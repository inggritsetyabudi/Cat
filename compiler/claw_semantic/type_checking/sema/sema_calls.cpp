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
    sema_detail::CallResolutionState state;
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
        // source (Char, a byte, a String clone, ...) is ratified
        // in the PRD/SPEC yet -- each needs its own semantics
        // decided first -- so today `String.from` is staged by
        // name: a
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
            } else if (canonicalTypeName(argumentType.name) == "Span" &&
                       argumentType.params.size() == 1 &&
                       canonicalTypeName(argumentType.params.front().name) == "UInt8") {
                // Ratified 2027-01-01 (D2): byte decoding has one
                // home, std.string text_from_utf8; the byte source
                // of String.from is closed, not staged.
                reportError(
                    call,
                    "`String.from` does not take bytes: byte-to-text decoding is `text_from_utf8` in `std.string`, the one way from `Span[UInt8]` to owned `String` (strict, `Maybe[String]`), with `text_from_utf8_lossy` for replacement decoding. Hint: `import std.string.text_from_utf8` and pass a `ref Span[UInt8]`.", "CAT0113");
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
            if (containsRawBorrowType(payloadType)) {
                reportError(
                    call->args.front().get(),
                    rawBorrowConfinementMessage("be stored in an Anchor"),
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

    if (const auto identResult = analyzeIdentCall(
            call, expectedType, type, state, finishClosureCall,
            statementCall);
        identResult.has_value()) {
        return *identResult;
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

    // Dating gate (compatibility decision 2027-01-01), before
    // the generic dispatch below so a generic dated callee
    // gates exactly like a plain one: `@since` newer than the
    // project edition and use at/after `removed_in` are
    // errors, a deprecated callee warns naming its replacement
    // and removal version.
    if (signature) {
        checkCompatUse(call->span,
                       describeCalleeExpr(call->callee.get()),
                       signature->compat);
        // `Point.new(...)` also names the type: a dated shape
        // or choice gates there even when the associated
        // function itself carries no dating metadata (a
        // generated `@constructor` carries the shape's, and
        // the check above already reported it).
        if (signature->compat.empty()) {
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(call->callee.get())) {
                if (const auto* objectIdent =
                        dynamic_cast<const IdentExpr*>(
                            member->object.get())) {
                    const auto sym = lookupSymbol(objectIdent->name);
                    if (sym && sym->kind == SymbolKind::Shape) {
                        if (const ShapeInfo* info =
                                lookupShape(objectIdent->name)) {
                            checkCompatUse(call->span,
                                           objectIdent->name,
                                           info->compat);
                        }
                    } else if (sym &&
                               sym->kind == SymbolKind::Choice) {
                        if (const ChoiceInfo* info =
                                lookupChoice(objectIdent->name)) {
                            checkCompatUse(call->span,
                                           objectIdent->name,
                                           info->compat);
                        }
                    }
                }
            }
        }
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
    if (signature && signature->externalInfo.has_value() && rawDepth == 0) {
        reportError(call->callee.get(), typedExternalRawRequirementMessage(call->callee.get()), "CAT0115");
    }

    const auto* calleeIdent = dynamic_cast<const IdentExpr*>(call->callee.get());
    const auto calleeSymbol = calleeIdent ? lookupSymbol(calleeIdent->name) : nullptr;
    const bool isBuiltinPrint = signature && signature->isBuiltin && calleeSymbol &&
        calleeSymbol->isBuiltin && calleeIdent &&
        (calleeIdent->name == "print" || calleeIdent->name == "println");

    analyzeResolvedCall(call, expectedType, type, state, statementCall,
                        isBuiltinPrint, calleeIdent);
    return false;
}

} // namespace claw::frontend
