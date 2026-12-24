#include "claw_semantic/type_checking/sema/sema_internal.h"
#include "claw_semantic/type_checking/numeric_literals.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

// Call sites for PRD section 22 points 1 and 3: generic functions
// monomorphize per concrete type argument set (inferred from the
// arguments or written explicitly, `print_all[Int32](xs)`), every
// bound is proved at the call, and `Type.default()` resolves
// through the `Default` contract. The instantiation is recorded so
// HIR/MIR/LIR track exactly which monomorphization was checked;
// native lowering of generic instantiations is staged and rejected
// by name at admission, never silently dispatched.

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;

namespace {

// Bind generic parameters by matching a parameter pattern type
// against an argument type. Borrows match their referent: a
// `ref T` parameter binds T from a `ref Int32` argument and from a
// plain `Int32` argument that will be borrowed at the call.
bool bindFromArgument(const ResolvedType& pattern, const ResolvedType& actual,
                      const std::unordered_set<std::string>& typeParams,
                      std::unordered_map<std::string, ResolvedType>& bindings,
                      std::string& conflictParam) {
    if (pattern.isGeneric && typeParams.contains(pattern.name)) {
        ResolvedType bound = actual;
        bound.viewKind.clear();
        bound.viewScope.clear();
        if (bound.category == TypeCategory::View) {
            bound.category = TypeCategory::Owned;
        }
        const auto it = bindings.find(pattern.name);
        if (it == bindings.end()) {
            bindings[pattern.name] = bound;
            return true;
        }
        if (!sameType(it->second, bound)) {
            conflictParam = pattern.name;
            return false;
        }
        return true;
    }
    if (pattern.params.size() != actual.params.size()) {
        return true; // shape mismatch is reported by the argument check
    }
    for (size_t i = 0; i < pattern.params.size(); ++i) {
        if (!bindFromArgument(pattern.params[i], actual.params[i], typeParams,
                              bindings, conflictParam)) {
            return false;
        }
    }
    return true;
}

} // namespace

