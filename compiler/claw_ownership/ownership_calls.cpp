#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"


namespace claw::frontend {

using namespace ownership_detail;

void OwnershipChecker::checkCallExpr(CallExpr* call) {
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
    methodSignature = resolveMethodSignature(call->callee.get());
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
                    checkExpr(arg.get(), argType.isOwned());
                }
            }
            finishTransient();
            return;
        }
    }

    if (isAnchorStaticConstructorCall(call->callee.get())) {
        for (auto& arg : call->args) {
            checkExpr(arg.get(), true);
        }
        finishTransient();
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
                const ResolvedType guardType =
                    isBorrowCarrierType(paramType) ? paramType : argType;
                checkExpr(arg, false);
                acquireView(arg, guardType);
                heldArgs.push_back({arg, guardType});
            } else {
                checkExpr(arg, paramType.isOwned());
            }
        }
        for (auto it = heldArgs.rbegin(); it != heldArgs.rend(); ++it) {
            releaseView(it->expr, it->type);
        }
        finishTransient();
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
                ResolvedType receiverViewType = methodSignature->receiverType;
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
                    acquireReceiverView(member->object.get(), receiverViewType);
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

    for (size_t i = 0; i < call->args.size(); ++i) {
        const ResolvedType paramType = i < signature->paramTypes.size() ? signature->paramTypes[i] : makeUnknownType();
        Expr* arg = call->args[i].get();

        // The parameter spelling may be a generic `T` the
        // instantiation bound to a carrier/view: the argument
        // value still borrows its candidate owners for the
        // call, so guard by the argument's actual type when
        // the parameter type does not name the carrier
        // (`gpair[Maybe[Span[Int32]]](merge, ref mut b)`
        // passed `check` and build before adversarial audit (integration batch 26)).
        const ResolvedType argType = typeOfExpr(arg);
        if (isBorrowCarrierType(paramType) ||
            isBorrowCarrierType(argType)) {
            const ResolvedType guardType =
                isBorrowCarrierType(paramType) ? paramType : argType;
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
            checkExpr(arg, false);
            acquireView(arg, guardType);
            borrowedArgs.push_back({arg, guardType});
        } else {
            checkExpr(arg, paramType.isOwned());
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
                        duplicateClosureCaptureTokens(
                            arg, rootIt->second.backendBindingKey);
                        if (!dynamic_cast<IdentExpr*>(arg)) {
                            acquireCarrierCandidateTokens(
                                arg, typeOfExpr(arg),
                                rootIt->second.backendBindingKey,
                                call, 0, false);
                        }
                        tagPendingClosureCaptures(
                            rootIt->second.backendBindingKey,
                            closureFrameDepth);
                        if (const auto rootPosition = findBindingPosition(
                                rootIt->second.bindingIdentity)) {
                            checkClosureCarrierScope(
                                call, rootIt->second.backendBindingKey,
                                rootPosition->first, rootIdent->name,
                                rootIt->second.isParameter);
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
            [&](Expr* target, Expr* source) {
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
            const std::string targetKey =
                rootIt->second.backendBindingKey;
            duplicateClosureCaptureTokens(source, targetKey);
            if (!dynamic_cast<IdentExpr*>(source) &&
                (typeContainsFnDeep(typeOfExpr(source)) ||
                 isBorrowCarrierType(typeOfExpr(source)))) {
                acquireCarrierCandidateTokens(
                    source, typeOfExpr(source), targetKey, call,
                    0, false);
            }
            tagPendingClosureCaptures(targetKey,
                                      closureFrameDepth);
            if (const auto rootPosition = findBindingPosition(
                    rootIt->second.bindingIdentity)) {
                checkClosureCarrierScope(
                    call, targetKey, rootPosition->first,
                    rootIdent->name,
                    rootIt->second.isParameter);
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
                for (const size_t sourceParam : effect.sources) {
                    adoptIntoTarget(target,
                                    inputExpr(sourceParam));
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
                    if (!varStates.contains(claim)) {
                        TrackedVar rootState;
                        rootState.type.name = "Pool";
                        rootState.type.category =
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
                            token.carrierBindingKey =
                                rootIt->second.backendBindingKey;
                            token.borrowId = nextBorrowId++;
                            acquireBorrowToken(token, call);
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
            acquireReceiverView(deferredReceiver, deferredReceiverType);
            borrowedArgs.push_back(
                {deferredReceiver, deferredReceiverType, false});
        }
    }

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
    finishTransient();
}

} // namespace claw::frontend
