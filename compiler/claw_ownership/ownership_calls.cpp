#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"


namespace claw::frontend {

using namespace ownership_detail;

void OwnershipChecker::checkCallExpr(CallExpr* call) {
    // Length-proof maintenance (see
    // ownership_at_most_one.cpp): a growth store, a
    // helper/method receiving a place mutably, or a
    // closure invocation mutating a captured
    // collection ends the at-most-one-element proof of
    // the place it may grow -- through aliases,
    // fields, and indexes alike -- before the call is
    // checked, so a scan after it is a may-repeat scan
    // again. Shrinking keeps the proof and
    // clear/reset prove the place empty.
    updateAtMostOneProofForCall(call);
    // Known-harmless element places (see
    // TrackedVar::knownHarmlessPlaces) survive plain
    // reads and growth stores of a known harmless
    // element: any other call that receives the
    // root by `ref mut`, by value, or as a mutating
    // receiver may replace an element, so the proof
    // ends here. A shared `ref` hand-off and builtin
    // header/view reads (including the `get_mut` /
    // `try_get_mut` slot derivation, whose assign
    // through the payload ends the proof) keep it.
    {
        const auto earlyMethod =
            resolveMethodSignature(call->callee.get());
        const bool builtinRead =
            earlyMethod.has_value() &&
            earlyMethod->isBuiltin &&
            (earlyMethod->name == "len" || earlyMethod->name == "chars_count" ||
             earlyMethod->name == "is_empty" ||
             earlyMethod->name == "capacity" ||
             earlyMethod->name == "contains" ||
             earlyMethod->name == "span" ||
             earlyMethod->name == "try_span" ||
             earlyMethod->name == "get" ||
             earlyMethod->name == "try_get" ||
             earlyMethod->name == "get_mut" ||
             earlyMethod->name == "try_get_mut");
        const bool growthStoreCall =
            earlyMethod.has_value() &&
            earlyMethod->isBuiltin &&
            (earlyMethod->name == "push" ||
             earlyMethod->name == "try_push" ||
             earlyMethod->name == "alloc" ||
             earlyMethod->name == "try_alloc" ||
             earlyMethod->name == "insert" ||
             earlyMethod->name == "replace");
        const auto clearRoot = [&](const Expr* place) {
            const Expr* root = place;
            while (root) {
                if (const auto* member =
                        dynamic_cast<const MemberExpr*>(
                            root)) {
                    root = member->object.get();
                } else if (const auto* index =
                               dynamic_cast<
                                   const IndexExpr*>(
                                   root)) {
                    root = index->object.get();
                } else if (const auto* borrow =
                               dynamic_cast<
                                   const BorrowExpr*>(
                                   root)) {
                    root = borrow->target.get();
                } else {
                    break;
                }
            }
            if (const auto* ident =
                    dynamic_cast<const IdentExpr*>(root)) {
                const auto it = varStates.find(ident->name);
                if (it != varStates.end()) {
                    it->second.knownHarmlessPlaces =
                        std::nullopt;
                }
                // The proof lives on the ultimate owned
                // root(s) an alias/carrier points at:
                // mutating through the alias ends it
                // there too, or a later assign into the
                // element the alias stored unknown
                // would read a stale known-harmless
                // proof.
                for (const auto& [key, name, placePath] :
                     successorUltimatePlaces(ident)) {
                    (void)key;
                    (void)placePath;
                    const auto ultimate =
                        varStates.find(name);
                    if (ultimate != varStates.end()) {
                        ultimate->second
                            .knownHarmlessPlaces =
                            std::nullopt;
                    }
                }
            }
        };
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(
                    call->callee.get())) {
            if (growthStoreCall) {
                recordGrowthStoreHarmless(call);
            } else if (!builtinRead) {
                clearRoot(member->object.get());
            }
        } else {
            clearRoot(call->callee.get());
        }
        for (const auto& arg : call->args) {
            if (!arg) {
                continue;
            }
            if (const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(
                        arg.get());
                borrow && !borrow->isMutable) {
                continue;
            }
            if (typeOfExpr(arg.get()).viewKind == "ref") {
                continue;
            }
            clearRoot(arg.get());
        }
    }
    checkHelperDropMutation(call);
    // A borrow-capture closure literal created while
    // evaluating this call (the immediate callee, an
    // argument, or nested inside either) is consumed by the
    // call when the result carries no borrow and no closure:
    // its capture borrow ends here, so the owner may change
    // after the call. A carrier/Fn result may still read
    // through the capture, so its guard travels to the
    // receiving binding/argument/scrutinee instead. The
    // callee must also be one that cannot keep the closure
    // (see finishTransient): a storing route keeps the guard
    // lexical, so a later owner mutation still conflicts.
    const size_t transientFrameDepth =
        pendingClosureCaptureFrames.size();
    std::optional<MethodSignature> methodSignature;
    const auto finishTransient = [&]() {
        const ResolvedType resultType = typeOfExpr(call);
        if (typeCarriesBorrow(resultType) ||
            typeContainsFnDeep(resultType)) {
            return;
        }
        // Only a call that cannot keep the closure ends its
        // capture borrow: an immediate literal, a plain named
        // `fn`, a choice/Anchor constructor wrapping a scalar
        // result, or a method whose receiver is not `ref mut`
        // and which is not a storing builtin. A `ref mut`
        // argument is a place the callee could store the
        // closure through (`stash(ref mut holder, || s[0])`
        // keeps the guard, so mutating the owner before the
        // stored closure runs still conflicts), and calling a
        // closure value may store the argument in its
        // environment for a later call.
        bool hasRefMutArg = false;
        for (const auto& arg : call->args) {
            if (!arg) {
                continue;
            }
            if (const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(arg.get());
                borrow && borrow->isMutable) {
                hasRefMutArg = true;
            }
            if (typeOfExpr(arg.get()).viewKind == "ref mut") {
                hasRefMutArg = true;
            }
        }
        if (hasRefMutArg) {
            return;
        }
        const bool storingBuiltin =
            methodSignature.has_value() && methodSignature->isBuiltin &&
            (methodSignature->name == "push" ||
             methodSignature->name == "try_push" ||
             methodSignature->name == "alloc" ||
             methodSignature->name == "try_alloc" ||
             methodSignature->name == "insert" ||
             methodSignature->name == "replace");
        const bool constructorCall =
            isAnchorStaticConstructorCall(call->callee.get()) ||
            (semantic != nullptr &&
             semantic->result().choiceConstructors.count(call) != 0);
        const bool calleeCannotKeep =
            constructorCall ||
            dynamic_cast<const ClosureExpr*>(call->callee.get()) !=
                nullptr ||
            (dynamic_cast<const IdentExpr*>(call->callee.get()) !=
                 nullptr &&
             resolveCallSignature(call->callee.get()) != nullptr) ||
            (methodSignature.has_value() && !storingBuiltin &&
             methodSignature->receiverType.viewKind != "ref mut");
        if (calleeCannotKeep) {
            releaseTransientBorrowCaptures(transientFrameDepth);
        }
    };
    if (isArenaStaticCall(call->callee.get())) {
        // Arena[T].new() takes no value arguments; the encoded type
        // argument is not a value expression to ownership-check.
        return;
    }
    // A builtin container store stamps the stored
    // closure's claim summary onto the receiver place, so
    // extracting it later (`pop`, `get`, `span()[i]`)
    // conflicts on a second live claim exactly as
    // extracting from a literal does.
    recordClaimContainerStore(call);
    recordCallStoreClaimEffects(call);
    methodSignature = resolveMethodSignature(call->callee.get());
    // Plain-`fn` provenance aliases between the inputs,
    // recorded before the receiver/arguments evaluate
    // and consume the bindings the candidate set reads.
    const FunctionSignature* scanSignature =
        resolveCallSignature(call->callee.get());
    const ProvParamCallFrame provFrame =
        scanSignature || methodSignature.has_value()
            ? provParamScanCall(call, scanSignature,
                                methodSignature)
            : provParamScanClosureCall(call);
    const bool provDeferred = !provFrame.aliases.empty();
    if (provDeferred) {
        provParamDeferStack.push_back(provFrame.aliases);
    }
    const auto finishProvParam = [&]() {
        if (provDeferred) {
            provParamDeferStack.pop_back();
        }
    };
    // A bound extraction kept intact (`val gone =
    // table.remove(ref key)`, `val gone =
    // take_pop(ref mut bags)`) clones the
    // container's stored-element guards onto the
    // keeping place and exempts this call's
    // receiver/target mutation from them, before
    // either is acquired below (integrasi60
    // residual). A discard or consuming extraction
    // registers nothing and keeps the extracting
    // conflict.
    markExtractionTransfer(call);
    // An owned receiver is checked below in its consuming context. Traversing
    // the callee here as well would evaluate a temporary receiver's arguments
    // twice, spuriously consuming an owned argument for a second time.
    if (!methodSignature.has_value() || !methodSignature->receiverType.isOwned()) {
        checkExpr(call->callee.get(), false);
    }