bool SemanticAnalyzer::analyzeGenericCall(
    CallExpr* call, const FunctionSignature& signature,
    const ResolvedType* expectedType, ResolvedType& type) {
    const std::string calleeName = describeCalleeExpr(call->callee.get());
    if (!signature.isGeneric()) {
        reportError(
            call,
            "Function '" + calleeName +
                "' is not generic, so it takes no type arguments. Hint: "
                "call it without brackets, `" + calleeName + "(...)`.", "CAT0104");
        for (auto& arg : call->args) {
            analyzeExpr(arg.get());
        }
        type = signature.returnType;
        analysisResult.exprTypes[call] = type;
        return true;
    }

    const std::unordered_set<std::string> typeParamSet(
        signature.typeParams.begin(), signature.typeParams.end());
    const std::unordered_set<std::string> activeParamSet(
        currentTypeParams.begin(), currentTypeParams.end());
    std::unordered_map<std::string, ResolvedType> bindings;

    if (!call->typeArgs.empty()) {
        if (call->typeArgs.size() != signature.typeParams.size()) {
            reportError(
                call,
                "Generic function '" + calleeName + "' expects " +
                    std::to_string(signature.typeParams.size()) +
                    " type argument(s), got " +
                    std::to_string(call->typeArgs.size()) + ". Hint: write `" +
                    calleeName + "[T](...)` with one type per parameter, "
                    "or drop the brackets and let the arguments infer them.", "CAT0104");
        }
        for (size_t i = 0; i < call->typeArgs.size() &&
                            i < signature.typeParams.size();
             ++i) {
            bindings[signature.typeParams[i]] =
                resolveTypeNode(call->typeArgs[i].get(), activeParamSet);
        }
    }

    if (call->args.size() != signature.paramTypes.size()) {
        reportError(
            call->callee.get(),
            "Call to '" + calleeName + "' expects " +
                std::to_string(signature.paramTypes.size()) +
                (signature.paramTypes.size() == 1 ? " argument, got "
                                                  : " arguments, got ") +
                std::to_string(call->args.size()) +
                argumentCountHint(calleeName, signature.paramTypes), "CAT0104");
    }

    // Analyze arguments once, against the substituted parameter type
    // when it is already known (explicit type arguments), so literal
    // inference sees the concrete target.
    std::vector<ResolvedType> argTypes;
    for (size_t i = 0; i < call->args.size(); ++i) {
        const ResolvedType* expected = nullptr;
        ResolvedType substituted;
        if (i < signature.paramTypes.size() && !call->typeArgs.empty()) {
            substituted = substituteType(signature.paramTypes[i], bindings);
            expected = &substituted;
        }
        ResolvedType argType = analyzeExpr(call->args[i].get(), expected);
        if (isNumericLiteralType(argType)) {
            argType = normalizeInferredLiteralType(argType);
            analysisResult.exprTypes[call->args[i].get()] = argType;
        }
        if (argType.isOpaqueExternal()) {
            reportError(call->args[i].get(),
                        opaqueExternalValueUseMessage(argType, "call argument"), "CAT0115");
        }
        argTypes.push_back(argType);
    }

    // Infer the remaining parameters from the arguments, then from
    // the expected result type (`val x: Int32 = make_default()`).
    for (size_t i = 0; i < argTypes.size() &&
                        i < signature.paramTypes.size();
         ++i) {
        std::string conflictParam;
        if (!bindFromArgument(signature.paramTypes[i], argTypes[i],
                              typeParamSet, bindings, conflictParam)) {
            reportError(
                call->args[i].get(),
                "Type parameter '" + conflictParam + "' of '" + calleeName +
                    "' is inferred as both '" +
                    bindings[conflictParam].describe() + "' and '" +
                    argTypes[i].describe() +
                    "'. Hint: make the arguments agree on one type, or "
                    "name it explicitly, for example `" + calleeName + "[" +
                    bindings[conflictParam].describe() + "](...)`.", "CAT0117");
        }
    }
    if (expectedType && !expectedType->isUnknown()) {
        std::string conflictParam;
        bindFromArgument(signature.returnType, *expectedType, typeParamSet,
                         bindings, conflictParam);
    }
    for (const auto& param : signature.typeParams) {
        if (!bindings.contains(param)) {
            reportError(
                call,
                "Cannot infer type parameter '" + param + "' of '" +
                    calleeName +
                    "' from the arguments. Hint: name it explicitly, "
                    "for example `" + calleeName + "[Int32](...)`.", "CAT0117");
            bindings[param] = makeUnknownType(param);
        }
    }

    // Argument checks against the instantiated signature.
    for (size_t i = 0; i < argTypes.size() &&
                        i < signature.paramTypes.size();
         ++i) {
        const ResolvedType expected =
            substituteType(signature.paramTypes[i], bindings);
        if (!canPassArgumentType(call->args[i].get(), argTypes[i], expected)) {
            reportError(
                call->args[i].get(),
                "Call argument type mismatch: expected " +
                    expected.describeWithOrigin() + ", got " +
                    argTypes[i].describeWithOrigin() + "." +
                    mismatchHint(expected, argTypes[i],
                                 "change the parameter type"), "CAT0101");
        }
        if (rawDepth == 0 && isRawAddressType(argTypes[i])) {
            reportError(call->args[i].get(),
                        "Raw address values may only cross call boundaries "
                        "inside raw blocks.", "CAT0115");
        }
    }

    // Prove every bound for the concrete instantiation. Inside
    // another generic definition the actual type may itself be a
    // parameter, proved from the enclosing bounds.
    std::vector<BoundCheck> checks;
    for (const auto& bound : signature.bounds) {
        BoundCheck check;
        check.param = bound.param;
        check.contract = bound.contract;
        check.contractIdentity = bound.contractIdentity;
        for (const auto& arg : bound.contractArgs) {
            check.contractArgs.push_back(substituteType(arg, bindings));
        }
        check.actual = bindings[bound.param];
        checks.push_back(std::move(check));
    }
    checkBoundChecks(checks, call, "generic function '" + calleeName + "'");

    GenericInstantiationInfo instantiation;
    instantiation.callee = calleeName;
    for (const auto& param : signature.typeParams) {
        instantiation.typeArgs.push_back(bindings[param]);
    }
    analysisResult.callInstantiations[call] = std::move(instantiation);

    type = substituteType(signature.returnType, bindings);
    if (type.isView() && type.viewScope.empty() &&
        signature.viewReturnSourceParam.has_value() &&
        *signature.viewReturnSourceParam < call->args.size()) {
        if (const auto* sourceType =
                lookupExprType(call->args[*signature.viewReturnSourceParam].get())) {
            type.viewScope = sourceType->viewScope;
        }
    }
    analysisResult.exprTypes[call] = type;
    return true;
}

