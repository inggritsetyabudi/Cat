#include "semantic/type_checking/sema/sema_internal.h"
#include "semantic/type_checking/builtin_methods.h"

#include "frontend/ast/ast.h"

#include <functional>
#include <unordered_set>

namespace claw::frontend {

using namespace sema_detail;

ResolvedType SemanticAnalyzer::resolveTypeNode(
    const TypeNode* node,
    const std::unordered_set<std::string>& localTypeParams) {
    if (node && node->name == "Self") {
        ResolvedType type = makePlainType("Self");
        if (!node->viewKind.empty()) {
            type = asViewType(type, node->viewKind);
        }
        return type;
    }
    ResolvedType type = typeCatalog.resolveType(node, localTypeParams, &diagnostics, target);
    if (node) {
        validateAnchorPayloadType(type, node, "type positions");
        // Unit is supported only as a function return type (maturity
        // K4). A Unit nested in a tuple/generic argument or behind a
        // borrow has no backend materialization; reject it here with a
        // span instead of passing check and failing in a backend.
        const std::function<bool(const ResolvedType&)> containsUnitParam =
            [&](const ResolvedType& t) {
                for (const ResolvedType& param : t.params) {
                    if (param.name == "Unit" || containsUnitParam(param)) {
                        return true;
                    }
                }
                return false;
            };
        if ((type.name == "Unit" && !type.viewKind.empty()) || containsUnitParam(type)) {
            reportError(
                node->span,
                "'Unit' cannot be stored inside '" + type.describe() +
                    "' yet; Unit is supported only as a function return type.");
        }
    }
    return type;
}

std::unordered_map<std::string, ResolvedType> SemanticAnalyzer::buildTypeBindingsChecked(
    const std::vector<std::string>& paramNames,
    const std::vector<ResolvedType>& argTypes,
    const std::string& context) {
    if (paramNames.empty()) {
        return {};
    }

    if (paramNames.size() != argTypes.size()) {
        reportError(
            "Generic argument count mismatch for " + context + ": expected " +
            std::to_string(paramNames.size()) + ", got " + std::to_string(argTypes.size()));
    }

    return buildTypeBindings(paramNames, argTypes);
}

ResolvedType SemanticAnalyzer::instantiateGenericType(
    const ResolvedType& type,
    const std::vector<std::string>& paramNames,
    const std::vector<ResolvedType>& argTypes,
    const std::string& context) {
    const auto bindings = buildTypeBindingsChecked(paramNames, argTypes, context);
    return substituteType(type, bindings);
}

std::optional<MethodSignature> SemanticAnalyzer::lookupMethodSignature(
    const ResolvedType& receiverType,
    const std::string& methodName) const {
    if (receiverType.isUnknown() || receiverType.isOpaqueExternal()) {
        return std::nullopt;
    }

    if (receiverType.name == "Arena" && methodName == "alloc") {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "look");
        signature.function.isExternal = true;
        signature.viewReturnFromReceiver = true;
        signature.isBuiltin = true;
        return signature;
    }
    
    if (receiverType.name == "Arena" && methodName == "reset") {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "edit");
        signature.function.returnType = makePlainType("Unit");
        signature.function.isExternal = true;
        signature.isBuiltin = true;
        return signature;
    }

    if (receiverType.name == "Anchor" && methodName == "get" && receiverType.params.size() == 1) {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "look");
        signature.function.returnType = asViewType(receiverType.params.front(), "look");
        signature.function.isExternal = true;
        signature.viewReturnFromReceiver = true;
        signature.isBuiltin = true;
        return signature;
    }

    // Array[T, N] carries two type arguments (element + length); the
    // old params.size()==1 condition could never match an Array, so
    // Array.span() was rejected as an unknown method (maturity K2/K6).
    if (methodName == "span" &&
        ((receiverType.name == "Vec" && receiverType.params.size() == 1) ||
         (receiverType.name == "Array" && receiverType.params.size() == 2))) {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "look");
        ResolvedType spanType = makeOwnedType("Span");
        spanType.params.push_back(receiverType.params.front());
        signature.function.returnType = std::move(spanType);
        signature.function.isExternal = true;
        signature.viewReturnFromReceiver = true;
        signature.isBuiltin = true;
        return signature;
    }

    // Vec growth/mutation names are staged, not ratified: the
    // canonical PRD fixes the `vec[...]` literal and the
    // `{ptr, len, cap}` representation but no push/pop/truncate
    // capacity or element-destruction contract. Register them with
    // element-shaped signatures only so `check` rejects each call
    // by name with a tutor hint (like clear/reserve/shrink_to_fit)
    // instead of a generic unknown-method error; no backend lowers
    // them. The signature shapes are error-recovery scaffolding,
    // not a ratified API.
    if (receiverType.name == "Vec" && receiverType.params.size() == 1 &&
        (methodName == "push" || methodName == "pop" || methodName == "truncate")) {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "edit");
        if (methodName == "push") {
            signature.function.paramTypes.push_back(receiverType.params.front());
            signature.function.returnType = makePlainType("Unit");
        } else if (methodName == "pop") {
            ResolvedType maybeType = makePlainType("Maybe");
            maybeType.params.push_back(receiverType.params.front());
            signature.function.returnType = std::move(maybeType);
        } else {
            signature.function.paramTypes.push_back(makePlainType("USize"));
            signature.function.returnType = makePlainType("Unit");
        }
        signature.function.isExternal = true;
        signature.isBuiltin = true;
        signature.isUnratifiedBuiltin = true;
        return signature;
    }

    for (const auto& spec : builtin_methods::builtinMethodSpecs()) {
        if (spec.receiverName != receiverType.name || spec.methodName != methodName) {
            continue;
        }

        MethodSignature signature;
        signature.name = spec.methodName;
        signature.receiverType = asViewType(receiverType, spec.receiverViewKind);
        signature.function.paramTypes = spec.paramTypes;
        signature.function.returnType = spec.returnType;
        signature.function.isExternal = true;
        signature.viewReturnSourceArg = spec.viewReturnSourceArg;
        signature.viewReturnFromReceiver = spec.viewReturnFromReceiver;
        signature.isBuiltin = true;
        signature.isUnratifiedBuiltin = spec.unratified;
        return signature;
    }

    const std::string fullMethodName = receiverType.name + "." + methodName;
    const auto it = analysisResult.functionsByName.find(fullMethodName);
    if (it != analysisResult.functionsByName.end()) {
        if (!it->second.receiverType.has_value()) {
            return std::nullopt;
        }
        // A method belongs to one nominal declaration: a same-spelled
        // shape from another module must not inherit this module's
        // methods (its layout may differ field by field).
        const ResolvedType& declaredReceiver = *it->second.receiverType;
        if (!receiverType.nominalIdentity.empty() &&
            !declaredReceiver.nominalIdentity.empty() &&
            receiverType.nominalIdentity != declaredReceiver.nominalIdentity) {
            return std::nullopt;
        }
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = it->second.receiverType.value();
        signature.function = it->second;
        signature.isBuiltin = false;
        return signature;
    }

    return std::nullopt;
}

} // namespace claw::frontend
