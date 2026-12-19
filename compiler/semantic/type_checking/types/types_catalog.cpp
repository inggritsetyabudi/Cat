#include "semantic/type_checking/types/types_internal.h"

#include "frontend/ast/ast.h"

#include <algorithm>
#include <utility>

namespace claw::frontend {

using namespace types_detail;

TypeCatalog::TypeCatalog()
    : builtinPlainTypes{
          "Bool", "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
          "UInt8", "UInt16", "UInt32", "UInt64", "UInt128",
          "Float32", "Float64", "Float128", "USize", "Unit", "Tuple", "Range", "Array",
          "Id", "ArenaError"},
      builtinOwnedTypes{
          "String", "Span", "CStr", "OwnedCStr", "Vec", "Map", "Queue",
          "Set", "Arena", "Pool", "Anchor", "Addr",
          "RawPtr", "RawMut", "Fn", "Maybe", "Result"},
      builtinViewTypes{"Str"} {
    for (const auto& name : builtinPlainTypes) {
        registerKnownTypeArity(name, 0);
    }
    for (const auto& name : builtinOwnedTypes) {
        registerKnownTypeArity(name, 0);
    }
    for (const auto& name : builtinViewTypes) {
        registerKnownTypeArity(name, 0);
    }

    registerKnownTypeArity("Span", 1);
    registerKnownTypeArity("Array", 2);
    registerKnownTypeArity("Vec", 1);
    registerKnownTypeArity("Queue", 1);
    registerKnownTypeArity("Set", 1);
    registerKnownTypeArity("Anchor", 1);
    registerKnownTypeArity("Range", 1);
    registerKnownTypeArity("Maybe", 1);
    registerKnownTypeArity("Arena", 1);
    registerKnownTypeArity("Pool", 2);
    registerKnownTypeArity("Id", 1);
    registerKnownTypeArity("Map", 2);
    registerKnownTypeArity("Result", 2);
}

void TypeCatalog::registerKnownTypeArity(const std::string& name, size_t arity) {
    knownTypeArities[name] = arity;
}

std::optional<size_t> TypeCatalog::lookupKnownTypeArity(const std::string& name) const {
    const auto it = knownTypeArities.find(name);
    return it != knownTypeArities.end() ? std::optional<size_t>(it->second) : std::nullopt;
}

void TypeCatalog::registerShapeName(const std::string& name, std::optional<size_t> arity) {
    shapeNames.insert(name);
    viewShapeScopeParams.erase(name);
    if (arity.has_value()) {
        registerKnownTypeArity(name, *arity);
    }
}

void TypeCatalog::registerViewShapeName(const std::string& name, const std::string& scopeParamName) {
    shapeNames.insert(name);
    viewShapeScopeParams[name] = scopeParamName;
    registerKnownTypeArity(name, 0);
}

void TypeCatalog::registerChoiceName(const std::string& name, std::optional<size_t> arity) {
    choiceNames.insert(name);
    if (arity.has_value()) {
        registerKnownTypeArity(name, *arity);
    }

}

void TypeCatalog::registerNominalIdentity(const std::string& name, const std::string& identity) {
    if (!identity.empty()) {
        nominalIdentities[name] = identity;
    }
}

std::string TypeCatalog::nominalIdentityFor(const std::string& name) const {
    const auto it = nominalIdentities.find(name);
    return it != nominalIdentities.end() ? it->second : std::string{};
}

bool TypeCatalog::hasNamedType(const std::string& name) const {
    const std::string canonical = canonicalTypeName(name);
    return contains(builtinPlainTypes, canonical) || contains(builtinOwnedTypes, canonical) ||
           contains(builtinViewTypes, canonical) ||
           contains(shapeNames, canonical) || contains(choiceNames, canonical);
}

bool TypeCatalog::isBuiltinTypeName(const std::string& name) const {
    const std::string canonical = canonicalTypeName(name);
    return contains(builtinPlainTypes, canonical) || contains(builtinOwnedTypes, canonical) ||
           contains(builtinViewTypes, canonical);
}

ResolvedType TypeCatalog::resolveType(
    const TypeNode* node,
    const std::unordered_set<std::string>& localTypeParams,
    std::vector<Diagnostic>* diagnostics,
    const TargetSpec& target) const {
    if (!node) {
        return makeUnknownType();
    }

    if (node->isTuple) {
        ResolvedType tuple;
        tuple.name = "Tuple";
        tuple.viewKind = node->viewKind;
        tuple.viewScope = node->viewScope;
        tuple.category = node->viewKind.empty() ? TypeCategory::Plain : TypeCategory::View;
        bool hasOwnedElement = false;
        for (size_t i = 0; i < node->params.size(); ++i) {
            ResolvedType elementType = resolveType(node->params[i].get(), localTypeParams, diagnostics, target);
            const bool fieldSupported = node->viewKind.empty()
                ? isSupportedTupleField(elementType)
                : isPlainConcreteTupleField(elementType);
            if (!fieldSupported) {
                if (diagnostics) {
                    diagnostics->push_back(Diagnostic{
                        "semantic",
                        "Tuple fields must be concrete plain values or Anchor[T] with concrete plain T; views, Span, generic fields, and other owned types are not supported.",
                        node->params[i] ? node->params[i]->span : node->span});
                }
            }
            hasOwnedElement = elementType.isOwned() || hasOwnedElement;
            tuple.params.push_back(std::move(elementType));
        }
        if (node->viewKind.empty() && hasOwnedElement) {
            tuple.category = TypeCategory::Owned;
        }
        return tuple;
    }

    ResolvedType type;
    type.name = contains(localTypeParams, node->name) ? node->name : canonicalTypeName(node->name);
    if (!contains(localTypeParams, node->name)) {
        const auto identityIt = nominalIdentities.find(type.name);
        if (identityIt != nominalIdentities.end()) {
            type.nominalIdentity = identityIt->second;
        }
    }
    type.viewKind = node->viewKind;
    type.scopeName = node->scopeName;
    type.viewScope = node->viewScope;

    std::optional<size_t> expectedArity;
    const auto viewShapeIt = viewShapeScopeParams.find(type.name);
    const bool isViewShape = viewShapeIt != viewShapeScopeParams.end() && !contains(localTypeParams, node->name);
    bool viewShapeScopeArgument = false;

    if (contains(localTypeParams, node->name)) {
        type.category = node->viewKind.empty() ? TypeCategory::Owned : TypeCategory::View;
        type.isGeneric = true;
        expectedArity = 0;
    } else if (contains(builtinPlainTypes, type.name)) {
        type.category = node->viewKind.empty() ? TypeCategory::Plain : TypeCategory::View;
        expectedArity = lookupKnownTypeArity(type.name);
    } else if (contains(builtinViewTypes, type.name)) {
        type.category = TypeCategory::View;
        if (type.viewKind.empty()) {
            type.viewKind = "look";
        }
        expectedArity = lookupKnownTypeArity(type.name);
    } else if (contains(builtinOwnedTypes, type.name) || contains(shapeNames, type.name) || contains(choiceNames, type.name)) {
        type.category = node->viewKind.empty() ? TypeCategory::Owned : TypeCategory::View;
        expectedArity = lookupKnownTypeArity(type.name);
        if (isViewShape && node->params.size() == 1) {
            const TypeNode* scopeArg = node->params.front().get();
            if (scopeArg && scopeArg->viewKind.empty() && scopeArg->viewScope.empty() &&
                scopeArg->scopeName.empty() && scopeArg->params.empty()) {
                type.scopeName = scopeArg->name;
                viewShapeScopeArgument = true;
            }
        }
    } else {
        type = makeUnknownType(type.name);
        if (diagnostics) {
            diagnostics->push_back(Diagnostic{"semantic", "Unknown type: " + node->name, node->span});
        }
    }

    if (isViewShape && !viewShapeScopeArgument && diagnostics) {
        diagnostics->push_back(Diagnostic{
            "semantic",
            "View shape '" + node->name + "' requires a scope name like '" + node->name + "[" +
                viewShapeIt->second + "]'.",
            node->span});
    } else if (!isViewShape && expectedArity.has_value() && node->params.size() != *expectedArity && diagnostics) {
        const bool arenaTyped = type.name == "Arena" || type.name == "Id";
        diagnostics->push_back(Diagnostic{
            "semantic",
            type.name == "Pool"
                ? "`Pool` needs a payload type and a compile-time capacity, for example "
                  "`Pool[Node, 4]`; got " +
                      std::to_string(node->params.size()) + " type arguments."
                : arenaTyped
                ? "`" + type.name + "` needs a payload type, for example `" + type.name +
                      "[Node]`; got " + std::to_string(node->params.size()) +
                      " type arguments."
                : "Type '" + node->name + "' expects " + std::to_string(*expectedArity) +
                      (*expectedArity == 1 ? " type argument, got " : " type arguments, got ") +
                      std::to_string(node->params.size()) + ".",
            node->span});
    }

    if (!isViewShape && (type.name == "Array" || type.name == "Pool")) {
        for (const auto& paramNode : node->params) {
            if (paramNode && paramNode->isIntegerConst) {
                ResolvedType length;
                length.name = paramNode->integerConstValue;
                length.category = TypeCategory::Plain;
                type.params.push_back(std::move(length));
            } else {
                type.params.push_back(resolveType(paramNode.get(), localTypeParams, diagnostics, target));
            }
        }

        if (node->params.size() == 2) {
            const TypeNode* lengthNode = node->params[1].get();
            const auto length = lengthNode && lengthNode->isIntegerConst
                ? parseFixedArrayLength(lengthNode->integerConstValue)
                : std::nullopt;
            if (!length.has_value() || *length == 0) {
                if (diagnostics) {
                    diagnostics->push_back(Diagnostic{
                        "semantic",
                        type.name == "Pool"
                            ? "Pool capacity must be a positive integer literal; "
                              "zero-capacity pools are not supported. Hint: write "
                              "`Pool[Node, 4]` with the slot count as a literal."
                            : "Fixed Array length must be a positive integer literal; zero-length arrays are not supported.",
                        lengthNode ? lengthNode->span : node->span});
                }
                type.category = TypeCategory::Unknown;
            } else {
                type.params[1].name = std::to_string(*length);
            }
            const ResolvedType& elementType = type.params.front();
            // Pool payloads follow the Arena payload rule (validated
            // in sema), not the fixed-Array element slice.
            if (type.name == "Pool") {
                // Capacity is part of the type; nothing else to check
                // here. Inline byte size is a lowering concern and
                // Pool lowering is staged by name at admission.
            } else if (!isSupportedCollectionElementType(elementType)) {
                if (diagnostics) {
                    diagnostics->push_back(Diagnostic{
                        "semantic",
                        "Only fixed Array[Int32, N], Array[UInt8, N] and Array[Id[T], N] are supported; array element type '" +
                            elementType.describe() + "' is out of scope.",
                        node->params[0] ? node->params[0]->span : node->span});
                }
                type.category = TypeCategory::Unknown;
            } else if (length.has_value() && *length > 0 &&
                       !fixedArrayByteSize(
                            *length,
                            elementType.name == "UInt8" ? 1
                            : elementType.name == "Id"  ? 24
                                                        : 4,
                            target)
                            .has_value()) {
                if (diagnostics) {
                    diagnostics->push_back(Diagnostic{
                        "semantic",
                        "Fixed Array byte size overflows the target size limit.",
                        lengthNode ? lengthNode->span : node->span});
                }
                type.category = TypeCategory::Unknown;
            }
        }
    } else if (!isViewShape) {
        for (size_t i = 0; i < node->params.size(); ++i) {
            ResolvedType paramType = resolveType(node->params[i].get(), localTypeParams, diagnostics, target);
            if (containsOwnedTupleValue(paramType) && diagnostics) {
                diagnostics->push_back(Diagnostic{
                    "semantic",
                    "Tuples with owned fields are supported only as direct tuple values; embedding them in another type is not supported.",
                    node->params[i] ? node->params[i]->span : node->span});
            }
            type.params.push_back(std::move(paramType));
        }
    }

    if (type.name == "Range" && type.params.size() == 1) {
        const ResolvedType& elementType = type.params.front();
        if (!isSupportedRangeElementType(elementType)) {
            if (diagnostics) {
                diagnostics->push_back(Diagnostic{
                    "semantic",
                    "Only Range[Int8], Range[Int16], Range[Int32], Range[Int64], Range[Int128], Range[UInt8], Range[UInt16], Range[UInt32], Range[UInt64], Range[UInt128], Range[USize], and Range[Char] are supported.",
                    node->span});
            }
            type.category = TypeCategory::Unknown;
        }
    }

    const auto containsBorrowedPayload = [](const auto& self, const ResolvedType& candidate) -> bool {
        // A named-scope aggregate (for example `Name[s]`) carries a statically
        // checked scope, not an untracked `Str`/view payload. Preserve its
        // validated use in generic shapes while rejecting raw borrowed views.
        if (candidate.isView() || candidate.name == "Span" || !candidate.viewScope.empty()) {
            return true;
        }
        return std::any_of(candidate.params.begin(), candidate.params.end(), [&](const ResolvedType& param) {
            return self(self, param);
        });
    };
    const bool trackedMaybeStr = type.name == "Maybe" && type.params.size() == 1 &&
        type.params.front().name == "Str" && type.params.front().isView() &&
        type.params.front().viewKind == "look" && type.params.front().params.empty() &&
        type.params.front().scopeName.empty() && type.params.front().viewScope.empty();
    // Arena final: `Result[ref T, ArenaError]` / `Result[ref mut T,
    // ArenaError]` is the one tracked borrowed payload besides
    // Maybe[Str]; it is the try_get/try_get_mut result and its borrow
    // provenance is checked like a plain ref. Arena[T]/Id[T] payloads
    // are validated by sema with the arena tutor diagnostic instead of
    // this generic one.
    const bool trackedArenaResult = type.name == "Result" && type.params.size() == 2 &&
        type.params.front().isView() && type.params.front().viewScope.empty() &&
        type.params[1].name == "ArenaError" && type.params[1].params.empty() &&
        type.params[1].viewKind.empty();
    const bool arenaTyped = type.name == "Arena" || type.name == "Pool" || type.name == "Id";
    if (!trackedMaybeStr && !trackedArenaResult && !arenaTyped &&
        std::any_of(type.params.begin(), type.params.end(), [&](const ResolvedType& param) {
            return containsBorrowedPayload(containsBorrowedPayload, param);
        })) {
        if (diagnostics) {
            diagnostics->push_back(Diagnostic{
                "semantic",
                "Type `" + type.describe() + "` cannot store a borrowed view inside its payload. Hint: use `String` for owned text, or keep `Str` as a local view and pass it directly.",
                node->span});
        }
        type.category = TypeCategory::Unknown;
    }

    const auto containsOwnedString = [](const auto& self, const ResolvedType& candidate) -> bool {
        if (candidate.name == "String" && candidate.isOwned()) {
            return true;
        }
        return std::any_of(candidate.params.begin(), candidate.params.end(), [&](const ResolvedType& param) {
            return self(self, param);
        });
    };
    const bool containerNeedsElementDrop = type.name == "Vec" || type.name == "Map" || type.name == "Set" || type.name == "Queue";
    if (containerNeedsElementDrop && std::any_of(type.params.begin(), type.params.end(), [&](const ResolvedType& param) {
            return containsOwnedString(containsOwnedString, param);
        })) {
        if (diagnostics) {
            diagnostics->push_back(Diagnostic{
                "semantic",
                "Type `" + type.describe() + "` cannot contain owned `String` values because cleanup of owned elements is not implemented yet. Hint: store `String` directly in a shape or choice, or keep each owner as a separate local.",
                node->span});
        }
        type.category = TypeCategory::Unknown;
    }

    // Vec/Span slice boundary: plain scalar or Id[T] elements (Bool, Char,
    // every integer width, USize, Float32, Float64) lower end to
    // end in both backends and need no per-element drop glue. Any
    // other element type (owned, borrowed, generic, Float128, or
    // an aggregate) is staged by name in check instead of passing
    // check and failing or leaking in a backend.
    if ((type.name == "Vec" || type.name == "Span") && type.params.size() == 1 &&
        type.category != TypeCategory::Unknown) {
        const ResolvedType& elementType = type.params.front();
        if (!isSupportedSequenceElementType(elementType)) {
            if (diagnostics) {
                diagnostics->push_back(Diagnostic{
                    "semantic",
                    "Only " + type.name +
                        " over a plain scalar or Id[T] element (Bool, Char, an integer width, "
                        "USize, Float32 or Float64) is supported today; " +
                        type.name + " element type '" + elementType.describe() +
                        "' is staged. Hint: use a plain scalar or Id[T] element, or a shape with "
                        "named fields for other data.",
                    node->params.empty() || !node->params.front() ? node->span
                                                                  : node->params.front()->span});
            }
            type.category = TypeCategory::Unknown;
        }
    }

    // Set/Map/Queue have no storage representation or lowering in
    // any backend yet. Rejecting the type itself in check keeps a
    // signature or field from passing check, failing the default
    // admission, and silently lowering as a bare pointer on the
    // legacy path.
    if ((type.name == "Set" || type.name == "Map" || type.name == "Queue") &&
        type.category != TypeCategory::Unknown) {
        if (diagnostics) {
            diagnostics->push_back(Diagnostic{
                "semantic",
                "Type `" + type.describe() + "` is staged: " + type.name +
                    " has no native lowering yet. Hint: use vec[...] with plain "
                    "scalar elements for an owned sequence today.",
                node->span});
        }
        type.category = TypeCategory::Unknown;
    }

    return type;
}

} // namespace claw::frontend