bool SemanticAnalyzer::analyzeDefaultCall(CallExpr* call, ResolvedType& type) {
    auto* member = dynamic_cast<MemberExpr*>(call->callee.get());
    if (!member || member->member != "default") {
        return false;
    }
    auto* objectIdent = dynamic_cast<IdentExpr*>(member->object.get());
    if (!objectIdent) {
        return false;
    }
    // Builtin type names are case-insensitive (Setya,
    // 2026-12-23): `int32.default()` and `vec[int32].default()`
    // name the same type as the capitalized spelling. A
    // same-named variable keeps the ordinary method reading
    // (checked below), and the resolved head is rewritten to
    // the canonical name for later passes.
    const std::string typeName = canonicalTypeName(objectIdent->name);
    const bool builtinName = typeName != objectIdent->name ||
                             typeCatalog.isBuiltinTypeName(typeName);
    const bool isTypeParam =
        std::find(currentTypeParams.begin(), currentTypeParams.end(),
                  objectIdent->name) != currentTypeParams.end();
    const bool uppercaseName =
        !objectIdent->name.empty() && objectIdent->name.front() >= 'A' &&
        objectIdent->name.front() <= 'Z';
    if (!isTypeParam && !uppercaseName && !builtinName &&
        member->typeArgs.empty()) {
        return false;
    }
    const auto objectSymbol = lookupSymbol(objectIdent->name);
    if (objectSymbol && objectSymbol->kind == SymbolKind::Variable) {
        return false; // a value named like a type: ordinary method call
    }
    if (objectSymbol && objectSymbol->kind == SymbolKind::Module) {
        return false;
    }
    if (builtinName && !isTypeParam) {
        objectIdent->name = typeName;
    }

    // A hand-written `default` method (inherent or the Default
    // contract implementation itself) keeps the ordinary method
    // path and its lowering, unless `@derive(Default)` also claims
    // the pair: then the two definitions overlap.
    const FunctionSignature* manual = lookupFunctionSignature(typeName + ".default");
    bool derivedDefault = false;
    for (const auto& impl : analysisResult.contractImpls) {
        if (impl.isDerived && impl.contractName == "Default" &&
            impl.targetName == typeName) {
            derivedDefault = true;
        }
    }
    if (manual && manual->contractName != "Default" && derivedDefault) {
        reportError(
            call,
            "Type '" + typeName +
                "' has both `@derive(Default)` and a hand-written "
                "`default` method. Hint: keep one definition of the "
                "default value; remove the derive or the method.", "CAT0105");
        type = makeUnknownType();
        analysisResult.exprTypes[call] = type;
        return true;
    }
    if (manual && member->typeArgs.empty() && !isTypeParam) {
        return false;
    }

    const std::unordered_set<std::string> activeParamSet(
        currentTypeParams.begin(), currentTypeParams.end());
    ResolvedType targetType;
    if (isTypeParam && member->typeArgs.empty()) {
        targetType.name = typeName;
        targetType.category = TypeCategory::Owned;
        targetType.isGeneric = true;
    } else {
        auto targetNode = std::make_unique<TypeNode>();
        targetNode->span = member->span;
        targetNode->name = typeName;
        for (const auto& arg : member->typeArgs) {
            targetNode->params.push_back(cloneTypeNode(*arg));
        }
        targetType = resolveTypeNode(targetNode.get(), activeParamSet);
    }

    if (!call->args.empty()) {
        reportError(
            call,
            "`" + targetType.describe() +
                ".default()` takes no arguments. Hint: the default "
                "value comes from the `Default` contract; pass values "
                "to a constructor such as `" + typeName + ".new(...)` "
                "instead.", "CAT0104");
        for (auto& arg : call->args) {
            analyzeExpr(arg.get());
        }
    }
    if (!satisfiesContract(targetType, "Default", {}, currentBounds)) {
        std::string hint;
        if (isTypeParam) {
            hint = " Hint: add the bound to the enclosing declaration, "
                   "for example `with " + typeName + ": Default`, so the "
                   "definition is checked against it.";
        } else if (lookupChoice(typeName) != nullptr) {
            // `@derive(Default)` on a choice is rejected by
            // design (Setya, 2026-12-23); tutor the manual
            // implementation only, never the derive.
            hint = " Hint: construct the variant you mean, or write "
                   "`implements " + targetType.describe() +
                   " with Default { fn default() -> " + targetType.describe() +
                   " { ... } }` by hand and return that variant "
                   "(`@derive(Default)` on a choice is rejected by "
                   "design).";
        } else if (const std::string builtin_hint =
                       builtinNoShowDefaultHint(targetType, "Default");
                   !builtin_hint.empty()) {
            hint = builtin_hint;
        } else {
            hint = " Hint: add `@derive(Default)` to '" + typeName +
                   "', or write `implements " + targetType.describe() +
                   " with Default { fn default() -> " + targetType.describe() +
                   " { ... } }`.";
        }
        reportError(
            call,
            "Type '" + targetType.describe() +
                "' does not implement contract 'Default', so `" +
                targetType.describe() + ".default()` is not available." +
                hint, "CAT0109");
        type = makeUnknownType();
        analysisResult.exprTypes[call] = type;
        return true;
    }

    if ((targetType.name == "Set" || targetType.name == "Map") &&
        !targetType.params.empty()) {
        // Constructing the empty collection still fixes the key
        // type, so the Hash/Equal gate runs here too.
        validateCollectionKeyType(
            targetType.params.front(), call,
            targetType.name == "Map" ? "a Map key" : "a Set element");
    }

    MethodSignature signature;
    signature.name = "default";
    signature.receiverType = targetType;
    signature.function.returnType = targetType;
    signature.function.isExternal = true;
    signature.isBuiltin = true;
    signature.contractName = "Default";
    signature.isDerived = derivedDefault;
    signature.isGenericImpl = isTypeParam;
    analysisResult.callMethodSignatures[call->callee.get()] = signature;
    analysisResult.exprTypes[member->object.get()] = targetType;
    analysisResult.exprTypes[call->callee.get()] = makeUnknownType("default");
    type = targetType;
    analysisResult.exprTypes[call] = type;
    return true;
}

} // namespace claw::frontend
