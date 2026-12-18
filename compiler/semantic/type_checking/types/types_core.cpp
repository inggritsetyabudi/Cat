#include "semantic/type_checking/types/types_internal.h"

#include <algorithm>
#include <limits>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace claw::frontend {

using namespace types_detail;

std::string canonicalTypeName(std::string_view name) {
    if (name == "str") return "Str";
    if (name == "string") return "String";
    std::string folded(name);
    for (char& character : folded) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }

    static const std::unordered_map<std::string, std::string> builtinScalarNames = {
        {"bool", "Bool"}, {"char", "Char"}, {"unit", "Unit"},
        {"int", "Int64"}, {"int8", "Int8"}, {"int16", "Int16"}, {"int32", "Int32"},
        {"int64", "Int64"}, {"int128", "Int128"},
        {"uint", "UInt64"}, {"uint8", "UInt8"}, {"uint16", "UInt16"}, {"uint32", "UInt32"},
        {"uint64", "UInt64"}, {"uint128", "UInt128"}, {"usize", "USize"},
        {"float", "Float64"}, {"float32", "Float32"}, {"float64", "Float64"},
        {"float128", "Float128"}};
    const auto builtin = builtinScalarNames.find(folded);
    if (builtin != builtinScalarNames.end()) {
        return builtin->second;
    }
    return std::string(name);
}

std::string nominalTypeIdentity(std::string_view moduleName, std::string_view typeName) {
    if (moduleName.empty()) {
        return std::string(typeName);
    }
    return std::string(moduleName) + "::" + std::string(typeName);
}

bool isSupportedRangeElementType(const ResolvedType& type) {
    return type.isPlain() && !type.isGeneric && type.params.empty() &&
        (type.name == "Int8" || type.name == "Int16" || type.name == "Int32" || type.name == "Int64" || type.name == "Int128" ||
         type.name == "UInt8" || type.name == "UInt16" || type.name == "UInt32" || type.name == "UInt64" || type.name == "UInt128" ||
         type.name == "USize" || type.name == "Char");
}

bool isSupportedRangeType(const ResolvedType& type) {
    return type.name == "Range" && type.isPlain() && type.params.size() == 1 &&
        isSupportedRangeElementType(type.params.front());
}

bool ResolvedType::isUnknown() const {
    return category == TypeCategory::Unknown;
}

bool ResolvedType::isOpaqueExternal() const {
    return category == TypeCategory::OpaqueExternal;
}

bool ResolvedType::isPlain() const {
    return category == TypeCategory::Plain;
}

bool ResolvedType::isOwned() const {
    return category == TypeCategory::Owned;
}

bool ResolvedType::isView() const {
    return category == TypeCategory::View;
}

std::string ResolvedType::describe() const {
    std::ostringstream out;
    if (!viewKind.empty()) {
        out << surfaceViewPrefix(viewKind);
        if (!viewScope.empty()) {
            out << "[" << viewScope << "]";
        }
        out << ' ';
    }
    if (isOpaqueExternal()) {
        out << "opaque external result";
        if (!name.empty()) {
            out << " from " << name;
        }
    } else if (name.empty()) {
        out << "<unknown>";
    } else if (name == "IntLiteral") {
        out << "integer literal";
    } else if (name == "FloatLiteral") {
        out << "float literal";
    } else {
        out << surfaceTypeName(name);
        if (viewKind.empty() && !scopeName.empty()) {
            out << '[' << scopeName << ']';
        }
    }
    if (!params.empty()) {
        out << "[";
        for (size_t i = 0; i < params.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << params[i].describe();
        }
        out << "]";
    }
    return out.str();
}

ResolvedType makeUnknownType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::Unknown;
    return type;
}

ResolvedType makeOpaqueExternalType(const std::string& name) {
    ResolvedType type;
    type.name = name;
    type.category = TypeCategory::OpaqueExternal;
    return type;
}

TargetSpec defaultTargetSpec() {
    return TargetSpec{};
}

std::optional<size_t> fixedArrayByteSize(
    size_t elementCount,
    size_t elementSizeBytes,
    const TargetSpec& target) {
    if (elementCount == 0 || elementSizeBytes == 0) {
        return std::nullopt;
    }

    const unsigned pointerWidthBits = target.pointerWidthBits == 0 ? 64u : target.pointerWidthBits;
    size_t maxObjectSizeBytes = std::numeric_limits<size_t>::max();
    if (pointerWidthBits < std::numeric_limits<size_t>::digits) {
        maxObjectSizeBytes = (size_t{1} << pointerWidthBits) - 1;
    }
    if (elementCount > maxObjectSizeBytes / elementSizeBytes) {
        return std::nullopt;
    }
    return elementCount * elementSizeBytes;
}

bool sameType(const ResolvedType& left, const ResolvedType& right) {
    const bool sameNominalType = !left.nominalIdentity.empty() && !right.nominalIdentity.empty()
        ? left.nominalIdentity == right.nominalIdentity
        : canonicalTypeName(left.name) == canonicalTypeName(right.name);
    if (!sameNominalType || left.viewKind != right.viewKind ||
        left.scopeName != right.scopeName || left.viewScope != right.viewScope ||
        left.params.size() != right.params.size()) {
        return false;
    }

    for (size_t i = 0; i < left.params.size(); ++i) {
        if (!sameType(left.params[i], right.params[i])) {
            return false;
        }
    }

    return true;
}

