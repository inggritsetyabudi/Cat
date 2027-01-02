#include "claw_ir/mir/mir_internal.h"
#include "claw_ir/mir/mir_expressions_internal.h"


#include <algorithm>
#include <limits>
#include <utility>

namespace claw::frontend {

using namespace mir_detail;

namespace mir_detail {

MirValue lowerCallExpr(
    const SemanticAnalyzer& sema,
    const CallExpr* call, const Expr* expr,
    FunctionLoweringContext& context,
    size_t& blockIndex) {
    if (const auto ctorIt = sema.result().choiceConstructors.find(call);
        ctorIt != sema.result().choiceConstructors.end()) {
        std::vector<MirValue> payloads;
        payloads.reserve(call->args.size());
        for (const auto& arg : call->args) {
            MirValue payload = lowerExpr(sema, arg.get(), context, blockIndex);
            if (payload.terminates) {
                return payload;
            }
            payloads.push_back(std::move(payload));
        }

        const std::string result = context.tempName();
        MirChoiceMakeInst choice{
            result,
            ctorIt->second.resultType.describeQualified(),
            ctorIt->second.variantName,
            std::move(payloads)};
        choice.borrowCarrierResult =
            typeCarriesBorrow(ctorIt->second.resultType);
        for (const ResolvedType& payloadType :
             ctorIt->second.payloadTypes) {
            choice.payloadPlainCopyOut.push_back(
                sema.isPlainCopyType(payloadType));
        }
        appendInst(context, blockIndex, std::move(choice));
        MirValue resultValue{result, exprType(sema, expr), false};
        stampBorrowPlaceKind(
            resultValue, &ctorIt->second.resultType);
        return resultValue;
    }

    auto callBuiltinTag = builtinCallTag(sema, call);
    std::string callee;
    std::vector<MirValue> args;
    std::optional<MirValue> builtinReceiver;
    std::optional<MirValue> methodReceiver;
    const Expr* methodReceiverExpr = nullptr;
    const ResolvedType* methodReceiverType = nullptr;
    std::optional<MethodSignature> methodSignature;
    // Receiver lowered to a borrowed place address (Vec growth):
    // it names the owner's slot, so it is never a temporary to drop.
    bool receiverIsBorrowedPlace = false;
    // Safe conversion `x.to[T]()`: the receiver is the member
    // object under the index callee; it lowers as the builtin
    // receiver (a plain integer copy, never mutated), exactly
    // like the checked_* family.
    const bool isToConversion = callBuiltinTag.has_value() &&
        callBuiltinTag->find(".to[") != std::string::npos;
    const ResolvedType* calleeType = sema.lookupExprType(call->callee.get());
    const bool closureCall = !callBuiltinTag.has_value() && calleeType &&
        calleeType->name == "Fn" && !calleeType->params.empty() &&
        !sema.lookupCallableSignature(call->callee.get()) &&
        !sema.lookupMethodSignature(call->callee.get(), call->args.size())
             .has_value();
    std::vector<MirTemporaryDrop> closureReceiverDrops;
    if (isToConversion) {
        const auto* indexCallee =
            dynamic_cast<const IndexExpr*>(call->callee.get());
        const auto* toMember = indexCallee
            ? dynamic_cast<const MemberExpr*>(indexCallee->object.get())
            : nullptr;
        if (toMember) {
            const MirValue receiver =
                lowerExpr(sema, toMember->object.get(), context, blockIndex);
            if (receiver.terminates) {
                return receiver;
            }
            methodReceiver = receiver;
            methodReceiverExpr = toMember->object.get();
            methodReceiverType = sema.lookupExprType(methodReceiverExpr);
            builtinReceiver = receiver;
            callee = receiver.text + ".to";
        }
    } else if (closureCall) {
        MirValue receiver = lowerExpr(sema, call->callee.get(), context, blockIndex);
        if (receiver.terminates) {
            return receiver;
        }
        callee = receiver.text;
        callBuiltinTag = std::string("Closure.call");
        if (!sema.isPlaceExpression(call->callee.get()) &&
            !calleeType->isPlain()) {
            if (!calleeType->viewKind.empty()) {
                // A borrowed closure receiver (`arena.get(id)(1)`,
                // `pool.get(id)(1)`): the fat pointer is a copy
                // viewing the owner's environment, so dropping
                // it would free the owner's closure. Only the
                // temporary owners behind the borrow drop.
                closureReceiverDrops = receiver.borrowedOwners;
            } else if (dynamic_cast<const MemberExpr*>(call->callee.get()) ||
                dynamic_cast<const IndexExpr*>(call->callee.get())) {
                // A projection receiver (`make().f(41)`,
                // `holders[0].f(1)` through a temporary) is a
                // loaded copy of the owner's closure field: the
                // owner drops it, exactly once, after the call.
                // Dropping the copy instead freed the
                // environment while leaking the owner's other
                // fields, and a borrowed payload projection
                // (`anchor.get().f(1)`) must drop nothing.
                closureReceiverDrops = receiver.borrowedOwners;
            } else {
                // An owned closure temporary (move literal,
                // returned closure, if/pick result) drops after
                // the call so its environment is freed exactly
                // once.
                closureReceiverDrops.push_back(MirTemporaryDrop{
                    receiver.text, calleeType->describeQualified(),
                    receiver.bindingKey});
            }
        }
        builtinReceiver = std::move(receiver);
    } else if (auto* memberCallee = dynamic_cast<const MemberExpr*>(call->callee.get())) {
        methodSignature = sema.lookupMethodSignature(call->callee.get(), call->args.size());
        if (methodSignature.has_value()) {
            methodReceiverExpr = memberCallee->object.get();
            methodReceiverType = sema.lookupExprType(methodReceiverExpr);
            // Vec push/try_push/pop write the buffer header back
            // into the owner slot, so a projection receiver must
            // lower to its place address, not a loaded copy whose
            // growth would be lost (and whose old buffer would be
            // freed twice). Ident and ref-mut-view receivers already
            // name the owner slot. Pool storage is inline in the
            // owner value, so every Pool method on a projection
            // (field, Array element, Span element) needs the same
            // place address: alloc/reset/get_mut write the header
            // and slots in place, and get/try_get return a borrow
            // of the owner's slot, never of a detached copy. Arena
            // needs no place: its handle copy names the same heap
            // storage. Queue try_push stores like push, so it
            // writes the header back too.
            const bool poolReceiver = methodSignature->isBuiltin &&
                methodSignature->receiverType.name == "Pool" &&
                methodSignature->name != "take";
            const bool poolMutating = poolReceiver &&
                (methodSignature->name == "alloc" ||
                 methodSignature->name == "try_alloc" ||
                 methodSignature->name == "get_mut" ||
                 methodSignature->name == "try_get_mut" ||
                 methodSignature->name == "reset");
            const bool capacityFamily = methodSignature->isBuiltin &&
                (methodSignature->receiverType.name == "Vec" ||
                 methodSignature->receiverType.name == "Set" ||
                 methodSignature->receiverType.name == "Map" ||
                 methodSignature->receiverType.name == "Queue") &&
                (methodSignature->name == "clear" ||
                 methodSignature->name == "reserve" ||
                 methodSignature->name == "try_reserve" ||
                 methodSignature->name == "shrink_to_fit" ||
                 methodSignature->name == "truncate");
            const bool ownerPlaceReceiver = methodSignature->isBuiltin &&
                ((methodSignature->receiverType.name == "Vec" &&
                  (methodSignature->name == "push" ||
                   methodSignature->name == "try_push" ||
                   methodSignature->name == "pop")) ||
                 // Set/Map/Queue mutation likewise writes the
                 // storage header back into the owner slot.
                 ((methodSignature->receiverType.name == "Set" ||
                   methodSignature->receiverType.name == "Map") &&
                  (methodSignature->name == "insert" ||
                   methodSignature->name == "remove")) ||
                 (methodSignature->receiverType.name == "Queue" &&
                  (methodSignature->name == "push" ||
                   methodSignature->name == "try_push" ||
                   methodSignature->name == "pop")) ||
                 // The capacity family (D5) writes the header
                 // back too (len/live, cap, head, index), so a
                 // projection receiver needs its place address.
                 capacityFamily ||
                 poolReceiver);
            std::optional<MirValue> placeReceiver;
            if (ownerPlaceReceiver &&
                (dynamic_cast<const MemberExpr*>(methodReceiverExpr) ||
                 dynamic_cast<const IndexExpr*>(methodReceiverExpr))) {
                const std::string receiverType = exprType(sema, methodReceiverExpr);
                const bool mutablePlace = !poolReceiver || poolMutating;
                const std::string viewType =
                    receiverType.rfind("ref ", 0) == 0
                        ? receiverType
                        : (mutablePlace ? "ref mut " : "ref ") +
                              receiverType;
                placeReceiver = lowerBorrowPlace(
                    sema, methodReceiverExpr, viewType, context,
                    blockIndex, mutablePlace);
            }
            receiverIsBorrowedPlace = placeReceiver.has_value();
            const MirValue receiver = placeReceiver.has_value()
                ? *placeReceiver
                : lowerExpr(sema, memberCallee->object.get(), context, blockIndex);
            if (receiver.terminates) {
                return receiver;
            }
            methodReceiver = receiver;
            if (callBuiltinTag.has_value()) {
                callee = receiver.text + "." + memberCallee->member;
                builtinReceiver = receiver;
            } else {
                callee = methodSignature->receiverType.name + "." + memberCallee->member;
                args.push_back(receiver);
            }
        } else {
            callee = calleeText(call->callee.get());
        }
    } else {
        callee = calleeText(call->callee.get());
    }

    const FunctionSignature* callableSignature = methodSignature.has_value()
        ? &methodSignature->function
        : sema.lookupCallableSignature(call->callee.get());
    const ResolvedType* callResultResolvedType = sema.lookupExprType(expr);
    // Implicit fn provenance: a result containing `fn`
    // carries its captures' borrow sources exactly like
    // a carrier result, so the same source stamps apply.
    const bool callResultCarriesBorrowedStorage =
        callResultResolvedType &&
        (hasBorrowedStorage(*callResultResolvedType) ||
         typeContainsFnValue(*callResultResolvedType));
    std::vector<MirTemporaryDrop> postCallDrops;
    std::vector<MirTemporaryDrop> receiverPostCallDrops;
    std::vector<MirTemporaryDrop> returnedBorrowOwners;
    const bool returnsBorrowFromReceiver = methodSignature.has_value() && callResultCarriesBorrowedStorage &&
        methodReturnsBorrowFromReceiver(*methodSignature);
    if (methodReceiver.has_value() && methodReceiverExpr && methodReceiverType) {
        if (returnsBorrowFromReceiver) {
            for (const auto& owner : methodReceiver->borrowedOwners) {
                appendUniqueTemporaryDrop(returnedBorrowOwners, owner);
            }
            if (methodReceiverType->name != "Arena" && methodReceiverType->name != "Pool" && hasOwnedTupleField(*methodReceiverType) &&
                !methodReceiver->projectionBorrow &&
                !sema.isPlaceExpression(methodReceiverExpr)) {
                appendUniqueTemporaryDrop(
                    returnedBorrowOwners,
                    MirTemporaryDrop{methodReceiver->text, methodReceiverType->describeQualified(), methodReceiver->bindingKey});
            }
        } else {
            for (const auto& owner : methodReceiver->borrowedOwners) {
                appendUniqueTemporaryDrop(receiverPostCallDrops, owner);
            }
            if (methodSignature.has_value() && methodSignature->receiverType.isView() &&
                methodReceiverType->name != "Arena" && methodReceiverType->name != "Pool" && hasOwnedTupleField(*methodReceiverType) &&
                !receiverIsBorrowedPlace && !methodReceiver->projectionBorrow &&
                !sema.isPlaceExpression(methodReceiverExpr)) {
                appendUniqueTemporaryDrop(
                    receiverPostCallDrops,
                    MirTemporaryDrop{methodReceiver->text, methodReceiverType->describeQualified(), methodReceiver->bindingKey});
            }
        }
    }

    args.reserve(args.size() + call->args.size());
    for (size_t i = 0; i < call->args.size(); ++i) {
        const Expr* argumentExpr = call->args[i].get();
        MirValue loweredArg = lowerExpr(sema, argumentExpr, context, blockIndex);
        if (loweredArg.terminates) {
            return loweredArg;
        }
        const ResolvedType* argumentType = sema.lookupExprType(argumentExpr);
        const ResolvedType* parameterType = callableSignature && i < callableSignature->paramTypes.size()
            ? &callableSignature->paramTypes[i]
            : nullptr;
        const bool borrowedRuntimePrint = callee == "print" || callee == "println";
        const bool borrowedParameter = parameterType && parameterType->isView();
        const bool transfersArgument = parameterType && parameterType->isOwned();
        const bool returnsBorrowFromArg = callReturnsBorrowFromArgument(
                callableSignature,
                methodSignature.has_value() ? &*methodSignature : nullptr,
                i) ||
            // A closure returning borrowed storage (Str) may
            // return one of its arguments; keep argument owners
            // alive with the result instead of dropping them
            // after the call.
            (closureCall && callResultCarriesBorrowedStorage);
        if (returnsBorrowFromArg && callResultCarriesBorrowedStorage) {
            for (const auto& owner : loweredArg.borrowedOwners) {
                appendUniqueTemporaryDrop(returnedBorrowOwners, owner);
            }
            if (argumentType && argumentType->name != "Arena" && argumentType->name != "Pool" && hasOwnedTupleField(*argumentType) &&
                !loweredArg.projectionBorrow &&
                !sema.isPlaceExpression(argumentExpr)) {
                appendUniqueTemporaryDrop(
                    returnedBorrowOwners,
                    MirTemporaryDrop{loweredArg.text, argumentType->describeQualified(), loweredArg.bindingKey});
            }
        } else {
            for (const auto& owner : loweredArg.borrowedOwners) {
                appendUniqueTemporaryDrop(postCallDrops, owner);
            }
            if (argumentType && argumentType->name != "Arena" && argumentType->name != "Pool" && hasOwnedTupleField(*argumentType) &&
                !loweredArg.projectionBorrow &&
                !sema.isPlaceExpression(argumentExpr) && !transfersArgument &&
                (borrowedRuntimePrint || borrowedParameter)) {
                appendUniqueTemporaryDrop(
                    postCallDrops,
                    MirTemporaryDrop{loweredArg.text, argumentType->describeQualified(), loweredArg.bindingKey});
            }
        }
        args.push_back(std::move(loweredArg));
    }
    for (const auto& drop : closureReceiverDrops) {
        // A closure result carrying a borrow may point into
        // the receiver environment, so an owned receiver
        // temporary (move literal, projection owner) drops
        // with the result's consumer, not right after the
        // call: `println((move || text.as_str())())` reads
        // the environment through the result. Binding the
        // result past the statement is still rejected by
        // the MIR temporary-escape check.
        if (closureCall && callResultCarriesBorrowedStorage) {
            appendUniqueTemporaryDrop(returnedBorrowOwners, drop);
        } else {
            appendUniqueTemporaryDrop(receiverPostCallDrops, drop);
        }
    }
    postCallDrops.insert(postCallDrops.begin(), receiverPostCallDrops.begin(), receiverPostCallDrops.end());
    const auto appendPostCallDrops = [&]() {
        for (auto it = postCallDrops.rbegin(); it != postCallDrops.rend(); ++it) {
            appendInst(context, blockIndex, MirDropInst{it->name, it->type, it->bindingKey});
        }
    };

    const std::string type = exprType(sema, expr);
    const auto callExternalInfo = externalCallInfo(sema, call, callee, type);
    // Every argument the return may-set names is a
    // borrow source, not only the first: a multi-source
    // return's provenance is the whole set.
    // Only a result that actually carries borrowed
    // storage at this instantiation stamps borrow
    // sources: a generic identity `pair[T](first, _) -> T`
    // proven source {0} returns an owned `Vec[Color]`
    // here, and stamping the temporary argument as a
    // borrow source rejected the binding as a temporary
    // escape. A carrier instantiation (`T = Str`) still
    // stamps exactly the proven sources.
    std::vector<size_t> borrowSourceArgs;
    for (size_t i = 0;
         callResultCarriesBorrowedStorage &&
         i < call->args.size();
         ++i) {
        // A proven source whose instantiated argument
        // type cannot carry provenance (a generic `T`
        // instantiated plain/owned, captured by `move`
        // into the returned closure's environment)
        // borrows no owner at this call: stamping the
        // temporary argument rejected the binding as a
        // temporary escape.
        const ResolvedType* argResolvedType =
            sema.lookupExprType(call->args[i].get());
        if (argResolvedType &&
            !sema.typeMayCarryFnProvenance(
                *argResolvedType)) {
            continue;
        }
        if (callReturnsBorrowFromArgument(
                callableSignature,
                methodSignature.has_value() ? &*methodSignature : nullptr,
                i)) {
            const size_t receiverOffset =
                methodReceiver.has_value() && !callBuiltinTag.has_value()
                    ? 1
                    : 0;
            borrowSourceArgs.push_back(receiverOffset + i);
        }
    }
    const std::optional<size_t> borrowSourceArg =
        borrowSourceArgs.empty()
            ? std::nullopt
            : std::optional<size_t>(borrowSourceArgs.front());
    const bool borrowFromReceiver = returnsBorrowFromReceiver;
    // Path confinement per borrow source, from the same
    // return equation that proved the may-set: the MIR
    // gate records provenance at `root.<path>` so a
    // disjoint-field mutation stays legal at build.
    std::map<size_t, std::vector<std::string>>
        borrowSourcePaths;
    std::vector<std::string> borrowReceiverPaths;
    if (callableSignature &&
        callableSignature->viewReturnSourceProven) {
        const auto joinPaths =
            [](const std::set<std::vector<std::string>>& paths) {
                std::vector<std::string> joined;
                for (const auto& path : paths) {
                    std::string text;
                    for (const std::string& step : path) {
                        if (!text.empty()) text += ".";
                        text += step == "[]" ? "*" : step;
                    }
                    joined.push_back(std::move(text));
                }
                return joined;
            };
        if (borrowFromReceiver) {
            if (const auto paths =
                    callableSignature->viewReturnSourcePaths
                        .find(0);
                paths != callableSignature
                             ->viewReturnSourcePaths.end()) {
                borrowReceiverPaths = joinPaths(paths->second);
            }
        }
        for (const size_t sourceIndex : borrowSourceArgs) {
            // args index back to signature source index:
            // a user-method receiver rides in args[0].
            const size_t signatureIndex =
                sourceIndex +
                (callBuiltinTag.has_value() &&
                         callableSignature->receiverType
                             .has_value()
                     ? 1
                     : 0);
            if (const auto paths =
                    callableSignature->viewReturnSourcePaths
                        .find(signatureIndex);
                paths != callableSignature
                             ->viewReturnSourcePaths.end()) {
                borrowSourcePaths[sourceIndex] =
                    joinPaths(paths->second);
            }
        }
    }
    // Identity only for a resolved local/imported declaration:
    // builtin, runtime print, and foreign calls keep their own
    // resolution metadata and must not claim a module symbol.
    // A generic call/method is a resolved declaration too (the
    // template or generic-impl method), so it carries the
    // identity under its Generic.call/Generic.method tag:
    // monomorphization resolves the template by symbol first,
    // and the MIR closure-escape summary resolves the callee
    // whose parameter summary decides the escape.
    const bool genericCall = callBuiltinTag.has_value() &&
        (*callBuiltinTag == "Generic.call" ||
         *callBuiltinTag == "Generic.method");
    const std::string calleeSymbol =
        callableSignature &&
                (!callBuiltinTag.has_value() || genericCall) &&
                !callExternalInfo.has_value() && callee != "print" &&
                callee != "println"
            ? callableSignature->identity
            : std::string{};
    // Monomorphization and contract provenance (PRD section 22
    // points 1-3) ride on the call instruction.
    std::vector<std::string> callTypeArgs;
    if (const auto instantiationIt =
            sema.result().callInstantiations.find(call);
        instantiationIt != sema.result().callInstantiations.end()) {
        for (const auto& typeArg : instantiationIt->second.typeArgs) {
            callTypeArgs.push_back(typeArg.describeQualified());
        }
    }
    const std::string callContract =
        methodSignature.has_value() ? methodSignature->contractName
                                    : std::string{};
    const std::string callContractIdentity =
        methodSignature.has_value()
            ? methodSignature->contractIdentity
            : std::string{};
    // Parameter-kind stamps for the move/borrow dataflow: the
    // resolved signature is the truth for builtin, foreign,
    // closure, and print calls too, not only for callees that
    // resolve to a MirFunction in the program.
    MirPlaceKind receiverParamKind = MirPlaceKind::Unknown;
    if (builtinReceiver.has_value()) {
        receiverParamKind = methodSignature.has_value()
            ? mirPlaceKind(&methodSignature->receiverType)
            : MirPlaceKind::Plain;
        // Closure call and `x.to[T]()` receivers are read,
        // never consumed or borrowed as a place; static
        // constructors carry no receiver value at all.
    }
    std::vector<MirPlaceKind> argParamKinds;
    argParamKinds.reserve(args.size());
    const size_t stampReceiverOffset =
        methodReceiver.has_value() && !callBuiltinTag.has_value()
            ? 1
            : 0;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i < stampReceiverOffset && methodSignature.has_value()) {
            argParamKinds.push_back(
                mirPlaceKind(&methodSignature->receiverType));
            continue;
        }
        const size_t argIndex = i - stampReceiverOffset;
        if (closureCall && calleeType &&
            argIndex + 1 < calleeType->params.size()) {
            argParamKinds.push_back(
                mirPlaceKind(&calleeType->params[argIndex]));
        } else if (callee == "print" || callee == "println") {
            // Runtime print reads its argument: an owned place
            // stays owned by the caller (a plain read, allowed
            // while a ref mut borrow of it is live).
            argParamKinds.push_back(MirPlaceKind::Plain);
        } else if (callBuiltinTag.has_value() &&
                   *callBuiltinTag == "Anchor.new") {
            argParamKinds.push_back(MirPlaceKind::Owned);
        } else if (callableSignature &&
                   argIndex < callableSignature->paramTypes.size()) {
            ResolvedType paramType =
                callableSignature->paramTypes[argIndex];
            if (const auto instantiationIt =
                    sema.result().callInstantiations.find(call);
                instantiationIt !=
                    sema.result().callInstantiations.end() &&
                !callableSignature->typeParams.empty()) {
                paramType = substituteType(
                    paramType,
                    buildTypeBindings(
                        callableSignature->typeParams,
                        instantiationIt->second.typeArgs));
            }
            argParamKinds.push_back(mirPlaceKind(&paramType));
        } else if (callBuiltinTag.has_value() &&
                   (*callBuiltinTag == "Char.from" ||
                    *callBuiltinTag == "Arena.new" ||
                    *callBuiltinTag == "Pool.new")) {
            // Static constructors over a plain/view argument:
            // the argument place is read, not consumed.
            argParamKinds.push_back(MirPlaceKind::Plain);
        } else {
            argParamKinds.push_back(MirPlaceKind::Unknown);
        }
    }

