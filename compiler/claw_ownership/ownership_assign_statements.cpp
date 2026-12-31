#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/range_literal.h"

#include <algorithm>
#include <iterator>
#include <unordered_set>

namespace claw::frontend {

using namespace ownership_detail;
void OwnershipChecker::checkAssignStmt(AssignStmt* assign) {
        if (assign->op != "=") {
            checkExpr(assign->target.get(), false);
        } else if (auto* index = dynamic_cast<IndexExpr*>(assign->target.get())) {
            checkExpr(index->object.get(), false);
            checkExpr(index->index.get(), false);
        }
    if (checkIdentAssignStmt(assign)) {
        return;
    }
    checkPlaceAssignStmt(assign);
}

bool OwnershipChecker::checkIdentAssignStmt(AssignStmt* assign) {
    if (auto* ident = dynamic_cast<IdentExpr*>(assign->target.get())) {
            const size_t closureFrameDepth =
                pendingClosureCaptureFrames.size();
            const ResolvedType assignedValueType = assign->value ? typeOfExpr(assign->value.get()) : makeUnknownType();
            const bool provenIndependentTuple =
                assign->value && assign->op == "=" &&
                assignedValueType.name == "Tuple" &&
                tupleValueProvenIndependent(
                    assign->value.get());
            auto it = varStates.find(ident->name);
            bool siblingRetargeted = false;
            if (it != varStates.end() && assign->value &&
                assign->op == "=") {
                const auto* rhsBorrowEarly =
                    dynamic_cast<const BorrowExpr*>(
                        assign->value.get());
                const bool writeThroughEarly =
                    semantic &&
                    semantic->isRefMutWriteThrough(
                        it->second.type,
                        assignedValueType,
                        rhsBorrowEarly &&
                            rhsBorrowEarly->isMutable);
                if (writeThroughEarly) {
                    // A guarded sibling stored through a
                    // slot carrier (`g = m` from
                    // `try_get_mut`/`get_mut`) into a
                    // known-harmless old element
                    // retargets its guard to the
                    // ultimate container before the
                    // move is checked, exactly as the
                    // element/field/Span assign forms.
                    // The plain-maker transfer below
                    // would retarget the same guard to
                    // the payload binding that dies at
                    // the end of the `pick`, so it runs
                    // only when this store did not
                    // qualify.
                    siblingRetargeted =
                        markAssignSiblingTransfer(assign);
                }
                if (!siblingRetargeted) {
                    const auto targetPosition =
                        findBindingPosition(
                            it->second.bindingIdentity);
                    markPlainMakerTransfer(
                        assign->value.get(), ident->name,
                        targetPosition.has_value()
                            ? targetPosition->first
                            : scopeStack.size(),
                        it->second.isParameter);
                }
            }
            if (it != varStates.end() && assign->value) {
                if (it->second.type->isUnknown() && !assignedValueType.isUnknown() && !assignedValueType.isOpaqueExternal()) {
                    it->second.type = assignedValueType;
                }
                // A write-through into borrowed storage moves
                // an owned right-hand side in, exactly like a
                // field store; only a carrier rebind/acquisition
                // leaves the value unconsumed.
                const auto* rhsBorrow =
                    dynamic_cast<const BorrowExpr*>(assign->value.get());
                const bool writeThroughValue = semantic &&
                    semantic->isRefMutWriteThrough(
                        it->second.type, assignedValueType,
                        rhsBorrow && rhsBorrow->isMutable);
                const bool consumeValue = assignedValueType.isOwned() &&
                    (!isBorrowCarrierType(it->second.type) ||
                     writeThroughValue);
                const auto boundCalls =
                    registerBoundStoreTargets(
                        assign->value.get(),
                        ident->name);
                checkExpr(assign->value.get(), consumeValue);
                unregisterBoundStoreTargets(
                    boundCalls, ident->name);
            } else if (assign->value) {
                checkExpr(assign->value.get(), assignedValueType.isOwned());
            }

            if (!pathReachable) {
                return true;
            }

            // Checking the value can replace varStates wholesale
            // (an `if`/`pick` expression merges its branch states
            // by assignment), which invalidates the iterator
            // found above; re-find the target in the merged map
            // instead of reading through a dangling iterator
            // (`part = if flag { Some(5) } else { None }` crashed
            // the checker with bad_alloc).
            it = varStates.find(ident->name);
            if (it != varStates.end()) {
                auto& state = it->second;
                if (assign->op == "=" &&
                    isBorrowCarrierType(state.type) &&
                    state.type->viewKind == "ref mut") {
                    // The slot now holds the assigned
                    // value: its known-harmless proof
                    // ends unless that value is itself
                    // known harmless, so a second
                    // guarded assign through the same
                    // slot keeps the conflict.
                    eraseHarmlessCarrierAssignPlace(assign);
                }
                if (hasActiveBorrow(state) &&
                    claimStoredGuardReport(state)) {
                    if (const auto* borrow = firstActiveBorrow(state)) {
                        reportError(assign, ownerConflictMessage(ident->name, *borrow, "assign to"));
                    } else {
                        reportError(assign, "Cannot assign to `" + ident->name + "` while a view of it is still in use. Hint: end the view's scope before assigning, or assign through `ref mut` instead.");
                    }
                }

                // Assigning through a `ref mut` carrier writes
                // to the borrowed storage (the shared sema
                // isRefMutWriteThrough predicate: an owned/plain
                // replacement value, or a plain value copying
                // out of another borrow in the swap form), and
                // compound assignment never rebinds either. Both
                // keep the carrier's lexical borrow live:
                // releasing it here let a second `ref mut`, an
                // arena/pool `reset`, or any other exclusive use
                // alias the still-live carrier. Only a plain `=`
                // rebind of a carrier (a read-only `ref`, a
                // Span, a Result carrier) releases the old
                // borrow and acquires the new one.
                const auto* rhsBorrow =
                    dynamic_cast<const BorrowExpr*>(assign->value.get());
                const bool writeThroughRefMut = semantic &&
                    semantic->isRefMutWriteThrough(
                        state.type, assignedValueType,
                        rhsBorrow && rhsBorrow->isMutable);
                const bool writeThroughCarrier =
                    isBorrowCarrierType(state.type) &&
                    (assign->op != "=" || writeThroughRefMut);

                // Deferred `val` (ratified design decision, 2026-12-22): the plain
                // `=` assignment that initializes it is legal
                // exactly when the binding is still uninitialized
                // on every path reaching here. Already live (or
                // moved away) means this is a second assignment;
                // maybe-live means some path already assigned.
                // The same state machine rejects a second
                // assignment in a loop/scan body, because the
                // back edge joins the initialized state into the
                // next iteration's entry.
                if (assign->op == "=" && !writeThroughCarrier &&
                    !state.isMutableStorage && state.declaredUninitialized) {
                    if (state.storageState == StorageState::Initialized ||
                        state.storageState == StorageState::Moved) {
                        reportError(
                            assign,
                            "Cannot assign to `" + ident->name +
                                "` because it is already initialized. Hint: a `val` "
                                "declared without an initializer is assigned exactly "
                                "once; declare it with `var` if it must change, or "
                                "bind the new value with a new `val`.");
                    } else if (state.storageState != StorageState::Uninitialized) {
                        reportError(
                            assign,
                            "Cannot assign to `" + ident->name +
                                "` because it may already be initialized on some "
                                "path reaching this assignment. Hint: assign a "
                                "deferred `val` on every path exactly once, for "
                                "example in both branches of an `if`/`else`, or "
                                "declare it with `var` if it must change.");
                    }
                }
                // A deferred `ref mut` carrier is acquired by its
                // first assignment; retargeting a live one stays
                // rejected (sema cannot tell the two apart, the
                // dataflow state can).
                if (assign->op == "=" && !writeThroughCarrier &&
                    state.type->viewKind == "ref mut" &&
                    assignedValueType.viewKind == "ref mut" &&
                    state.storageState != StorageState::Uninitialized &&
                    (state.isMutableStorage || !state.declaredUninitialized)) {
                    ResolvedType peeledType = semantic
                        ? semantic->refMutPointeeType(state.type)
                              .value_or(
                                  ResolvedType(state.type))
                        : ResolvedType(state.type);
                    peeledType.viewKind.clear();
                    peeledType.viewScope.clear();
                    if (!rhsBorrow && semantic &&
                        !semantic->isPlainCopyType(peeledType)) {
                        // The swap form with an owned pointee:
                        // copying it out would move out of
                        // borrowed storage (the sema message).
                        reportError(
                            assign,
                            "Cannot copy owned `" + peeledType.describe() +
                                "` out of a borrow into '" + ident->name +
                                "': that would move out of borrowed storage. Hint: "
                                "move an owned value in with `" +
                                ident->name + " = value` instead.");
                    } else {
                        reportError(
                            assign,
                            "Cannot rebind `ref mut` view binding '" + ident->name +
                                "' to a different value. Hint: bind a new view with a new `val` in a narrower scope, or write through the existing view with `" +
                                ident->name + " = value`.");
                    }
                }
                // Writing through a carrier reads the carrier
                // itself, so a deferred carrier must be acquired
                // before any write-through.
                if (assign->op == "=" && writeThroughCarrier &&
                    state.storageState != StorageState::Initialized) {
                    reportError(
                        assign, unavailableValueMessage(state.storageState, ident->name));
                }
                if (writeThroughCarrier) {
                    checkWriteThroughCarrier(assign, state);
                    if (assign->op == "=" && semantic &&
                        state.type->viewKind == "ref mut" &&
                        semantic->refMutPointeeType(state.type)) {
                        ResolvedType peeledType =
                            *semantic->refMutPointeeType(state.type);
                        // Replacing the pointee drops the old
                        // owned value exactly once, at the
                        // owner's address, after the right-hand
                        // side has been evaluated (the MIR
                        // drops-before-statement slot), and the
                        // store-through reinitializes the slot.
                        // A plain pointee has nothing to drop; a
                        // compound assignment computes from the
                        // old value and never reaches here.
                        if (peeledType.isOwned() ||
                            peeledType.isGeneric ||
                            typeContainsFnDeep(peeledType)) {
                            recordDropBeforeStmt(
                                assign, ident->name, peeledType,
                                ident->backendBindingKey, false);
                        }
                        // Storing a value that holds a closure
                        // into borrowed storage is an escape
                        // like a field store: adopt the capture
                        // guard on the carrier and scope-check
                        // it there, so a borrow-capture closure
                        // cannot outlive its captures through
                        // the owner. (A direct borrow-capture
                        // literal is already rejected by sema;
                        // an aggregate payload is the route that
                        // would slip.)
                        if (typeContainsFnDeep(peeledType) &&
                            assign->value) {
                            adoptClosureValue(
                                assign->value.get(),
                                state.backendBindingKey,
                                closureFrameDepth, ident->name);
                            // The stored value lives in
                            // the ultimate container the
                            // carrier writes through
                            // (`slot = claimer` from
                            // `get_mut`), not in the
                            // carrier binding that dies
                            // with its branch: adopt the
                            // capture guard and claim
                            // summary there too, at the
                            // carrier's place, or
                            // mutating the captured owner
                            // / claiming beside a live
                            // handle after extraction
                            // read stale storage / panicked
                            // (integrasi43 audit).
                            recordClaimSummary(
                                state.backendBindingKey,
                                ident->name,
                                claimSummaryOf(
                                    assign->value.get()));
                            for (const auto& [ultimateKey,
                                              ultimateName,
                                              ultimatePath] :
                                 successorUltimatePlaces(
                                     ident)) {
                                if (ultimateKey ==
                                    state.backendBindingKey) {
                                    continue;
                                }
                                adoptClosureValue(
                                    assign->value.get(),
                                    ultimateKey,
                                    closureFrameDepth,
                                    ultimateName);
                                recordClaimSummary(
                                    ultimateKey, ultimateName,
                                    prefixedClaimSummary(
                                        claimSummaryOf(
                                            assign->value
                                                .get()),
                                        ultimatePath));
                            }
                            if (const auto targetPosition =
                                    findBindingPosition(
                                        state.bindingIdentity)) {
                                checkClosureCarrierScope(
                                    assign, state.backendBindingKey,
                                    targetPosition->first,
                                    ident->name, state.isParameter);
                            }
                        }
                    }
                } else if (isBorrowCarrierType(state.type) ||
                           typeContainsFnDeep(state.type)) {
                    releaseLexicalBorrow(state);
                    state.lexicalBorrow.reset();
                    if (!typeContainsFnDeep(state.type)) {
                        // A view carrier rebind kills every token
                        // the previous value acquired, including
                        // the multi-root tokens of a closure-call
                        // result; a closure carrier's adopt below
                        // clones before it kills, so `f = stash(f)`
                        // stays guarded.
                        releaseClosureCaptureTokens(
                            state.backendBindingKey);
                    }
                    if (typeContainsFnDeep(state.type)) {
                        // A closure value owns its environment:
                        // replacing it drops the old environment
                        // exactly once, like any owned rebind.
                        // (Borrow carriers own nothing to drop.)
                        if (shouldScheduleDrop(state) ||
                            shouldScheduleConditionalDrop(state)) {
                            recordDropBeforeStmt(
                                assign, ident->name, state.type,
                                ident->backendBindingKey,
                                shouldScheduleConditionalDrop(state));
                        }
                    }
                    if (typeContainsFnDeep(state.type) && assign->value) {
                        adoptClosureValue(assign->value.get(),
                                          state.backendBindingKey,
                                          closureFrameDepth, ident->name);
                        // The receiving binding may not sit in an
                        // outer scope than a captured owner, or
                        // the closure could be called after the
                        // owner drops (the MIR build rejection,
                        // pulled into `check`); a container
                        // wrapper does not launder the escape.
                        if (const auto targetPosition =
                                findBindingPosition(state.bindingIdentity)) {
                            // A keeping store later in
                            // this branch may retarget
                            // the guard to an outer
                            // container (`carrier = m()`
                            // then `olds.push(Bag { fs:
                            // vec[m] })`): defer the
                            // depth-only escape to the
                            // owner frame's exit
                            // (integrasi57 residual).
                            const bool savedDefer =
                                deferCarrierScopeEscape;
                            deferCarrierScopeEscape = true;
                            checkClosureCarrierScope(
                                assign, state.backendBindingKey,
                                targetPosition->first, ident->name,
                                state.isParameter);
                            deferCarrierScopeEscape =
                                savedDefer;
                        }
                    }
                    if (assign->value &&
                        isBorrowCarrierType(state.type)) {
                        // Carrier result of a closure literal
                        // call: tag its capture clone to this
                        // binding (after the old value's tokens
                        // were killed above, so the new clone
                        // is not killed with them).
                        tagPendingClosureCaptures(
                            state.backendBindingKey,
                            closureFrameDepth);
                    }
                    if (assign->value) {
                        std::optional<BorrowToken> token;
                        if (!carrierNeedsCandidateTokens(assign->value.get()) &&
                            (token = resolveBorrowToken(assign->value.get(), state.type))) {
                            token->borrowId = nextBorrowId++;
                            token->carrierBindingKey = state.backendBindingKey;
                            const auto targetPosition = findBindingPosition(state.bindingIdentity);
                            if (!targetPosition.has_value() || !borrowFitsBindingScope(*token, *targetPosition)) {
                                reportError(
                                    assign,
                                    "Borrowed view `" + state.type->describe() + "` would still be in use after the value it refers to is gone. Hint: keep the view inside the block where its owner lives, or return a view only from a ref parameter.");
                            } else if (acquireBorrowToken(*token, assign->value.get())) {
                                state.lexicalBorrow = token;
                            }
                        } else if (isBorrowCarrierType(state.type)) {
                            if (const auto targetPosition =
                                    findBindingPosition(
                                        state.bindingIdentity)) {
                                const auto acquired =
                                    acquireCarrierCandidateTokens(
                                        assign->value.get(), state.type,
                                        state.backendBindingKey, assign,
                                        targetPosition->first, true);
                                if (!acquired.empty()) {
                                    state.lexicalBorrow =
                                        acquired.front();
                                }
                            }
                        }
                    }
                } else {
                    if (shouldScheduleDrop(state) ||
                        shouldScheduleConditionalDrop(state)) {
                        recordDropBeforeStmt(
                            assign, ident->name, state.type, ident->backendBindingKey,
                            shouldScheduleConditionalDrop(state));
                    }
                    state.activeBorrows.clear();
                }
                if (assign->op == "=" &&
                    !writeThroughCarrier) {
                    state.provenAtMostOnePlaces =
                        assign->value
                            ? provenAtMostOnePlacesOf(
                                  assign->value.get())
                            : std::set<std::vector<
                                  std::string>>{};
                    state.provenAtMostOneElement =
                        state.provenAtMostOnePlaces
                            ->count(std::vector<
                                    std::string>{}) != 0;
                    state.provenExactElementCounts =
                        assign->value
                            ? provenExactCountsOf(
                                  assign->value.get())
                            : std::map<
                                  std::vector<
                                      std::string>,
                                  size_t>{};
                    state.provenIndependentTuple =
                        provenIndependentTuple;
                    state.provenWritableSpan =
                        assign->value &&
                        exprProvenWritableSpan(
                            assign->value.get());
                    state.knownHarmlessPlaces =
                        assign->value
                            ? knownHarmlessPlacesOf(
                                  assign->value.get())
                            : std::nullopt;
                    if (assign->value) {
                        recordClosurePairIndependent(
                            ident->name,
                            assign->value.get());
                        recordClosureWritableSpan(
                            ident->name,
                            assign->value.get());
                    }
                }
                if (assign->op != "=" ||
                    writeThroughCarrier) {
                    updateAtMostOneProofForAssign(
                        assign->target.get(),
                        assign->value.get(),
                        assign->op == "=");
                }
                applyPlainMakerTransfers(ident->name);
                applyBoundStoreTransfers(assign->value.get(),
                                      ident->name);
                state.storageState = StorageState::Initialized;
                if (!writeThroughCarrier) {
                    state.isStaticBorrow = isStaticBorrowExpr(assign->value.get());
                    // The slot now holds the assigned literal:
                    // its Fn category follows the value, not
                    // the declaration. Without this a slot
                    // declared with a move literal and rebound
                    // to a borrow literal stayed Owned, so a
                    // call-only use consumed it and the loop
                    // back edge reported possibly-moved instead
                    // of letting the escape gate judge the
                    // borrow literal (and the reverse rebind
                    // stayed View, so a stored move literal was
                    // never consumed).
                    if (assign->op == "=") {
                        copyFnCategories(state.type.mut(), assignedValueType);
                    }
                }
            }
            return true;
    }
    return false;
}

} // namespace claw::frontend
