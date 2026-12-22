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
        if (!signature || !signature->receiverType.has_value()) {
            return false;
        }
        for (auto& arg : call->args) {
            analyzeExpr(arg.get());
        }
        reportError(
            call,
            "`" + memberName + "` is a method of `" + objectName +
                "` and needs a receiver value, so `" + qualifiedName +
                "(...)` cannot call it through the type name. Hint: "
                "call it on a value, for example `value." + memberName +
                "(...)`; only associated functions without `self`, "
                "such as `" + objectName +
                ".new(...)`, are called through the type.");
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
                "(...)`.");
    } else if (contractMethod) {
        reportError(
            call,
            "`" + memberName + "` is an associated function of contract `" +
                objectName + "`, but `" + objectName + "." + memberName +
                "(...)` names no implementing type to call it on. "
                "Hint: call it through the implementing type, for "
                "example `Point." + memberName + "(...)`.");
    } else {
        reportError(
            call,
            "Contract `" + objectName + "` does not declare a method `" +
                memberName +
                "`. Hint: call contract methods on a value whose type "
                "implements `" + objectName +
                "`, for example `value.method(...)`.");
    }
    type = makeUnknownType();
    analysisResult.exprTypes[call] = type;
    return true;
}

} // namespace claw::frontend
