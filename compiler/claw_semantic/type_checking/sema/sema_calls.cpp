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
    // Set/Map key-lookup method context (`get`/`get_mut`/
    // `contains`/`remove`): the key argument is exactly
    // `ref K`, read-only, so tutor argument diagnostics name
    // that form instead of a bare type mismatch.
    std::string keyLookupMethodName;
    std::optional<ResolvedType> keyLookupReceiverType;

    // Associated `Type.default()` through the Default contract
    // (PRD section 22 point 3); a hand-written default method keeps
    // the ordinary path inside the handler.
    if (analyzeDefaultCall(call, type)) {
        return true;
    }

    // There is no Queue literal (ratified design decision, 2026-12-24): a bare
    // `queue(...)` with no function or binding of that name in
    // scope is the staged literal, named with its one way
    // instead of an undefined-function error. A user `queue`
    // function or closure keeps the ordinary call path.
    if (auto* calleeIdent = dynamic_cast<IdentExpr*>(call->callee.get());
        calleeIdent && calleeIdent->name == "queue" &&
        !lookupSymbol(calleeIdent->name) &&
        !(expectedType && lookupChoiceForType(*expectedType) &&
          lookupChoiceForType(*expectedType)->variants.contains("queue"))) {
        for (auto& arg : call->args) {
            analyzeExpr(arg.get());
        }
        reportError(
            call,
            "Collection literal `queue(...)` is staged: a Queue "
            "has no literal form. Hint: construct an empty queue "
            "with `Queue[T].default()` and add elements with "
            "`push(value)`; `pop()` takes the front element "
            "(first in, first out).",
            "CAT0113");
        type = makeUnknownType();
        analysisResult.exprTypes[call] = type;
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
                                member->member + "(...)`.", "CAT0116");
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
                                "`import ...{ " + inner->member + " }`.", "CAT0110");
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
            reportError(call, "Char.from(n) expects exactly one UInt32 argument. Hint: pass a Unicode scalar value such as 97_UInt32; the result is Maybe[Char], so handle it with `pick`.", "CAT0104");
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            const ResolvedType argumentType = analyzeExpr(call->args[i].get(), &expectedArg);
            if (i == 0 && !canPassArgumentType(call->args[i].get(), argumentType, expectedArg)) {
                reportError(
                    call->args[i].get(),
                    "Char.from(n) requires UInt32, got " + argumentType.describeDiagnostic() +
                        ". Hint: convert explicitly first, for example `value as UInt32`, then handle the Maybe[Char] result with `pick`.", "CAT0101");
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
        // Decision (ratified design decision, 2026-12-23): `String.from` is extended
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
            reportError(call, "`String.from` is staged for a future non-`Str` source and accepts no source yet, so this call has no usable form today. Hint: for a `Str` source write `value.to_string()`; that is the one way from `Str` to owned `String`.", "CAT0113");
        } else {
            const ResolvedType argumentType = analyzeExpr(call->args.front().get());
            if (canPassArgumentType(call->args.front().get(), argumentType, strView)) {
                reportError(
                    call,
                    "`String.from` does not take a `Str` source. Hint: write `value.to_string()`; `Str.to_string()` is the one way from `Str` to owned `String`, and `String.from` is staged for a future non-`Str` source (none is ratified yet).", "CAT0113");
            } else if (canonicalTypeName(argumentType.name) == "String" &&
                       !argumentType.isView()) {
                reportError(
                    call,
                    "`String.from` is staged for a future non-`Str` source and no such source is ratified yet, so it does not accept a `String` either. Hint: copy an owned `String` with `value.clone()`, or borrow and copy with `value.as_str().to_string()`.", "CAT0113");
            } else {
                reportError(
                    call,
                    "`String.from` is staged for a future non-`Str` source and no such source is ratified yet, so it does not accept `" +
                        argumentType.describeDiagnostic() +
                        "` today. Hint: for a `Str` source write `value.to_string()`; a non-`Str` `String.from` source needs its own ratified decision first and is not silently accepted.", "CAT0113");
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
                        targetName + "]` result with `pick`.", "CAT0104");
                ok = false;
            }
            if (targetName == "Char") {
                reportError(
                    call,
                    "`to[Char]()` is not part of Cat: a `Char` is a "
                    "Unicode scalar value and is reached only through "
                    "`Char.from(n)`, which takes a `UInt32` and returns "
                    "`Maybe[Char]`. Hint: convert to `UInt32` first if "
                    "needed, then call `Char.from(value)`.", "CAT0113");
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
                        "conversion.", "CAT0113");
                ok = false;
            }
            if (!integerReceiver && !receiverType.isUnknown()) {
                reportError(
                    call,
                    "`to[" + targetName + "]()` needs an integer "
                    "receiver, got '" +
                        receiverType.describeDiagnostic() +
                        "'. Hint: `to[T]()` is the safe integer "
                        "conversion returning `Maybe[T]` (`None` when "
                        "the value does not fit); Char converts with "
                        "`value as UInt32` first, and float conversion "
                        "keeps the `as` cast.", "CAT0101");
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
                    "closure type is " + fnType.describeDiagnostic() + ".", "CAT0104");
        }
        for (size_t i = 0; i < call->args.size(); ++i) {
            const ResolvedType* paramType =
                i < paramCount ? &fnType.params[i] : nullptr;
            const ResolvedType argType = analyzeExpr(call->args[i].get(), paramType);
            if (argType.isOpaqueExternal()) {
                reportError(call->args[i].get(), opaqueExternalValueUseMessage(argType, "call argument"), "CAT0115");
            } else if (paramType && !canPassArgumentType(call->args[i].get(), argType, *paramType)) {
                reportError(
                    call->args[i].get(),
                    "Argument type mismatch: expected " +
                        paramType->describeDiagnosticWithOrigin() + ", got " +
                        argType.describeDiagnosticWithOrigin() + "." +
                        mismatchHint(*paramType, argType,
                                     "change the closure parameter type"), "CAT0101");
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
        } else if (auto* closureCallee =
                       dynamic_cast<ClosureExpr*>(call->callee.get())) {
            // The expected result determines the closure's
            // return type (`val c: Color = (|| green)()`), and
            // the argument types determine its unannotated
            // parameters; annotated parameters keep their own
            // spelling. Without both, plain analysis keeps the
            // ordinary CAT0116/CAT0117 roots.
            std::optional<ResolvedType> expectedFn;
            if (expectedType && !expectedType->isUnknown() &&
                !expectedType->isOpaqueExternal() &&
                call->args.size() == closureCallee->params.size()) {
                ResolvedType fn;
                fn.name = "Fn";
                fn.category = TypeCategory::Plain;
                bool determined = true;
                for (size_t i = 0; i < closureCallee->params.size();
                     ++i) {
                    if (closureCallee->params[i].type) {
                        fn.params.push_back(makeUnknownType(
                            closureCallee->params[i].name));
                    } else if (const auto peek =
                                   peekBareCaseExprType(
                                       call->args[i].get())) {
                        fn.params.push_back(*peek);
                    } else {
                        determined = false;
                        break;
                    }
                }
                if (determined) {
                    fn.params.push_back(*expectedType);
                    expectedFn = fn;
                }
            }
            fnType = expectedFn.has_value()
                ? analyzeExpr(call->callee.get(), &*expectedFn)
                : analyzeExpr(call->callee.get());
        } else if (dynamic_cast<CallExpr*>(call->callee.get()) ||
                   dynamic_cast<IfExpr*>(call->callee.get()) ||
                   dynamic_cast<PickExpr*>(call->callee.get()) ||
                   dynamic_cast<IndexExpr*>(call->callee.get())) {
            // A returned/chosen/indexed closure value: `make()(1)`.
            const ResolvedType calleeType = analyzeExpr(call->callee.get());
            // The callee is analyzed exactly once, here. Falling
            // through with an unknown type must not analyze it again
            // below: a call chain `a()()()...` over a non-callable
            // value otherwise re-analyzes the inner chain at every
            // level, which is exponential in the chain length.
            skipCalleeAnalysis = true;
            if (calleeType.name == "Fn" && !calleeType.params.empty()) {
                fnType = calleeType;
            } else if (!calleeType.isUnknown()) {
                for (auto& arg : call->args) {
                    analyzeExpr(arg.get());
                }
                reportError(
                    call,
                    "Value of type `" + calleeType.describeDiagnostic() +
                        "` is not callable. Hint: only a `fn(A) -> R` "
                        "closure value or a named `fn` can be called.", "CAT0104");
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
                                  std::to_string(marker->args.size()) + " type arguments.", "CAT0111");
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
                ? (arenaHead == "Pool" ? headType.describeDiagnostic()
                                       : arenaHead + "[" + payloadType.describeDiagnostic() + "]")
                : arenaHead;
            if (arenaHead == "Id") {
                if (!payloadKnown) {
                    reportError(
                        call,
                        "`Id` needs a payload type, for example `Id[Node]`, and cannot be "
                        "constructed directly; handles only come from `arena.alloc(...)` "
                        "or `arena.try_alloc(...)`.", "CAT0111");
                } else {
                    reportError(
                        call,
                        "`" + spelled +
                            "` cannot be constructed directly; handles only come from "
                            "`arena.alloc(...)` or `arena.try_alloc(...)`.", "CAT0112");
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
                        "`reset` or `len` on the binding.", "CAT0103");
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
                        : "`Arena[T].new()` expects exactly 0 arguments.", "CAT0104");
            }
            if (!payloadKnown) {
                reportError(
                    call,
                    arenaHead == "Pool"
                        ? "`Pool` needs a payload type and a compile-time capacity, "
                          "for example `Pool[Node, 4]`; write `Pool[Node, 4].new()` "
                          "so `alloc` and `get` know the payload type and capacity."
                        : "`Arena` needs a payload type, for example `Arena[Node]`; write "
                          "`Arena[Node].new()` so `alloc` and `get` know the payload type.", "CAT0111");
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
            const bool collectionOwner = !lookupSymbol(objectIdent->name) &&
                (owner == "Set" || owner == "Map" || owner == "Queue");
            if (collectionOwner && member->member != "default") {
                // Set/Map/Queue have exactly one construction
                // form each (ratified design decision, 2026-12-24): the `set(...)` /
                // `map{...}` literal or `Type.default()` for
                // Set/Map, `Queue[T].default()` + `push` for
                // Queue (its literal is staged). `.new()` /
                // `.from(...)` are not second spellings, and a
                // receiver method called through the type name
                // has no receiver to read.
                for (auto& arg : call->args) {
                    analyzeExpr(arg.get());
                }
                std::string spelled = owner +
                    (owner == "Map" ? "[K, V]" : "[T]");
                if (!member->typeArgs.empty()) {
                    auto typeNode = std::make_unique<TypeNode>();
                    typeNode->span = member->span;
                    typeNode->name = owner;
                    for (const auto& arg : member->typeArgs) {
                        typeNode->params.push_back(cloneTypeNode(*arg));
                    }
                    const std::unordered_set<std::string> activeParams(
                        currentTypeParams.begin(), currentTypeParams.end());
                    spelled = resolveTypeNode(typeNode.get(), activeParams)
                                  .describeDiagnostic();
                }
                const std::string construction =
                    owner == "Set"
                        ? "construct one with the `set(...)` literal, "
                          "or empty with `Set[T].default()`"
                    : owner == "Map"
                        ? "construct one with the `map{...}` literal, "
                          "or empty with `Map[K, V].default()`"
                        : "construct an empty queue with "
                          "`Queue[T].default()` and add elements "
                          "with `push(value)`; a Queue literal is "
                          "staged";
                if (member->member == "new" || member->member == "from") {
                    reportError(
                        call,
                        "`" + spelled + "." + member->member +
                            "(...)` is not a constructor: " +
                            construction + ".",
                        owner == "Queue" ? "CAT0113" : "CAT0103");
                } else {
                    reportError(
                        call,
                        "`" + member->member + "` is a method of `" +
                            spelled +
                            "` and needs a receiver value, so `" +
                            spelled + "." + member->member +
                            "(...)` cannot call it through the type "
                            "name. Hint: " +
                            construction +
                            ", then call `" + member->member +
                            "(...)` on the binding.",
                        "CAT0116");
                }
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
            reportError(call, "Anchor.new(...) expects exactly 1 argument.", "CAT0104");
        }

        ResolvedType payloadType = makeUnknownType();
        ResolvedType effectivePayloadType = makeUnknownType();
        if (!call->args.empty()) {
            payloadType = analyzeExpr(call->args.front().get(), expectedPayloadType);
            if (containsCStrType(payloadType)) {
                reportError(
                    call->args.front().get(),
                    cStrConfinementMessage("be stored in an Anchor"),
                    "CAT0115");
            }
            if (payloadType.isOpaqueExternal()) {
                reportError(call->args.front().get(), opaqueExternalValueUseMessage(payloadType, "Anchor payload"), "CAT0115");
            }
            if (rawDepth == 0 && isRawAddressType(payloadType)) {
                reportError(call->args.front().get(), "Raw address values may only appear inside raw blocks.", "CAT0115");
            }
            // A plain payload copies out of a borrow into
            // the Anchor slot (`Anchor[Point].new(rp)` with
            // `rp: ref Point` anchors a copy, exactly like
            // any plain slot); an owned payload behind a
            // borrow still cannot be anchored directly.
            effectivePayloadType = payloadType;
            if (expectedPayloadType &&
                canCopyOutPlain(payloadType, *expectedPayloadType)) {
                effectivePayloadType = *expectedPayloadType;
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
            if (!payloadType.isUnknown() && !payloadType.isOpaqueExternal()) {
                canValidatePayloadGraph =
                    isAnchorPayloadTypeAllowed(effectivePayloadType);
                if (!canValidatePayloadGraph) {
                    reportError(call->args.front().get(), anchorPayloadTypeError(payloadType), "CAT0111");
                }
            }
            if (expectedPayloadType && !payloadType.isOpaqueExternal() &&
                !canPassArgumentType(call->args.front().get(), payloadType, *expectedPayloadType)) {
                reportError(
                    call->args.front().get(),
                    "Anchor payload type mismatch: expected " + expectedPayloadType->describeDiagnosticWithOrigin() +
                        ", got " + payloadType.describeDiagnosticWithOrigin() + "." +
                        mismatchHint(*expectedPayloadType, payloadType,
                                     "change the Anchor payload type"), "CAT0111");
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
            type.params.push_back(normalizeInferredLiteralType(effectivePayloadType));
        }
        if (canValidatePayloadGraph && !validateAnchorPayloadType(type, call, "Anchor.new payloads")) {
            type = makeUnknownType();
        }
        analysisResult.exprTypes[call] = type;
        return true;
    }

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
                        if (containsCStrType(argType)) {
                            reportError(
                                call->args[i].get(),
                                cStrConfinementMessage(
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
            if (containsCStrType(receiverType)) {
                reportError(
                    member->object.get(),
                    cStrConfinementMessage("be used as a method receiver"),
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
                          member->member == "pop"))) {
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

    if (signature && !methodSignature.has_value() &&
        signature->viewReturnSourceExpr.has_value() &&
        typeCarriesBorrow(signature->returnType)) {
        // An imported declaration's equation travels in its
        // signature; record the call site so specialization
        // can re-evaluate it here (a concrete exported
        // forward to a generic dispatch narrows only at
        // this call, in this module's implementation
        // registry). A local declaration's equation is
        // attached at refine and its collapsed summary is
        // already exact, so it needs no per-call copy.
        FunctionSignature recorded = *signature;
        recorded.enclosingBounds = currentBounds;
        analysisResult.callFunctionSignatures[call->callee.get()] =
            std::move(recorded);
    }
    if (methodSignature.has_value()) {
        // Record the resolution made with the current generic
        // context active, and prove the bounds a generic implements
        // block carries (PRD section 22 point 2).
        MethodSignature recordedMethod = *methodSignature;
        recordedMethod.function.enclosingBounds = currentBounds;
        analysisResult.callMethodSignatures[call->callee.get()] =
            std::move(recordedMethod);
        checkBoundChecks(
            methodSignature->boundChecks, call,
            "method '" + methodSignature->name + "' of '" +
                methodSignature->receiverType.describeDiagnostic() + "'");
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
        reportError(call->callee.get(), opaqueExternalRawRequirementMessage(call->callee.get()), "CAT0115");
    }
    if (signature && signature->isDeprecated) {
        reportWarning(
            call,
            "'" + describeCalleeExpr(call->callee.get()) +
                "' is deprecated. Hint: move this call to the replacement "
                "the deprecation points at, or keep it only while migrating.", "CAT0118");
    }
    if (signature && signature->externalInfo.has_value() && rawDepth == 0) {
        reportError(call->callee.get(), typedExternalRawRequirementMessage(call->callee.get()), "CAT0115");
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
            // Every resolved signature is exact, `foreign c` and
            // imported module functions included (PRD section 22.6);
            // an untyped dependency call has no signature at all and
            // takes the opaque path above, never this check.
            const std::string calleeName = dynamic_cast<IdentExpr*>(call->callee.get())
                ? dynamic_cast<IdentExpr*>(call->callee.get())->name
                : describeCalleeExpr(call->callee.get());
            reportError(
                call->callee.get(),
                "Call to '" + calleeName + "' expects " +
                    std::to_string(signature->paramTypes.size()) +
                    (signature->paramTypes.size() == 1 ? " argument, got " : " arguments, got ") +
                    std::to_string(call->args.size()) +
                    argumentCountHint(calleeName, signature->paramTypes), "CAT0104");
        }

        std::unordered_map<std::string, std::string> scopeBindings;
        for (size_t i = 0; i < call->args.size(); ++i) {
            const ResolvedType* paramType = i < signature->paramTypes.size() ? &signature->paramTypes[i] : nullptr;
            ResolvedType argType;
            if (!isBuiltinPrint ||
                !analyzeBareCaseShowContext(call->args[i].get(), argType,
                                            true)) {
                argType = analyzeExpr(call->args[i].get(), paramType);
            }
            // A storing builtin (`push`/`try_push`/`replace` into
            // a Vec/Array, `alloc`/`try_alloc` into an Arena/Pool)
            // keeps its argument in the receiver: storing a
            // borrow-capture closure there is an escape even in
            // the owner's own scope, rejected here at `check`
            // instead of only at native admission.
            if ((vecMethodName == "push" || vecMethodName == "try_push") &&
                i == 0) {
                reportBorrowClosureStore(
                    call->args[i].get(), argType,
                    "in a " +
                        (vecReceiverType.has_value()
                             ? vecReceiverType->name
                             : std::string("Vec")) +
                        " with `" + vecMethodName + "(...)`");
            } else if (vecMethodName == "insert" &&
                       vecReceiverType.has_value() &&
                       (vecReceiverType->name == "Set" ||
                        vecReceiverType->name == "Map")) {
                // Both insert arguments are stored (a duplicate
                // key/element drops the incoming one, but the
                // stored form is the same escape either way).
                reportBorrowClosureStore(
                    call->args[i].get(), argType,
                    "in a " + vecReceiverType->name +
                        " with `insert(...)`");
            } else if (vecMethodName == "replace" && i == 1) {
                reportBorrowClosureStore(
                    call->args[i].get(), argType,
                    "in a " +
                        (vecReceiverType.has_value()
                             ? vecReceiverType->name
                             : std::string("collection")) +
                        " with `replace(...)`");
            } else if ((arenaMethodName == "alloc" ||
                        arenaMethodName == "try_alloc") &&
                       i == 0) {
                const std::string owner =
                    arenaReceiverType.has_value()
                        ? arenaReceiverType->name
                        : std::string("Arena");
                reportBorrowClosureStore(
                    call->args[i].get(), argType,
                    std::string("in ") +
                        (owner == "Arena" ? "an " : "a ") + owner +
                        " with `" + arenaMethodName + "(...)`");
            }
            if (isBuiltinPrint && isNumericLiteralType(argType)) {
                // Dynamic print parameters supply no concrete context.
                // Finish default literal inference, including range checks,
                // before the backend sees a literal-only pseudo-type.
                const ResolvedType inferredType = normalizeInferredLiteralType(argType);
                argType = analyzeExpr(call->args[i].get(), &inferredType);
            }
            if (argType.isOpaqueExternal()) {
                reportError(call->args[i].get(), opaqueExternalValueUseMessage(argType, "call argument"), "CAT0115");
                continue;
            }
            // The one legal sink for a `raw CStr` borrow: the
            // matching `foreign c` parameter inside `raw { }`.
            // Every other call argument -- Cat functions, builtin
            // storing methods, print -- is a store or an escape.
            const bool foreignCStrArg =
                signature->externalInfo.has_value() && rawDepth > 0 &&
                paramType && paramType->name == "CStr" &&
                argType.name == "CStr";
            if (containsCStrType(argType) && !foreignCStrArg) {
                reportError(
                    call->args[i].get(),
                    cStrConfinementMessage(
                        "be passed to a Cat function, builtin or "
                        "storing call"),
                    "CAT0115");
                continue;
            }
            if (isBuiltinPrint && !isRuntimePrintableType(argType)) {
                // Name the one legal way to print this type
                // (integration batch 28): a bare "cannot print" leaves a
                // derive-Show user guessing whether println or
                // the derive is wrong.
                std::string printHint;
                if (argType.name == "Maybe") {
                    printHint = " Hint: handle the `Maybe` first, "
                        "for example `pick value { Some(v) { "
                        "println(v) } None { println(\"none\") } }`; "
                        "`println` prints scalars and text directly.";
                } else if (argType.name == "Result") {
                    printHint = " Hint: handle the `Result` first, "
                        "for example `pick value { Ok(v) { "
                        "println(v) } Fail(e) { println(e) } }`, or "
                        "propagate it with `try` in a "
                        "`Result`-returning function; `println` "
                        "prints scalars and text directly.";
                } else if (argType.name == "Vec" ||
                           argType.name == "Array" ||
                           argType.name == "Span" ||
                           argType.name == "Set" ||
                           argType.name == "Queue") {
                    printHint = " Hint: print its size with "
                        "`println(values.len())`, or walk it with "
                        "`scan item over values { println(item) }`; "
                        "`println` prints scalars and text directly, "
                        "not a whole collection.";
                } else if (argType.name == "Map") {
                    printHint = " Hint: print its size with "
                        "`println(values.len())`, or walk it with "
                        "`scan entry over values { println(entry.0) }` "
                        "(`entry.0` is the key, `entry.1` the value); "
                        "`println` prints scalars and text directly, "
                        "not a whole collection.";
                } else if (satisfiesContract(argType, "Show", {},
                                             currentBounds)) {
                    printHint = " Hint: this type implements "
                        "`Show`, so print its text with "
                        "`println(value.show())`; `println` itself "
                        "prints scalars and text directly.";
                } else if (argType.isGeneric) {
                    printHint = " Hint: bound the parameter with "
                        "`with " + argType.name + ": Show`, then "
                        "print its text with `println(value.show())`; "
                        "`println` itself prints scalars and text "
                        "directly.";
                } else if (lookupShapeForType(argType) ||
                           lookupChoiceForType(argType)) {
                    printHint = " Hint: add `@derive(Show)` to `" +
                        argType.name + "`, then print its text with "
                        "`println(value.show())`, or print one field "
                        "or payload at a time; `println` itself "
                        "prints scalars and text directly.";
                } else {
                    printHint = " Hint: print a scalar or text "
                        "value instead, for example a field, an "
                        "element, or `value.show()` when the type "
                        "implements `Show`.";
                }
                reportError(
                    call->args[i].get(),
                    "Builtin '" + calleeIdent->name + "' cannot print value of type " + argType.describeDiagnostic() + "." + printHint, "CAT0101");
                continue;
            }
            if (rawDepth == 0 &&
                ((paramType && isRawAddressType(*paramType)) || isRawAddressType(argType))) {
                reportError(
                    call->args[i].get(),
                    "Raw address values may only cross call boundaries inside raw blocks.", "CAT0115");
            }
            const bool scopesBound = !paramType ||
                bindSignatureScopes(*paramType, argType, *signature, scopeBindings, call->args[i].get());
            const ResolvedType instantiatedParam = paramType
                ? instantiateSignatureType(*paramType, scopeBindings)
                : makeUnknownType();
            if (!keyLookupMethodName.empty() && i == 0 && paramType &&
                argType.viewKind == "ref mut") {
                // The lookup key is read-only by contract
                // (`get(ref K)`, `get_mut(ref K)`, `contains`,
                // `remove`): a `ref mut` key would suggest the
                // stored key can be changed through the lookup,
                // which would corrupt its stored hash. The
                // ordinary downgrade of a `ref mut` argument to
                // a `ref` parameter does not apply here; the
                // one form is `ref key`. For `get_mut` only the
                // value borrow is mutable, never the key.
                reportError(
                    call->args[i].get(),
                    "`" + keyLookupMethodName +
                        "` takes the key as `ref " +
                        keyLookupReceiverType->params.front()
                            .describeDiagnostic() +
                        "`, not `ref mut`: the key is only read "
                        "for the lookup, and a stored key must "
                        "never change under its hash. Hint: pass "
                        "`" + keyLookupMethodName + "(ref key)`" +
                        (keyLookupMethodName == "get_mut"
                             ? "; only the returned value borrow "
                               "is `ref mut`, the key stays "
                               "read-only."
                             : "."),
                    "CAT0101");
            } else if (!keyLookupMethodName.empty() && i == 0 &&
                       paramType && argType.viewKind.empty() &&
                       !argType.isUnknown() &&
                       canPassArgumentType(call->args[i].get(), argType,
                                           instantiatedParam)) {
                // An owned key that would silently auto-borrow
                // (a `String` key passed by value): the lookup
                // form is exactly `ref K`, so name it instead
                // of accepting a second spelling. The key is
                // only read for the search, never moved into
                // the container or changed under its hash.
                reportError(
                    call->args[i].get(),
                    "`" + keyLookupMethodName + "` takes the key "
                    "as `" +
                        instantiatedParam.describeDiagnostic() +
                        "`, but got `" +
                        argType.describeDiagnostic() +
                        "`. Hint: pass `" + keyLookupMethodName +
                        "(ref key)`; the key is only read for the "
                        "lookup, so it is borrowed, never moved or "
                        "changed" +
                        (keyLookupMethodName == "get_mut"
                             ? ", and only the returned value "
                               "borrow is `ref mut`."
                             : "."),
                    "CAT0101");
            }
            if (paramType && scopesBound && !canPassArgumentType(call->args[i].get(), argType, instantiatedParam)) {
                if (!arenaMethodName.empty() && arenaReceiverType.has_value() &&
                    !arenaReceiverType->params.empty()) {
                    const ResolvedType& payload = arenaReceiverType->params.front();
                    const std::string got = isNumericLiteralType(argType)
                        ? normalizeInferredLiteralType(argType).describeDiagnostic()
                        : argType.describeDiagnostic();
                    if (arenaMethodName == "alloc" || arenaMethodName == "try_alloc") {
                        reportError(
                            call->args[i].get(),
                            "`" + arenaMethodName + "` needs `" + payload.describeDiagnostic() +
                                "`, but got `" + got +
                                "`. Hint: this " +
                                (arenaReceiverType->name == "Pool"
                                     ? std::string("pool")
                                     : std::string("arena")) +
                                " stores `" + payload.describeDiagnostic() +
                                "` payloads; convert the value first or use an `" +
                                arenaReceiverType->name + "[" + got +
                                (arenaReceiverType->name == "Pool"
                                     ? std::string(", N]`.")
                                     : std::string("]`.")), "CAT0101");
                    } else {
                        reportError(
                            call->args[i].get(),
                            "this " +
                                (arenaReceiverType->name == "Pool"
                                     ? std::string("pool")
                                     : std::string("arena")) +
                                "'s `" + arenaMethodName + "` needs `Id[" +
                                payload.describeDiagnostic() + "]`, but got `" + got +
                                "`. Hint: pass a handle from this arena's `alloc` or "
                                "`try_alloc`.", "CAT0101");
                    }
                } else if ((vecMethodName == "push" || vecMethodName == "try_push" ||
                            (vecMethodName == "replace" && i == 1)) &&
                           vecReceiverType.has_value() &&
                           !vecReceiverType->params.empty()) {
                    const ResolvedType& element = vecReceiverType->params.front();
                    const std::string got = isNumericLiteralType(argType)
                        ? normalizeInferredLiteralType(argType).describeDiagnostic()
                        : argType.describeDiagnostic();
                    reportError(
                        call->args[i].get(),
                        "`" + vecMethodName + "` needs `" + element.describeDiagnostic() +
                            "`, but got `" + got +
                            "`. Hint: this " + vecReceiverType->name +
                            " stores `" + element.describeDiagnostic() +
                            "` elements; convert the value first or use a `" +
                            vecReceiverType->name + "[" + got +
                            (vecReceiverType->name == "Array" ? ", N]`." : "]`."), "CAT0101");
                } else if (!keyLookupMethodName.empty() && i == 0) {
                    // Owned key (or a wrong key type): name the
                    // one lookup form. The key is borrowed for
                    // the search only -- never moved, stored, or
                    // mutated -- so an owned argument is not
                    // consumed by a lookup.
                    reportError(
                        call->args[i].get(),
                        "`" + keyLookupMethodName + "` takes the "
                        "key as `" +
                            instantiatedParam.describeDiagnostic() +
                            "`, but got `" +
                            argType.describeDiagnostic() +
                            "`. Hint: pass `" + keyLookupMethodName +
                            "(ref key)`; the key is only read for "
                            "the lookup, so it is borrowed, never "
                            "moved or changed" +
                            (keyLookupMethodName == "get_mut"
                                 ? ", and only the returned value "
                                   "borrow is `ref mut`."
                                 : "."),
                        "CAT0101");
                } else if (instantiatedParam.name == "CStr") {
                    // Cat text never converts implicitly: the one
                    // producer is `text.as_c_str()`, whose must-use
                    // Result must be discriminated first, so the
                    // argument is its Ok payload (ratified design decision,
                    // 2026-12-26).
                    reportError(
                        call->args[i].get(),
                        "Call argument type mismatch: expected `raw CStr`, got " +
                            argType.describeDiagnosticWithOrigin() +
                            ". Hint: Cat text does not convert to `raw CStr` "
                            "implicitly; call `text.as_c_str()` and pass "
                            "its Ok payload, for example `pick "
                            "text.as_c_str() { Ok(c) { raw { strlen(c) } } "
                            "Fail(error) { ... } }`, or `val c = try "
                            "text.as_c_str()` in a function returning "
                            "`Result[T, CStrError]`.", "CAT0101");
                } else {
                    reportError(
                        call->args[i].get(),
                        "Call argument type mismatch: expected " + instantiatedParam.describeDiagnosticWithOrigin() +
                            ", got " + argType.describeDiagnosticWithOrigin() + "." +
                            mismatchHint(instantiatedParam, argType,
                                         "change the parameter type"), "CAT0101");
                }
            }
        }

        std::vector<std::string> returnScopes;
        collectNamedScopeNames(signature->returnType, returnScopes);
        for (const auto& scopeName : returnScopes) {
            if (std::find(signature->scopeParams.begin(), signature->scopeParams.end(), scopeName) != signature->scopeParams.end() &&
                scopeBindings.find(scopeName) == scopeBindings.end()) {
                reportError(call, "Could not work out which scope '" + scopeName + "' the return value belongs to.", "CAT0114");
            }
        }

        type = instantiateSignatureType(signature->returnType, scopeBindings);
        {
            // The result may borrow from every source in the
            // callee's return may-set (receiver counting as
            // source 0 for a method). It inherits a named
            // scope only when every source agrees on it: no
            // single scope name can name a union of scopes,
            // and the ownership may-set binds every owner
            // either way.
            std::vector<const Expr*> sourceExprs;
            const auto* memberCallee =
                dynamic_cast<const MemberExpr*>(call->callee.get());
            if (methodSignature.has_value() &&
                methodSignature->viewReturnFromReceiver &&
                memberCallee) {
                sourceExprs.push_back(memberCallee->object.get());
            } else if (methodSignature.has_value() &&
                       methodSignature->viewReturnSourceArg.has_value() &&
                       *methodSignature->viewReturnSourceArg <
                           call->args.size()) {
                sourceExprs.push_back(
                    call->args[*methodSignature->viewReturnSourceArg]
                        .get());
            } else {
                const bool methodReceiver =
                    methodSignature.has_value() &&
                    signature->receiverType.has_value();
                for (const size_t source :
                     signature->viewReturnSources()) {
                    if (methodReceiver && source == 0 &&
                        memberCallee) {
                        sourceExprs.push_back(
                            memberCallee->object.get());
                    } else {
                        const size_t argIndex =
                            methodReceiver ? source - 1 : source;
                        if (argIndex < call->args.size()) {
                            sourceExprs.push_back(
                                call->args[argIndex].get());
                        }
                    }
                }
            }
            std::optional<std::string> commonScope;
            bool scopeAgrees = !sourceExprs.empty();
            for (const Expr* sourceExpr : sourceExprs) {
                const ResolvedType* sourceType =
                    lookupExprType(sourceExpr);
                if (!sourceType) {
                    scopeAgrees = false;
                    break;
                }
                std::string scope = sourceType->viewScope;
                if (scope.empty() && !sourceType->params.empty() &&
                    (sourceType->name == "Maybe" ||
                     sourceType->name == "Result")) {
                    scope = sourceType->params.front().viewScope;
                }
                if (!commonScope.has_value()) {
                    commonScope = scope;
                } else if (*commonScope != scope) {
                    scopeAgrees = false;
                    break;
                }
            }
            if (scopeAgrees && commonScope.has_value() &&
                !commonScope->empty()) {
                if (type.isView() && type.viewScope.empty()) {
                    type.viewScope = *commonScope;
                } else if ((type.name == "Maybe" ||
                            type.name == "Result") &&
                           !type.params.empty() &&
                           type.params.front().isView() &&
                           type.params.front().viewScope.empty()) {
                    type.params.front().viewScope = *commonScope;
                }
            }
        }
    } else {
        if (!externalCall) {
            if (auto* calleeIdent = dynamic_cast<IdentExpr*>(call->callee.get())) {
                const auto sym = lookupSymbol(calleeIdent->name);
                if (sym && sym->kind == SymbolKind::Variable) {
                    reportError(calleeIdent, "Expression is not callable: " + calleeIdent->name, "CAT0104");
                }
            }
        }

        for (auto& arg : call->args) {
            const ResolvedType argType = analyzeExpr(arg.get());
            if (argType.isOpaqueExternal()) {
                reportError(arg.get(), opaqueExternalValueUseMessage(argType, "call argument"), "CAT0115");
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
