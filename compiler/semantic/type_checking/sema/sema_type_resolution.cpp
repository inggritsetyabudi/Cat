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
        validateArenaTypesInType(type, node);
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

    if (receiverType.name == "Arena" || receiverType.name == "Pool") {
        // Arena final surface, shared identically by Arena[T] (heap,
        // growing) and Pool[T, N] (inline, fixed capacity; a full
        // pool is OOM: alloc aborts, try_alloc returns None). The
        // receiver borrow kind is the contract:
        // alloc/try_alloc/get_mut/try_get_mut/reset mutate the
        // receiver (ref mut), get/try_get/len only read it (ref).
        // get/get_mut/try_get/try_get_mut return a borrow rooted in
        // the receiver, so the existing borrow checker blocks
        // alloc/reset/get_mut while that borrow is live. There is no
        // per-slot free on either type.
        const ResolvedType payload = !receiverType.params.empty()
            ? receiverType.params.front()
            : makeUnknownType();
        ResolvedType idType = makePlainType("Id");
        idType.params.push_back(payload);
        MethodSignature signature;
        signature.name = methodName;
        signature.function.isExternal = true;
        signature.isBuiltin = true;
        if (methodName == "alloc" || methodName == "try_alloc") {
            signature.receiverType = asViewType(receiverType, "edit");
            signature.function.paramTypes.push_back(payload);
            if (methodName == "alloc") {
                signature.function.returnType = idType;
            } else {
                ResolvedType maybeType = makeOwnedType("Maybe");
                maybeType.params.push_back(idType);
                signature.function.returnType = std::move(maybeType);
            }
            return signature;
        }
        if (methodName == "get" || methodName == "get_mut" ||
            methodName == "try_get" || methodName == "try_get_mut") {
            const bool mutableBorrow = methodName == "get_mut" || methodName == "try_get_mut";
            signature.receiverType = asViewType(receiverType, mutableBorrow ? "edit" : "look");
            signature.function.paramTypes.push_back(idType);
            signature.viewReturnFromReceiver = true;
            ResolvedType borrowType = asViewType(payload, mutableBorrow ? "edit" : "look");
            if (methodName == "get" || methodName == "get_mut") {
                signature.function.returnType = std::move(borrowType);
            } else {
                ResolvedType resultType = makeOwnedType("Result");
                resultType.params.push_back(std::move(borrowType));
                resultType.params.push_back(makePlainType("ArenaError"));
                signature.function.returnType = std::move(resultType);
            }
            return signature;
        }
        if (methodName == "reset") {
            signature.receiverType = asViewType(receiverType, "edit");
            signature.function.returnType = makePlainType("Unit");
            return signature;
        }
        if (methodName == "len") {
            signature.receiverType = asViewType(receiverType, "look");
            signature.function.returnType = makePlainType("USize");
            return signature;
        }
        if (receiverType.name == "Arena" &&
            (methodName == "pool" || methodName == "bump")) {
            // `Arena.pool(...)` is not a constructor (the fixed
            // profile is the Pool[T, N] type) and a mixed-type bump
            // arena is not part of the design; both are registered
            // only so the call is rejected by name with a tutor
            // diagnostic.
            signature.receiverType = asViewType(receiverType, "edit");
            signature.function.returnType = makeUnknownType();
            signature.isUnratifiedBuiltin = true;
            return signature;
        }
        return std::nullopt;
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

    // Vec growth (ratified by Setya 2026-12-19, PRD section 2):
    // push/try_push/pop on a ref mut receiver over the plain scalar
    // or Id[T] element slice. push aborts on allocation failure like
    // Arena.alloc; try_push returns Maybe[T] (None stored, Some(value)
    // hands the element back); pop returns Maybe[T], None when empty,
    // and moves the element out. The exclusive receiver borrow is
    // what keeps a live Span from observing a reallocation.
    // truncate stays staged: register it with an element-shaped
    // signature only so `check` rejects it by name with a tutor hint
    // (like clear/reserve/shrink_to_fit); no backend lowers it.
    if (receiverType.name == "Vec" && receiverType.params.size() == 1 &&
        (methodName == "push" || methodName == "try_push" ||
         methodName == "pop" || methodName == "truncate")) {
        MethodSignature signature;
        signature.name = methodName;
        signature.receiverType = asViewType(receiverType, "edit");
        if (methodName == "push" || methodName == "try_push") {
            signature.function.paramTypes.push_back(receiverType.params.front());
        }
        if (methodName == "push") {
            signature.function.returnType = makePlainType("Unit");
        } else if (methodName == "try_push" || methodName == "pop") {
            ResolvedType maybeType = makeOwnedType("Maybe");
            maybeType.params.push_back(receiverType.params.front());
            signature.function.returnType = std::move(maybeType);
        } else {
            signature.function.paramTypes.push_back(makePlainType("USize"));
            signature.function.returnType = makePlainType("Unit");
            signature.isUnratifiedBuiltin = true;
        }
        signature.function.isExternal = true;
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