    if (semantic != nullptr) {
        const auto constructorIt = semantic->result().choiceConstructors.find(call);
        if (constructorIt != semantic->result().choiceConstructors.end()) {
            for (auto& arg : call->args) {
                if (arg) {
                    const ResolvedType argType = typeOfExpr(arg.get());
                    ++fnExtractionTransferDepth;
                    checkExpr(arg.get(), argType.isOwned());
                    --fnExtractionTransferDepth;
                }
            }
            finishTransient();
            finishProvParam();
            return;
        }
    }

    if (isAnchorStaticConstructorCall(call->callee.get())) {
        for (auto& arg : call->args) {
            ++fnExtractionTransferDepth;
            checkExpr(arg.get(), true);
            --fnExtractionTransferDepth;
        }
        finishTransient();
        finishProvParam();
        return;
    }

    const FunctionSignature* signature = resolveCallSignature(call->callee.get());
    if (!signature && !methodSignature.has_value()) {
        // Calling a closure / fn-typed value: owned parameters
        // consume their arguments, borrowed parameters do not.
        // A borrow-carrier argument (a merge temporary, a
        // `ref mut` place) is held across the remaining
        // arguments and the call exactly as on the signature
        // path below: the callee receives every argument at
        // once, so a later `ref mut`/move argument aliasing a
        // candidate owner conflicts, and a carrier evaluated
        // after a `ref mut` argument conflicts with the token
        // that argument still holds. Without the guard both
        // orders passed `check` (adversarial audit (integration batch 26)).
        const ResolvedType calleeType = typeOfExpr(call->callee.get());
        struct HeldArg {
            Expr* expr;
            ResolvedType type;
        };
        std::vector<HeldArg> heldArgs;
        for (size_t i = 0; i < call->args.size(); ++i) {
            Expr* arg = call->args[i].get();
            const ResolvedType paramType =
                calleeType.name == "Fn" &&
                        i + 1 < calleeType.params.size()
                    ? calleeType.params[i]
                    : makeUnknownType();
            const ResolvedType argType = typeOfExpr(arg);
            if (isBorrowCarrierType(paramType) ||
                isBorrowCarrierType(argType)) {
                // Guard by the actual type when the
                // parameter spelling does not name the fn
                // element the argument carries (see the
                // signature path below, integrasi46 audit).
                const ResolvedType guardType =
                    isBorrowCarrierType(paramType) &&
                            !(typeContainsFnDeep(argType) &&
                              !typeContainsFnDeep(paramType))
                        ? paramType
                        : argType;
                checkExpr(arg, false);
                acquireView(arg, guardType);
                heldArgs.push_back({arg, guardType});
            } else {
                ++fnExtractionTransferDepth;
                checkExpr(arg, paramType.isOwned());
                --fnExtractionTransferDepth;
            }
        }
        for (auto it = heldArgs.rbegin(); it != heldArgs.rend(); ++it) {
            releaseView(it->expr, it->type);
        }
        checkClosureClaimCall(call);
        provParamCheckClosureCall(call, provFrame);
        finishTransient();
        finishProvParam();
        return;
    }