    // Implicit fn provenance store effects, stamped for
    // the MIR gate (see MirCallInst::storeEffects).
    // Input indices count the builtin receiver as 0 when
    // present, then the arguments.
    std::vector<MirCallInst::StoreEffect> callStoreEffects;
    {
        const std::string tag = callBuiltinTag.value_or("");
        const bool builtinStoring =
            tag == "Vec.push" || tag == "Vec.try_push" ||
            tag == "Queue.push" || tag == "Queue.try_push" ||
            tag == "Set.insert" || tag == "Map.insert" ||
            tag == "Vec.replace" || tag == "Array.replace" ||
            tag == "Arena.alloc" || tag == "Arena.try_alloc" ||
            tag == "Pool.alloc" || tag == "Pool.try_alloc";
        if (builtinStoring && builtinReceiver.has_value()) {
            // Only a stored value that may carry implicit
            // provenance binds its source owners to the
            // receiver place; storing a plain copy
            // (`set.insert(three)`) borrows nothing.
            MirCallInst::StoreEffect effect;
            effect.target = 0;
            const std::vector<size_t> candidates =
                tag == "Map.insert"
                    ? std::vector<size_t>{1, 2}
                    : (tag == "Vec.replace" ||
                               tag == "Array.replace"
                           ? std::vector<size_t>{2}
                           : std::vector<size_t>{1});
            for (const size_t source : candidates) {
                const size_t argIndex = source - 1;
                const ResolvedType* argType =
                    argIndex < call->args.size()
                        ? sema.lookupExprType(
                              call->args[argIndex].get())
                        : nullptr;
                if (!argType ||
                    sema.typeMayCarryFnProvenance(*argType)) {
                    effect.sources.push_back(source);
                }
            }
            if (!effect.sources.empty()) {
                callStoreEffects.push_back(std::move(effect));
            }
        } else if (!callExternalInfo.has_value() &&
                   callee != "print" && callee != "println" &&
                   (callableSignature || closureCall)) {
            // Signature input types in signature index
            // space (receiver is 0 for a method).
            std::vector<std::optional<ResolvedType>>
                signatureInputs;
            if (callableSignature &&
                callableSignature->receiverType.has_value()) {
                signatureInputs.push_back(
                    callableSignature->receiverType);
            }
            if (closureCall && calleeType) {
                // The closure value itself is input 0 in
                // MIR input space; its parameters follow.
                signatureInputs.push_back(*calleeType);
                for (size_t i = 0;
                     i + 1 < calleeType->params.size(); ++i) {
                    signatureInputs.push_back(
                        calleeType->params[i]);
                }
            } else if (callableSignature) {
                for (const auto& param :
                     callableSignature->paramTypes) {
                    signatureInputs.push_back(param);
                }
            }
            // Signature index -> MIR input index: a
            // builtin receiver rides outside args, a user
            // method receiver is args[0], a plain
            // function has no receiver input.
            const auto inputIndex = [&](size_t signatureIndex) {
                if (closureCall) {
                    return signatureIndex;
                }
                if (callableSignature &&
                    callableSignature->receiverType.has_value() &&
                    builtinReceiver.has_value()) {
                    return signatureIndex;
                }
                if (callableSignature &&
                    callableSignature->receiverType.has_value()) {
                    return signatureIndex;
                }
                return signatureIndex;
            };
            if (callableSignature &&
                !callableSignature->storeEffects.empty()) {
                for (const auto& [target, effect] :
                     callableSignature->storeEffects) {
                    MirCallInst::StoreEffect stamped;
                    stamped.target = inputIndex(target);
                    for (const size_t source : effect.sources) {
                        stamped.sources.push_back(
                            inputIndex(source));
                    }
                    stamped.staticClaims.assign(
                        effect.staticClaims.begin(),
                        effect.staticClaims.end());
                    callStoreEffects.push_back(
                        std::move(stamped));
                }
            } else if (!callableSignature ||
                       !callableSignature
                            ->storeEffectsProven) {
                // Unproven callee: every provenance input
                // may be stored into every `ref mut`
                // fn-container input.
                for (size_t target = 0;
                     target < signatureInputs.size();
                     ++target) {
                    const auto& targetType =
                        signatureInputs[target];
                    // The target place must be able to
                    // hold a closure: an fn-containing
                    // type (nominal fields expanded) or a
                    // generic that may instantiate as one.
                    // A plain carrier container
                    // (`ref mut Vec[Span[T]]`) cannot store
                    // a closure, so binding its sources
                    // would over-guard ordinary calls.
                    if (!targetType.has_value() ||
                        targetType->viewKind != "ref mut" ||
                        !(sema.typeContainsFnNominal(
                              *targetType) ||
                          (typeMayCarryBorrow(*targetType) &&
                           !typeCarriesBorrow(
                               *targetType)))) {
                        continue;
                    }
                    MirCallInst::StoreEffect effect;
                    effect.target = inputIndex(target);
                    for (size_t source = 0;
                         source < signatureInputs.size();
                         ++source) {
                        if (source == target) {
                            continue;
                        }
                        const auto& sourceType =
                            signatureInputs[source];
                        if (sourceType.has_value() &&
                            typeMayCarryProvenance(
                                *sourceType)) {
                            effect.sources.push_back(
                                inputIndex(source));
                        }
                    }
                    if (!effect.sources.empty()) {
                        callStoreEffects.push_back(
                            std::move(effect));
                    }
                }
            }
        }
    }
    // Proven helper stores / keeping extraction,
    // stamped from the ownership proof (see
    // MirCallInst::provenHelperStores).
    std::vector<MirCallInst::ProvenHelperStore>
        provenHelperStores;
    std::vector<size_t> provenHelperNoDropInputs;
    bool keepingExtraction = false;
    if (context.ownership) {
        if (const auto it = context.ownership
                                ->provenHelperStores.find(
                                    call);
            it != context.ownership->provenHelperStores
                      .end()) {
            for (const ProvenHelperStore& proven :
                 it->second) {
                provenHelperStores.push_back(
                    {proven.sourceInput,
                     proven.targetInput,
                     proven.handBackIncoming,
                     proven.handBackOld,
                     proven.extraction});
            }
        }
        if (const auto it = context.ownership
                                ->provenHelperNoDropInputs
                                .find(call);
            it != context.ownership
                      ->provenHelperNoDropInputs
                      .end()) {
            provenHelperNoDropInputs = it->second;
        }
        keepingExtraction = context.ownership
                                ->keepingExtractionCalls
                                .count(call) != 0;
    }
    if (type == "Unit") {
        MirCallInst inst{
            std::nullopt, callee, std::move(args), type, callBuiltinTag, callExternalInfo, builtinReceiver, calleeSymbol, borrowSourceArg, borrowSourceArgs, borrowFromReceiver};
        inst.typeArgs = callTypeArgs;
        inst.contractName = callContract;
        inst.contractIdentity = callContractIdentity;
        inst.argParamKinds = argParamKinds;
        inst.receiverParamKind = receiverParamKind;
        inst.borrowSourcePaths = borrowSourcePaths;
        inst.borrowReceiverPaths = borrowReceiverPaths;
        inst.storeEffects = callStoreEffects;
        inst.provenHelperStores = provenHelperStores;
        inst.provenHelperNoDropInputs =
            provenHelperNoDropInputs;
        inst.keepingExtraction = keepingExtraction;
        appendInst(context, blockIndex, std::move(inst));
        appendPostCallDrops();
        return MirValue{"unit", "Unit", true};
    }

