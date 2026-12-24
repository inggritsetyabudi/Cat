#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

// Type-path calls: `Point.new(...)` names a type (or contract),
// not a value. Simple means one way to call each function: a
// method with `self` is called on a value (`point.get()`), and
// only associated functions without `self` — constructors,
// factories, `Type.default()` — go through the type path.
// `Point.get()` has no receiver to read and `Point.get(point)`
// is not a second spelling, so the receiver form is rejected
// here with a tutor hint instead of reaching MIR as a call that
// passes too few arguments. A contract name is not a value and
// names no concrete implementing type, so no method is called
// through it either.

namespace claw::frontend {

bool SemanticAnalyzer::analyzeTypePathCall(CallExpr* call,
                                           const std::string& objectName,
                                           const std::string& memberName,
                                           SymbolKind objectKind,
                                           const FunctionSignature*& signature,
                                           ResolvedType& type) {
    if (objectKind == SymbolKind::Shape ||
        objectKind == SymbolKind::Choice) {
        const std::string qualifiedName = objectName + "." + memberName;
        signature = lookupFunctionSignature(qualifiedName);
        if (signature && !signature->receiverType.has_value()) {
            return false;
        }
        for (auto& arg : call->args) {
            analyzeExpr(arg.get());
        }
        if (!signature) {
            // No associated function by this name: a qualified
            // case (`Signal.on()`, `Result.Ok(1)`) is not a
            // second construction spelling, `show()` is a
            // receiver method, and anything else is an unknown
            // member. None of them may type as an unknown call.
            const ChoiceInfo* info =
                objectKind == SymbolKind::Choice
                    ? lookupChoice(objectName)
                    : nullptr;
            if (info && info->variants.contains(memberName)) {
                const std::string caseSpelled =
                    info->variants.at(memberName)
                            .payloadTypes.empty()
                        ? memberName
                        : memberName + "(...)";
                reportError(
                    call,
                    "`" + qualifiedName +
                        "` is not how a case is constructed: cases "
                        "are written by their bare name where the "
                        "expected type is known, for example `val "
                        "value: " +
                        objectName + " = " + caseSpelled + "`.", "CAT0116");
            } else if (memberName == "show") {
                reportError(
                    call,
                    "`show` is a method of `" + objectName +
                        "` and needs a receiver value, so `" +
                        qualifiedName +
                        "(...)` cannot call it through the type "
                        "name. Hint: call it on a value, for "
                        "example `value.show()`.", "CAT0116");
            } else if (memberName == "new") {
                // Suggesting `Box.new(...)` here would be circular:
                // that is exactly the constructor that is missing.
                // Name how one is declared instead. A generic shape
                // cannot use `@constructor` or a generic `new` yet,
                // so its constructor is concrete per instantiation.
                const ShapeInfo* shape = lookupShape(objectName);
                const bool genericShape =
                    shape && !shape->typeParams.empty();
                const bool foreignShape = shape && shape->isForeign;
                reportError(
                    call,
                    "`" + objectName +
                        "` does not declare a constructor `new`. Hint: " +
                        (genericShape
                             ? "declare a concrete constructor, for "
                               "example `implements " + objectName +
                                   "[Int32] { " +
                                   (foreignShape ? "share " : "") +
                                   "fn new(...) -> " + objectName +
                                   "[Int32] { ... } }` in the module that "
                                   "defines `" + objectName +
                                   "`; `@constructor` and a generic "
                                   "`implements " + objectName +
                                   "[T]` constructor are not supported yet."
                             : foreignShape
                                   ? "declare `share fn new(...)` in an "
                                     "`implements " + objectName +
                                     "` block (or put `@constructor` on "
                                     "the shape) in the module that "
                                     "defines `" + objectName +
                                     "`; only a shared constructor "
                                     "crosses the module boundary."
                                   : "declare one with `implements " +
                                         objectName +
                                         " { fn new(...) -> " + objectName +
                                         " { ... } }`, or put "
                                         "`@constructor` on the shape to "
                                         "generate it from its fields."), "CAT0103");
            } else {
                reportError(
                    call,
                    "`" + objectName +
                        "` does not declare a member `" + memberName +
                        "`. Hint: receiver methods are called on a "
                        "value (`value.method(...)`) and associated "
                        "functions are called through the type (`" +
                        objectName + ".new(...)`).", "CAT0103");
            }
            type = makeUnknownType();
            analysisResult.exprTypes[call] = type;
            return true;
        }
        reportError(
            call,
            "`" + memberName + "` is a method of `" + objectName +
                "` and needs a receiver value, so `" + qualifiedName +
                "(...)` cannot call it through the type name. Hint: "
                "call it on a value, for example `value." + memberName +
                "(...)`; only associated functions without `self`, "
                "such as `" + objectName +
                ".new(...)`, are called through the type.", "CAT0116");
        type = makeUnknownType();
        analysisResult.exprTypes[call] = type;
        return true;
    }

    // Contract path: a receiver method goes on a value, an
    // associated function through the implementing type.
    for (auto& arg : call->args) {
        analyzeExpr(arg.get());
    }
    const auto contractIt = analysisResult.contractsByName.find(objectName);
    const FunctionSignature* contractMethod = nullptr;
    if (contractIt != analysisResult.contractsByName.end()) {
        const auto methodIt = contractIt->second.methods.find(memberName);
        if (methodIt != contractIt->second.methods.end()) {
            contractMethod = &methodIt->second;
        }
    }
    if (contractMethod && contractMethod->receiverType.has_value()) {
        reportError(
            call,
            "`" + memberName + "` is a contract method of `" + objectName +
                "` and needs a receiver value, so `" + objectName + "." +
                memberName +
                "(...)` cannot call it through the contract name. "
                "Hint: call it on a value whose type implements `" +
                objectName + "`, for example `value." + memberName +
                "(...)`.", "CAT0116");
    } else if (contractMethod) {
        reportError(
            call,
            "`" + memberName + "` is an associated function of contract `" +
                objectName + "`, but `" + objectName + "." + memberName +
                "(...)` names no implementing type to call it on. "
                "Hint: call it through the implementing type, for "
                "example `Point." + memberName + "(...)`.", "CAT0116");
    } else {
        reportError(
            call,
            "Contract `" + objectName + "` does not declare a method `" +
                memberName +
                "`. Hint: call contract methods on a value whose type "
                "implements `" + objectName +
                "`, for example `value.method(...)`.", "CAT0103");
    }
    type = makeUnknownType();
    analysisResult.exprTypes[call] = type;
    return true;
}

} // namespace claw::frontend