    struct BorrowedArg {
        Expr* expr;
        ResolvedType type;
        bool spanReceiver = false;
    };
    std::vector<BorrowedArg> borrowedArgs;
    // Two-phase borrow for a `ref mut` method receiver whose
    // place is a plain ident/member chain (`v.push(v[0].clone())`,
    // `bag.add(bag.name.clone())`): the receiver borrow is
    // reserved while the arguments evaluate and only acquired
    // once they are done, so a transient shared borrow inside
    // an argument that produces an owned/scalar value does not
    // conflict with the receiver it feeds. The token is still
    // acquired before the call itself, so anything the
    // arguments leave live across the call still conflicts: a
    // named view or Span from before the call, a carrier or
    // borrow-capture closure argument the callee may keep, and
    // an explicit `ref` argument aliasing the receiver. A
    // receiver place that crosses an index or a call
    // (`bags[0].items.push(...)`, `arena.get_mut(id).push(...)`)
    // is not deferred: its address may be materialized before
    // the arguments run, and an argument that grows the
    // container behind it would leave that address stale.
    Expr* deferredReceiver = nullptr;
    ResolvedType deferredReceiverType;
    std::string deferredReceiverRoot;
    if (methodSignature.has_value()) {
        if (auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
            if (methodSignature->receiverType.isView()) {
                const bool spanReceiver = methodSignature->isBuiltin &&
                    (methodSignature->name == "span" ||
                     methodSignature->name == "try_span");
                // A method handing back a `ref mut` view of its
                // receiver (`Pool.take`, `get_mut`) borrows the
                // receiver exclusively for the call, whatever the
                // declared receiver kind: report that conflict
                // once, in the result's kind, instead of a shared
                // receiver error plus the carrier's exclusive one.
                ResolvedType receiverViewType = substituteType(
                    methodSignature->receiverType,
                    claimTypeBindings);
                if (methodSignature->viewReturnFromReceiver &&
                    methodSignature->function.returnType.viewKind ==
                        "ref mut" &&
                    receiverViewType.viewKind == "ref") {
                    receiverViewType.viewKind = "ref mut";
                }
                const Expr* placeRoot = member->object.get();
                while (const auto* placeMember =
                           dynamic_cast<const MemberExpr*>(placeRoot)) {
                    placeRoot = placeMember->object.get();
                }
                const auto* placeRootIdent =
                    dynamic_cast<const IdentExpr*>(placeRoot);
                if (!spanReceiver &&
                    receiverViewType.viewKind == "ref mut" &&
                    placeRootIdent) {
                    deferredReceiver = member->object.get();
                    deferredReceiverType = receiverViewType;
                    deferredReceiverRoot = placeRootIdent->name;
                } else if (spanReceiver) {
                    acquireView(member->object.get(), receiverViewType, spanReceiver);
                    borrowedArgs.push_back({member->object.get(), receiverViewType, spanReceiver});
                } else {
                    const bool growthStore =
                        methodSignature->isBuiltin &&
                        (methodSignature->name == "push" ||
                         methodSignature->name == "try_push" ||
                         methodSignature->name == "alloc" ||
                         methodSignature->name == "try_alloc");
                    // Extracting builtins drop a stored
                    // element: their receiver borrow
                    // conflicts with a stored-element
                    // guard even through a shared-kind
                    // carrier token (see
                    // extractingReceiverDepth).
                    const bool extracting =
                        methodSignature->isBuiltin &&
                        (methodSignature->name == "pop" ||
                         methodSignature->name == "remove" ||
                         methodSignature->name == "replace" ||
                         methodSignature->name == "reset");
                    if (growthStore) {
                        ++growthStoreDepth;
                    }
                    if (extracting) {
                        ++extractingReceiverDepth;
                    }
                    acquireReceiverView(member->object.get(), receiverViewType);
                    if (extracting) {
                        --extractingReceiverDepth;
                    }
                    if (growthStore) {
                        --growthStoreDepth;
                    }
                    borrowedArgs.push_back({member->object.get(), receiverViewType, spanReceiver});
                }
            } else if (methodSignature->receiverType.isOwned()) {
                // An owned receiver is passed by value. Consume the complete
                // receiver binding; do not attempt field-level bookkeeping
                // (partial moves remain unsupported by the MemberExpr guard).
                checkExpr(member->object.get(), true);
            }
        }
        signature = &methodSignature->function;
    }

    // A builtin storing method (`push`, `alloc`, `replace`)
    // keeps its argument in the receiver: a borrow-capture
    // closure stored into a receiver declared outside the
    // captured owner's scope escapes exactly like an outer
    // assignment, so adopt its guard on the receiver root and
    // scope-check it there. Sema already rejects storing a
    // borrow closure value itself at `check` in any scope
    // (CAT0114); this guard covers container-wrapped values
    // whose capture tokens travel with the argument.
    const bool storingBuiltinMethod =
        methodSignature.has_value() && methodSignature->isBuiltin &&
        (methodSignature->name == "push" ||
         methodSignature->name == "try_push" ||
         methodSignature->name == "alloc" ||
         methodSignature->name == "try_alloc" ||
         methodSignature->name == "insert" ||
         methodSignature->name == "replace");
    const size_t closureFrameDepth = pendingClosureCaptureFrames.size();
    // Bound-result stores whose result this call's
    // keeping store argument holds
    // (`olds.push(bags.replace(...))`): applied to
    // the receiver root once the whole call is
    // checked, so the store does not conflict with
    // the guard it creates.
    std::vector<std::pair<std::vector<const Expr*>,
                          std::string>>
        boundStoreApplies;

