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
    // The hidden drop flag decides at runtime (Setya,
    // 2026-12-22); reads still need no runtime check because
    // definite assignment proves them statically.
    return isTrackedOwned(state.type) &&
        (state.storageState == StorageState::MaybeUninitialized ||
         state.storageState == StorageState::MaybeMoved ||
         state.storageState == StorageState::MaybeUnavailable);
}

void OwnershipChecker::mergeTrackedState(TrackedVar& target, const TrackedVar& source) const {
    target.storageState = mergeStorageState(target.storageState, source.storageState);
    target.isStaticBorrow = target.isStaticBorrow && source.isStaticBorrow;
    // If either branch still holds the closure capture, a later move
    // may move the capture, so the merged binding stays a capture.
    target.isClosureCapture = target.isClosureCapture || source.isClosureCapture;
    target.declaredUninitialized =
        target.declaredUninitialized || source.declaredUninitialized;
    for (const auto& borrow : source.activeBorrows) {
        if (std::find(target.activeBorrows.begin(), target.activeBorrows.end(), borrow) == target.activeBorrows.end()) {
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
