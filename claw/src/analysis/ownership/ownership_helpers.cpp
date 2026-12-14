#include "analysis/ownership/ownership_internal.h"

#include "analysis/sema.h"
#include "ast/ast.h"

#include <algorithm>

namespace claw::frontend {

using namespace ownership_detail;

namespace ownership_detail {

bool isDefinitelyInitialized(StorageState state) {
    return state == StorageState::Initialized;
}

bool isBorrowedStrMaybeType(const ResolvedType& type) {
    return type.name == "Maybe" && type.params.size() == 1 &&
        type.params.front().name == "Str" && type.params.front().isView() &&
        type.params.front().viewKind == "look" && type.params.front().params.empty();
}

bool isBorrowCarrierType(const ResolvedType& type) {
    return type.isView() || type.name == "Span" || isBorrowedStrMaybeType(type);
}

bool isBorrowRootType(const ResolvedType& type) {
    return type.isOwned() || isBorrowCarrierType(type);
}

StorageState mergeStorageState(StorageState left, StorageState right) {
    return left == right ? left : StorageState::MaybeUninitialized;
}

std::string unavailableValueMessage(StorageState state, const std::string& name) {
    if (state == StorageState::Moved) {
        return "Use of moved value -> " + name + ". Hint: use the value before moving it, or call `clone()` when a separate owned copy is required.";
    }
    return "Use of uninitialized value -> " + name;
}

bool isIndexedPathSegment(std::string_view segment) {
    return segment == "[]";
}

std::string formatBorrowTarget(const BorrowToken& token) {
    std::string text = token.rootName;
    for (const auto& segment : token.accessPath) {
        if (isIndexedPathSegment(segment)) {
            text += "[]";
        } else {
            text += "." + segment;
        }
    }
    return text;
}

bool borrowPathsOverlap(const BorrowToken& left, const BorrowToken& right) {
    if (left.rootBindingIdentity.empty() || right.rootBindingIdentity.empty() ||
        left.rootBindingIdentity != right.rootBindingIdentity) {
        return false;
    }

    const size_t shared = std::min(left.accessPath.size(), right.accessPath.size());
    for (size_t i = 0; i < shared; ++i) {
        if (left.accessPath[i] != right.accessPath[i]) {
            return isIndexedPathSegment(left.accessPath[i]) || isIndexedPathSegment(right.accessPath[i]);
        }
        if (isIndexedPathSegment(left.accessPath[i])) {
            return true;
        }
    }

    return true;
}

bool borrowPathIsPrefix(const BorrowToken& prefix, const BorrowToken& value) {
    if (prefix.rootBindingIdentity.empty() || value.rootBindingIdentity.empty() ||
        prefix.rootBindingIdentity != value.rootBindingIdentity ||
        prefix.accessPath.size() > value.accessPath.size()) {
        return false;
    }

    for (size_t i = 0; i < prefix.accessPath.size(); ++i) {
        if (prefix.accessPath[i] != value.accessPath[i]) {
            return false;
        }
        if (isIndexedPathSegment(prefix.accessPath[i]) && i + 1 != prefix.accessPath.size()) {
            return false;
        }
    }

    return true;
}

bool borrowTokensConflict(const BorrowToken& left, const BorrowToken& right) {
    return borrowPathsOverlap(left, right) && (left.viewKind == "edit" || right.viewKind == "edit");
}

const BorrowToken* firstActiveBorrow(const TrackedVar& state) {
    return state.activeBorrows.empty() ? nullptr : &state.activeBorrows.front();
}

bool hasActiveBorrow(const TrackedVar& state) {
    return !state.activeBorrows.empty();
}

std::string borrowKindLabel(std::string_view viewKind) {
    return viewKind == "edit" ? "ref mut view" : "ref view";
}

std::string borrowConflictMessage(const BorrowToken& requested, const BorrowToken& existing) {
    return "Cannot create " + borrowKindLabel(requested.viewKind) + " of `" +
        formatBorrowTarget(requested) + "` while `" + formatBorrowTarget(existing) +
        "` is still borrowed.";
}

std::string ownerMutationConflictMessage(std::string_view ownerName, const BorrowToken& existing, std::string_view action) {
    return "Cannot " + std::string(action) + " `" + std::string(ownerName) +
        "` while `" + formatBorrowTarget(existing) + "` is still borrowed. Hint: end the view's scope before moving or replacing its owner.";
}

std::string pathMutationConflictMessage(std::string_view target, const BorrowToken& existing) {
    return "Cannot mutate `" + std::string(target) + "` while `" + formatBorrowTarget(existing) + "` is still borrowed.";
}

bool isArenaNewCall(const Expr* callee) {
    const auto* member = dynamic_cast<const MemberExpr*>(callee);
    if (!member) {
        return false;
    }
    const auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get());
    return objectIdent && objectIdent->name == "Arena" && member->member == "new";
}

bool isAnchorStaticConstructorCall(const Expr* callee) {
    const auto* member = dynamic_cast<const MemberExpr*>(callee);
    if (!member) {
        return false;
    }
    const auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get());
    return objectIdent && objectIdent->name == "Anchor" && member->member == "new";
}

void releaseBorrowTokenInStateMap(
    std::unordered_map<std::string, TrackedVar>& stateMap,
    const BorrowToken& token) {
    const auto it = stateMap.find(token.rootName);
    if (token.rootBindingIdentity.empty() || it == stateMap.end() || !isBorrowRootType(it->second.type) ||
        it->second.bindingIdentity != token.rootBindingIdentity) {
        return;
    }

    auto& borrows = it->second.activeBorrows;
    const auto match = std::find(borrows.rbegin(), borrows.rend(), token);
    if (match != borrows.rend()) {
        borrows.erase(std::prev(match.base()));
    }
}

} // namespace ownership_detail

} // namespace claw::frontend