    for (size_t i = 0; i < call->args.size(); ++i) {
        // An instantiation recheck decides this body at the
        // concrete type bindings it was seeded with, so a
        // generic parameter spelling (`T`, `Vec[T]`) reads
        // as the instantiated type here exactly as the
        // plain spelling does in the definition check
        // (integrasi46 audit: the generic keeping helper
        // `stash_generic[T](m, ref mut Vec[T])` rechecked
        // with `T` still generic, so its `makers.push(m)`
        // never took the stored-sibling path the plain
        // helper's push takes).
        const ResolvedType paramType = substituteType(
            i < signature->paramTypes.size()
                ? signature->paramTypes[i]
                : makeUnknownType(),
            claimTypeBindings);
        Expr* arg = call->args[i].get();

        // The parameter spelling may be a generic `T` the
        // instantiation bound to a carrier/view: the argument
        // value still borrows its candidate owners for the
        // call, so guard by the argument's actual type when
        // the parameter type does not name the carrier
        // (`gpair[Maybe[Span[Int32]]](merge, ref mut b)`
        // passed `check` and build before adversarial audit (integration batch 26)).
        // The same holds one level in: a `ref mut Vec[T]`
        // parameter is a carrier spelling that does not
        // name the fn element the actual `ref mut Vec[fn]`
        // argument carries, and guarding by the generic
        // spelling upgraded every candidate guard to
        // `ref mut` of the whole owner, so the exact
        // generic self-store `stash_generic(make(ref
        // self.xs), ref mut self.fs)` conflicted with
        // itself where the plain form is exact
        // (integrasi46 audit).
        const ResolvedType argType = typeOfExpr(arg);
        if (isBorrowCarrierType(paramType) ||
            isBorrowCarrierType(argType)) {
            const ResolvedType guardType =
                isBorrowCarrierType(paramType) &&
                        !(typeContainsFnDeep(argType) &&
                          !typeContainsFnDeep(paramType))
                    ? paramType
                    : argType;
            // Evaluate the argument first, then acquire its
            // borrow: the argument value (and the borrow it
            // carries) only exists once evaluation finishes.
            // A downgrade temporary nested in this call
            // (`read_all(downgrade(ref mut other))`) therefore
            // ends its inner `ref mut` source borrow before
            // the result `ref` token is acquired, instead of
            // conflicting with itself. The acquired token is
            // still held across the remaining arguments and
            // the call, so a later argument borrowing or
            // mutating the same owner still conflicts, and a
            // downgrade evaluated under an already-live shared
            // argument still conflicts inside its own call.
            // A carrier argument stored by a proven
            // helper (`stash_maker(m, ref mut
            // makers)` while `f` may borrow `m`) is
            // the plain stored-sibling form, not a
            // borrow the call holds: the guard
            // retargets to the helper's target and
            // the argument moves exactly as the
            // aggregate-wrapped form does, instead of
            // the carrier token conflicting with the
            // move at the MIR gate (integrasi60
            // residual). An unproven helper keeps the
            // carrier guard below.
            std::optional<HelperTransfer>
                carrierTransfer;
            if (paramType.isOwned() &&
                !storingBuiltinMethod) {
                carrierTransfer =
                    markHelperSiblingTransfer(call,
                                              arg);
            }
            if (carrierTransfer.has_value()) {
                const std::string boundRoot =
                    carrierTransfer->rootName;
                const std::vector<const Expr*>
                    boundCalls =
                        registerBoundStoreTargets(
                            arg, boundRoot);
                if (!boundCalls.empty()) {
                    boundStoreApplies.push_back(
                        {boundCalls, boundRoot});
                }
                ++fnExtractionTransferDepth;
                checkExpr(arg, true);
                --fnExtractionTransferDepth;
                unregisterBoundStoreTargets(boundCalls,
                                            boundRoot);
            } else {
                // The provenance pair check may have
                // reported this same drop on an earlier
                // pass over the body; exempt this
                // argument from the guards it named so
                // the drop reports exactly once.
                if (const auto* ident =
                        dynamic_cast<const IdentExpr*>(
                            arg);
                    ident &&
                    provParamReportedConflicts.count(
                        {call, ident->name})) {
                    for (const auto& [name, state] :
                         varStates) {
                        (void)name;
                        for (const BorrowToken& active :
                             state.activeBorrows) {
                            if (active.rootName ==
                                ident->name) {
                                siblingStoreGuardExemptions
                                    .insert(
                                        {arg,
                                         active
                                             .borrowId});
                            }
                        }
                    }
                }
                const size_t diagnosticsBefore =
                    diagnostics.size();
                checkExpr(arg, false);
                acquireView(arg, guardType);
                if (diagnostics.size() >
                    diagnosticsBefore) {
                    if (const auto* ident =
                            dynamic_cast<
                                const IdentExpr*>(arg)) {
                        provParamReportedConflicts
                            .insert({call,
                                     ident->name});
                    }
                }
                borrowedArgs.push_back(
                    {arg, guardType});
            }
        } else {
            // A guarded element stored into a local
            // container by growth (`makers.push(m)` while
            // `f` may borrow `m`) retargets its guard to
            // the container instead of conflicting with
            // the move; see markStoredSiblingTransfer.
            // A keeping store that holds its argument
            // outright (`push`/`alloc`, Map `insert`
            // and `replace` values) also keeps a
            // bound-result store nested in that
            // argument: register its result against
            // the receiver root. `try_push`/
            // `try_alloc`/Set `insert` can hand the
            // argument back or drop it, so they keep
            // the ordinary move conflict there.
            std::vector<const Expr*> boundCalls;
            std::string boundRoot;
            // A bound-result outer store (`insert`/
            // `replace`) keeps a nested bound-result
            // store's handed-back element in its
            // container only while its own result is
            // kept: a consuming outer result
            // (`drop_bag(bags2.replace(0,
            // bags.replace(0, ...)))`) drops the outer
            // handed-back element before the carrier's
            // last use, so registering the inner store
            // against the outer container there let the
            // whole form pass check where the
            // same-container form already conflicted
            // (integrasi57 audit). A keeping outer
            // store is already registered against its
            // keeping place by the enclosing context
            // (outermost wins), and growth
            // `push`/`alloc` keeps its argument
            // outright, so both still register.
            if (storingBuiltinMethod &&
                methodSignature.has_value() &&
                paramType.isOwned() &&
                ((methodSignature->name == "push" ||
                  methodSignature->name == "alloc") &&
                     i == 0 ||
                 (methodSignature->name == "insert" &&
                  methodSignature->receiverType.name ==
                      "Map" &&
                  i == 1 &&
                  boundStoreTargets.count(call)) ||
                 (methodSignature->name == "replace" &&
                  i == 1 &&
                  boundStoreTargets.count(call)))) {
                if (const auto* member =
                        dynamic_cast<const MemberExpr*>(
                            call->callee.get())) {
                    const Expr* root =
                        member->object.get();
                    while (root) {
                        if (const auto* inner =
                                dynamic_cast<
                                    const MemberExpr*>(
                                    root)) {
                            root = inner->object.get();
                        } else if (const auto* inner =
                                       dynamic_cast<
                                           const IndexExpr*>(
                                           root)) {
                            root = inner->object.get();
                        } else if (const auto* inner =
                                       dynamic_cast<
                                           const BorrowExpr*>(
                                           root)) {
                            root = inner->target.get();
                        } else {
                            break;
                        }
                    }
                    if (const auto* ident =
                            dynamic_cast<
                                const IdentExpr*>(root)) {
                        boundRoot = ident->name;
                        boundCalls =
                            registerBoundStoreTargets(
                                arg, boundRoot);
                        if (!boundCalls.empty()) {
                            boundStoreApplies.push_back(
                                {boundCalls,
                                 boundRoot});
                        }
                    }
                }
            }
            if (storingBuiltinMethod &&
                paramType.isOwned()) {
                markStoredSiblingTransfer(call, arg);
            } else if (paramType.isOwned()) {
                // A guarded element stored by a proven
                // helper (`stash(m, ref mut makers)`)
                // retargets the same way; see
                // markHelperSiblingTransfer. The proven
                // target root is also the keeping place
                // for a bound-result store nested in
                // the argument
                // (`stash_old(bags.replace(...), ref
                // mut olds)`), exactly as the direct
                // `olds.push(bags.replace(...))`
                // argument registers it above
                // (integrasi56 audit): the handed-back
                // element lands in the helper's target
                // and the guard clones there once the
                // whole call is checked. An unproven
                // helper (drops, conditionally stores,
                // or returns the element) registers
                // nothing and keeps the move conflict.
                if (const auto helperTransfer =
                        markHelperSiblingTransfer(call,
                                                  arg)) {
                    boundRoot =
                        helperTransfer->rootName;
                    boundCalls =
                        registerBoundStoreTargets(
                            arg, boundRoot);
                    if (!boundCalls.empty()) {
                        boundStoreApplies.push_back(
                            {boundCalls, boundRoot});
                    }
                }
            }
            ++fnExtractionTransferDepth;
            checkExpr(arg, paramType.isOwned());
            --fnExtractionTransferDepth;
            // A bound-result store nested directly in
            // another keeping bound-result store's
            // value argument into the same container
            // (`val old = bags.replace(1,
            // bags.replace(0, Bag { fs: vec[m] }))`):
            // the inner store retargeted its guard to
            // the container and the keeping place
            // while this argument was checked, after
            // the outer receiver exemption was
            // decided, so the outer deferred receiver
            // borrow conflicted with that very guard
            // (integrasi55 residual). The outer store
            // keeps the inner handed-back element in
            // the container and hands its own old
            // element to the same keeping place the
            // guard already clones to, exactly as a
            // sequential second store does, so exempt
            // exactly this receiver node from the
            // stored-element guards now on the root.
            // A consuming outer result never reaches
            // here (no keeping registration), and a
            // value shape outside the bound-store
            // grammar (a helper call result) collects
            // no inner store and keeps the conflict
            // (integrasi56 audit).
            if (storingBuiltinMethod &&
                methodSignature.has_value() &&
                boundStoreTargets.count(call) &&
                ((methodSignature->name == "insert" ||
                  methodSignature->name == "replace") &&
                     i == 1 ||
                 methodSignature->name == "try_push" &&
                     i == 0)) {
                std::vector<const Expr*> innerCalls;
                collectBoundStoreCalls(arg, innerCalls);
                const auto* member =
                    dynamic_cast<const MemberExpr*>(
                        call->callee.get());
                const Expr* root =
                    member ? member->object.get()
                           : nullptr;
                while (root) {
                    if (const auto* innerMember =
                            dynamic_cast<
                                const MemberExpr*>(
                                root)) {
                        root = innerMember->object.get();
                    } else if (const auto* innerIndex =
                                   dynamic_cast<
                                       const IndexExpr*>(
                                       root)) {
                        root = innerIndex->object.get();
                    } else if (const auto* borrow =
                                   dynamic_cast<
                                       const BorrowExpr*>(
                                       root)) {
                        root = borrow->target.get();
                    } else {
                        break;
                    }
                }
                const auto* rootIdent =
                    dynamic_cast<const IdentExpr*>(root);
                bool nestedSameRoot = false;
                for (const Expr* innerCall : innerCalls) {
                    if (innerCall == call || !rootIdent) {
                        continue;
                    }
                    const auto* innerCallExpr =
                        dynamic_cast<const CallExpr*>(
                            innerCall);
                    const auto* innerMember =
                        innerCallExpr
                            ? dynamic_cast<
                                  const MemberExpr*>(
                                  innerCallExpr->callee
                                      .get())
                            : nullptr;
                    const Expr* innerRoot =
                        innerMember
                            ? innerMember->object.get()
                            : nullptr;
                    while (innerRoot) {
                        if (const auto* placeMember =
                                dynamic_cast<
                                    const MemberExpr*>(
                                    innerRoot)) {
                            innerRoot =
                                placeMember->object.get();
                        } else if (
                            const auto* placeIndex =
                                dynamic_cast<
                                    const IndexExpr*>(
                                    innerRoot)) {
                            innerRoot =
                                placeIndex->object.get();
                        } else if (
                            const auto* borrow =
                                dynamic_cast<
                                    const BorrowExpr*>(
                                    innerRoot)) {
                            innerRoot =
                                borrow->target.get();
                        } else {
                            break;
                        }
                    }
                    const auto* innerRootIdent =
                        dynamic_cast<const IdentExpr*>(
                            innerRoot);
                    if (innerRootIdent &&
                        innerRootIdent->name ==
                            rootIdent->name) {
                        nestedSameRoot = true;
                    }
                }
                if (nestedSameRoot && member &&
                    rootIdent) {
                    const auto rootIt =
                        varStates.find(rootIdent->name);
                    if (rootIt != varStates.end()) {
                        for (const BorrowToken& guard :
                             rootIt->second
                                 .activeBorrows) {
                            if (guard
                                    .storedElementGuard) {
                                siblingStoreGuardExemptions
                                    .insert(
                                        {member->object
                                             .get(),
                                         guard.borrowId});
                            }
                        }
                    }
                }
            }
            if (!boundRoot.empty()) {
                unregisterBoundStoreTargets(boundCalls,
                                            boundRoot);
            }
        }
        if (storingBuiltinMethod &&
            typeContainsFnDeep(typeOfExpr(arg))) {
            if (auto* member =
                    dynamic_cast<MemberExpr*>(call->callee.get())) {
                const Expr* root = member->object.get();
                while (root) {
                    if (const auto* innerMember =
                            dynamic_cast<const MemberExpr*>(root)) {
                        root = innerMember->object.get();
                    } else if (const auto* innerIndex =
                                   dynamic_cast<const IndexExpr*>(root)) {
                        root = innerIndex->object.get();
                    } else if (const auto* borrow =
                                   dynamic_cast<const BorrowExpr*>(root)) {
                        root = borrow->target.get();
                    } else {
                        break;
                    }
                }
                if (const auto* rootIdent =
                        dynamic_cast<const IdentExpr*>(root)) {
                    const auto rootIt = varStates.find(rootIdent->name);
                    if (rootIt != varStates.end() &&
                        !rootIt->second.backendBindingKey.empty()) {
                        // A store through a `ref mut` alias
                        // (`r.push(f)`) guards the ultimate
                        // owned root(s), not the alias: the
                        // closure lives in the container
                        // after the alias's last use.
                        auto targets =
                            successorUltimatePlaces(rootIdent);
                        if (targets.empty()) {
                            targets.emplace_back(
                                rootIt->second.backendBindingKey,
                                rootIdent->name,
                                std::string{});
                        }
                        // Receiver place path inside the
                        // root binding (`h.fs.push` -> fs),
                        // for the self-guard slot below.
                        std::vector<std::string>
                            receiverPath;
                        {
                            const Expr* place =
                                member->object.get();
                            while (place &&
                                   !dynamic_cast<
                                       const IdentExpr*>(
                                       place)) {
                                if (const auto* inner =
                                        dynamic_cast<
                                            const MemberExpr*>(
                                            place)) {
                                    receiverPath.insert(
                                        receiverPath.begin(),
                                        inner->member);
                                    place =
                                        inner->object.get();
                                } else if (const auto* inner =
                                               dynamic_cast<
                                                   const IndexExpr*>(
                                                   place)) {
                                    receiverPath.insert(
                                        receiverPath.begin(),
                                        "[]");
                                    place =
                                        inner->object.get();
                                } else if (const auto* inner =
                                               dynamic_cast<
                                                   const BorrowExpr*>(
                                                   place)) {
                                    place =
                                        inner->target.get();
                                } else {
                                    break;
                                }
                            }
                        }
                        for (const auto& [targetKey, targetName,
                                          targetPlace] :
                             targets) {
                            const auto beforeIds =
                                carrierTokenIds(targetKey);
                            duplicateClosureCaptureTokens(
                                arg, targetKey);
                            if (!dynamic_cast<IdentExpr*>(arg)) {
                                acquireCarrierCandidateTokens(
                                    arg, typeOfExpr(arg), targetKey,
                                    call, 0, false);
                            }
                            tagPendingClosureCaptures(
                                targetKey, closureFrameDepth);
                            {
                                std::vector<std::string> slot;
                                bool slotKnown = true;
                                for (size_t i = 0;
                                     i < targetPlace.size();) {
                                    if (targetPlace.compare(
                                            i, 2, "[]") ==
                                        0) {
                                        slot.push_back("[]");
                                        i += 2;
                                    } else if (targetPlace[i] ==
                                               '.') {
                                        size_t j = i + 1;
                                        while (j <
                                                   targetPlace
                                                       .size() &&
                                               targetPlace[j] !=
                                                   '.' &&
                                               targetPlace[j] !=
                                                   '[') {
                                            ++j;
                                        }
                                        slot.push_back(
                                            targetPlace.substr(
                                                i + 1,
                                                j - i - 1));
                                        i = j;
                                    } else {
                                        slotKnown = false;
                                        break;
                                    }
                                }
                                // An alias receiver's
                                // descent is empty (the
                                // ultimate place names
                                // it); a direct receiver
                                // descent is the place.
                                if (slot.empty()) {
                                    slot = receiverPath;
                                }
                                slot.push_back("[]");
                                if (slotKnown) {
                                    tagSelfGuardSlot(
                                        targetName,
                                        targetKey, slot,
                                        beforeIds);
                                }
                            }
                            const auto targetIt =
                                varStates.find(targetName);
                            if (targetIt != varStates.end()) {
                                if (const auto rootPosition =
                                        findBindingPosition(
                                            targetIt->second
                                                .bindingIdentity)) {
                                    checkClosureCarrierScope(
                                        call, targetKey,
                                        rootPosition->first,
                                        targetName,
                                        targetIt->second
                                            .isParameter);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    const auto adoptStoreEffects = [&]() {
        // Implicit fn provenance store effects: a callee
        // that stores a closure/carrier through a parameter
        // place binds the source owners to the target place
        // in this frame, so mutating/moving/dropping a
        // source while the target lives conflicts. Proven
        // effects name exactly the sources; an unknown
        // callee conservatively may store any fn/carrier
        // argument into any `ref mut` fn-container place.
        const bool isMethodCall = methodSignature.has_value();
        const auto inputExpr =
            [&](size_t paramIndex) -> Expr* {
            if (isMethodCall && paramIndex == 0) {
                if (auto* member = dynamic_cast<MemberExpr*>(
                        call->callee.get())) {
                    return member->object.get();
                }
                return nullptr;
            }
            const size_t argIndex =
                isMethodCall ? paramIndex - 1 : paramIndex;
            return argIndex < call->args.size()
                ? call->args[argIndex].get()
                : nullptr;
        };
        const auto adoptIntoTarget =
            [&](Expr* target, Expr* source,
                bool provenSource = false) {
            // Only a value that may hold a closure adopts
            // capture guards into the target place. A
            // plain borrow argument (`get_mut(ref k)`)
            // is not stored by the call; adopting its
            // borrow token onto the receiver root made
            // the scope check report the key escaping
            // into `self` (integrasi47 audit).
            if (!provenSource &&
                !typeContainsFnDeep(typeOfExpr(source))) {
                return;
            }
            if (!target || !source || target == source) {
                return;
            }
            const Expr* root = target;
            while (root) {
                if (const auto* innerMember =
                        dynamic_cast<const MemberExpr*>(root)) {
                    root = innerMember->object.get();
                } else if (const auto* innerIndex =
                               dynamic_cast<const IndexExpr*>(
                                   root)) {
                    root = innerIndex->object.get();
                } else if (const auto* borrow =
                               dynamic_cast<const BorrowExpr*>(
                                   root)) {
                    root = borrow->target.get();
                } else {
                    break;
                }
            }
            const auto* rootIdent =
                dynamic_cast<const IdentExpr*>(root);
            if (!rootIdent) {
                return;
            }
            const auto rootIt = varStates.find(rootIdent->name);
            if (rootIt == varStates.end() ||
                rootIt->second.backendBindingKey.empty()) {
                return;
            }
            // A successor through a `ref mut` alias
            // (`stash(f, r)`) guards the ultimate owned
            // root(s) the alias may point at, exactly as
            // the direct `stash(f, ref mut fs)` guards
            // `fs`; an untracked alias keeps the old
            // alias tagging and the escaping
            // classification that freezes the source.
            auto targets = successorUltimateRoots(rootIdent);
            if (targets.empty()) {
                targets.push_back(
                    {rootIt->second.backendBindingKey,
                     rootIdent->name});
            }
            for (const auto& [targetKey, targetName] : targets) {
                duplicateClosureCaptureTokens(source, targetKey);
                if (!dynamic_cast<IdentExpr*>(source) &&
                    (typeContainsFnDeep(typeOfExpr(source)) ||
                     isBorrowCarrierType(typeOfExpr(source)))) {
                    acquireCarrierCandidateTokens(
                        source, typeOfExpr(source), targetKey,
                        call, 0, false);
                }
                tagPendingClosureCaptures(targetKey,
                                          closureFrameDepth);
                const auto targetIt = varStates.find(targetName);
                if (targetIt != varStates.end()) {
                    if (const auto rootPosition =
                            findBindingPosition(
                                targetIt->second.bindingIdentity)) {
                        checkClosureCarrierScope(
                            call, targetKey, rootPosition->first,
                            targetName,
                            targetIt->second.isParameter);
                    }
                }
            }
        };
        // Self-referential store guard: the stored value
        // may borrow a place inside the target itself
        // (`arm` storing a closure capturing `self.xs`
        // into `self.fs`). Guard exactly those paths of
        // the target root, tagged with the target carrier,
        // so a later sibling mutation or a method that
        // mutates-then-calls conflicts at this frame
        // exactly as a direct install here does. Paths are
        // relative to the target root.
        const auto placePathOf =
            [](const Expr* place) {
                std::vector<std::string> path;
                while (place) {
                    if (const auto* member =
                            dynamic_cast<const MemberExpr*>(
                                place)) {
                        path.insert(path.begin(),
                                    member->member);
                        place = member->object.get();
                    } else if (const auto* index =
                                   dynamic_cast<
                                       const IndexExpr*>(
                                       place)) {
                        path.insert(path.begin(), "[]");
                        place = index->object.get();
                    } else if (const auto* borrow =
                                   dynamic_cast<
                                       const BorrowExpr*>(
                                       place)) {
                        place = borrow->target.get();
                    } else {
                        break;
                    }
                }
                return path;
            };
        const auto rootIdentOf =
            [](const Expr* place) -> const IdentExpr* {
            while (place) {
                if (const auto* member =
                        dynamic_cast<const MemberExpr*>(place)) {
                    place = member->object.get();
                } else if (const auto* index =
                               dynamic_cast<const IndexExpr*>(
                                   place)) {
                    place = index->object.get();
                } else if (const auto* borrow =
                               dynamic_cast<const BorrowExpr*>(
                                   place)) {
                    place = borrow->target.get();
                } else {
                    break;
                }
            }
            return dynamic_cast<const IdentExpr*>(place);
        };
        const auto acquireSelfGuard =
            [&](Expr* target,
                const std::set<std::vector<std::string>>&
                    paths,
                const std::optional<
                    std::set<std::vector<std::string>>>&
                    placePaths) {
                const IdentExpr* rootIdent =
                    target ? rootIdentOf(target) : nullptr;
                if (!rootIdent || paths.empty()) {
                    return;
                }
                const auto rootIt =
                    varStates.find(rootIdent->name);
                if (rootIt == varStates.end() ||
                    rootIt->second.backendBindingKey.empty()) {
                    return;
                }
                auto targets =
                    successorUltimateRoots(rootIdent);
                if (targets.empty()) {
                    targets.push_back(
                        {rootIt->second.backendBindingKey,
                         rootIdent->name});
                }
                for (const auto& [targetKey, targetName] :
                     targets) {
                    const auto targetIt =
                        varStates.find(targetName);
                    if (targetIt == varStates.end()) {
                        continue;
                    }
                    const bool directRoot =
                        targetName == rootIdent->name;
                    // Exact slots the stored closure may
                    // land in, inside this root: the target
                    // place path plus each summary place.
                    // Unknown/empty summary places, and an
                    // alias target, keep one whole-root
                    // token with no named slot.
                    std::vector<std::optional<
                        std::vector<std::string>>>
                        slots;
                    if (directRoot && placePaths.has_value() &&
                        !placePaths->empty()) {
                        for (const auto& place :
                             *placePaths) {
                            std::vector<std::string> full =
                                placePathOf(target);
                            full.insert(full.end(),
                                        place.begin(),
                                        place.end());
                            slots.push_back(
                                std::move(full));
                        }
                    } else {
                        slots.push_back(std::nullopt);
                    }
                    for (const auto& path : paths) {
                        for (const auto& slot : slots) {
                            BorrowToken token;
                            token.rootName = targetName;
                            // Through an alias the exact
                            // place inside the ultimate root
                            // is not named here; guard the
                            // whole root.
                            token.accessPath =
                                directRoot
                                    ? path
                                    : std::vector<
                                          std::string>{};
                            token.viewKind = "ref";
                            token.rootBindingIdentity =
                                targetIt->second
                                    .bindingIdentity;
                            token.borrowId =
                                nextBorrowId++;
                            token.carrierBindingKey =
                                targetKey;
                            token.selfGuard = true;
                            hasSelfGuardTokens = true;
                            token.carrierAccessPath = slot;
                            acquireBorrowToken(token, call);
                        }
                    }
                }
            };
        if (signature && signature->storeEffectsProven &&
            !signature->externalInfo.has_value()) {
            const std::function<bool(const ResolvedType&)>
                typeHasGeneric =
                    [&](const ResolvedType& type) {
                        if (type.isGeneric) return true;
                        for (const ResolvedType& param :
                             type.params) {
                            if (typeHasGeneric(param)) {
                                return true;
                            }
                        }
                        return false;
                    };
            for (const auto& [targetParam, effect] :
                 signature->storeEffects) {
                Expr* target = inputExpr(targetParam);
                // A proven effect over a generic target
                // (`run_bound[T](v: ref mut T, f)` dispatching
                // to a contract that may store) narrows at a
                // concrete instantiation whose target type
                // cannot hold an fn at all (`Caller { n }`):
                // nothing can be stored into it, so the
                // source owners stay unbound. A generic or
                // fn-containing target keeps the effect.
                if (target) {
                    const ResolvedType targetType =
                        typeOfExpr(target);
                    if (!typeHasGeneric(targetType) &&
                        !typeContainsFnDeep(targetType)) {
                        continue;
                    }
                }
                {
                    std::set<std::vector<std::string>>
                        selfPaths;
                    const std::vector<std::string> targetPath =
                        placePathOf(target);
                    for (const auto& path : effect.selfPaths) {
                        std::vector<std::string> full =
                            targetPath;
                        full.insert(full.end(), path.begin(),
                                    path.end());
                        selfPaths.insert(std::move(full));
                    }
                    acquireSelfGuard(target, selfPaths,
                                     effect.placePaths);
                }
                for (const size_t sourceParam : effect.sources) {
                    Expr* source = inputExpr(sourceParam);
                    const auto effectPaths =
                        effect.sourcePaths.find(sourceParam);
                    const std::set<std::vector<std::string>>
                        suffixes =
                            effectPaths ==
                                    effect.sourcePaths.end()
                                ? std::set<std::vector<
                                      std::string>>{{}}
                                : effectPaths->second;
                    const IdentExpr* targetRoot =
                        target ? rootIdentOf(target) : nullptr;
                    const IdentExpr* sourceRoot =
                        source ? rootIdentOf(source) : nullptr;
                    if (sourceParam == targetParam ||
                        (targetRoot && sourceRoot &&
                         targetRoot->name ==
                             sourceRoot->name)) {
                        // The stored value borrows the
                        // target place itself (self-store),
                        // or a place of the same root the
                        // target lives in.
                        const std::vector<std::string> base =
                            sourceParam == targetParam
                                ? placePathOf(target)
                                : placePathOf(source);
                        std::set<std::vector<std::string>>
                            selfPaths;
                        for (const auto& suffix : suffixes) {
                            std::vector<std::string> full =
                                base;
                            full.insert(full.end(),
                                        suffix.begin(),
                                        suffix.end());
                            selfPaths.insert(
                                std::move(full));
                        }
                        acquireSelfGuard(target, selfPaths,
                                     effect.placePaths);
                        if (sourceParam == targetParam) {
                            continue;
                        }
                    }
                    adoptIntoTarget(target, source, true);
                }
                // Static claims stored through the target
                // guard the root while the target lives.
                for (const std::string& claim :
                     effect.staticClaims) {
                    BorrowToken token;
                    token.rootName = claim;
                    token.viewKind = "ref mut";
                    token.rootBindingIdentity =
                        "static:" + claim;
                    token.heldClaimGuard = true;
                    if (!varStates.contains(claim)) {
                        TrackedVar rootState;
                        rootState.type.mut().name = "Pool";
                        rootState.type.mut().category =
                            TypeCategory::Owned;
                        rootState.storageState =
                            StorageState::Initialized;
                        rootState.bindingIdentity =
                            token.rootBindingIdentity;
                        varStates[claim] = std::move(rootState);
                    }
                    const Expr* root = target;
                    while (root) {
                        if (const auto* innerMember =
                                dynamic_cast<const MemberExpr*>(
                                    root)) {
                            root = innerMember->object.get();
                        } else if (const auto* innerIndex =
                                       dynamic_cast<
                                           const IndexExpr*>(
                                           root)) {
                            root = innerIndex->object.get();
                        } else if (const auto* borrow =
                                       dynamic_cast<
                                           const BorrowExpr*>(
                                           root)) {
                            root = borrow->target.get();
                        } else {
                            break;
                        }
                    }
                    if (const auto* rootIdent =
                            dynamic_cast<const IdentExpr*>(root)) {
                        const auto rootIt =
                            varStates.find(rootIdent->name);
                        if (rootIt != varStates.end()) {
                            // Through a `ref mut` alias the
                            // claim lives in the ultimate
                            // container, not the alias.
                            auto targets =
                                successorUltimateRoots(rootIdent);
                            if (targets.empty()) {
                                targets.push_back(
                                    {rootIt->second
                                         .backendBindingKey,
                                     rootIdent->name});
                            }
                            for (const auto& [targetKey,
                                              targetName] :
                                 targets) {
                                (void)targetName;
                                BorrowToken claimToken = token;
                                claimToken.carrierBindingKey =
                                    targetKey;
                                claimToken.borrowId =
                                    nextBorrowId++;
                                acquireBorrowToken(claimToken,
                                                   call);
                            }
                        }
                    }
                }
            }
        } else if (!storingBuiltinMethod) {
            std::vector<Expr*> targets;
            std::vector<Expr*> values;
            const size_t inputCount =
                (isMethodCall ? 1 : 0) + call->args.size();
            for (size_t i = 0; i < inputCount; ++i) {
                Expr* input = inputExpr(i);
                if (!input) {
                    continue;
                }
                const ResolvedType inputType = typeOfExpr(input);
                if (inputType.viewKind == "ref mut" &&
                    typeContainsFnDeep(inputType)) {
                    targets.push_back(input);
                }
                if (isBorrowCarrierType(inputType) ||
                    typeContainsFnDeep(inputType)) {
                    values.push_back(input);
                }
            }
            if (auto* calleeIdent = dynamic_cast<IdentExpr*>(
                    call->callee.get())) {
                if (typeContainsFnDeep(
                        typeOfExpr(calleeIdent))) {
                    values.push_back(calleeIdent);
                }
            }
            for (Expr* target : targets) {
                for (Expr* value : values) {
                    adoptIntoTarget(target, value);
                }
            }
        }
    };

    if (deferredReceiver) {
        // The arguments ran before the receiver borrow was
        // acquired, so they could move the receiver's root out
        // from under the call (`bag.add(consume(bag))`): that
        // is a use of the moved root, exactly as if the borrow
        // had been held across the argument. Rebinding the
        // root to a fresh value first stays legal; the place
        // is the same slot either way.
        const auto rootIt = varStates.find(deferredReceiverRoot);
        if (rootIt != varStates.end() &&
            !isDefinitelyInitialized(rootIt->second.storageState)) {
            reportError(
                call,
                unavailableValueMessage(rootIt->second.storageState,
                                        deferredReceiverRoot));
        } else {
            // Growth (`push`/`try_push`/`alloc`/
            // `try_alloc`) drops no stored element and
            // copies heap-stable element headers, so
            // its receiver borrow is exempt from a
            // stored-element guard on the container; a
            // real view/Span borrow still conflicts.
            const bool growthStore =
                methodSignature.has_value() &&
                methodSignature->isBuiltin &&
                (methodSignature->name == "push" ||
                 methodSignature->name == "try_push" ||
                 methodSignature->name == "alloc" ||
                 methodSignature->name == "try_alloc");
            const bool extracting =
                methodSignature.has_value() &&
                methodSignature->isBuiltin &&
                (methodSignature->name == "pop" ||
                 methodSignature->name == "remove" ||
                 methodSignature->name == "replace" ||
                 methodSignature->name == "reset");
            if (growthStore) {
                ++growthStoreDepth;
            }
            if (extracting) {
                ++extractingReceiverDepth;
            }
            acquireReceiverView(deferredReceiver, deferredReceiverType);
            if (extracting) {
                --extractingReceiverDepth;
            }
            if (growthStore) {
                --growthStoreDepth;
            }
            borrowedArgs.push_back(
                {deferredReceiver, deferredReceiverType, false});
        }
    }

    boundStoreGuardExemptIds.clear();
    for (auto it = borrowedArgs.rbegin(); it != borrowedArgs.rend(); ++it) {
        if (it->spanReceiver) {
            releaseView(it->expr, it->type, it->spanReceiver);
        } else {
            releaseReceiverView(it->expr, it->type);
        }
    }
    // Adopt store-effect provenance only after the call's
    // transient argument borrows are released: releasing a
    // carrier argument (`a.as_str()`) must not kill the
    // guard token the stored closure keeps on `a`.
    adoptStoreEffects();
    // A proven claiming closure handed through a `fn`
    // parameter: recheck the callee body with the summary
    // seeded, so two live claims through the parameter
    // conflict here instead of panicking at runtime.
    maybeRecheckClaimInstantiation(call, signature, methodSignature);
    checkClaimEffects(call, signature, methodSignature);
    checkClosureClaimCall(call);
    // A Set/Map builtin hashes/compares its key type
    // and a derived/builtin show/hash/equal runs the
    // generated implementation: both claim through
    // user code at this site (integrasi44 audit).
    {
        std::vector<const Expr*> implicitInputs;
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(
                    call->callee.get())) {
            implicitInputs.push_back(member->object.get());
        }
        for (const auto& arg : call->args) {
            implicitInputs.push_back(arg.get());
        }
        checkImplicitClaimExpr(call, implicitInputs);
    }
    provParamCheckCall(call, signature, methodSignature, provFrame);
    for (const auto& [calls, target] :
         boundStoreApplies) {
        applyBoundStoreTransfers(calls, target);
    }
    finishTransient();
    finishProvParam();
}

} // namespace claw::frontend