bool isNumericTypeName(const std::string& name) {
    static const std::unordered_set<std::string> numericTypes = {
        "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128",
        "Float32", "Float64", "Float128", "USize"};
    return contains(numericTypes, canonicalTypeName(name));
}

bool isIntegerLikeTypeName(const std::string& name) {
    static const std::unordered_set<std::string> integerLikeTypes = {
        "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128",
        "USize"};
    return contains(integerLikeTypes, name);
}

bool isIntegerLiteralType(const ResolvedType& type) {
    return type.category == TypeCategory::Plain && type.viewKind.empty() && type.name == "IntLiteral";
}

bool canAssignType(const ResolvedType& from, const ResolvedType& to) {
    if (from.isOpaqueExternal() || to.isOpaqueExternal()) {
        return false;
    }

    if (from.name == "Never") {
        return true;
    }

    if (from.isUnknown() || to.isUnknown()) {
        return true;
    }

    if (sameType(from, to)) {
        return true;
    }

    if (isIntegerLiteralType(from) && to.isPlain() && isIntegerLikeTypeName(to.name)) {
        return true;
    }

    if (from.viewKind == "edit" && to.viewKind == "look") {
        ResolvedType weakened = from;
        weakened.viewKind = "look";
        return sameType(weakened, to);
    }

    return false;
}

bool canCompareTypes(const ResolvedType& left, const ResolvedType& right) {
    auto peelView = [](const ResolvedType& t) -> ResolvedType {
        ResolvedType r = t;
        r.viewKind.clear();
        r.viewScope.clear();
        if (r.category == TypeCategory::View) {
            r.category = (isNumericTypeName(r.name) || r.name == "Bool" || r.name == "Char")
                ? TypeCategory::Plain
                : TypeCategory::Owned;
        }
        return r;
    };
    ResolvedType L = peelView(left);
    ResolvedType R = peelView(right);

    if (sameType(L, R)) {
        return true;
    }

    if (isIntegerLiteralType(L) && isIntegerLikeTypeName(R.name)) {
        return true;
    }
    if (isIntegerLiteralType(R) && isIntegerLikeTypeName(L.name)) {
        return true;
    }

    return false;
}

ResolvedType adaptMemberType(const ResolvedType& baseType, const ResolvedType& fieldType) {
    if (!baseType.isView() || fieldType.isPlain() || fieldType.isView()) {
        return fieldType;
    }

    ResolvedType adapted = fieldType;
    adapted.viewKind = baseType.viewKind;
    adapted.scopeName = baseType.scopeName;
    adapted.viewScope = baseType.viewScope;
    adapted.category = TypeCategory::View;
    return adapted;
}

std::unordered_map<std::string, ResolvedType> buildTypeBindings(
    const std::vector<std::string>& paramNames,
    const std::vector<ResolvedType>& argTypes) {
    std::unordered_map<std::string, ResolvedType> bindings;
    const size_t count = std::min(paramNames.size(), argTypes.size());
    for (size_t i = 0; i < count; ++i) {
        bindings[paramNames[i]] = argTypes[i];
    }
    return bindings;
}

ResolvedType substituteType(
    const ResolvedType& type,
    const std::unordered_map<std::string, ResolvedType>& bindings) {
    if (type.isGeneric) {
        const auto it = bindings.find(type.name);
        if (it != bindings.end()) {
            ResolvedType substituted = it->second;
            if (!type.viewKind.empty()) {
                substituted.viewKind = type.viewKind;
                substituted.scopeName = type.scopeName;
                substituted.viewScope = type.viewScope;
                substituted.category = TypeCategory::View;
            }
            if (!type.scopeName.empty()) {
                substituted.scopeName = type.scopeName;
            }
            return substituted;
        }
    }

    ResolvedType substituted = type;
    substituted.params.clear();
    for (const auto& param : type.params) {
        substituted.params.push_back(substituteType(param, bindings));
    }
    return substituted;
}

void collectNamedScopeNames(const ResolvedType& type, std::vector<std::string>& names) {
    auto add = [&](const std::string& name) {
        if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    };
    add(type.scopeName);
    add(type.viewScope);
    for (const auto& param : type.params) {
        collectNamedScopeNames(param, names);
    }
}

void populateFunctionScopeMetadata(FunctionSignature& signature) {
    signature.scopeParams.clear();
    std::vector<std::string> returnScopes;
    collectNamedScopeNames(signature.returnType, returnScopes);
    for (const auto& param : signature.paramTypes) {
        collectNamedScopeNames(param, signature.scopeParams);
    }
    for (const auto& scopeName : returnScopes) {
        if (std::find(signature.scopeParams.begin(), signature.scopeParams.end(), scopeName) == signature.scopeParams.end()) {
            signature.scopeParams.push_back(scopeName);
        }
    }

    signature.scopeReturnSourceParam.reset();
    for (size_t i = 0; i < signature.paramTypes.size(); ++i) {
        std::vector<std::string> paramScopes;
        collectNamedScopeNames(signature.paramTypes[i], paramScopes);
        if (std::any_of(returnScopes.begin(), returnScopes.end(), [&](const std::string& scopeName) {
                return std::find(paramScopes.begin(), paramScopes.end(), scopeName) != paramScopes.end();
            })) {
            signature.scopeReturnSourceParam = i;
            break;
        }
    }
}

} // namespace claw::frontend
