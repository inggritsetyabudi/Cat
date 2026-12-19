#include "semantic/type_checking/sema/sema_internal.h"
#include "semantic/type_checking/builtin_methods.h"
#include "semantic/type_checking/choice_utils.h"
#include "semantic/type_checking/numeric_literals.h"

#include "frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;

bool SemanticAnalyzer::analyzeCallExpr(CallExpr* call, const ResolvedType* expectedType, ResolvedType& type) {
    const bool statementCall = statementCallPending;
    statementCallPending = false;
    const FunctionSignature* signature = nullptr;
    std::optional<MethodSignature> methodSignature;
    bool externalCall = false;
    bool opaqueExternalCall = false;
    bool skipCalleeAnalysis = false;
    std::string opaqueExternalCallee;
    // Arena method context for tutor argument diagnostics below.
    std::string arenaMethodName;
    std::optional<ResolvedType> arenaReceiverType;
    // Vec growth method context, same purpose.
    std::string vecMethodName;
    std::optional<ResolvedType> vecReceiverType;

    if (isCharFromCall(call->callee.get())) {
        // PRD section 20: UInt32 -> Char only through Char.from(n),
        // which returns Maybe[Char] (None for surrogates / > U+10FFFF).
        const ResolvedType expectedArg = makePlainType("UInt32");
        if (call->args.size() != 1) {
            reportError(call, "Char.from(n) expects exactly one UInt32 argument. Hint: pass a Unicode scalar value such as 97_UInt32; the result is Maybe[Char], so handle it with `pick`.");
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            const ResolvedType argumentType = analyzeExpr(call->args[i].get(), &expectedArg);
            if (i == 0 && !canPassArgumentType(call->args[i].get(), argumentType, expectedArg)) {
                reportError(
                    call->args[i].get(),
                    "Char.from(n) requires UInt32, got " + argumentType.describe() +
                        ". Hint: convert explicitly first, for example `value as UInt32`, then handle the Maybe[Char] result with `pick`.");
            }
        }
        type = makeOwnedType("Maybe");
        type.params.push_back(makePlainType("Char"));
        analysisResult.exprTypes[call] = type;
        return true;
    }

    if (isStringFromCall(call->callee.get())) {
        const ResolvedType expectedView = makeStrViewType();
        if (call->args.size() != 1) {
            reportError(call, "String.from(view) expects exactly one Str view argument. Hint: pass a string literal or call `owner.as_str()` to copy owned text.");
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            const ResolvedType argumentType = analyzeExpr(call->args[i].get(), &expectedView);
            if (i == 0 && !canPassArgumentType(call->args[i].get(), argumentType, expectedView)) {
                reportError(
                    call->args[i].get(),
                    "String.from(view) requires Str, got " + argumentType.describe() +
                        ". Hint: pass a string literal or borrowed `Str`; when the source is a `String`, call `owner.as_str()`.");
            }
        }
        type = makeOwnedType("String");
        analysisResult.exprTypes[call] = type;
        return true;
    }

    {
        std::string arenaHead;
        std::string arenaMember;
        const Expr* arenaPayloadExpr = nullptr;
        if (arenaStaticCall(call->callee.get(), arenaHead, arenaMember, arenaPayloadExpr)) {
            for (auto& arg : call->args) {
                analyzeExpr(arg.get());
            }
            ResolvedType payloadType = makeUnknownType();
            ResolvedType headType = makeUnknownType();
            bool payloadKnown = false;
            if (arenaPayloadExpr) {
                if (const auto* marker = dynamic_cast<const CallExpr*>(arenaPayloadExpr);
                    marker && dynamic_cast<const IdentExpr*>(marker->callee.get()) &&
                    dynamic_cast<const IdentExpr*>(marker->callee.get())->name ==
                        "__arena_type_args") {
                    reportError(
                        call,
                        arenaHead == "Pool"
                            ? "`Pool` needs a payload type and a compile-time capacity, "
                              "for example `Pool[Node, 4]`; got " +
                                  std::to_string(marker->args.size()) + " type arguments."
                            : "`" + arenaHead + "` needs exactly one payload type, for example `" +
                                  arenaHead + "[Node]`; got " +
                                  std::to_string(marker->args.size()) + " type arguments.");
                } else if (arenaHead == "Pool") {
                    // Pool[T, N]: the two type arguments arrive as a
                    // tuple encoding; rebuild the Pool type node so
                    // capacity and payload validation run in one place.
                    if (const auto* tuple =
                            dynamic_cast<const TupleExpr*>(arenaPayloadExpr);
                        tuple && tuple->elements.size() == 2) {
                        auto poolNode = std::make_unique<TypeNode>();
                        poolNode->span = call->span;
                        poolNode->name = "Pool";
                        bool decoded = true;
                        for (const auto& element : tuple->elements) {
                            auto param = decodeTypeExpr(element.get());
                            if (!param) {
                                decoded = false;
                                break;
                            }
                            poolNode->params.push_back(std::move(param));
                        }
                        if (decoded) {
                            headType = resolveTypeNode(poolNode.get(), {});
                            if (headType.params.size() == 2) {
                                payloadType = headType.params.front();
                                payloadKnown = true;
                            }
                        }
                    }
                } else if (auto payloadNode = decodeTypeExpr(arenaPayloadExpr)) {
                    payloadType = resolveTypeNode(payloadNode.get(), {});
                    payloadKnown = true;
                }
            }
            const std::string spelled = payloadKnown
                ? (arenaHead == "Pool" ? headType.describe()
                                       : arenaHead + "[" + payloadType.describe() + "]")
                : arenaHead;
            if (arenaHead == "Arena" &&
                (arenaMember == "pool" || arenaMember == "bump")) {
                reportError(
                    call,
                    arenaMember == "pool"
                        ? "`" + spelled +
                              ".pool(...)` is not a constructor. Hint: the "
                              "fixed-capacity profile is its own type: bind "
                              "`var pool: Pool[T, N] = Pool[T, N].new()` with a "
                              "compile-time capacity `N`; a full pool behaves like "
                              "allocation failure (`alloc` aborts, `try_alloc` "
                              "returns `None`)."
                        : "`" + spelled +
                              ".bump(...)` is not part of Cat: there is no "
                              "mixed-type bump arena. Hint: use one `Arena[T]` "
                              "(or `Pool[T, N]`) per payload type; `alloc` aborts "
                              "on allocation failure and `try_alloc` returns "
                              "`Maybe[Id[T]]`.");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            if (arenaHead == "Id") {
                if (!payloadKnown) {
                    reportError(
                        call,
                        "`Id` needs a payload type, for example `Id[Node]`, and cannot be "
                        "constructed directly; handles only come from `arena.alloc(...)` "
                        "or `arena.try_alloc(...)`.");
                } else {
                    reportError(
                        call,
                        "`" + spelled +
                            "` cannot be constructed directly; handles only come from "
                            "`arena.alloc(...)` or `arena.try_alloc(...)`.");
                }
                type = makePlainType("Id");
                if (payloadKnown) {
                    type.params.push_back(payloadType);
                }
                analysisResult.exprTypes[call] = type;
                return true;
            }
            if (arenaMember != "new") {
                reportError(
                    call,
                    "`" + spelled + "` has no constructor `" + spelled + "." + arenaMember +
                        "(...)`. Hint: construct it with `" +
                        (arenaHead == "Pool" ? std::string("Pool[T, N].new()")
                                             : std::string("Arena[T].new()")) +
                        "`, then call "
                        "`alloc`, `try_alloc`, `get`, `get_mut`, `try_get`, `try_get_mut`, "
                        "`reset` or `len` on the binding.");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            if (!call->args.empty()) {
                reportError(
                    call,
                    arenaHead == "Pool"
                        ? "`Pool[T, N].new()` expects exactly 0 arguments; the "
                          "capacity is part of the type."
                        : "`Arena[T].new()` expects exactly 0 arguments.");
            }
            if (!payloadKnown) {
                reportError(
                    call,
                    arenaHead == "Pool"
                        ? "`Pool` needs a payload type and a compile-time capacity, "
                          "for example `Pool[Node, 4]`; write `Pool[Node, 4].new()` "
                          "so `alloc` and `get` know the payload type and slot count."
                        : "`Arena` needs a payload type, for example `Arena[Node]`; write "
                          "`Arena[Node].new()` so `alloc` and `get` know the payload type.");
            } else if (arenaHead != "Pool") {
                // Pool payload validation already ran through
                // resolveTypeNode on the rebuilt Pool type node.
                validateArenaPayloadType(payloadType, call);
            }
            if (arenaHead == "Pool" && payloadKnown) {
                type = headType;
            } else {
                type = makeOwnedType(arenaHead);
                type.params.push_back(payloadType);
                if (arenaHead == "Pool") {
                    ResolvedType capacity;
                    capacity.name = "0";
                    capacity.category = TypeCategory::Plain;
                    type.params.push_back(std::move(capacity));
                }
            }
            if (const auto* member = dynamic_cast<const MemberExpr*>(call->callee.get())) {
                analysisResult.exprTypes[member->object.get()] = type;
            }
            analysisResult.exprTypes[call] = type;
            return true;
        }
    }

    if (const auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
        if (const auto* objectIdent = dynamic_cast<IdentExpr*>(member->object.get())) {
            const std::string& owner = objectIdent->name;
            const bool collectionOwner =
                owner == "Vec" || owner == "Set" || owner == "Map" || owner == "Queue";
            if (collectionOwner && (member->member == "new" || member->member == "from")) {
                // PRD section 2 removes Vec/Set/Map .new()/.from() in
                // favour of literals, and keeps Queue.new() only until
                // its literal is decided; none of them lower today, so
                // name the staged boundary instead of a generic
                // unknown-method failure.
                for (auto& arg : call->args) {
                    analyzeExpr(arg.get());
                }
                reportError(
                    call,
                    "`" + owner + "." + member->member +
                        "(...)` cannot be used: " +
                        (owner == "Vec"
                             ? "Vec is constructed with the `vec[...]` literal, not a "
                               "constructor"
                             : owner == "Queue"
                                 ? "Queue has no native lowering yet and its literal "
                                   "form is still undecided"
                                 : owner + " has no native lowering yet and its "
                                           "collection literal form is staged") +
                        ". Hint: use vec[...] for an owned Vec with plain scalar or Id[T] elements "
                        "sequence today.");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
        }
    }

    if (isAnchorStaticConstructorCall(call->callee.get())) {
        const ResolvedType* expectedPayloadType = nullptr;
        if (expectedType && !expectedType->isUnknown() && !expectedType->isOpaqueExternal() &&
            expectedType->name == "Anchor" && expectedType->params.size() == 1) {
            expectedPayloadType = &expectedType->params.front();
        }

        bool canValidatePayloadGraph = false;
        if (call->args.size() != 1) {
            reportError(call, "Anchor.new(...) expects exactly 1 argument.");
        }

        ResolvedType payloadType = makeUnknownType();
        if (!call->args.empty()) {
            payloadType = analyzeExpr(call->args.front().get(), expectedPayloadType);
            if (payloadType.isOpaqueExternal()) {
                reportError(call->args.front().get(), opaqueExternalValueUseMessage(payloadType, "Anchor payload"));
            }
            if (rawDepth == 0 && isRawAddressType(payloadType)) {
                reportError(call->args.front().get(), "Raw address values may only appear inside raw blocks.");
            }
            if (!payloadType.isUnknown() && !payloadType.isOpaqueExternal()) {
                canValidatePayloadGraph = isAnchorPayloadTypeAllowed(payloadType);
                if (!canValidatePayloadGraph) {
                    reportError(call->args.front().get(), anchorPayloadTypeError(payloadType));
                }
            }
            if (expectedPayloadType && !payloadType.isOpaqueExternal() &&
                !canPassArgumentType(call->args.front().get(), payloadType, *expectedPayloadType)) {
                reportError(
                    call->args.front().get(),
                    "Anchor payload type mismatch: expected " + expectedPayloadType->describeWithOrigin() +
                        ", got " + payloadType.describeWithOrigin());
            }
        }

        if (expectedType && !expectedType->isUnknown() && !expectedType->isOpaqueExternal() &&
            expectedType->name == "Anchor" && expectedType->params.size() == 1) {
            type = *expectedType;
        } else {
            type = makeOwnedType("Anchor");
            if (isIntegerLiteralType(payloadType)) {
                validateInferredIntegerLiteral(call->args.front().get(), "Int32");
            }
            type.params.push_back(normalizeInferredLiteralType(payloadType));
        }
        if (canValidatePayloadGraph && !validateAnchorPayloadType(type, call, "Anchor.new payloads")) {
            type = makeUnknownType();
        }
        analysisResult.exprTypes[call] = type;
        return true;
    }

    if (auto* calleeIdent = dynamic_cast<IdentExpr*>(call->callee.get())) {
        if (expectedType && !expectedType->isUnknown() && !expectedType->isOpaqueExternal()) {
            if (const auto* choiceInfo = lookupChoiceForType(*expectedType)) {
                if (const auto variantInfo = choice_utils::resolveChoiceVariantInfo(*choiceInfo, *expectedType, calleeIdent->name)) {
                    if (call->args.size() != variantInfo->payloadTypes.size()) {
                        reportError(
                            call,
                            "Constructor '" + calleeIdent->name + "' expects " +
                                std::to_string(variantInfo->payloadTypes.size()) +
                                (variantInfo->payloadTypes.size() == 1 ? " argument, got " : " arguments, got ") +
                                std::to_string(call->args.size()));
                    }

                    for (size_t i = 0; i < call->args.size(); ++i) {
                        const ResolvedType* payloadType = i < variantInfo->payloadTypes.size()
                            ? &variantInfo->payloadTypes[i]
                            : nullptr;
                        const ResolvedType argType = analyzeExpr(call->args[i].get(), payloadType);
                        if (argType.isOpaqueExternal()) {
                            reportError(call->args[i].get(), opaqueExternalValueUseMessage(argType, "constructor argument"));
                            continue;
                        }
                        if (payloadType && !canPassArgumentType(call->args[i].get(), argType, *payloadType)) {
                            reportError(
                                call->args[i].get(),
                                "Constructor argument type mismatch: expected " + payloadType->describeWithOrigin() +
                                    ", got " + argType.describeWithOrigin() + stringOwnershipHint(*payloadType, argType));
                        }
                    }

                    ChoiceConstructorInfo constructorInfo;
                    constructorInfo.resultType = *expectedType;
                    constructorInfo.variantName = choice_utils::findChoiceVariantName(*choiceInfo, calleeIdent->name).value_or(calleeIdent->name);
                    constructorInfo.payloadTypes = variantInfo->payloadTypes;
                    analysisResult.choiceConstructors[call] = std::move(constructorInfo);
                    type = *expectedType;
                    analysisResult.exprTypes[call] = type;
                    return true;
                }
            }
        }

        // A local binding shadows a same-named function, including a
        // prelude builtin. Do not recover the hidden signature by name.
        const auto resolvedCallee = lookupSymbol(calleeIdent->name);
        if (!resolvedCallee || resolvedCallee->kind == SymbolKind::Function) {
            signature = lookupFunctionSignature(calleeIdent->name);
        }
        if (!signature) {
            const auto sym = lookupSymbol(calleeIdent->name);
            if (sym && sym->kind == SymbolKind::Function && sym->isExternal) {
                externalCall = true;
                opaqueExternalCall = true;
                opaqueExternalCallee = calleeIdent->name;
            }
        }
    } else if (auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
        if (auto* objectIdent = dynamic_cast<IdentExpr*>(member->object.get())) {
            const auto sym = lookupSymbol(objectIdent->name);
            if (sym && sym->kind == SymbolKind::Module) {
                if (sym->moduleInfo) {
                    const auto exported = sym->moduleInfo->exportedItems.find(member->member);
                    if (exported != sym->moduleInfo->exportedItems.end()) {
                        if (exported->second.kind == SymbolKind::Function && exported->second.functionSignature.has_value()) {
                            signature = &*exported->second.functionSignature;
                            // The callee member is a call target, not a
                            // value read; analyzing it as a value would
                            // reject the very call it names.
                            skipCalleeAnalysis = true;
                        } else if (exported->second.kind != SymbolKind::Function) {
                            reportError(call, "Module member is not callable: " + objectIdent->name + "." + member->member);
                            skipCalleeAnalysis = true;
                        } else {
                            externalCall = true;
                            opaqueExternalCall = true;
                            opaqueExternalCallee = describeCalleeExpr(call->callee.get());
                        }
                    } else {
                        reportError(call, "Module '" + objectIdent->name + "' does not expose callable member '" + member->member + "'.");
                        skipCalleeAnalysis = true;
                    }
                } else {
                    externalCall = true;
                    opaqueExternalCall = true;
                    opaqueExternalCallee = describeCalleeExpr(call->callee.get());
                }
            } else if (sym && (sym->kind == SymbolKind::Shape || sym->kind == SymbolKind::Choice)) {
                const std::string qualifiedName = objectIdent->name + "." + member->member;
                signature = lookupFunctionSignature(qualifiedName);
                if (signature) {
                    skipCalleeAnalysis = true;
                }
            }
        }

        if (!signature && !externalCall && !skipCalleeAnalysis) {
            if (auto* objectIdent = dynamic_cast<IdentExpr*>(member->object.get())) {
                if (objectIdent->name == "Anchor" && member->member == "new") {
                    if (call->args.size() != 1) {
                        reportError(call, "Constructor 'Anchor.new' expects exactly 1 argument.");
                    } else {
                        const ResolvedType* payloadExpectedType =
                            (expectedType && expectedType->name == "Anchor" && expectedType->params.size() == 1)
                                ? &expectedType->params.front()
                                : nullptr;
                        ResolvedType payloadType = analyzeExpr(call->args[0].get(), payloadExpectedType);
                        if (isIntegerLiteralType(payloadType)) {
                            validateInferredIntegerLiteral(call->args[0].get(), "Int32");
                        }
                        payloadType = normalizeInferredLiteralType(payloadType);
                        if (isNumericLiteralType(payloadType)) {
                            analysisResult.exprTypes[call->args[0].get()] = payloadType;
                        }

                        ResolvedType anchorType = makeOwnedType("Anchor");
                        if (payloadExpectedType) {
                            anchorType.params.push_back(*payloadExpectedType);
                            if (!canAssignType(payloadType, *payloadExpectedType)) {
                                reportError(
                                    call->args[0].get(),
                                    "Anchor.new payload type mismatch: expected " + payloadExpectedType->describeWithOrigin() +
                                        ", got " + payloadType.describeWithOrigin());
                            }
                        } else {
                            anchorType.params.push_back(payloadType);
                        }

                        if (!validateAnchorPayloadType(anchorType, call, "Anchor.new payloads")) {
                            type = makeUnknownType();
                        } else {
                            type = anchorType;
                        }
                        analysisResult.exprTypes[call] = type;
                        return true;
                    }
                }
            }

            const ResolvedType receiverType = analyzeExpr(member->object.get());
            if (receiverType.isOpaqueExternal()) {
                reportError(member->object.get(), opaqueExternalValueUseMessage(receiverType, "method receiver"));
                skipCalleeAnalysis = true;
            } else {
                methodSignature = lookupMethodSignature(receiverType, member->member);
                if (methodSignature.has_value()) {
                    if (methodSignature->isUnratifiedBuiltin) {
                        reportError(
                            call,
                            builtin_methods::unratifiedBuiltinMethodMessage(
                                receiverType.name, member->member));
                    }
                    signature = &methodSignature->function;
                    if (receiverType.name == "Vec" &&
                        (member->member == "push" || member->member == "try_push" ||
                         member->member == "pop")) {
                        vecMethodName = member->member;
                        vecReceiverType = receiverType;
                    }
                    if (receiverType.name == "Arena" ||
                        receiverType.name == "Pool") {
                        arenaMethodName = member->member;
                        arenaReceiverType = receiverType;
                        // A borrow of a nested arena payload
                        // (`outer.get_mut(id).alloc(...)`) is rooted in
                        // a named arena, not a temporary arena value.
                        bool borrowedReceiver = false;
                        if (const auto* receiverCall =
                                dynamic_cast<const CallExpr*>(member->object.get())) {
                            const auto receiverMethod =
                                lookupMethodSignature(receiverCall->callee.get());
                            borrowedReceiver = receiverMethod.has_value() &&
                                receiverMethod->viewReturnFromReceiver &&
                                receiverType.isView();
                        }
                        if (const auto* borrow =
                                dynamic_cast<const BorrowExpr*>(member->object.get())) {
                            borrowedReceiver = isPlaceExpression(borrow->target.get());
                        }
                        if (!borrowedReceiver && !isPlaceExpression(member->object.get())) {
                            // A temporary Arena/Pool has no owner to
                            // free it and no binding the borrow checker
                            // can root the returned borrow in.
                            const std::string payload = !receiverType.params.empty()
                                ? receiverType.params.front().describe()
                                : "T";
                            const bool isPool = receiverType.name == "Pool";
                            const std::string spelledType = isPool
                                ? receiverType.describe()
                                : "Arena[" + payload + "]";
                            reportError(
                                member->object.get(),
                                "`" + spelledType + "." + member->member +
                                    "(...)` receiver must be a named " +
                                    receiverType.name +
                                    " binding or field, "
                                    "not a temporary. Hint: bind `var " +
                                    (isPool ? std::string("pool") : std::string("arena")) +
                                    " = " + spelledType + ".new()` first, then call `" +
                                    (isPool ? std::string("pool") : std::string("arena")) +
                                    "." + member->member + "(...)`.");
                        }
                        if (member->member == "reset" && !statementCall) {
                            const std::string owner =
                                receiverType.name == "Pool" ? "pool" : "arena";
                            reportError(
                                call,
                                "`" + owner +
                                    ".reset()` is a statement, not a value. "
                                    "Hint: call `" +
                                    owner + ".reset()` as its own statement.");
                        }
                    }

                    if (!canPassArgumentType(member->object.get(), receiverType, methodSignature->receiverType)) {
                        if ((receiverType.name == "Arena" ||
                             receiverType.name == "Pool") &&
                            methodSignature->receiverType.viewKind == "edit") {
                            const bool readOnlyRef = receiverType.isView() &&
                                receiverType.viewKind == "look";
                            const std::string owner =
                                receiverType.name == "Pool" ? "pool" : "arena";
                            reportError(
                                member->object.get(),
                                "`" + member->member +
                                    "` needs a mutable " + owner +
                                    " (`var` or `ref mut`), not " +
                                    (readOnlyRef ? "a read-only `ref`" : "`val`") +
                                    ". Hint: declare the " + owner +
                                    " with `var`, or pass "
                                    "`ref mut " + owner +
                                    "` so the mutation is visible at the "
                                    "call site.");
                        } else if (!vecMethodName.empty()) {
                            const bool readOnlyRef = receiverType.isView() &&
                                receiverType.viewKind == "look";
                            const bool temporary = !receiverType.isView() &&
                                !isPlaceExpression(member->object.get());
                            reportError(
                                member->object.get(),
                                "`" + member->member +
                                    "` needs a mutable Vec (`var` or `ref mut`), not " +
                                    (readOnlyRef ? "a read-only `ref`"
                                                 : temporary ? "a temporary Vec"
                                                             : "`val`") +
                                    ". Hint: declare the Vec with `var`, or pass "
                                    "`ref mut values` so the mutation is visible at "
                                    "the call site" +
                                    (temporary
                                         ? "; growing a temporary would lose the result."
                                         : "."));
                        } else {
                            reportError(
                                member->object.get(),
                                "Method receiver type mismatch: expected " + methodSignature->receiverType.describeWithOrigin() +
                                    ", got " + receiverType.describeWithOrigin());
                        }
                    }
                } else if (!receiverType.isUnknown() && !lookupShapeForType(receiverType)) {
                    reportError(call, "Type '" + receiverType.name + "' does not provide method '" + member->member + "'.");
                    skipCalleeAnalysis = true;
                }
            }
        }
    }

    if (!methodSignature.has_value() && !skipCalleeAnalysis && !opaqueExternalCall) {
        analyzeExpr(call->callee.get());
    }

    if (opaqueExternalCall && rawDepth == 0) {
        reportError(call->callee.get(), opaqueExternalRawRequirementMessage(call->callee.get()));
    }
    if (signature && signature->isDeprecated) {
        reportWarning(
            call,
            "'" + describeCalleeExpr(call->callee.get()) +
                "' is deprecated. Hint: move this call to the replacement "
                "the deprecation points at, or keep it only while migrating.");
    }
    if (signature && signature->externalInfo.has_value() && signature->externalInfo->rawOnly && rawDepth == 0) {
        reportError(call->callee.get(), typedExternalRawRequirementMessage(call->callee.get()));
    }

    const auto* calleeIdent = dynamic_cast<const IdentExpr*>(call->callee.get());
    const auto calleeSymbol = calleeIdent ? lookupSymbol(calleeIdent->name) : nullptr;
    const bool isBuiltinPrint = signature && signature->isBuiltin && calleeSymbol &&
        calleeSymbol->isBuiltin && calleeIdent &&
        (calleeIdent->name == "print" || calleeIdent->name == "println");

    if (signature) {
        if (call->args.size() != signature->paramTypes.size()) {
            // Builtin methods carry exact signatures, so their arity
            // is checked like Arena's; only a one-parameter external
            // (foreign) signature stays exempt below.
            if (isBuiltinPrint || !arenaMethodName.empty() ||
                (methodSignature.has_value() && methodSignature->isBuiltin) ||
                !signature->isExternal || signature->paramTypes.size() != 1) {
                const std::string calleeName = dynamic_cast<IdentExpr*>(call->callee.get())
                    ? dynamic_cast<IdentExpr*>(call->callee.get())->name
                    : describeCalleeExpr(call->callee.get());
                reportError(
                    call,
                    "Call to '" + calleeName + "' expects " +
                        std::to_string(signature->paramTypes.size()) +
                        (signature->paramTypes.size() == 1 ? " argument, got " : " arguments, got ") +
                        std::to_string(call->args.size()));
            }
        }

        std::unordered_map<std::string, std::string> scopeBindings;
        for (size_t i = 0; i < call->args.size(); ++i) {
            const ResolvedType* paramType = i < signature->paramTypes.size() ? &signature->paramTypes[i] : nullptr;
            ResolvedType argType = analyzeExpr(call->args[i].get(), paramType);
            if (isBuiltinPrint && isNumericLiteralType(argType)) {
                // Dynamic print parameters supply no concrete context.
                // Finish default literal inference, including range checks,
                // before the backend sees a literal-only pseudo-type.
                const ResolvedType inferredType = normalizeInferredLiteralType(argType);
                argType = analyzeExpr(call->args[i].get(), &inferredType);
            }
            if (argType.isOpaqueExternal()) {
                reportError(call->args[i].get(), opaqueExternalValueUseMessage(argType, "call argument"));
                continue;
            }
            if (isBuiltinPrint && !isRuntimePrintableType(argType)) {
                reportError(
                    call->args[i].get(),
                    "Builtin '" + calleeIdent->name + "' cannot print value of type " + argType.describe() + ".");
                continue;
            }
            if (rawDepth == 0 &&
                ((paramType && isRawAddressType(*paramType)) || isRawAddressType(argType))) {
                reportError(
                    call->args[i].get(),
                    "Raw address values may only cross call boundaries inside raw blocks.");
            }
            const bool scopesBound = !paramType ||
                bindSignatureScopes(*paramType, argType, *signature, scopeBindings, call->args[i].get());
            const ResolvedType instantiatedParam = paramType
                ? instantiateSignatureType(*paramType, scopeBindings)
                : makeUnknownType();
            if (paramType && scopesBound && !canPassArgumentType(call->args[i].get(), argType, instantiatedParam)) {
                if (!arenaMethodName.empty() && arenaReceiverType.has_value() &&
                    !arenaReceiverType->params.empty()) {
                    const ResolvedType& payload = arenaReceiverType->params.front();
                    const std::string got = isNumericLiteralType(argType)
                        ? normalizeInferredLiteralType(argType).describe()
                        : argType.describe();
                    if (arenaMethodName == "alloc" || arenaMethodName == "try_alloc") {
                        reportError(
                            call->args[i].get(),
                            "`" + arenaMethodName + "` needs `" + payload.describe() +
                                "`, but got `" + got +
                                "`. Hint: this " +
                                (arenaReceiverType->name == "Pool"
                                     ? std::string("pool")
                                     : std::string("arena")) +
                                " stores `" + payload.describe() +
                                "` payloads; convert the value first or use an `" +
                                arenaReceiverType->name + "[" + got +
                                (arenaReceiverType->name == "Pool"
                                     ? std::string(", N]`.")
                                     : std::string("]`.")));
                    } else {
                        reportError(
                            call->args[i].get(),
                            "this " +
                                (arenaReceiverType->name == "Pool"
                                     ? std::string("pool")
                                     : std::string("arena")) +
                                "'s `" + arenaMethodName + "` needs `Id[" +
                                payload.describe() + "]`, but got `" + got +
                                "`. Hint: pass a handle from this arena's `alloc` or "
                                "`try_alloc`.");
                    }
                } else if ((vecMethodName == "push" || vecMethodName == "try_push") &&
                           vecReceiverType.has_value() &&
                           vecReceiverType->params.size() == 1) {
                    const ResolvedType& element = vecReceiverType->params.front();
                    const std::string got = isNumericLiteralType(argType)
                        ? normalizeInferredLiteralType(argType).describe()
                        : argType.describe();
                    reportError(
                        call->args[i].get(),
                        "`" + vecMethodName + "` needs `" + element.describe() +
                            "`, but got `" + got +
                            "`. Hint: this Vec stores `" + element.describe() +
                            "` elements; convert the value first or use a `Vec[" +
                            got + "]`.");
                } else {
                    reportError(
                        call->args[i].get(),
                        "Call argument type mismatch: expected " + instantiatedParam.describeWithOrigin() +
                            ", got " + argType.describeWithOrigin() + stringOwnershipHint(instantiatedParam, argType));
                }
            }
        }

        std::vector<std::string> returnScopes;
        collectNamedScopeNames(signature->returnType, returnScopes);
        for (const auto& scopeName : returnScopes) {
            if (std::find(signature->scopeParams.begin(), signature->scopeParams.end(), scopeName) != signature->scopeParams.end() &&
                scopeBindings.find(scopeName) == scopeBindings.end()) {
                reportError(call, "Could not work out which scope '" + scopeName + "' the return value belongs to.");
            }
        }

        type = instantiateSignatureType(signature->returnType, scopeBindings);
        if (type.isView() && type.viewScope.empty() && signature->viewReturnSourceParam.has_value()) {
            const size_t sourceIndex = *signature->viewReturnSourceParam;
            if (sourceIndex < call->args.size()) {
                if (const auto* sourceType = lookupExprType(call->args[sourceIndex].get())) {
                    type.viewScope = sourceType->viewScope;
                }
            }
        }
        if (type.isView() && methodSignature.has_value()) {
            if (methodSignature->viewReturnFromReceiver) {
                if (auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
                    if (const auto* receiverType = lookupExprType(member->object.get())) {
                        if (type.viewScope.empty()) {
                            type.viewScope = receiverType->viewScope;
                        }
                    }
                }
            } else if (methodSignature->viewReturnSourceArg.has_value()) {
                const size_t sourceIndex = *methodSignature->viewReturnSourceArg;
                if (sourceIndex < call->args.size()) {
                    if (const auto* sourceType = lookupExprType(call->args[sourceIndex].get())) {
                        if (type.viewScope.empty()) {
                            type.viewScope = sourceType->viewScope;
                        }
                    }
                }
            }
        }
        if (isBorrowedStrMaybeType(type)) {
            const ResolvedType* sourceType = nullptr;
            if (methodSignature.has_value() && methodSignature->viewReturnFromReceiver) {
                if (auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
                    sourceType = lookupExprType(member->object.get());
                }
            } else if (signature->viewReturnSourceParam.has_value()) {
                const size_t sourceIndex = *signature->viewReturnSourceParam;
                if (sourceIndex < call->args.size()) {
                    sourceType = lookupExprType(call->args[sourceIndex].get());
                }
            }
            if (sourceType) {
                inheritMaybeStrViewScope(type, *sourceType);
            }
        }
        if (isBorrowedArenaResultType(type) && methodSignature.has_value() &&
            methodSignature->viewReturnFromReceiver &&
            type.params.front().viewScope.empty()) {
            if (auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
                if (const auto* receiverType = lookupExprType(member->object.get())) {
                    type.params.front().viewScope = receiverType->viewScope;
                }
            }
        }
    } else {
        if (!externalCall) {
            if (auto* calleeIdent = dynamic_cast<IdentExpr*>(call->callee.get())) {
                const auto sym = lookupSymbol(calleeIdent->name);
                if (sym && sym->kind == SymbolKind::Variable) {
                    reportError(calleeIdent, "Expression is not callable: " + calleeIdent->name);
                }
            }
        }

        for (auto& arg : call->args) {
            const ResolvedType argType = analyzeExpr(arg.get());
            if (argType.isOpaqueExternal()) {
                reportError(arg.get(), opaqueExternalValueUseMessage(argType, "call argument"));
            }
        }

        if (opaqueExternalCall) {
            type = opaqueExternalCallee.empty()
                ? makeOpaqueExternalCallType(call->callee.get())
                : makeOpaqueExternalType(opaqueExternalCallee);
        }
    }
    return false;
}

} // namespace claw::frontend
