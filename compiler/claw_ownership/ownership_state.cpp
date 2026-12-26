#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>

namespace claw::frontend {

using namespace ownership_detail;

ResolvedType OwnershipChecker::typeOfExpr(const Expr* expr) const {
    const ResolvedType* type = semantic->lookupExprType(expr);
    return type ? *type : makeUnknownType();
}

namespace {

// May-borrow lattice, same as sema: a slot that may hold a
// borrow capture on some path is View, else may-owned is
// Owned, else Plain.
TypeCategory joinCategory(TypeCategory left, TypeCategory right) {
    if (left == TypeCategory::View || right == TypeCategory::View) {
        return TypeCategory::View;
    }
    if (left == TypeCategory::Owned || right == TypeCategory::Owned) {
        return TypeCategory::Owned;
    }
    if (left == TypeCategory::Plain || right == TypeCategory::Plain) {
        return TypeCategory::Plain;
    }
    return left;
}

void joinFnCategoryTree(ResolvedType& target,
                        const ResolvedType& source) {
    if (target.name != source.name ||
        target.params.size() != source.params.size()) {
        return;
    }
    if (target.name == "Fn") {
        target.category = joinCategory(target.category, source.category);
    }
    for (size_t i = 0; i < target.params.size(); ++i) {
        joinFnCategoryTree(target.params[i], source.params[i]);
    }
}

} // namespace

void OwnershipChecker::copyFnCategories(ResolvedType& target,
                                        const ResolvedType& source) const {
    if (!target.viewKind.empty() || target.name != source.name ||
        target.params.size() != source.params.size() ||
        !typeContainsFnDeep(target)) {
        return;
    }
    if (target.name == "Fn") {
        target.category = source.category;
    }
    for (size_t i = 0; i < target.params.size(); ++i) {
        copyFnCategories(target.params[i], source.params[i]);
    }
}

bool OwnershipChecker::isTrackedOwned(const ResolvedType& type) const {
    return type.isOwned();
}

bool OwnershipChecker::shouldScheduleDrop(const TrackedVar& state) const {
    return isTrackedOwned(state.type) && state.storageState == StorageState::Initialized;
}

bool OwnershipChecker::shouldScheduleConditionalDrop(const TrackedVar& state) const {
    // A value is present on some paths and absent (never
    // assigned, or already moved) on others. Dropping
    // unconditionally would drop uninitialized/moved storage;
    // dropping never would leak on the paths that assigned.
    // The hidden drop flag decides at runtime (ratified design decision,
    // 2026-12-22); reads still need no runtime check because
    // definite assignment proves them statically.
    return isTrackedOwned(state.type) &&
        (state.storageState == StorageState::MaybeUninitialized ||
         state.storageState == StorageState::MaybeMoved ||
         state.storageState == StorageState::MaybeUnavailable);
}

void OwnershipChecker::mergeTrackedState(TrackedVar& target, const TrackedVar& source) const {
    // The merged slot may hold either branch's literal: join
    // the Fn category tree so a borrow literal on one path
    // keeps the slot View (not consumed by a call argument)
    // and a move literal on one path keeps it Owned.
    joinFnCategoryTree(target.type, source.type);
    target.storageState = mergeStorageState(target.storageState, source.storageState);
    target.isStaticBorrow = target.isStaticBorrow && source.isStaticBorrow;
    // If either branch still holds the closure capture, a later move
    // may move the capture, so the merged binding stays a capture.
    target.isClosureCapture = target.isClosureCapture || source.isClosureCapture;
    target.declaredUninitialized =
        target.declaredUninitialized || source.declaredUninitialized;
    for (const auto& borrow : source.activeBorrows) {
        // Token equality ignores borrowId/carrierBindingKey so
        // the same borrow snapshot on both paths joins as one,
        // but two distinct borrows of the same root acquired
        // on different paths (a carrier's own token on one
        // path, the clone a move-capture closure adopted on
        // the other) are separate may-guards: dropping either
        // loses the carrier identity last-use release and
        // rebind kill key on, so the surviving token either
        // never releases (false reject after the closure is
        // rebound) or releases while the closure is still
        // live. Keep both when their ids differ; a transient
        // token (id 0) still joins by equality.
        const bool present = std::any_of(
            target.activeBorrows.begin(), target.activeBorrows.end(),
            [&](const BorrowToken& existing) {
                return existing == borrow &&
                    (borrow.borrowId == 0 ||
                     existing.borrowId == borrow.borrowId);
            });
        if (!present) {
            target.activeBorrows.push_back(borrow);
        }
    }
    if (target.storageState != StorageState::Initialized || target.lexicalBorrow != source.lexicalBorrow) {
        target.lexicalBorrow.reset();
    }
}

std::unordered_map<std::string, TrackedVar> OwnershipChecker::retainExistingStates(
    const std::unordered_map<std::string, TrackedVar>& baseline,
    const std::unordered_map<std::string, TrackedVar>& current) const {
    auto retained = baseline;
    for (auto& [name, state] : retained) {
        const auto it = current.find(name);
        if (it != current.end()) {
            state = it->second;
        }
    }
    return retained;
}

} // namespace claw::frontend
