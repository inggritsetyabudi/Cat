#include "claw_semantic/type_checking/sema/sema_internal.h"
#include "claw_semantic/type_checking/builtin_methods.h"
#include "claw_semantic/type_checking/choice_utils.h"
#include "claw_semantic/type_checking/numeric_literals.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <cstddef>

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;
std::optional<bool> SemanticAnalyzer::analyzeIdentCall(
    CallExpr* call, const ResolvedType* expectedType, ResolvedType& type,
    sema_detail::CallResolutionState& state,
    const std::function<bool(const ResolvedType&)>& finishClosureCall,
    bool statementCall) {
    auto& signature = state.signature;
    auto& methodSignature = state.methodSignature;
    auto& externalCall = state.externalCall;
    auto& opaqueExternalCall = state.opaqueExternalCall;
    auto& skipCalleeAnalysis = state.skipCalleeAnalysis;
    auto& opaqueExternalCallee = state.opaqueExternalCallee;
    auto& arenaMethodName = state.arenaMethodName;
    auto& arenaReceiverType = state.arenaReceiverType;
    auto& vecMethodName = state.vecMethodName;
    auto& vecReceiverType = state.vecReceiverType;
    auto& keyLookupMethodName = state.keyLookupMethodName;
    auto& keyLookupReceiverType = state.keyLookupReceiverType;
    if (auto* calleeIdent = dynamic_cast<IdentExpr*>(call->callee.get())) {
        // A local variable of the same name keeps its meaning
        // in expected-type position too: a closure binding
        // named like a payload case is called, never read as
        // the constructor (the closure path above already
        // handled the Fn-typed binding).
        const auto calleeSymbol = lookupSymbol(calleeIdent->name);
        const bool shadowedByVariable =
            calleeSymbol && calleeSymbol->kind == SymbolKind::Variable;
        if (!shadowedByVariable && expectedType &&
            expectedType->isUnknown() &&
            !expectedType->isOpaqueExternal()) {
            // The expected choice type itself was already rejected
            // (for example `W[Span[Int32]]` storing a borrowed
            // payload, CAT0114 at the annotation): constructing
            // its case here is not a second, undefined-name error.
            // Still analyze the arguments so their own errors
            // surface.
            if (const auto* choiceInfo = lookupChoiceForType(*expectedType);
                choiceInfo &&
                choiceInfo->variants.contains(calleeIdent->name)) {
                const auto variantInfo =
                    choice_utils::resolveChoiceVariantInfo(
                        *choiceInfo, *expectedType, calleeIdent->name);
                for (size_t i = 0; i < call->args.size(); ++i) {
                    const ResolvedType* payloadType =
                        variantInfo &&
                                i < variantInfo->payloadTypes.size()
                            ? &variantInfo->payloadTypes[i]
                            : nullptr;
                    analyzeExpr(call->args[i].get(), payloadType);
                }
                type = makeUnknownType(calleeIdent->name);
                analysisResult.exprTypes[call] = type;
                return true;
            }
        }
        if (!shadowedByVariable && expectedType &&
            !expectedType->isUnknown() &&
            !expectedType->isOpaqueExternal()) {
            if (const auto* choiceInfo = lookupChoiceForType(*expectedType)) {
                if (const auto variantInfo = choice_utils::resolveChoiceVariantInfo(*choiceInfo, *expectedType, calleeIdent->name)) {
                    if (call->args.size() != variantInfo->payloadTypes.size()) {
                        reportError(
                            call->callee.get(),
                            "Constructor '" + calleeIdent->name + "' expects " +
                                std::to_string(variantInfo->payloadTypes.size()) +
                                (variantInfo->payloadTypes.size() == 1 ? " argument, got " : " arguments, got ") +
                                std::to_string(call->args.size()) +
                                argumentCountHint(calleeIdent->name, variantInfo->payloadTypes), "CAT0104");
                    }

                    for (size_t i = 0; i < call->args.size(); ++i) {
                        const ResolvedType* payloadType = i < variantInfo->payloadTypes.size()
                            ? &variantInfo->payloadTypes[i]
                            : nullptr;
                        const ResolvedType argType = analyzeExpr(call->args[i].get(), payloadType);
                        if (containsRawBorrowType(argType)) {
                            reportError(
                                call->args[i].get(),
                                rawBorrowConfinementMessage(
                                    "be stored in a choice payload"),
                                "CAT0115");
                        }
                        reportBorrowClosureStore(
                            call->args[i].get(), argType,
                            "in a choice payload");
                        if (argType.isOpaqueExternal()) {
                            reportError(call->args[i].get(), opaqueExternalValueUseMessage(argType, "constructor argument"), "CAT0115");
                            continue;
                        }
                        if (payloadType && !canPassArgumentType(call->args[i].get(), argType, *payloadType)) {
                            reportError(
                                call->args[i].get(),
                                "Constructor argument type mismatch: expected " + payloadType->describeDiagnosticWithOrigin() +
                                    ", got " + argType.describeDiagnosticWithOrigin() + "." +
                                    mismatchHint(*payloadType, argType,
                                                 "change the variant payload type"), "CAT0101");
                        }
                    }

                    checkCompatUse(call->span, expectedType->name,
                                   choiceInfo->compat);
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

        // A type, contract, module, or builtin name is not a
        // callable (`Signal()`, `Measurable(1)`); only a named
        // function or a closure value is called.
        if (rejectBareNameCall(call, type)) {
            return true;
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
                            reportError(
                                spanOr(member->memberSpan, member->span),
                                "Module member '" + objectIdent->name + "." +
                                    member->member +
                                    "' is a type, not a callable. Hint: "
                                    "import it by name, for example "
                                    "`import ...{ " + member->member +
                                    " }`, then construct it with `" +
                                    member->member + ".new(...)`.", "CAT0116");
                            skipCalleeAnalysis = true;
                        } else {
                            externalCall = true;
                            opaqueExternalCall = true;
                            opaqueExternalCallee = describeCalleeExpr(call->callee.get());
                        }
                    } else {
                        // Private and nonexistent members look the
                        // same through a namespace (only the shared
                        // surface is visible here); say so and name
                        // both fixes, plus the exact spelling when
                        // a shared member is one typo away
                        // (integration batch 28: `doubl` means `double`).
                        std::vector<std::string> exportedNames;
                        for (const auto& [exportedName, exportedBinding] :
                             sym->moduleInfo->exportedItems) {
                            (void)exportedBinding;
                            exportedNames.push_back(exportedName);
                        }
                        const std::string suggestion =
                            closestNameSuggestion(exportedNames,
                                                  member->member);
                        reportError(
                            spanOr(member->memberSpan, member->span),
                            "Module '" + objectIdent->name +
                                "' does not expose callable member '" +
                                member->member + "'. Hint: " +
                                (suggestion.empty()
                                     ? "only a `share fn` can be called "
                                       "through a module name; check the "
                                       "spelling, or mark the function "
                                       "`share` in its module and import "
                                       "it by name."
                                     : "did you mean `" +
                                           objectIdent->name + "." +
                                           suggestion +
                                           "(...)`? Names are "
                                           "case-sensitive, and only a "
                                           "`share fn` can be called "
                                           "through a module name."),
                            "CAT0110");
                        skipCalleeAnalysis = true;
                    }
                } else {
                    externalCall = true;
                    opaqueExternalCall = true;
                    opaqueExternalCallee = describeCalleeExpr(call->callee.get());
                }
            } else if (sym && (sym->kind == SymbolKind::Shape ||
                               sym->kind == SymbolKind::Choice ||
                               sym->kind == SymbolKind::Contract)) {
                if (analyzeTypePathCall(call, objectIdent->name,
                                        member->member, sym->kind,
                                        signature, type)) {
                    return true;
                }
                if (signature) {
                    skipCalleeAnalysis = true;
                }
            }
        }

        if (!signature && !externalCall && !skipCalleeAnalysis) {
            if (auto* objectIdent = dynamic_cast<IdentExpr*>(member->object.get())) {
                if (canonicalTypeName(objectIdent->name) == "Anchor" &&
                    member->member == "new" &&
                    !lookupSymbol(objectIdent->name)) {
                    objectIdent->name = "Anchor";
                    if (call->args.size() != 1) {
                        reportError(call, "Constructor 'Anchor.new' expects exactly 1 argument.", "CAT0104");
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

                        // Plain payload copy-out, as in the
                        // `Anchor[T].new(...)` form above.
                        ResolvedType effectivePayloadType = payloadType;
                        if (payloadExpectedType &&
                            canCopyOutPlain(payloadType,
                                            *payloadExpectedType)) {
                            effectivePayloadType = *payloadExpectedType;
                        } else if ((payloadType.viewKind == "ref" ||
                                    payloadType.viewKind == "ref mut") &&
                                   payloadType.viewScope.empty()) {
                            ResolvedType peeled = payloadType;
                            peeled.viewKind.clear();
                            peeled.scopeName.clear();
                            peeled.category = TypeCategory::Plain;
                            if (isPlainCopyType(peeled)) {
                                effectivePayloadType = peeled;
                            }
                        }
                        ResolvedType anchorType = makeOwnedType("Anchor");
                        if (payloadExpectedType) {
                            anchorType.params.push_back(*payloadExpectedType);
                            if (!canAssignType(payloadType, *payloadExpectedType) &&
                                !canCopyOutPlain(payloadType, *payloadExpectedType)) {
                                reportError(
                                    call->args[0].get(),
                                    "Anchor.new payload type mismatch: expected " + payloadExpectedType->describeDiagnosticWithOrigin() +
                                        ", got " + payloadType.describeDiagnosticWithOrigin(), "CAT0111");
                            }
                        } else {
                            anchorType.params.push_back(effectivePayloadType);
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

            // Static take (ratified design decision, 2026-12-21): a static
            // whose type has mutating methods is shared by
            // default, so the only access path is take(), which
            // claims the one exclusive handle. Direct method
            // calls on the static, take() on a non-static, and
            // take() on a static with no mutating methods are
            // all rejected by name with the tutor hint.
            bool staticReceiver = false;
            bool staticPoolReceiver = false;
            std::string staticReceiverName;
            if (auto* objectIdent = dynamic_cast<IdentExpr*>(member->object.get())) {
                const auto objectSymbol = lookupSymbol(objectIdent->name);
                if (objectSymbol && objectSymbol->isStatic) {
                    staticReceiver = true;
                    staticReceiverName = objectIdent->name;
                    staticPoolReceiver = objectSymbol->type.name == "Pool" &&
                        objectSymbol->type.viewKind.empty();
                }
            }
            if (staticReceiver && member->member == "take" && !staticPoolReceiver) {
                for (auto& arg : call->args) {
                    analyzeExpr(arg.get());
                }
                reportError(
                    call,
                    "`" + staticReceiverName +
                        ".take()` is not available: `take()` claims exclusive "
                        "access to a static whose type has mutating methods "
                        "(today `Pool[T, N]`), and this static has none. Hint: "
                        "read the static directly; it is shared and immutable.", "CAT0114");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            if (staticPoolReceiver && member->member != "take") {
                for (auto& arg : call->args) {
                    analyzeExpr(arg.get());
                }
                reportError(
                    call,
                    "Static pool `" + staticReceiverName +
                        "` cannot be used directly: a static is shared, and "
                        "`" + member->member +
                        "` needs the exclusive handle. Hint: claim it once "
                        "with `var pool = " + staticReceiverName +
                        ".take()`, then call `pool." + member->member +
                        "(...)`; a second `take()` panics.", "CAT0114");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            const Expr* previousStaticTakeReceiver = staticTakeReceiver;
            if (staticPoolReceiver && member->member == "take") {
                staticTakeReceiver = member->object.get();
            }
            bool receiverHandledError = false;
            const ResolvedType receiverType = analyzeMethodReceiver(
                call, member, expectedType, receiverHandledError);
            staticTakeReceiver = previousStaticTakeReceiver;
            if (receiverHandledError) {
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            if (member->member == "take" && !staticReceiver &&
                receiverType.name == "Pool") {
                for (auto& arg : call->args) {
                    analyzeExpr(arg.get());
                }
                reportError(
                    call,
                    "`take()` is only for a static pool: a local pool is "
                    "already exclusively owned. Hint: call the pool methods "
                    "directly on the `var` binding, or pass `ref mut pool` "
                    "so the mutation is visible at the call site.", "CAT0114");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            if (containsRawBorrowType(receiverType)) {
                reportError(
                    member->object.get(),
                    rawBorrowConfinementMessage("be used as a method receiver"),
                    "CAT0115");
                skipCalleeAnalysis = true;
            } else if (receiverType.isOpaqueExternal()) {
                reportError(member->object.get(), opaqueExternalValueUseMessage(receiverType, "method receiver"), "CAT0115");
                skipCalleeAnalysis = true;
            } else if (const std::optional<ResolvedType> fieldFnType =
                           closureFieldType(member, receiverType);
                       fieldFnType.has_value()) {
                analysisResult.exprTypes[member] = *fieldFnType;
                return finishClosureCall(*fieldFnType);
            } else {
                methodSignature = lookupMethodSignature(receiverType, member->member, call->args.size());
                if (methodSignature.has_value() &&
                    member->member == "drop" &&
                    methodSignature->contractIdentity == "builtin::Drop") {
                    // `drop` is compiler-called exactly once per
                    // owned value; an explicit call would run it
                    // twice (once here, once at the real drop).
                    reportError(
                        call,
                        "`drop` cannot be called explicitly: the "
                        "compiler calls it exactly once when the "
                        "value is dropped. Hint: to drop a value "
                        "earlier, end its scope sooner, assign over "
                        "the binding, or move it into a consuming "
                        "function; a `std.fs` `File` is closed "
                        "early with its consuming `close()`.",
                        "CAT0109");
                }
                if (methodSignature.has_value()) {
                    if (methodSignature->isUnratifiedBuiltin) {
                        reportError(
                            call,
                            builtin_methods::unratifiedBuiltinMethodMessage(
                                receiverType.name, member->member), "CAT0103");
                    }
                    signature = &methodSignature->function;
                    if ((receiverType.name == "Set" ||
                         receiverType.name == "Map") &&
                        !receiverType.params.empty() &&
                        methodSignature->isBuiltin) {
                        // Every Set/Map method reads keys through
                        // Hash/Equal storage, so the key gate runs
                        // at the method call as at construction.
                        validateCollectionKeyType(
                            receiverType.params.front(), call,
                            receiverType.name == "Map" ? "a Map key"
                                                       : "a Set element");
                    }
                    if ((receiverType.name == "Vec" &&
                         (member->member == "push" || member->member == "try_push" ||
                          member->member == "pop" || member->member == "replace")) ||
                        (receiverType.name == "Array" &&
                         member->member == "replace") ||
                        ((receiverType.name == "Set" ||
                          receiverType.name == "Map") &&
                         (member->member == "insert" ||
                          member->member == "remove" ||
                          (receiverType.name == "Map" &&
                           member->member == "get_mut"))) ||
                        (receiverType.name == "Queue" &&
                         (member->member == "push" ||
                          member->member == "try_push" ||
                          member->member == "pop")) ||
                        // Capacity family (D5): every form needs
                        // the exclusive owner, so a val/ref/
                        // temporary receiver gets the same
                        // mutable-receiver tutor as push.
                        ((receiverType.name == "Vec" ||
                          receiverType.name == "Set" ||
                          receiverType.name == "Map" ||
                          receiverType.name == "Queue") &&
                         (member->member == "clear" ||
                          member->member == "reserve" ||
                          member->member == "try_reserve" ||
                          member->member == "shrink_to_fit" ||
                          ((receiverType.name == "Vec" ||
                            receiverType.name == "Queue") &&
                           member->member == "truncate")))) {
                        vecMethodName = member->member;
                        vecReceiverType = receiverType;
                    }
                    if ((receiverType.name == "Set" ||
                         receiverType.name == "Map") &&
                        !receiverType.params.empty() &&
                        methodSignature->isBuiltin &&
                        (member->member == "get" ||
                         member->member == "get_mut" ||
                         member->member == "contains" ||
                         member->member == "remove")) {
                        keyLookupMethodName = member->member;
                        keyLookupReceiverType = receiverType;
                    }
                    // A mutating method on a Vec element
                    // (`outer[0].push(...)`, `pools[0].alloc(...)`)
                    // fails the receiver borrow not because the
                    // owner is `val` -- it may well be `var` -- but
                    // because Vec elements are only borrowed
                    // through `.span()`. Name that rule and the
                    // legal form instead of the generic
                    // mutable-receiver message, whose "not `val`"
                    // sends the user to fix a declaration that is
                    // already right. The same holds for an element
                    // of a temporary span, which is shared: the
                    // mutable span must be bound from a `ref mut`
                    // owner first.
                    const auto vecElementTutor =
                        [&]() -> std::optional<std::string> {
                        if (methodSignature->receiverType.viewKind !=
                            "ref mut") {
                            return std::nullopt;
                        }
                        std::string suffix;
                        const Expr* cursor = member->object.get();
                        while (cursor) {
                            if (const auto* proj =
                                    dynamic_cast<const MemberExpr*>(cursor)) {
                                suffix = "." + proj->member + suffix;
                                cursor = proj->object.get();
                                continue;
                            }
                            const auto* index =
                                dynamic_cast<const IndexExpr*>(cursor);
                            if (!index) {
                                return std::nullopt;
                            }
                            const ResolvedType* objectType =
                                lookupExprType(index->object.get());
                            if (!objectType ||
                                (objectType->name != "Vec" &&
                                 objectType->name != "Span")) {
                                suffix.clear();
                                cursor = index->object.get();
                                continue;
                            }
                            std::string indexText = "0";
                            if (const auto* literal =
                                    dynamic_cast<const IntExpr*>(
                                        index->index.get())) {
                                indexText = literal->value;
                            } else if (const auto* ident =
                                           dynamic_cast<const IdentExpr*>(
                                               index->index.get())) {
                                indexText = ident->name;
                            }
                            const std::string callForm =
                                "`elements[" + indexText + "]" + suffix +
                                "." + member->member + "(...)`";
                            const std::string headline =
                                "`" + member->member +
                                "` cannot borrow " +
                                (objectType->name == "Vec"
                                     ? std::string("a Vec element directly "
                                                   "for mutation; Vec "
                                                   "elements are borrowed "
                                                   "through `.span()` "
                                                   "first")
                                     : std::string("an element through a "
                                                   "shared or temporary "
                                                   "span for "
                                                   "mutation; the span "
                                                   "must be a mutable "
                                                   "span bound from a "
                                                   "`ref mut` owner")) +
                                ". Hint: ";
                            // Concrete form when the Vec itself is
                            // named storage (`outer`, `holder.values`)
                            // or already a `ref mut` borrow of it.
                            const Expr* ownerCursor = index->object.get();
                            bool namedOwner =
                                objectType->name == "Vec";
                            while (namedOwner && ownerCursor) {
                                if (dynamic_cast<const IdentExpr*>(
                                        ownerCursor)) {
                                    break;
                                }
                                if (const auto* ownerProj =
                                        dynamic_cast<const MemberExpr*>(
                                            ownerCursor)) {
                                    ownerCursor = ownerProj->object.get();
                                    continue;
                                }
                                namedOwner = false;
                            }
                            if (namedOwner) {
                                const std::string ownerText =
                                    describeCalleeExpr(index->object.get());
                                if (objectType->isView() &&
                                    objectType->viewKind == "ref mut") {
                                    return headline +
                                        "bind `var elements = " +
                                        ownerText + ".span(0, " +
                                        ownerText +
                                        ".len())` first, then call " +
                                        callForm + ".";
                                }
                                if (objectType->isView()) {
                                    return headline +
                                        "this Vec is behind a read-only "
                                        "`ref`, so take the span from a "
                                        "`ref mut` borrow of the owner "
                                        "instead: `var elements = "
                                        "owner.span(0, owner.len())`, "
                                        "then call " + callForm + ".";
                                }
                                ResolvedType vecType = *objectType;
                                vecType.viewKind.clear();
                                vecType.viewScope.clear();
                                return headline +
                                    "declare the Vec with `var` if it "
                                    "is not already, bind `var owner: "
                                    "ref mut " + vecType.describe() +
                                    " = ref mut " + ownerText +
                                    "`, then `var elements = "
                                    "owner.span(0, owner.len())`, and "
                                    "call " + callForm + ".";
                            }
                            return headline +
                                "bind a mutable span from a `ref mut` "
                                "owner first, for example `var "
                                "elements = owner.span(0, "
                                "owner.len())` where `owner` is a "
                                "`ref mut` borrow of the Vec (for an "
                                "Arena/Pool payload, from "
                                "`get_mut(id)`), then call " +
                                callForm + ".";
                        }
                        return std::nullopt;
                    };
                    const std::optional<std::string> elementTutor =
                        vecElementTutor();
                    if (receiverType.name == "Arena" ||
                        receiverType.name == "Pool") {
                        arenaMethodName = member->member;
                        arenaReceiverType = receiverType;
                        // A borrow of a nested arena payload
                        // (`outer.get_mut(id).alloc(...)`) is rooted in
                        // a named arena, not a temporary arena value.
                        // The same holds for a projection out of
                        // borrowed storage at any depth
                        // (`arena.get_mut(id).pool.alloc(...)`,
                        // `values.span(0, 1)[0].get(id)`): the
                        // receiver names the owner's inline storage,
                        // and a returned borrow is rooted in that
                        // owner (a borrow that itself borrows an
                        // owned temporary is still caught by the
                        // temporary-borrow check on the result).
                        bool borrowedReceiver = false;
                        if (const auto* receiverCall =
                                dynamic_cast<const CallExpr*>(member->object.get())) {
                            const auto receiverMethod =
                                lookupMethodSignature(receiverCall->callee.get());
                            borrowedReceiver = receiverMethod.has_value() &&
                                receiverMethod->viewReturnFromReceiver &&
                                receiverType.isView();
                        }
                        {
                            const Expr* cursor = member->object.get();
                            while (cursor && !borrowedReceiver) {
                                const Expr* object = nullptr;
                                if (const auto* proj =
                                        dynamic_cast<const MemberExpr*>(cursor)) {
                                    object = proj->object.get();
                                } else if (const auto* index =
                                               dynamic_cast<const IndexExpr*>(cursor)) {
                                    object = index->object.get();
                                } else {
                                    break;
                                }
                                const ResolvedType* objectType =
                                    lookupExprType(object);
                                borrowedReceiver = objectType &&
                                    hasBorrowedStorageType(*objectType);
                                cursor = object;
                            }
                        }
                        if (const auto* borrow =
                                dynamic_cast<const BorrowExpr*>(member->object.get())) {
                            borrowedReceiver = isPlaceExpression(borrow->target.get());
                        }
                        if (!borrowedReceiver && !elementTutor.has_value() &&
                            !isPlaceExpression(member->object.get())) {
                            // A temporary Arena/Pool has no owner to
                            // free it and no binding the borrow checker
                            // can root the returned borrow in.
                            const std::string payload = !receiverType.params.empty()
                                ? receiverType.params.front().describeDiagnostic()
                                : "T";
                            const bool isPool = receiverType.name == "Pool";
                            const std::string spelledType = isPool
                                ? receiverType.describeDiagnostic()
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
                                    "." + member->member + "(...)`.", "CAT0114");
                        }
                        if (member->member == "reset" && !statementCall) {
                            const std::string owner =
                                receiverType.name == "Pool" ? "pool" : "arena";
                            reportError(
                                call,
                                "`" + owner +
                                    ".reset()` is a statement, not a value. "
                                    "Hint: call `" +
                                    owner + ".reset()` as its own statement.", "CAT0116");
                        }
                    }

                    // A method receiver auto-borrows: `n.describe()`
                    // on a plain scalar receiver is the same borrow
                    // as `p.describe()` on a shape, even though a
                    // plain function argument must write `ref`
                    // explicitly. A plain Array[T, N] receiver also
                    // auto-borrows as `ref mut` (replace writes its
                    // elements in place), but only when the receiver
                    // expression is mutable storage: a `val` Array, a
                    // read-only `ref` Array, and a temporary still
                    // fall through to the mutable-receiver diagnostic
                    // below.
                    const bool plainReceiverBorrow =
                        receiverType.isPlain() &&
                        (methodSignature->receiverType.viewKind == "ref" ||
                         (receiverType.name == "Array" &&
                          methodSignature->receiverType.viewKind == "ref mut" &&
                          canBorrowExprAsRefMut(member->object.get()))) &&
                        receiverType.name ==
                            methodSignature->receiverType.name &&
                        receiverType.params.size() ==
                            methodSignature->receiverType.params.size();
                    if (!plainReceiverBorrow &&
                        !canPassArgumentType(member->object.get(), receiverType, methodSignature->receiverType)) {
                        if (elementTutor.has_value()) {
                            reportError(
                                member->object.get(), *elementTutor,
                                "CAT0112");
                        } else if ((receiverType.name == "Arena" ||
                             receiverType.name == "Pool") &&
                            methodSignature->receiverType.viewKind == "ref mut") {
                            const bool readOnlyRef = receiverType.isView() &&
                                receiverType.viewKind == "ref";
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
                                    "call site.", "CAT0112");
                        } else if (!vecMethodName.empty()) {
                            const bool readOnlyRef = receiverType.isView() &&
                                receiverType.viewKind == "ref";
                            const bool temporary = !receiverType.isView() &&
                                !isPlaceExpression(member->object.get());
                            reportError(
                                member->object.get(),
                                "`" + member->member +
                                    "` needs a mutable " + receiverType.name +
                                    " (`var` or `ref mut`), not " +
                                    (readOnlyRef ? "a read-only `ref`"
                                                 : temporary
                                                       ? "a temporary " + receiverType.name
                                                       : "`val`") +
                                    ". Hint: declare the " + receiverType.name +
                                    " with `var`, or pass "
                                    "`ref mut values` so the mutation is visible at "
                                    "the call site" +
                                    (temporary
                                         ? "; mutating a temporary would lose the result."
                                         : "."), "CAT0112");
                        } else {
                            reportError(
                                member->object.get(),
                                "Method receiver type mismatch: expected " + methodSignature->receiverType.describeDiagnosticWithOrigin() +
                                    ", got " + receiverType.describeDiagnosticWithOrigin(), "CAT0101");
                        }
                    }
                } else if (!receiverType.isUnknown() && receiverType.isGeneric) {
                    // Definition checking: a parameter only has the
                    // methods its bounds promise.
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Type parameter '" + receiverType.name +
                            "' has no method '" + member->member +
                            "' from its bounds. Hint: add a bound that "
                            "provides it, for example `with " +
                            receiverType.name + ": Show` for `show()`, or "
                            "declare a contract with `fn " + member->member +
                            "(self: ref)` and bound `" + receiverType.name +
                            "` by it.", "CAT0109");
                    skipCalleeAnalysis = true;
                } else if (!receiverType.isUnknown() &&
                           (member->member == "hash" ||
                            member->member == "equal") &&
                           !satisfiesContract(
                               receiverType,
                               member->member == "hash" ? "Hash" : "Equal",
                               {}, currentBounds)) {
                    const std::string contract =
                        member->member == "hash" ? "Hash" : "Equal";
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Type '" + receiverType.describeDiagnostic() +
                            "' does not implement contract '" +
                            contract + "', so `" + member->member +
                            "(...)` is not available." +
                            hashEqualTutorHint(receiverType, contract),
                        "CAT0109");
                    skipCalleeAnalysis = true;
                } else if (!receiverType.isUnknown() &&
                           member->member == "show" &&
                           !satisfiesContract(receiverType, "Show", {},
                                              currentBounds)) {
                    const std::string builtin_hint =
                        noShowDefaultHint(receiverType, "Show");
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Type '" + receiverType.describeDiagnostic() +
                            "' does not implement contract 'Show', so "
                            "`show()` is not available." +
                            (builtin_hint.empty()
                                 ? " Hint: add `@derive(Show)` to '" +
                                       receiverType.name +
                                       "', or write `implements " +
                                       receiverType.describeDiagnostic() +
                                       " with Show { fn show(self: ref) "
                                       "-> String { ... } }`."
                                 : builtin_hint), "CAT0109");
                    skipCalleeAnalysis = true;
                } else if (!receiverType.isUnknown() &&
                           (!lookupShapeForType(receiverType) ||
                            !lookupShapeForType(receiverType)->fields.contains(member->member))) {
                    // A shape receiver with no such method (including
                    // a non-shared method of an imported shape, which
                    // is not exported) names the missing method; a
                    // closure field of that name was already resolved
                    // above, and a non-closure field falls through to
                    // callee analysis instead.
                    const ShapeInfo* receiverShape =
                        lookupShapeForType(receiverType);
                    // Diagnostic taxonomy (docs/compiler/
                    // diagnostic-codes.md): an unknown method on a
                    // fully visible type (builtin or declared in
                    // this module) is CAT0103. A receiver whose
                    // declaration lives in another module only
                    // exposes its shared surface here, so a method
                    // absent from that surface is indistinguishable
                    // from a private one and stays CAT0110
                    // (visibility/share), like a module member that
                    // is not exposed. That covers an imported shape
                    // or choice (its nominal identity names another
                    // module; builtin choices carry no identity) and
                    // a type whose declaration was never imported
                    // here at all.
                    const bool foreignReceiver =
                        (receiverShape && receiverShape->isForeign) ||
                        (!receiverType.nominalIdentity.empty() &&
                         receiverType.nominalIdentity !=
                             nominalTypeIdentity(currentModuleName,
                                                 receiverType.name));
                    const std::string nearMiss =
                        builtin_methods::nearMissMethodHint(
                            receiverType.name, member->member);
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Type '" + receiverType.name +
                            "' does not provide method '" + member->member +
                            "'." + nearMiss +
                            (foreignReceiver
                                 ? " Hint: only `share fn` methods of '" +
                                       receiverType.name +
                                       "' cross its module boundary; a "
                                       "method without `share` stays "
                                       "private to its defining module, "
                                       "so check the spelling or mark it "
                                       "`share` there."
                                 : (!nearMiss.empty()
                                        ? ""
                                        : receiverShape
                                              ? " Hint: check the spelling, or "
                                                "define it in an `implements " +
                                                    receiverType.name +
                                                    " { fn " + member->member +
                                                    "(self: ref) { ... } }` block."
                                              : " Hint: check the spelling; "
                                                "methods come from the receiver "
                                                "type '" +
                                                    receiverType.name +
                                                    "', so this call needs a "
                                                    "receiver that provides '" +
                                                    member->member + "'.")), foreignReceiver ? "CAT0110" : "CAT0103");
                    skipCalleeAnalysis = true;
                } else if (receiverType.isUnknown()) {
                    // The receiver was already analyzed above and its
                    // own diagnostic reported; analyzing the member
                    // callee as a value would re-analyze the receiver
                    // (duplicated diagnostics, and exponential time
                    // on a chain like `a.b().b().b()...`).
                    skipCalleeAnalysis = true;
                }
            }
        }
    }
    return std::nullopt;
}

} // namespace claw::frontend
