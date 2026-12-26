#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>

namespace claw::frontend {

using namespace ownership_detail;

namespace ownership_detail {

bool isDefinitelyInitialized(StorageState state) {
    return state == StorageState::Initialized;
}

std::optional<bool> literalBoolCondition(const Expr* expr) {
    if (const auto* literal = dynamic_cast<const BoolExpr*>(expr)) {
        return literal->value;
    }
    if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
        if (unary->op == "not") {
            if (const auto inner = literalBoolCondition(unary->operand.get())) {
                return !*inner;
            }
        }
    }
    return std::nullopt;
}

// Borrow-carrier Maybe: Maybe[Str] and Maybe[Span[T]] (try_span).
// Mirrors the sema helper of the same name.
bool isBorrowedStrMaybeType(const ResolvedType& type) {
    if (type.name != "Maybe" || type.params.size() != 1) {
        return false;
    }
    const ResolvedType& payload = type.params.front();
    if (payload.isView() &&
        (payload.viewKind == "ref" || payload.viewKind == "ref mut")) {
        // Maybe[ref Str] (range view), Maybe[ref V]
        // (Map.get, 2026-12-24), and Maybe[ref mut V]
        // (Map.get_mut, 2026-12-26): the payload borrow is
        // rooted in the owner the Maybe came from, so the
        // carrier can be bound, picked, and returned from a
        // `ref mut` parameter exactly like its shared mirror,
        // with the exclusive borrow tracked on the owner.
        return payload.scopeName.empty() && payload.viewScope.empty();
    }
    return payload.name == "Span" && payload.params.size() == 1 &&
        payload.viewKind.empty();
}

bool isBorrowedSpanMaybeType(const ResolvedType& type) {
    // try_span result: the Span borrow lives in the Some payload,
    // so the whole Maybe is a borrow carrier like Maybe[ref Str];
    // the owner must not resize while it is live.
    return type.name == "Maybe" && type.params.size() == 1 &&
        type.params.front().name == "Span" && !type.params.front().isView() &&
        type.params.front().params.size() == 1;
}

bool isBorrowedArenaResultType(const ResolvedType& type) {
    // Arena/Pool try_get carrier and the as_c_str carrier
    // `Result[raw CStr, CStrError]`: the Ok payload borrows its
    // owner, so the whole Result is tracked as a borrow.
    return type.name == "Result" && type.params.size() == 2 &&
        type.params.front().isView() && type.params.front().viewScope.empty() &&
        ((type.params[1].name == "ArenaError" &&
          type.params[1].params.empty() &&
          type.params[1].viewKind.empty()) ||
         (type.params.front().name == "CStr" &&
          type.params.front().viewKind == "raw" &&
          type.params[1].name == "CStrError" &&
          type.params[1].params.empty() &&
          type.params[1].viewKind.empty()));
}

bool isBorrowCarrierType(const ResolvedType& type) {
    return type.isView() || type.name == "Span" || isBorrowedStrMaybeType(type) ||
        isBorrowedSpanMaybeType(type) || isBorrowedArenaResultType(type);
}

bool typeContainsFn(const ResolvedType& type) {
    if (type.name == "Fn") {
        return true;
    }
    for (const ResolvedType& param : type.params) {
        if (typeContainsFn(param)) {
            return true;
        }
    }
    return false;
}

bool isBorrowRootType(const ResolvedType& type) {
    // Any concrete local can be the root of a ref view, including plain
    // values such as Int32: the owner must not be mutated or moved while
    // the view is live, exactly as for owned shapes.
    return !type.isUnknown() && !type.isOpaqueExternal();
}

StorageState mergeStorageState(StorageState left, StorageState right) {
    if (left == right) {
        return left;
    }
    const auto isMaybe = [](StorageState state) {
        return state == StorageState::MaybeUninitialized ||
            state == StorageState::MaybeMoved ||
            state == StorageState::MaybeUnavailable;
    };
    // Joining a maybe-state with anything keeps the wider cause:
    // maybe-uninitialized joined with moved (or vice versa) is
    // unavailable for different reasons on different paths.
    if (left == StorageState::MaybeUnavailable ||
        right == StorageState::MaybeUnavailable) {
        return StorageState::MaybeUnavailable;
    }
    if (isMaybe(left) || isMaybe(right)) {
        const StorageState maybe = isMaybe(left) ? left : right;
        const StorageState other = isMaybe(left) ? right : left;
        if (other == StorageState::Initialized) {
            return maybe;
        }
        const bool maybeIsUninit = maybe == StorageState::MaybeUninitialized;
        const bool otherIsUninit = other == StorageState::Uninitialized;
        return maybeIsUninit == otherIsUninit
            ? maybe
            : StorageState::MaybeUnavailable;
    }
    if (left == StorageState::Initialized || right == StorageState::Initialized) {
        const StorageState other =
            left == StorageState::Initialized ? right : left;
        return other == StorageState::Uninitialized
            ? StorageState::MaybeUninitialized
            : StorageState::MaybeMoved;
    }
    // Uninitialized joined with Moved: unavailable either way.
    return StorageState::MaybeUnavailable;
}

std::string unavailableValueMessage(StorageState state, const std::string& name) {
    if (state == StorageState::Moved) {
        return "Use of moved value -> " + name + ". Hint: use the value before moving it, or call `clone()` when a separate owned copy is required.";
    }
    if (state == StorageState::MaybeMoved) {
        return "Use of possibly moved value -> " + name +
            ". Hint: an earlier loop iteration or branch may already have moved `" + name +
            "`; create the value inside the loop, assign a fresh value before using it again, or move a `clone()` instead.";
    }
    if (state == StorageState::MaybeUninitialized) {
        // No "mov" substring anywhere: the diagnostic code is
        // derived from the message and this is CAT0200, not the
        // moved-value CAT0201.
        return "Use of possibly uninitialized value -> " + name +
            ". Hint: `" + name + "` is assigned on some paths but not on "
            "every path reaching this use; assign it in the other branch "
            "too, or assign it before the branch.";
    }
    if (state == StorageState::MaybeUnavailable) {
        return "Use of possibly uninitialized value -> " + name +
            ". Hint: on some paths `" + name + "` was never assigned, and "
            "on others its value was already taken; assign a fresh value "
            "on every path before this use.";
    }
    return "Use of uninitialized value -> " + name +
        ". Hint: assign `" + name + "` a value before using it; an "
        "uninitialized `var` has no default value.";
}

bool isIndexedPathSegment(std::string_view segment) {
    return segment == "[]";
}

std::string formatBorrowTarget(const BorrowToken& token) {
    // A static Pool root keys on its module-qualified
    // identity (`src.lib::pool`), and the diagnostic keeps
    // that origin: an imported claim's static is not a name
    // in the caller's module, and two modules may each own
    // a `pool`. A claim whose module is unknown keys on the
    // bare name and is shown as exactly that, never with a
    // guessed module.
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
    if (!borrowPathsOverlap(left, right)) {
        return false;
    }
    // A reserved destination place (held across an
    // assignment's right-hand side) conflicts only with a
    // genuine `ref mut` borrow or mutation of the place:
    // a shared transient read that ends before the store
    // and a nested reservation of the same place are the
    // two-phase borrow the store itself performs.
    if (left.reservedPlace || right.reservedPlace) {
        const BorrowToken& other =
            left.reservedPlace ? right : left;
        return !other.reservedPlace &&
            other.viewKind == "ref mut";
    }
    return left.viewKind == "ref mut" || right.viewKind == "ref mut";
}

const BorrowToken* firstActiveBorrow(const TrackedVar& state) {
    return state.activeBorrows.empty() ? nullptr : &state.activeBorrows.front();
}

bool hasActiveBorrow(const TrackedVar& state) {
    return !state.activeBorrows.empty();
}

std::string borrowKindLabel(std::string_view viewKind) {
    return viewKind == "ref mut" ? "ref mut view" : "ref view";
}

std::string borrowConflictMessage(const BorrowToken& requested, const BorrowToken& existing) {
    if (existing.reservedPlace) {
        return "Cannot create " + borrowKindLabel(requested.viewKind) +
            " of `" + formatBorrowTarget(requested) +
            "` while the assignment to `" +
            formatBorrowTarget(existing) +
            "` is still evaluating its value. Hint: finish "
            "computing the value first, then assign it; the "
            "destination place is already borrowed for the "
            "store, so its owner cannot change underneath it.";
    }
    return "Cannot create " + borrowKindLabel(requested.viewKind) + " of `" +
        formatBorrowTarget(requested) + "` while `" + formatBorrowTarget(existing) +
        "` is still borrowed. Hint: end the existing view's scope before "
        "creating this one; a `ref mut` view cannot be alive together with "
        "any other view of the same value, so take the views one at a time.";
}

std::string ownerMutationConflictMessage(std::string_view ownerName, const BorrowToken& existing, std::string_view action) {
    return "Cannot " + std::string(action) + " `" + std::string(ownerName) +
        "` while `" + formatBorrowTarget(existing) + "` is still borrowed. Hint: end the view's scope before moving or replacing its owner.";
}

std::string pathMutationConflictMessage(std::string_view target, const BorrowToken& existing) {
    return "Cannot mutate `" + std::string(target) + "` while `" + formatBorrowTarget(existing) +
        "` is still borrowed. Hint: end the view's scope before mutating its "
        "owner" +
        (existing.viewKind == "ref mut"
             ? ", or mutate through the `ref mut` view you already hold."
             : "; a read-only `ref` view must be finished before the value "
               "changes under it.");
}

bool isArenaStaticCall(const Expr* callee) {
    const auto* member = dynamic_cast<const MemberExpr*>(callee);
    if (!member) {
        return false;
    }
    if (const auto* objectIdent = dynamic_cast<const IdentExpr*>(member->object.get())) {
        return objectIdent->name == "Arena" || objectIdent->name == "Pool" ||
            objectIdent->name == "Id";
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(member->object.get())) {
        const auto* headIdent = dynamic_cast<const IdentExpr*>(index->object.get());
        return headIdent && (headIdent->name == "Arena" || headIdent->name == "Pool" ||
            headIdent->name == "Id");
    }
    return false;
}

bool isArenaNewCall(const Expr* callee) {
    const auto* member = dynamic_cast<const MemberExpr*>(callee);
    return member && member->member == "new" && isArenaStaticCall(callee);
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
