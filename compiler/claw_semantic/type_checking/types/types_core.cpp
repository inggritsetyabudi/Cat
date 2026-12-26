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
    // Builtin type/contract names are case-insensitive (ratified design decision,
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
    if (choice.name == "CStrError") {
        // Builtin failure choice of Str/String.as_c_str (ratified design decision,
        // 2026-12-26): InteriorNul for a NUL byte inside the text,
        // NotTerminated for a Str view whose following byte is not
        // the terminator. Discriminated with an ordinary `pick`.
        return choice.typeParams.empty() && choice.variants.size() == 2 &&
            caseIs(0, "InteriorNul", {}) && caseIs(1, "NotTerminated", {});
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

// mode: 0 = surface/IR spelling, 1 = module-qualified IR
// spelling, 2 = spelling with defining module, 3 = diagnostic
// spelling, 4 = diagnostic spelling with defining module.
// Diagnostic modes drop the redundant `ref` on `Str`/`Span`
// (already borrowed views; see describeDiagnostic).
std::string identityModule(const ResolvedType& type) {
    const std::size_t sep = type.nominalIdentity.rfind("::");
    return sep == std::string::npos ? std::string{} : type.nominalIdentity.substr(0, sep);
}

std::string describeImpl(
    const ResolvedType& type, int mode, const std::string& parentModule = {}) {
    std::ostringstream out;
    const bool diagnostic = mode >= 3;
    const bool redundantViewPrefix = diagnostic &&
        type.viewKind == "ref" && type.viewScope.empty() &&
        type.scopeName.empty() &&
        (type.name == "Str" || type.name == "Span");
    // `raw CStr` is the surface/diagnostic spelling; the IR
    // spelling is plain `CStr` so backend type parsing sees one
    // pointer type, exactly like `ref Str` folds to `Str`.
    const bool rawCStrPrefix = type.name == "CStr" &&
        type.viewKind == "raw" && !diagnostic;
    if (!type.viewKind.empty() && !redundantViewPrefix && !rawCStrPrefix) {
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
        if (!type.viewKind.empty() && !redundantViewPrefix) {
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
    if ((mode == 2 || mode == 4) && !type.nominalIdentity.empty() &&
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

std::string ResolvedType::describeDiagnostic() const {
    return describeImpl(*this, 3);
}

std::string ResolvedType::describeDiagnosticWithOrigin() const {
    return describeImpl(*this, 4);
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

    // A closure returning an exclusive view can stand where
    // a closure returning the shared view is expected
    // (`Vec[fn() -> ref Pool]` accepting a grabber of type
    // `fn() -> ref mut Pool` by push, binding, or argument):
    // the signature's return is a view handed out at call
    // time, not stored storage, and it downgrades exactly
    // as a direct `ref mut` value does. Parameters stay
    // invariant and containers of closures stay invariant
    // (`Vec[fn() -> ref mut T]` is not a `Vec[fn() -> ref
    // T]`), so only the fn value itself weakens.
    if (from.name == "Fn" && to.name == "Fn" &&
        from.viewKind == to.viewKind &&
        from.params.size() == to.params.size() &&
        !from.params.empty()) {
        for (size_t i = 0; i + 1 < from.params.size(); ++i) {
            if (!sameType(from.params[i], to.params[i])) {
                return false;
            }
        }
        return canAssignType(from.params.back(), to.params.back());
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
    if (type.isView() || type.name == "Span" ||
        !type.scopeName.empty() || !type.viewScope.empty()) {
        return true;
    }
    // A function type's parameters are a signature, not stored
    // borrows (a closure value's captures are tracked through
    // its creation provenance, not its type), and an Id[T] is a
    // plain arena handle even when T carries a borrow: neither
    // makes the value itself borrow an owner.
    if (type.name == "Fn" || type.name == "Id") {
        return false;
    }
    // Every other aggregate carries a borrow when any part of
    // it does: Maybe[ref T] for every T (Map.get returns
    // Maybe[ref V]), Maybe[Span[T]], Result[ref T, ArenaError],
    // a scoped view shape, and a generic aggregate instantiated
    // with one (`Box[Name[s]]`, `Maybe[Name[s]]`). Without the
    // recursive forms an unproven result of that type got no
    // candidate stamp at all in the MIR gate, so it stayed
    // unknown and a rebound carrier kept its previous owner
    // forever. Storage of a borrow payload in most of these
    // shapes is rejected by sema (CAT0114); the predicate only
    // decides provenance stamping, so naming them here is the
    // conservative direction, never a new permission.
    return std::any_of(
        type.params.begin(), type.params.end(),
        [](const ResolvedType& param) {
            return typeCarriesBorrow(param);
        });
}

bool typeMayCarryBorrow(const ResolvedType& type) {
    if (typeCarriesBorrow(type)) {
        return true;
    }
    if (type.name == "Fn" || type.name == "Id") {
        return false;
    }
    if (type.isGeneric) {
        return true;
    }
    return std::any_of(
        type.params.begin(), type.params.end(),
        [](const ResolvedType& param) {
            return typeMayCarryBorrow(param);
        });
}

bool typeContainsFnValue(const ResolvedType& type) {
    if (type.name == "Fn") {
        return true;
    }
    if (type.name == "Id") {
        return false;
    }
    return std::any_of(
        type.params.begin(), type.params.end(),
        [](const ResolvedType& param) {
            return typeContainsFnValue(param);
        });
}

bool typeMayCarryProvenance(const ResolvedType& type) {
    return typeMayCarryBorrow(type) || typeContainsFnValue(type);
}

ViewSourceExpr unionViewSources(ViewSourceExpr left,
                                const ViewSourceExpr& right) {
    left.unknown = left.unknown || right.unknown;
    // Path confinement survives a union only when every
    // side that names the parameter confines it: a side
    // borrowing the whole root widens the union back to
    // the whole root.
    for (const size_t param : right.params) {
        const auto rightPaths = right.paramPaths.find(param);
        if (!left.params.contains(param)) {
            if (rightPaths != right.paramPaths.end()) {
                left.paramPaths[param] = rightPaths->second;
            }
        } else if (rightPaths == right.paramPaths.end()) {
            left.paramPaths.erase(param);
        } else if (const auto leftPaths =
                       left.paramPaths.find(param);
                   leftPaths != left.paramPaths.end()) {
            leftPaths->second.insert(rightPaths->second.begin(),
                                     rightPaths->second.end());
        }
    }
    left.params.insert(right.params.begin(), right.params.end());
    left.staticClaims.insert(right.staticClaims.begin(),
                             right.staticClaims.end());
    left.calls.insert(left.calls.end(), right.calls.begin(),
                      right.calls.end());
    return left;
}

std::optional<std::set<size_t>> evaluateViewSources(
    const ViewSourceExpr& expr,
    const std::unordered_map<std::string, std::set<size_t>>&
        calleeSources) {
    if (expr.unknown) {
        return std::nullopt;
    }
    std::set<size_t> sources = expr.params;
    for (const auto& call : expr.calls) {
        std::set<size_t> selected;
        if (call.hasFixedSources) {
            selected.insert(call.fixedSources.begin(),
                            call.fixedSources.end());
        } else {
            const auto found = calleeSources.find(call.calleeIdentity);
            if (found == calleeSources.end()) {
                return std::nullopt;
            }
            selected = found->second;
        }
        for (const size_t index : selected) {
            if (index >= call.inputs.size()) {
                return std::nullopt;
            }
            const auto input =
                evaluateViewSources(call.inputs[index], calleeSources);
            if (!input.has_value()) {
                return std::nullopt;
            }
            sources.insert(input->begin(), input->end());
        }
    }
    return sources;
}

std::set<size_t> FunctionSignature::viewReturnSources() const {
    if (viewReturnSourceProven) {
        return std::set<size_t>(viewReturnSourceParams.begin(),
                                viewReturnSourceParams.end());
    }
    if (!viewReturnSourceParams.empty()) {
        return std::set<size_t>(viewReturnSourceParams.begin(),
                                viewReturnSourceParams.end());
    }
    if (viewReturnSourceParam.has_value() &&
        *viewReturnSourceParam !=
            std::numeric_limits<size_t>::max()) {
        return {*viewReturnSourceParam};
    }
    return {};
}

bool FunctionSignature::hasViewReturnSourceSummary() const {
    return viewReturnSourceProven ||
        viewReturnSourceParam.has_value() ||
        !viewReturnSourceParams.empty();
}

bool FunctionSignature::viewReturnIsStatic() const {
    return hasViewReturnSourceSummary() &&
        viewReturnSources().empty();
}

bool FunctionSignature::viewReturnSourceIncludes(
    size_t paramIndex) const {
    return viewReturnSources().contains(paramIndex);
}

void FunctionSignature::setViewReturnSources(
    std::set<size_t> sources, bool proven) {
    viewReturnSourceParams.assign(sources.begin(), sources.end());
    viewReturnSourceProven = proven;
    if (sources.size() == 1) {
        viewReturnSourceParam = *sources.begin();
    } else if (sources.empty()) {
        viewReturnSourceParam =
            std::numeric_limits<size_t>::max();
    } else {
        viewReturnSourceParam.reset();
    }
}

namespace {

// A parameter can be the source of a returned borrow when
// its type carries one, or when it is (or contains) a
// closure the body could call and forward a capture from.
bool typeMayCarryBorrowSource(const ResolvedType& type) {
    // A scoped view shape (`PairView[borrow]`) carries
    // borrowed fields without itself being a view/carrier:
    // its scope name is the tell, at any nesting level. A
    // generic parameter may instantiate as a carrier, so it
    // is a candidate source until the body equation narrows
    // the set exactly.
    if (type.isView() || typeMayCarryBorrow(type) ||
        type.name == "Fn" || !type.scopeName.empty() ||
        !type.viewScope.empty()) {
        return true;
    }
    return std::any_of(type.params.begin(), type.params.end(),
                       typeMayCarryBorrowSource);
}

} // namespace

void deriveConservativeViewReturnSource(FunctionSignature& signature) {
    // Only a definite carrier return seeds the conservative
    // summary. A may-carry return (`T`, `Set[T]`) gets its
    // summary from a proven body equation instead
    // (refineViewReturnSummaries): seeding every generic
    // input here would guard owned instantiations whose
    // result borrows nothing (`collect("a".to_string(),
    // ...)` returning `Set[String]`), while a carrier
    // instantiation of an unproven equation is already
    // guarded by the caller's candidate set.
    if ((!typeCarriesBorrow(signature.returnType) &&
         !typeContainsFnValue(signature.returnType)) ||
        signature.hasViewReturnSourceSummary()) {
        return;
    }
    std::set<size_t> sources;
    if (signature.receiverType.has_value() &&
        typeMayCarryBorrowSource(*signature.receiverType)) {
        sources.insert(0);
    }
    const size_t offset = signature.receiverType.has_value() ? 1 : 0;
    for (size_t i = 0; i < signature.paramTypes.size(); ++i) {
        if (typeMayCarryBorrowSource(signature.paramTypes[i])) {
            sources.insert(offset + i);
        }
    }
    signature.setViewReturnSources(std::move(sources), false);
}

} // namespace claw::frontend
