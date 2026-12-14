#include "analysis/sema/sema_internal.h"
#include "analysis/builtin_methods.h"

#include "ast/ast.h"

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

    if (methodName == "span" && (receiverType.name == "Vec" || receiverType.name == "Array") && receiverType.params.size() == 1) {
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
        return signature;
    }

    const std::string fullMethodName = receiverType.name + "." + methodName;
    const auto it = analysisResult.functionsByName.find(fullMethodName);
    if (it != analysisResult.functionsByName.end()) {
        if (!it->second.receiverType.has_value()) {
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
