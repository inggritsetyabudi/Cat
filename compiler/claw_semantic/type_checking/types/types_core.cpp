#include "claw_semantic/type_checking/types/types_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/builtin_type_names.h"

#include <algorithm>
#include <limits>
#include <sstream>
#include <string_view>
#include <unordered_map>

namespace claw::frontend {

using namespace types_detail;

std::string canonicalTypeName(std::string_view name) {
    // Builtin type/contract names are case-insensitive (Setya,
    // 2026-12-23): one table in the frontend is the identity map
    // for parser, sema, and fmt. The parser already canonicalizes
    // type positions; this keeps every other name path (bounds,
    // associated heads, decoded type arguments) on the same map.
    if (const auto builtin = canonicalBuiltinTypeName(name)) {
        return *builtin;
    }
    // Pre-existing width aliases, not case variants: `int` is
    // Int64, `uint` is UInt64, `float` is Float64.
    const std::string folded = foldBuiltinName(name);
    if (folded == "int") return "Int64";
    if (folded == "uint") return "UInt64";
    if (folded == "float") return "Float64";
    return std::string(name);
}

std::string nominalTypeIdentity(std::string_view moduleName, std::string_view typeName) {
    if (moduleName.empty()) {
        return std::string(typeName);
    }
    return std::string(moduleName) + "::" + std::string(typeName);
}

bool isBuiltinChoiceTemplateDecl(const ChoiceDecl& choice) {
    const auto caseIs = [&choice](std::size_t index, const char* tag,
                                  std::initializer_list<const char*> payloads) {
        if (index >= choice.variants.size()) {
            return false;
        }
        const ChoiceVariant& variant = choice.variants[index];
        if (variant.tag != tag || variant.payloads.size() != payloads.size()) {
            return false;
        }
        std::size_t i = 0;
        for (const char* payload : payloads) {
            const FnParam& param = variant.payloads[i++];
            if (!param.type || param.type->name != payload ||
                !param.type->params.empty() || !param.type->viewKind.empty()) {
                return false;
            }
        }
        return true;
    };
    if (choice.name == "Result") {
        return choice.typeParams == std::vector<std::string>{"T", "E"} &&
            choice.variants.size() == 2 && caseIs(0, "Ok", {"T"}) &&
            caseIs(1, "Fail", {"E"});
    }
    if (choice.name == "Maybe") {
        return choice.typeParams == std::vector<std::string>{"T"} &&
            choice.variants.size() == 2 && caseIs(0, "None", {}) &&
            caseIs(1, "Some", {"T"});
    }
    if (choice.name == "ArenaError") {
        // Builtin failure choice of Arena.try_get/try_get_mut: the
        // cause is discriminated with an ordinary `pick`, exactly
        // like any other payload-less choice.
        return choice.typeParams.empty() && choice.variants.size() == 3 &&
            caseIs(0, "StaleId", {}) && caseIs(1, "ForeignId", {}) &&
            caseIs(2, "OutOfBounds", {});
    }
    return false;
}

// Element types that lower end to end in Array[T, N] / Vec[T] /
// Span[T] today: the plain Int32/UInt8 slice plus Id[T], the plain
// arena handle. Id elements need no per-element drop, so Vec[Id[T]]
// drop is exactly the buffer free and Array[Id[T], N] stays plain.
bool isSupportedCollectionElementType(const ResolvedType& type) {
    if (!type.isPlain() || type.isGeneric || !type.viewKind.empty() ||
        !type.scopeName.empty() || !type.viewScope.empty()) {
        return false;
    }
    if ((type.name == "Int32" || type.name == "UInt8") && type.params.empty()) {
        return true;
    }
    return type.name == "Id" && type.params.size() == 1 &&
        !type.params.front().isUnknown() && !type.params.front().isView();
}

bool isSupportedSequenceElementType(const ResolvedType& type) {
    return isPlainScalarElementType(type) ||
        (type.isPlain() && !type.isGeneric && type.viewKind.empty() &&
         type.scopeName.empty() && type.viewScope.empty() &&
         type.name == "Id" && type.params.size() == 1 &&
         !type.params.front().isUnknown() && !type.params.front().isView());
}

bool isSupportedRangeElementType(const ResolvedType& type) {
    return type.isPlain() && !type.isGeneric && type.params.empty() &&
        (type.name == "Int8" || type.name == "Int16" || type.name == "Int32" || type.name == "Int64" || type.name == "Int128" ||
         type.name == "UInt8" || type.name == "UInt16" || type.name == "UInt32" || type.name == "UInt64" || type.name == "UInt128" ||
         type.name == "USize" || type.name == "Char");
}

bool isPlainScalarElementType(const ResolvedType& type) {
    return type.isPlain() && !type.isGeneric && type.params.empty() &&
        type.viewKind.empty() &&
        (type.name == "Bool" || type.name == "Char" ||
         type.name == "Int8" || type.name == "Int16" || type.name == "Int32" ||
         type.name == "Int64" || type.name == "Int128" ||
         type.name == "UInt8" || type.name == "UInt16" || type.name == "UInt32" ||
         type.name == "UInt64" || type.name == "UInt128" || type.name == "USize" ||
         type.name == "Float32" || type.name == "Float64");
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

namespace {

// mode: 0 = surface spelling, 1 = module-qualified IR spelling,
// 2 = diagnostic spelling with defining module.
std::string identityModule(const ResolvedType& type) {
    const std::size_t sep = type.nominalIdentity.rfind("::");
    return sep == std::string::npos ? std::string{} : type.nominalIdentity.substr(0, sep);
}

std::string describeImpl(
    const ResolvedType& type, int mode, const std::string& parentModule = {}) {
    std::ostringstream out;
    if (!type.viewKind.empty()) {
        out << surfaceViewPrefix(type.viewKind);
        if (!type.viewScope.empty()) {
            out << "[" << type.viewScope << "]";
        }
        out << ' ';
    }
    if (type.isOpaqueExternal()) {
        out << "opaque external result";
        if (!type.name.empty()) {
            out << " from " << type.name;
        }
    } else if (type.name.empty()) {
        out << "<unknown>";
    } else if (type.name == "IntLiteral") {
        out << "integer literal";
    } else if (type.name == "FloatLiteral") {
        out << "float literal";
    } else if (mode == 1 && !type.nominalIdentity.empty()) {
        out << type.nominalIdentity;
        if (type.viewKind.empty() && !type.scopeName.empty()) {
            out << '[' << type.scopeName << ']';
        }
    } else {
        out << surfaceTypeName(type.name);
        if (type.viewKind.empty() && !type.scopeName.empty()) {
            out << '[' << type.scopeName << ']';
        }
    }
    if (type.name == "Fn" && !type.params.empty()) {
        // Function type spelling `fn(A, B) -> R` (return type last),
        // never the internal Fn[A, B, R] encoding.
        out.str("");
        out.clear();
        if (!type.viewKind.empty()) {
            out << surfaceViewPrefix(type.viewKind) << ' ';
        }
        out << "fn(";
        for (size_t i = 0; i + 1 < type.params.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << describeImpl(type.params[i], mode, identityModule(type));
        }
        out << ") -> " << describeImpl(type.params.back(), mode, identityModule(type));
        return out.str();
    }
    if (!type.params.empty()) {
        out << "[";
        for (size_t i = 0; i < type.params.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << describeImpl(type.params[i], mode, identityModule(type));
        }
        out << "]";
    }
    if (mode == 2 && !type.nominalIdentity.empty() &&
        type.name != "IntLiteral" && type.name != "FloatLiteral" &&
        !type.isOpaqueExternal()) {
        // Skip a nested origin that repeats the enclosing type's
        // module; it adds noise, not identity information.
        const std::string module = identityModule(type);
        if (!module.empty() && module != parentModule) {
            out << " (from " << module << ")";
        }
    }
    return out.str();
}

} // namespace

std::string ResolvedType::describe() const {
    return describeImpl(*this, 0);
}

std::string ResolvedType::describeQualified() const {
    return describeImpl(*this, 1);
}

std::string ResolvedType::describeWithOrigin() const {
    return describeImpl(*this, 2);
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

ResolvedType autoDerefScalarType(const ResolvedType& type) {
    if (type.viewKind != "ref" && type.viewKind != "ref mut") {
        return type;
    }
    ResolvedType peeled = type;
    peeled.viewKind.clear();
    peeled.viewScope.clear();
    peeled.scopeName.clear();
    peeled.category = TypeCategory::Plain;
    if (!isPlainScalarElementType(peeled) && peeled.name != "Unit") {
        return type;
    }
    return peeled;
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

    if (from.viewKind == "ref mut" && to.viewKind == "ref") {
        ResolvedType weakened = from;
        weakened.viewKind = "ref";
        return sameType(weakened, to);
    }

    // Auto-deref: a plain scalar read through `ref`/`ref mut`
    // copies out where the plain value is expected (initializer,
    // assignment, return, call argument). The borrow itself is
    // never stored into the plain slot.
    const ResolvedType derefed = autoDerefScalarType(from);
    if (derefed.viewKind.empty() && !from.viewKind.empty()) {
        return sameType(derefed, to);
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

bool typeCarriesBorrow(const ResolvedType& type) {
    if (type.isView() || type.name == "Span") {
        return true;
    }
    if (type.name == "Maybe" && type.params.size() == 1) {
        const ResolvedType& payload = type.params.front();
        // Maybe[ref T] is a borrow carrier for every T, not
        // only Str (Map.get returns Maybe[ref V]): without it
        // an unproven Maybe[ref T] result got no candidate
        // stamp at all, so a zero-input call such as
        // `make[Maybe[ref Int32]]()` over a `T: Default`
        // bound stayed unknown in the MIR gate and a rebound
        // carrier kept its previous owner forever. Mirrors
        // the ownership pass carrier predicate.
        return payload.isView() ||
            (payload.name == "Span" && payload.params.size() == 1 &&
             payload.viewKind.empty());
    }
    return type.name == "Result" && type.params.size() == 2 &&
        type.params.front().isView() &&
        type.params[1].name == "ArenaError";
}

void deriveConservativeViewReturnSource(FunctionSignature& signature) {
    if (!typeCarriesBorrow(signature.returnType) ||
        signature.viewReturnSourceParam.has_value()) {
        return;
    }
    if (signature.receiverType.has_value() &&
        signature.receiverType->isView()) {
        signature.viewReturnSourceParam = 0;
        return;
    }
    const size_t offset = signature.receiverType.has_value() ? 1 : 0;
    std::optional<size_t> source;
    for (size_t i = 0; i < signature.paramTypes.size(); ++i) {
        if (!signature.paramTypes[i].isView() &&
            !typeCarriesBorrow(signature.paramTypes[i])) {
            continue;
        }
        if (source.has_value()) {
            return; // ambiguous: call-site candidate tracking covers it
        }
        source = offset + i;
    }
    signature.viewReturnSourceParam =
        source.value_or(std::numeric_limits<size_t>::max());
}

} // namespace claw::frontend
