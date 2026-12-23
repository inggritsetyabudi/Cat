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

    // Associated `Type.default()` through the Default contract
    // (PRD section 22 point 3); a hand-written default method keeps
    // the ordinary path inside the handler.
    if (analyzeDefaultCall(call, type)) {
        return true;
    }

    // Qualified constructor/method path (`api.Point.new(...)`):
    // a module namespace exposes shared functions to call and
    // shared types to import by name; it is not a type path.
    // Reject once here with the import-by-name tutor instead of
    // analyzing `api.Point` as a value twice downstream.
    if (auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
        if (auto* inner = dynamic_cast<MemberExpr*>(member->object.get())) {
            if (auto* objectIdent = dynamic_cast<IdentExpr*>(inner->object.get())) {
                const auto sym = lookupSymbol(objectIdent->name);
                if (sym && sym->kind == SymbolKind::Module &&
                    !inner->member.empty() &&
                    inner->member.front() >= 'A' &&
                    inner->member.front() <= 'Z') {
                    for (auto& arg : call->args) {
                        analyzeExpr(arg.get());
                    }
                    const bool exportedType = sym->moduleInfo &&
                        sym->moduleInfo->exportedItems.contains(inner->member) &&
                        sym->moduleInfo->exportedItems.at(inner->member).kind !=
                            SymbolKind::Function;
                    if (exportedType) {
                        reportError(
                            call,
                            "Qualified type paths are not part of Cat: `" +
                                objectIdent->name + "." + inner->member + "." +
                                member->member +
                                "(...)` cannot call through a module name. "
                                "Hint: import the type by name, for example "
                                "`import ...{ " + inner->member +
                                " }`, then write `" + inner->member + "." +
                                member->member + "(...)`.");
                    } else {
                        reportError(
                            call,
                            "Module '" + objectIdent->name +
                                "' does not share a type named '" +
                                inner->member + "', so `" + objectIdent->name +
                                "." + inner->member + "." + member->member +
                                "(...)` cannot be called. Hint: only a "
                                "`share shape` or `share choice` crosses a "
                                "module boundary; mark it `share` in its "
                                "module and import it by name, for example "
                                "`import ...{ " + inner->member + " }`.");
                    }
                    type = makeUnknownType();
                    analysisResult.exprTypes[call] = type;
                    return true;
                }
            }
        }
    }

    if (auto* head = builtinHeadIdent(call->callee.get());
        isCharFromCall(call->callee.get()) && head &&
        !lookupSymbol(head->name)) {
        head->name = "Char";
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

    if (auto* head = builtinHeadIdent(call->callee.get());
        isStringFromCall(call->callee.get()) && head &&
        !lookupSymbol(head->name)) {
        head->name = "String";
        // Decision (Setya, 2026-12-23): `String.from` is extended
        // beyond `Str` sources, and `Str` to owned `String` is
        // spelled one way only, `value.to_string()`. No non-`Str`
        // source (Char, a byte, Span[UInt8], a String clone, ...)
        // is ratified in the PRD/SPEC yet -- each needs its own
        // semantics (UTF-8 validation, failure shape) decided
        // first -- so today `String.from` is staged by name: a
        // `Str` argument is tutored to `to_string()`, any other
        // argument is rejected as not-yet-ratified, and nothing
        // is silently accepted.
        const ResolvedType strView = makeStrViewType();
        if (call->args.size() != 1) {
            for (auto& arg : call->args) {
                analyzeExpr(arg.get());
            }
            reportError(call, "`String.from` is staged for a future non-`Str` source and accepts no source yet, so this call has no usable form today. Hint: for a `Str` source write `value.to_string()`; that is the one way from `Str` to owned `String`.");
        } else {
            const ResolvedType argumentType = analyzeExpr(call->args.front().get());
            if (canPassArgumentType(call->args.front().get(), argumentType, strView)) {
                reportError(
                    call,
                    "`String.from` does not take a `Str` source. Hint: write `value.to_string()`; `Str.to_string()` is the one way from `Str` to owned `String`, and `String.from` is staged for a future non-`Str` source (none is ratified yet).");
            } else if (canonicalTypeName(argumentType.name) == "String" &&
                       !argumentType.isView()) {
                reportError(
                    call,
                    "`String.from` is staged for a future non-`Str` source and no such source is ratified yet, so it does not accept a `String` either. Hint: copy an owned `String` with `value.clone()`, or borrow and copy with `value.as_str().to_string()`.");
            } else {
                reportError(
                    call,
                    "`String.from` is staged for a future non-`Str` source and no such source is ratified yet, so it does not accept `" +
                        argumentType.describe() +
                        "` today. Hint: for a `Str` source write `value.to_string()`; a non-`Str` `String.from` source needs its own ratified decision first and is not silently accepted.");
            }
        }
        type = makeOwnedType("String");
        analysisResult.exprTypes[call] = type;
        return true;
    }

    // `x.to[T]()` is the safe conversion returning `Maybe[T]`
    // (PRD section 20 point 2, reaffirmed section 22 point 13):
    // `Some(value)` when the integer fits the target type, `None`
    // when it does not, in every mode. The decided surface is
    // integer to integer (the 11 integer types); Char is reached
    // only through `Char.from(n)`, and float conversion keeps its
    // decided `as` behaviour (saturation / IEEE), so those forms
    // are rejected by name instead of inventing semantics. The
    // parser reads the bracket group as an index over the member,
    // so recognize that shape here. An uppercase index name is a
    // type spelling (variables are lowercase), so indexing a real
    // `to` field is untouched.
    if (const auto* index = dynamic_cast<IndexExpr*>(call->callee.get())) {
        const auto* member = dynamic_cast<MemberExpr*>(index->object.get());
        auto* target = dynamic_cast<IdentExpr*>(index->index.get());
        const std::string targetCanonical =
            target ? canonicalTypeName(target->name) : std::string{};
        if (member && member->member == "to" && target &&
            !target->name.empty() &&
            ((target->name.front() >= 'A' && target->name.front() <= 'Z') ||
             (targetCanonical != target->name &&
              !lookupSymbol(target->name)))) {
            const std::string targetName = targetCanonical;
            target->name = targetCanonical;
            const ResolvedType receiverType = analyzeExpr(member->object.get());
            for (auto& arg : call->args) {
                analyzeExpr(arg.get());
            }
            const auto isIntegerName = [](const std::string& name) {
                return isIntegerLikeTypeName(name) && name != "Char";
            };
            const bool integerReceiver =
                (isIntegerName(receiverType.name) &&
                 receiverType.params.empty()) ||
                isIntegerLiteralType(receiverType);
            bool ok = true;
            if (!call->args.empty()) {
                reportError(
                    call,
                    "`to[" + targetName +
                        "]()` takes no arguments; the receiver is the "
                        "value being converted. Hint: write `value.to[" +
                        targetName + "]()` and handle the `Maybe[" +
                        targetName + "]` result with `pick`.");
                ok = false;
            }
            if (targetName == "Char") {
                reportError(
                    call,
                    "`to[Char]()` is not part of Cat: a `Char` is a "
                    "Unicode scalar value and is reached only through "
                    "`Char.from(n)`, which takes a `UInt32` and returns "
                    "`Maybe[Char]`. Hint: convert to `UInt32` first if "
                    "needed, then call `Char.from(value)`.");
                ok = false;
            } else if (!isIntegerName(targetName)) {
                reportError(
                    call,
                    "`to[" + targetName +
                        "]()` is not a decided conversion: `to[T]()` "
                        "converts between integer types and returns "
                        "`Maybe[T]`. Hint: use an integer target such as "
                        "`to[Int8]()`; float conversion keeps the `as` "
                        "cast (saturating to integer, IEEE between "
                        "floats), and text/Bool/Unit have no numeric "
                        "conversion.");
                ok = false;
            }
            if (!integerReceiver && !receiverType.isUnknown()) {
                reportError(
                    call,
                    "`to[" + targetName + "]()` needs an integer "
                    "receiver, got '" +
                        receiverType.describe() +
                        "'. Hint: `to[T]()` is the safe integer "
                        "conversion returning `Maybe[T]` (`None` when "
                        "the value does not fit); Char converts with "
                        "`value as UInt32` first, and float conversion "
                        "keeps the `as` cast.");
                ok = false;
            }
            if (!ok || receiverType.isUnknown()) {
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            type = makeOwnedType("Maybe");
            type.params.push_back(makePlainType(targetName));
            analysisResult.exprTypes[call] = type;
            return true;
        }
    }

    // Calling a function-typed value (PRD section 22 point 10):
    // a closure binding, a `fn(...) -> ...` parameter, a shape or
    // tuple field holding a closure, or a closure literal directly.
    // The callee's declared `fn(A) -> R` signature checks the
    // arguments and types the result, whatever expression produced
    // the closure value. A member callee is resolved in the method
    // path below, where the receiver type is already analyzed once;
    // resolving it here only for a named receiver typed
    // `make().f(41)` as `<unknown>` and skipped argument checking.
    const auto finishClosureCall = [&](const ResolvedType& fnType) {
        const size_t paramCount = fnType.params.size() - 1;
        if (call->args.size() != paramCount) {
            reportError(
                call,
                "Call to '" + describeCalleeExpr(call->callee.get()) +
                    "' expects " + std::to_string(paramCount) +
                    (paramCount == 1 ? " argument, got " : " arguments, got ") +
                    std::to_string(call->args.size()) + ". Hint: the "
                    "closure type is " + fnType.describe() + ".");
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            const ResolvedType* paramType =
                i < paramCount ? &fnType.params[i] : nullptr;
            const ResolvedType argType = analyzeExpr(call->args[i].get(), paramType);
            if (argType.isOpaqueExternal()) {
                reportError(call->args[i].get(), opaqueExternalValueUseMessage(argType, "call argument"));
            } else if (paramType && !canPassArgumentType(call->args[i].get(), argType, *paramType)) {
                reportError(
                    call->args[i].get(),
                    "Argument type mismatch: expected " +
                        paramType->describeWithOrigin() + ", got " +
                        argType.describeWithOrigin() + "." +
                        mismatchHint(*paramType, argType,
                                     "change the closure parameter type"));
            }
        }
        type = fnType.params.back();
        analysisResult.exprTypes[call] = type;
        return true;
    };

    {
        std::optional<ResolvedType> fnType;
        if (auto* calleeIdent = dynamic_cast<IdentExpr*>(call->callee.get())) {
            const auto symbol = lookupSymbol(calleeIdent->name);
            if (symbol && symbol->kind == SymbolKind::Variable &&
                symbol->type.name == "Fn" && !symbol->type.params.empty()) {
                fnType = symbol->type;
                analyzeExpr(call->callee.get());
            }
        } else if (dynamic_cast<ClosureExpr*>(call->callee.get())) {
            fnType = analyzeExpr(call->callee.get());
        } else if (dynamic_cast<CallExpr*>(call->callee.get()) ||
                   dynamic_cast<IfExpr*>(call->callee.get()) ||
                   dynamic_cast<PickExpr*>(call->callee.get()) ||
                   dynamic_cast<IndexExpr*>(call->callee.get())) {
            // A returned/chosen/indexed closure value: `make()(1)`.
            const ResolvedType calleeType = analyzeExpr(call->callee.get());
            if (calleeType.name == "Fn" && !calleeType.params.empty()) {
                fnType = calleeType;
            } else if (!calleeType.isUnknown()) {
                for (auto& arg : call->args) {
                    analyzeExpr(arg.get());
                }
                reportError(
                    call,
                    "Value of type `" + calleeType.describe() +
                        "` is not callable. Hint: only a `fn(A) -> R` "
                        "closure value or a named `fn` can be called.");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
        }
        if (fnType.has_value() && fnType->name == "Fn" && !fnType->params.empty()) {
            return finishClosureCall(*fnType);
        }
    }

    {
        std::string arenaHead;
        std::string arenaMember;
        const Expr* arenaPayloadExpr = nullptr;
        auto* arenaHeadIdent = builtinHeadIdent(call->callee.get());
        const auto arenaHeadSymbol =
            arenaHeadIdent ? lookupSymbol(arenaHeadIdent->name) : nullptr;
        if (arenaStaticCall(call->callee.get(), arenaHead, arenaMember, arenaPayloadExpr) &&
            !(arenaHeadSymbol &&
              arenaHeadSymbol->kind == SymbolKind::Variable)) {
            if (arenaHeadIdent) {
                arenaHeadIdent->name = arenaHead;
            }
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
            if (arenaHead == "Arena" && arenaMember == "pool") {
                reportError(
                    call,
                    "`" + spelled +
                        ".pool(...)` is not a constructor. Hint: the "
                        "fixed-capacity profile is its own type: bind "
                        "`var pool: Pool[T, N] = Pool[T, N].new()` with a "
                        "compile-time capacity `N`; a full pool behaves like "
                        "allocation failure (`alloc` aborts, `try_alloc` "
                        "returns `None`).");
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
                          "so `alloc` and `get` know the payload type and capacity."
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
            const std::string owner = canonicalTypeName(objectIdent->name);
            const bool collectionOwner =
                !lookupSymbol(objectIdent->name) &&
                (owner == "Vec" || owner == "Set" || owner == "Map" ||
                 owner == "Queue");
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
                        ". Hint: use vec[...] for an owned Vec sequence today.");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
        }
    }

    if (auto* head = builtinHeadIdent(call->callee.get());
        isAnchorStaticConstructorCall(call->callee.get()) && head &&
        !lookupSymbol(head->name)) {
        head->name = "Anchor";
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
                        ", got " + payloadType.describeWithOrigin() + "." +
                        mismatchHint(*expectedPayloadType, payloadType,
                                     "change the Anchor payload type"));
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
                            call->callee.get(),
                            "Constructor '" + calleeIdent->name + "' expects " +
                                std::to_string(variantInfo->payloadTypes.size()) +
                                (variantInfo->payloadTypes.size() == 1 ? " argument, got " : " arguments, got ") +
                                std::to_string(call->args.size()) +
                                argumentCountHint(calleeIdent->name, variantInfo->payloadTypes));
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
                                    ", got " + argType.describeWithOrigin() + "." +
                                    mismatchHint(*payloadType, argType,
                                                 "change the variant payload type"));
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
                                call,
                                "Module member '" + objectIdent->name + "." +
                                    member->member +
                                    "' is a type, not a callable. Hint: "
                                    "import it by name, for example "
                                    "`import ...{ " + member->member +
                                    " }`, then construct it with `" +
                                    member->member + ".new(...)`.");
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
                        // only the case differs.
                        std::string caseMatch;
                        for (const auto& [exportedName, exportedBinding] :
                             sym->moduleInfo->exportedItems) {
                            (void)exportedBinding;
                            if (exportedName.size() == member->member.size()) {
                                bool same = true;
                                for (size_t i = 0; i < exportedName.size(); ++i) {
                                    if (std::tolower(static_cast<unsigned char>(exportedName[i])) !=
                                        std::tolower(static_cast<unsigned char>(member->member[i]))) {
                                        same = false;
                                        break;
                                    }
                                }
                                if (same) {
                                    caseMatch = exportedName;
                                    break;
                                }
                            }
                        }
                        reportError(
                            call,
                            "Module '" + objectIdent->name +
                                "' does not expose callable member '" +
                                member->member + "'. Hint: " +
                                (caseMatch.empty()
                                     ? "only a `share fn` can be called "
                                       "through a module name; check the "
                                       "spelling, or mark the function "
                                       "`share` in its module and import "
                                       "it by name."
                                     : "names are case-sensitive; did you "
                                       "mean `" + objectIdent->name + "." +
                                           caseMatch + "(...)`?"));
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

            // Static take (Setya decision, 2026-12-21): a static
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
                        "read the static directly; it is shared and immutable.");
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
                        "(...)`; a second `take()` panics.");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            const Expr* previousStaticTakeReceiver = staticTakeReceiver;
            if (staticPoolReceiver && member->member == "take") {
                staticTakeReceiver = member->object.get();
            }
            const ResolvedType receiverType = analyzeExpr(member->object.get());
            staticTakeReceiver = previousStaticTakeReceiver;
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
                    "so the mutation is visible at the call site.");
                type = makeUnknownType();
                analysisResult.exprTypes[call] = type;
                return true;
            }
            if (receiverType.isOpaqueExternal()) {
                reportError(member->object.get(), opaqueExternalValueUseMessage(receiverType, "method receiver"));
                skipCalleeAnalysis = true;
            } else if (const std::optional<ResolvedType> fieldFnType =
                           closureFieldType(member, receiverType);
                       fieldFnType.has_value()) {
                analysisResult.exprTypes[member] = *fieldFnType;
                return finishClosureCall(*fieldFnType);
            } else {
                methodSignature = lookupMethodSignature(receiverType, member->member, call->args.size());
                if (methodSignature.has_value()) {
                    if (methodSignature->isUnratifiedBuiltin) {
                        reportError(
                            call,
                            builtin_methods::unratifiedBuiltinMethodMessage(
                                receiverType.name, member->member));
                    }
                    signature = &methodSignature->function;
                    if ((receiverType.name == "Vec" &&
                         (member->member == "push" || member->member == "try_push" ||
                          member->member == "pop" || member->member == "replace")) ||
                        (receiverType.name == "Array" &&
                         member->member == "replace")) {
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
                        if ((receiverType.name == "Arena" ||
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
                                    "call site.");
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
                                         : "."));
                        } else {
                            reportError(
                                member->object.get(),
                                "Method receiver type mismatch: expected " + methodSignature->receiverType.describeWithOrigin() +
                                    ", got " + receiverType.describeWithOrigin());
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
                            "` by it.");
                    skipCalleeAnalysis = true;
                } else if (!receiverType.isUnknown() &&
                           member->member == "show" &&
                           !satisfiesContract(receiverType, "Show", {},
                                              currentBounds)) {
                    const std::string builtin_hint =
                        builtinNoShowDefaultHint(receiverType, "Show");
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Type '" + receiverType.describe() +
                            "' does not implement contract 'Show', so "
                            "`show()` is not available." +
                            (builtin_hint.empty()
                                 ? " Hint: add `@derive(Show)` to '" +
                                       receiverType.name +
                                       "', or write `implements " +
                                       receiverType.describe() +
                                       " with Show { fn show(self: ref) "
                                       "-> String { ... } }`."
                                 : builtin_hint));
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
                    const std::string nearMiss =
                        builtin_methods::nearMissMethodHint(
                            receiverType.name, member->member);
                    const bool legacyByteMethod =
                        member->member == "byte_at" ||
                        member->member == "first_byte" ||
                        member->member == "last_byte" ||
                        member->member == "find_byte" ||
                        member->member == "count_byte" ||
                        member->member == "contains_byte";
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Type '" + receiverType.name +
                            "' does not provide method '" + member->member +
                            "'." + nearMiss +
                            (receiverShape && receiverShape->isForeign
                                 ? " Hint: only `share fn` methods of '" +
                                       receiverType.name +
                                       "' cross its module boundary; a "
                                       "method without `share` stays "
                                       "private to its defining module, "
                                       "so check the spelling or mark it "
                                       "`share` there."
                                 : (!nearMiss.empty() || legacyByteMethod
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
                                                    member->member + "'.")));
                    skipCalleeAnalysis = true;
                }
            }
        }
    }

    if (methodSignature.has_value()) {
        // Record the resolution made with the current generic
        // context active, and prove the bounds a generic implements
        // block carries (PRD section 22 point 2).
        analysisResult.callMethodSignatures[call->callee.get()] =
            *methodSignature;
        checkBoundChecks(
            methodSignature->boundChecks, call,
            "method '" + methodSignature->name + "' of '" +
                methodSignature->receiverType.describe() + "'");
    }

    // A named function in callee position is called, not read
    // as a value, so it is not analyzed as a bare name; every
    // other callee form (closure variable, undefined name) is.
    const auto analyzeCallee = [&]() {
        if (auto* calleeIdent =
                dynamic_cast<IdentExpr*>(call->callee.get())) {
            const auto calleeSymbol = lookupSymbol(calleeIdent->name);
            if (calleeSymbol &&
                calleeSymbol->kind == SymbolKind::Function) {
                analysisResult.exprTypes[call->callee.get()] =
                    makeUnknownType(calleeIdent->name);
                return;
            }
        }
        analyzeExpr(call->callee.get());
    };

    if (signature && !methodSignature.has_value() &&
        (signature->isGeneric() || !call->typeArgs.empty())) {
        if (!skipCalleeAnalysis) {
            analyzeCallee();
        }
        return analyzeGenericCall(call, *signature, expectedType, type);
    }

    if (!methodSignature.has_value() && !skipCalleeAnalysis && !opaqueExternalCall) {
        analyzeCallee();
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
        reportError(call->callee.get(), typedExternalRawRequirementMessage(call->callee.get(), signature->externalInfo->fromForeignBlock));
    }

    const auto* calleeIdent = dynamic_cast<const IdentExpr*>(call->callee.get());
    const auto calleeSymbol = calleeIdent ? lookupSymbol(calleeIdent->name) : nullptr;
    const bool isBuiltinPrint = signature && signature->isBuiltin && calleeSymbol &&
        calleeSymbol->isBuiltin && calleeIdent &&
        (calleeIdent->name == "print" || calleeIdent->name == "println");

    if (signature) {
        // span() with zero arguments is the retained whole-collection
        // form; span(a, b) is the section 22 range form. Both share
        // one signature, so zero is accepted here and every other
        // count must match exactly.
        const bool wholeSpanForm = methodSignature.has_value() &&
            methodSignature->isBuiltin && methodSignature->name == "span" &&
            call->args.empty();
        if (!wholeSpanForm && call->args.size() != signature->paramTypes.size()) {
            // Builtin methods carry exact signatures, so their arity
            // is checked like Arena's; the external one-parameter arity
            // exemption below is for legacy opaque contracts, while a
            // `foreign c` signature is exact (PRD section 22.6).
            const bool foreignExactArity = signature->externalInfo.has_value() &&
                signature->externalInfo->fromForeignBlock;
            if (isBuiltinPrint || !arenaMethodName.empty() || foreignExactArity ||
                (methodSignature.has_value() && methodSignature->isBuiltin) ||
                !signature->isExternal || signature->paramTypes.size() != 1) {
                const std::string calleeName = dynamic_cast<IdentExpr*>(call->callee.get())
                    ? dynamic_cast<IdentExpr*>(call->callee.get())->name
                    : describeCalleeExpr(call->callee.get());
                reportError(
                    call->callee.get(),
                    "Call to '" + calleeName + "' expects " +
                        std::to_string(signature->paramTypes.size()) +
                        (signature->paramTypes.size() == 1 ? " argument, got " : " arguments, got ") +
                        std::to_string(call->args.size()) +
                        argumentCountHint(calleeName, signature->paramTypes));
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
                } else if ((vecMethodName == "push" || vecMethodName == "try_push" ||
                            (vecMethodName == "replace" && i == 1)) &&
                           vecReceiverType.has_value() &&
                           !vecReceiverType->params.empty()) {
                    const ResolvedType& element = vecReceiverType->params.front();
                    const std::string got = isNumericLiteralType(argType)
                        ? normalizeInferredLiteralType(argType).describe()
                        : argType.describe();
                    reportError(
                        call->args[i].get(),
                        "`" + vecMethodName + "` needs `" + element.describe() +
                            "`, but got `" + got +
                            "`. Hint: this " + vecReceiverType->name +
                            " stores `" + element.describe() +
                            "` elements; convert the value first or use a `" +
                            vecReceiverType->name + "[" + got +
                            (vecReceiverType->name == "Array" ? ", N]`." : "]`."));
                } else if (instantiatedParam.name == "CStr") {
                    // No Cat value converts to `raw CStr` yet: text
                    // production (`as_c_str`) is staged pending the
                    // NUL/ownership decisions, so name that boundary
                    // instead of a bare mismatch (PRD section 15
                    // example is not ratified semantics).
                    reportError(
                        call->args[i].get(),
                        "Call argument type mismatch: expected `raw CStr`, got " +
                            argType.describeWithOrigin() +
                            ". Hint: Cat text does not convert to `raw CStr` "
                            "implicitly, and `as_c_str()` is staged until "
                            "NUL termination, interior-NUL handling and "
                            "result ownership are decided; pass scalars "
                            "across the `foreign c` boundary today.");
                } else {
                    reportError(
                        call->args[i].get(),
                        "Call argument type mismatch: expected " + instantiatedParam.describeWithOrigin() +
                            ", got " + argType.describeWithOrigin() + "." +
                            mismatchHint(instantiatedParam, argType,
                                         "change the parameter type"));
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
