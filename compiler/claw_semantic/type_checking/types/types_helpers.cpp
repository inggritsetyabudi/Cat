#include "claw_semantic/type_checking/types/types_internal.h"

#include "claw_semantic/type_checking/numeric_literals.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <sstream>
#include <string_view>
#include <utility>

namespace claw::frontend {

using namespace types_detail;

namespace types_detail {

bool contains(const std::unordered_set<std::string>& set, const std::string& value) {
    return set.find(value) != set.end();
}

std::optional<size_t> parseFixedArrayLength(std::string_view text) {
    const auto literal = numeric_literals::parseIntegerLiteralText(std::string(text));
    if (!literal.valid || !literal.suffix.empty()) {
        return std::nullopt;
    }
    unsigned long long value = 0;
    const auto parsed = std::from_chars(
        literal.magnitude.data(), literal.magnitude.data() + literal.magnitude.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != literal.magnitude.data() + literal.magnitude.size() ||
        value > std::numeric_limits<size_t>::max()) {
        return std::nullopt;
    }
    return static_cast<size_t>(value);
}

std::string surfaceTypeName(std::string_view name) {
    return std::string(name);
}

std::string surfaceViewPrefix(std::string_view viewKind) {
    if (viewKind == "ref") return "ref";
    if (viewKind == "ref mut") return "ref mut";
    return std::string(viewKind);
}

size_t pointerSizeBytes(const TargetSpec& target) {
    const unsigned widthBits = target.pointerWidthBits == 0 ? 64u : std::min(target.pointerWidthBits, 128u);
    return std::max<size_t>(1, widthBits / 8);
}

size_t roundUp(size_t value, size_t align) {
    if (align <= 1) {
        return value;
    }
    const size_t remainder = value % align;
    return remainder == 0 ? value : value + (align - remainder);
}

bool hasGenericPlaceholder(const ResolvedType& type) {
    if (type.isGeneric) {
        return true;
    }
    for (const auto& param : type.params) {
        if (hasGenericPlaceholder(param)) {
            return true;
        }
    }
    return false;
}

bool isPlainConcreteTupleField(const ResolvedType& type) {
    // Id[T] is a plain handle whatever T is: the payload type is not
    // stored in the tuple, so it does not make the field owned.
    if (type.name == "Id" && type.isPlain() && type.params.size() == 1 &&
        type.viewKind.empty() && type.scopeName.empty() && type.viewScope.empty()) {
        return true;
    }
    if (!type.isPlain() || type.isOwned() || type.isView() || type.isUnknown() || type.isOpaqueExternal() ||
        type.isGeneric || !type.scopeName.empty() || !type.viewScope.empty()) {
        return false;
    }
    return std::all_of(type.params.begin(), type.params.end(), isPlainConcreteTupleField);
}

bool isSupportedTupleField(const ResolvedType& type) {
    if (isPlainConcreteTupleField(type)) {
        return true;
    }
    if (type.isView() || type.isUnknown() || type.isOpaqueExternal() || type.isGeneric ||
        !type.scopeName.empty() || !type.viewScope.empty()) {
        return false;
    }
    if (type.name == "Tuple" && type.isOwned()) {
        return std::all_of(type.params.begin(), type.params.end(), isSupportedTupleField);
    }
    if (type.name == "Anchor" && type.isOwned() && type.params.size() == 1) {
        return isPlainConcreteTupleField(type.params.front());
    }
    // An owned closure field: the fat pointer's environment
    // drops exactly once with the tuple, like a shape field
    // or Vec element holding one. The annotated `fn(A) -> R`
    // type is owned; a borrow-capture closure is a view and
    // stays rejected above.
    if (type.name == "Fn" && type.isOwned()) {
        return true;
    }
    return false;
}

bool containsOwnedTupleValue(const ResolvedType& type) {
    if (type.name == "Tuple" && type.isOwned()) {
        return true;
    }
    return std::any_of(type.params.begin(), type.params.end(), containsOwnedTupleValue);
}

std::string canonicalTypeKey(const ResolvedType& type) {
    std::ostringstream out;
    if (!type.viewKind.empty()) {
        out << type.viewKind << ':';
        if (!type.viewScope.empty()) {
            out << '[' << type.viewScope << ']';
        }
    }
    if (!type.scopeName.empty()) {
        out << '[' << type.scopeName << "]:";
    }
    // Identity, not spelling: two same-named nominal types from
    // different modules are different layout keys.
    out << (type.nominalIdentity.empty() ? type.name : type.nominalIdentity);
    if (!type.params.empty()) {
        out << '<';
        for (size_t i = 0; i < type.params.size(); ++i) {
            if (i > 0) {
                out << ',';
            }
            out << canonicalTypeKey(type.params[i]);
        }
        out << '>';
    }
    return out.str();
}

std::optional<TypeLayoutInfo> scalarLayout(const std::string& name, size_t size, size_t align) {
    TypeLayoutInfo layout;
    layout.typeName = name;
    layout.repr = "claw-core";
    layout.abi = "claw";
    layout.kind = TypeLayoutKind::Scalar;
    layout.passKind = size == 0 ? AbiPassKind::Void : AbiPassKind::Scalar;
    layout.ffiStable = true;
    layout.sizeBytes = size;
    layout.alignBytes = std::max<size_t>(1, align);
    return layout;
}

std::optional<TypeLayoutInfo> pointerLayout(
    const std::string& name,
    const TargetSpec& target,
    bool ffiStable,
    TypeLayoutKind kind,
    AbiPassKind passKind,
    std::string repr) {
    TypeLayoutInfo layout;
    layout.typeName = name;
    layout.repr = std::move(repr);
    layout.abi = "claw";
    layout.kind = kind;
    layout.passKind = passKind;
    layout.ffiStable = ffiStable;
    layout.sizeBytes = pointerSizeBytes(target);
    layout.alignBytes = pointerSizeBytes(target);
    return layout;
}

} // namespace types_detail

} // namespace claw::frontend