    const std::string result = context.tempName();
    std::optional<MirValue> borrowSourceValue;
    if (borrowFromReceiver && builtinReceiver.has_value()) {
        borrowSourceValue = builtinReceiver;
    } else if (borrowFromReceiver && methodReceiver.has_value() &&
               !args.empty()) {
        // User-method receiver is args[0]; keep the borrow
        // root chain for a later call taking this result.
        borrowSourceValue = args.front();
    } else if (borrowSourceArg.has_value() &&
               *borrowSourceArg < args.size()) {
        borrowSourceValue = args[*borrowSourceArg];
    }
    MirCallInst inst{
        result, callee, std::move(args), type, callBuiltinTag, callExternalInfo, builtinReceiver, calleeSymbol, borrowSourceArg, borrowSourceArgs, borrowFromReceiver};
    inst.typeArgs = callTypeArgs;
    inst.contractName = callContract;
    inst.contractIdentity = callContractIdentity;
    inst.argParamKinds = std::move(argParamKinds);
    inst.receiverParamKind = receiverParamKind;
    inst.borrowSourcePaths = borrowSourcePaths;
    inst.borrowReceiverPaths = borrowReceiverPaths;
    inst.storeEffects = callStoreEffects;
    inst.provenHelperStores = provenHelperStores;
        inst.provenHelperNoDropInputs =
            provenHelperNoDropInputs;
    inst.keepingExtraction = keepingExtraction;
    // Borrow provenance stamps the source indices cannot
    // express: a closure result may borrow a capture
    // or a borrow-typed argument (may-set), and a callee
    // whose returns are all static borrows no owner.
    inst.borrowFromClosureInputs =
        closureCall && callResultCarriesBorrowedStorage;
    // Builtin element move-out (pop/remove/replace and the
    // try-push hand-back) transfers the element's closure
    // environment out of the container with the result;
    // stamp it so provenance roots at the adopting place,
    // never at the container (pushing the container after
    // a pop stays legal).
    inst.borrowEnvResult = callBuiltinTag.has_value() &&
        (*callBuiltinTag == "Vec.pop" ||
         *callBuiltinTag == "Vec.try_push" ||
         *callBuiltinTag == "Vec.replace" ||
         *callBuiltinTag == "Array.replace" ||
         *callBuiltinTag == "Queue.pop" ||
         *callBuiltinTag == "Queue.try_push" ||
         *callBuiltinTag == "Map.insert" ||
         *callBuiltinTag == "Map.remove") &&
        (type.find("fn(") != std::string::npos ||
         callResultCarriesBorrowedStorage);
    const bool borrowSourceProven =
        (callableSignature &&
         callableSignature->viewReturnSourceProven) ||
        (methodSignature.has_value() &&
         (methodSignature->function.viewReturnSourceProven ||
          (methodSignature->isBuiltin &&
           (methodSignature->viewReturnFromReceiver ||
            methodSignature->viewReturnSourceArg.has_value()))));
    // A derived static source (no borrow-typed input in
    // the signature derivation) is not proof by itself:
    // an Fn-typed input's captures are invisible to the
    // derivation, so only a body-proven static return
    // stamps static here. An unproven derived static
    // falls through to the candidate may-set below, which
    // records the Fn/borrow inputs and records static
    // only when that set is genuinely empty.
    inst.borrowStaticResult = !closureCall &&
        callResultCarriesBorrowedStorage &&
        callReturnsStaticBorrow(callableSignature) &&
        borrowSourceProven;
    // A carrier/borrow result whose source is not body-proven
    // (a contract or generic-bound method, an export summary
    // the body walk could not prove, a local fn whose returns
    // merge several parameter sources into one derived index)
    // may borrow any borrow-typed input, not only the derived
    // source above -- and no owner outside that input set,
    // because a safe body may only return a borrow of a
    // borrow-typed parameter/receiver or a static. Stamp the
    // candidate may-set so the MIR gate tracks exactly the
    // frontend multi-candidate owners instead of treating
    // the result as unknown (which kept a rebound carrier
    // bound to its previous owner forever). Builtin and
    // foreign results keep their existing stamps/unknown
    // provenance; a generic call/method is a user declaration
    // and is included.
    const bool exactBorrowSource =
        borrowSourceArg.has_value() || borrowFromReceiver;
    inst.borrowFromCandidateInputs = !closureCall &&
        !inst.borrowStaticResult &&
        !callExternalInfo.has_value() &&
        (!callBuiltinTag.has_value() || genericCall) &&
        callResultResolvedType &&
        typeMayCarryProvenance(*callResultResolvedType) &&
        !(exactBorrowSource && borrowSourceProven);
    appendInst(context, blockIndex, std::move(inst));
    appendPostCallDrops();
    MirValue resultValue{result, type, false};
    resultValue.borrowedOwners = std::move(returnedBorrowOwners);
    stampBorrowPlaceKind(resultValue, callResultResolvedType);
    // A borrow result names its source root on the value too,
    // so a later call taking this temp as its borrow source
    // (`choose_view(outer.as_str())`) keeps the chain.
    const MirValue* borrowSource = borrowSourceValue.has_value()
        ? &*borrowSourceValue
        : nullptr;
    if (borrowSource) {
        resultValue.borrowRootKey = borrowSource->bindingKey.empty()
            ? borrowSource->borrowRootKey
            : borrowSource->bindingKey;
        resultValue.borrowRootName = !borrowSource->bindingKey.empty()
            ? borrowSource->text
            : (borrowSource->borrowRootName.empty()
                   ? borrowSource->text
                   : borrowSource->borrowRootName);
        resultValue.borrowRootKind = borrowSource->bindingKey.empty()
            ? borrowSource->borrowRootKind
            : borrowSource->placeKind;
        resultValue.borrowPath = borrowSource->borrowPath;
    }
    return resultValue;
}

MirValue lowerFStringExpr(
    const SemanticAnalyzer& sema,
    const FStringExpr* fstring, const Expr* expr,
    FunctionLoweringContext& context,
    size_t& blockIndex) {
    // Literal segments and interpolated values in source order
    // under one builtin tag; the backend expands the builtin
    // Show subset and rejects user/derived Show by name.
    // Interpolation borrows each value (Show takes `ref self`),
    // so a place keeps its owner, while an owned temporary
    // (a nested f-string, `view.to_string()`, a `show()` call)
    // is dropped exactly once after the expansion, mirroring a
    // borrowed call argument.
    std::vector<MirValue> args;
    std::vector<MirTemporaryDrop> postFormatDrops;
    for (const auto& part : fstring->parts) {
        if (part.expr) {
            const MirValue value = lowerExpr(sema, part.expr.get(), context, blockIndex);
            if (value.terminates) {
                return value;
            }
            for (const auto& owner : value.borrowedOwners) {
                appendUniqueTemporaryDrop(postFormatDrops, owner);
            }
            const ResolvedType* partType = sema.lookupExprType(part.expr.get());
            if (partType && partType->name != "Arena" && partType->name != "Pool" &&
                hasOwnedTupleField(*partType) && !value.projectionBorrow &&
                !sema.isPlaceExpression(part.expr.get())) {
                appendUniqueTemporaryDrop(
                    postFormatDrops,
                    MirTemporaryDrop{value.text, partType->describeQualified(),
                                     value.bindingKey});
            }
            args.push_back(value);
        } else if (!part.text.empty()) {
            args.push_back(MirValue{quoted(part.text), "Str", false});
        }
    }
    const std::string type = exprType(sema, expr);
    const std::string result = context.tempName();
    MirCallInst format{
        result, "fstring.format", std::move(args), type,
        std::optional<std::string>{"FString.format"},
        std::nullopt, std::nullopt, std::string{}, std::nullopt, {}, false};
    // Interpolation reads each value (allowed while a ref mut
    // borrow of it is live); it never consumes the owner.
    format.argParamKinds.assign(
        format.args.size(), MirPlaceKind::Plain);
    appendInst(context, blockIndex, std::move(format));
    for (auto it = postFormatDrops.rbegin(); it != postFormatDrops.rend(); ++it) {
        appendInst(context, blockIndex, MirDropInst{it->name, it->type, it->bindingKey});
    }
    MirValue value{result, type, false};
    value.placeKind = MirPlaceKind::Owned;
    return value;
}

MirValue lowerExpr(
    const SemanticAnalyzer& sema,
    const Expr* expr,
    FunctionLoweringContext& context,
    size_t& blockIndex) {
    const SpanGuard spanGuard(context, expr ? expr->span : SourceSpan{});
    if (!expr) {
        return MirValue{"unit", "Unit", true};
    }

    if (auto* value = dynamic_cast<const IntExpr*>(expr)) {
        return MirValue{value->value, exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const CharExpr*>(expr)) {
        return MirValue{std::to_string(value->value), exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const FloatExpr*>(expr)) {
        return MirValue{value->value, exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const StringExpr*>(expr)) {
        return MirValue{quoted(value->value), exprType(sema, expr), false};
    }
    if (auto* value = dynamic_cast<const BoolExpr*>(expr)) {
        return MirValue{value->value ? "true" : "false", exprType(sema, expr), false};
    }
    if (auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        return lowerTupleExpr(sema, tuple, expr, context, blockIndex);
    }
    if (auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        return lowerArrayExpr(sema, array, expr, context, blockIndex);
    }
    if (auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        return lowerIfExpr(sema, ifExpr, expr, context, blockIndex);
    }
    if (auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
        return lowerPickExpr(sema, pickExpr, expr, context, blockIndex);
    }
    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        return lowerIdentExpr(sema, ident, expr, context, blockIndex);
    }
    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return lowerMemberExpr(sema, member, expr, context, blockIndex);
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return lowerIndexExpr(sema, index, expr, context, blockIndex);
    }
    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return lowerBorrowExpr(sema, borrow, expr, context, blockIndex);
    }
    if (auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
        return lowerUnaryExpr(sema, unary, expr, context, blockIndex);
    }
    if (auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        return lowerBinaryExpr(sema, binary, expr, context, blockIndex);
    }
    if (auto* shapeInit = dynamic_cast<const ShapeInitExpr*>(expr)) {
        return lowerShapeInitExpr(sema, shapeInit, expr, context, blockIndex);
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        return lowerCallExpr(sema, call, expr, context, blockIndex);
    }
    if (auto* closure = dynamic_cast<const ClosureExpr*>(expr)) {
        return lowerClosureExpr(sema, closure, context, blockIndex);
    }

    if (auto* fstring = dynamic_cast<const FStringExpr*>(expr)) {
        return lowerFStringExpr(sema, fstring, expr, context, blockIndex);
    }
    // Dispatch above is exhaustive over the expression kinds sema
    // accepts. Reaching here means a node kind was added without
    // its MIR lowering; fail loudly as a compiler bug instead of
    // flowing a placeholder "<expr>" value into the program.
    throwMirInternal(expr ? expr->span : SourceSpan{}, "expression");
}

} // namespace mir_detail

} // namespace claw::frontend
