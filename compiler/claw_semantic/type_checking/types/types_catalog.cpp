#include "claw_semantic/type_checking/types/types_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <utility>

namespace claw::frontend {

using namespace types_detail;

TypeCatalog::TypeCatalog()
    : builtinPlainTypes{
          "Bool", "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
          "UInt8", "UInt16", "UInt32", "UInt64", "UInt128",
          "Float32", "Float64", "Float128", "USize", "Unit", "Tuple", "Range", "Array",
          "Id", "ArenaError", "CStrError"},
      builtinOwnedTypes{
          "String", "Span", "OwnedCStr", "Vec", "Map", "Queue",
          "Set", "Arena", "Pool", "Anchor", "Addr",
          "RawPtr", "RawMut", "Fn", "Maybe", "Result"},
      // `CStr` is a borrowed view like `Str`: the `raw CStr`
      // payload of `as_c_str()` points into the source text and
      // is never owned or freed by Cat.
      builtinViewTypes{"Str", "CStr"} {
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

    // One root, one diagnostic (integration batch 28): the same invalid
    // spelled type is resolved once per spelling site -- an
    // annotation plus `Map[Str, Int32].default()` is one
    // mistake, not two identical CAT0114s. Identical message
    // and code already reported in this analysis is not
    // repeated; the type still resolves Unknown either way.
    const auto pushDiagnosticOnce = [diagnostics](Diagnostic diagnostic) {
        if (!diagnostics) return;
        for (const auto& existing : *diagnostics) {
            if (existing.message == diagnostic.message &&
                existing.code == diagnostic.code) {
                return;
            }
        }
        diagnostics->push_back(std::move(diagnostic));
    };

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
                    pushDiagnosticOnce(Diagnostic{
                        "semantic",
                        "Tuple fields must be concrete plain values, Anchor[T] with concrete plain T, or an owned `fn(A) -> R` closure; views, Span, generic fields, and other owned types are not supported. Hint: keep an owned value in a shape field or a Vec element, or capture it in a `move` closure stored in the tuple.",
                        node->params[i] ? node->params[i]->span : node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0111"});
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

    if (node->isFnType) {
        // Function type `fn(A, B) -> R`: params are the parameter
        // types with the return type last. An annotated fn value is
        // owned (a move closure or a plain function value); a
        // borrow-capture closure carries View category from sema so
        // escape checks can tell it apart.
        ResolvedType fn;
        fn.name = "Fn";
        fn.viewKind = node->viewKind;
        fn.viewScope = node->viewScope;
        fn.category = node->viewKind.empty() ? TypeCategory::Owned : TypeCategory::View;
        for (const auto& paramNode : node->params) {
            fn.params.push_back(resolveType(paramNode.get(), localTypeParams, diagnostics, target));
        }
        fn.params.push_back(resolveType(node->fnReturnType.get(), localTypeParams, diagnostics, target));
        return fn;
    }

    // `Fn` and `Tuple` are internal names for the `fn(A) -> R`
    // and `(A, B)` type forms above, not types a program can
    // spell: a bare `Fn`/`Tuple` (any casing, with or without
    // bracket arguments) is rejected by name instead of
    // resolving as an arity-0 builtin. A generic parameter that
    // happens to carry the name still shadows it.
    if (!contains(localTypeParams, node->name)) {
        std::string folded = node->name;
        for (char& character : folded) {
            if (character >= 'A' && character <= 'Z') {
                character = static_cast<char>(character - 'A' + 'a');
            }
        }
        const std::string canonical =
            folded == "fn" ? "Fn" : folded == "tuple" ? "Tuple" : "";
        if (!canonical.empty()) {
            if (diagnostics) {
                pushDiagnosticOnce(Diagnostic{
                    "semantic",
                    canonical == "Fn"
                        ? "`Fn` is not a type you can write: a function "
                          "value type spells its signature, for example "
                          "`fn(Int32) -> Int32`. Hint: replace `Fn` with "
                          "the `fn(...) -> ...` form."
                        : "`Tuple` is not a type you can write: a tuple "
                          "type spells its elements, for example "
                          "`(Int32, Str)`. Hint: replace `Tuple` with "
                          "the `(A, B)` form.",
                    node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0111"});
            }
            return makeUnknownType(canonical);
        }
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
            type.viewKind = "ref";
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
            // Name the likely fix: a lowercase spelling is a case
            // mistake, a lone capital is usually a type parameter
            // named where it is not in scope (a local annotation
            // inside a generic function), and anything else is a
            // spelling or a missing import of a shared type.
            std::string hint;
            if (!node->name.empty() && node->name.front() >= 'a' &&
                node->name.front() <= 'z') {
                hint = " Hint: a type you declare is PascalCase, for "
                       "example `Point`; only builtin types may be "
                       "written in any casing, for example `int32` "
                       "or `vec[int32]`. Check the spelling and case.";
            } else if (node->name.size() == 1) {
                hint = " Hint: if '" + node->name +
                       "' is a type parameter, it cannot be named in "
                       "a local annotation yet; omit the annotation "
                       "and let the type be inferred, or use a "
                       "concrete type here.";
            } else {
                hint = " Hint: check the spelling and case; a type "
                       "from another module must be `share`d there "
                       "and imported by name, for example "
                       "`import src.api.{ " + node->name + " }`.";
            }
            pushDiagnosticOnce(Diagnostic{
                "semantic", "Unknown type: " + node->name + hint, node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0102"});
        }
    }

    if (isViewShape && !viewShapeScopeArgument && diagnostics) {
        pushDiagnosticOnce(Diagnostic{
            "semantic",
            "View shape '" + node->name + "' requires a scope name like '" + node->name + "[" +
                viewShapeIt->second + "]'.",
            node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0111"});
    } else if (!isViewShape && expectedArity.has_value() && node->params.size() != *expectedArity && diagnostics) {
        const bool arenaTyped = type.name == "Arena" || type.name == "Id";
        pushDiagnosticOnce(Diagnostic{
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
            node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0111"});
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
                    pushDiagnosticOnce(Diagnostic{
                        "semantic",
                        type.name == "Pool"
                            ? "Pool capacity must be a positive integer literal; "
                              "zero-capacity pools are not supported. Hint: write "
                              "`Pool[Node, 4]` with the capacity as a literal."
                            : "Fixed Array length must be a positive integer literal; zero-length arrays are not supported.",
                        lengthNode ? lengthNode->span : node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0107"});
                }
                type.category = TypeCategory::Unknown;
            } else {
                type.params[1].name = std::to_string(*length);
            }
            const ResolvedType& elementType = type.params.front();
            // Pool payloads follow the Arena payload rule (validated
            // in sema). Array[T, N] element T is unrestricted
            // (ratified design decision, 2026-12-19, PRD section 22 point 5), including
            // drop types; an Array of owned elements is itself
            // owned so drop scheduling walks it (reverse order is
            // the lowering contract; general element drop glue is
            // staged by name at admission). Borrowed elements are
            // rejected by the borrowed-payload rule below and
            // Float128 by the staged-element rule below.
            if (type.name == "Array" && type.viewKind.empty() &&
                elementType.isOwned()) {
                type.category = TypeCategory::Owned;
            }
            if (type.name == "Pool") {
                // Capacity is part of the type; nothing else to check
                // here. Inline byte size is a lowering concern;
                // admission caps the inline size by name.
            } else if (length.has_value() && *length > 0) {
                // Array[T, N] stores N element slots inline for
                // every T (PRD section 22 point 5), so the byte
                // size guard uses T's real layout stride from
                // types_layout, not a hardcoded scalar size. The
                // catalog has no declaration table, so this layer
                // resolves builtin and nested Array/Pool/Tuple
                // elements against an empty analysis; shape,
                // choice and Maybe/Result elements resolve in
                // semantic validation, which re-checks every
                // spelled Array against the full analysis.
                const AnalysisResult emptyAnalysis;
                const auto stride = fixedArrayElementStrideBytes(
                    elementType, emptyAnalysis, target);
                if (stride.has_value() &&
                    !fixedArrayByteSize(*length, *stride, target).has_value()) {
                    if (diagnostics) {
                        pushDiagnosticOnce(Diagnostic{
                            "semantic",
                            fixedArrayOverflowDiagnostic(type, *length, *stride),
                            lengthNode ? lengthNode->span : node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0107"});
                    }
                    type.category = TypeCategory::Unknown;
                }
            }
        }
    } else if (!isViewShape) {
        for (size_t i = 0; i < node->params.size(); ++i) {
            ResolvedType paramType = resolveType(node->params[i].get(), localTypeParams, diagnostics, target);
            if (containsOwnedTupleValue(paramType) && diagnostics) {
                pushDiagnosticOnce(Diagnostic{
                    "semantic",
                    "Tuples with owned fields are supported only as direct tuple values; embedding them in another type is not supported.",
                    node->params[i] ? node->params[i]->span : node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0113"});
            }
            type.params.push_back(std::move(paramType));
        }
    }

    if (type.name == "Range" && type.params.size() == 1) {
        const ResolvedType& elementType = type.params.front();
        if (!isSupportedRangeElementType(elementType)) {
            if (diagnostics) {
                pushDiagnosticOnce(Diagnostic{
                    "semantic",
                    "Only Range[Int8], Range[Int16], Range[Int32], Range[Int64], Range[Int128], Range[UInt8], Range[UInt16], Range[UInt32], Range[UInt64], Range[UInt128], Range[USize], and Range[Char] are supported.",
                    node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0111"});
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
        if (candidate.name == "Fn") {
            // A closure signature is not stored storage: the
            // stored value is the owned fat pointer and a
            // `ref` parameter/result is a view passed at call
            // time (the typeContainsBorrowedStorage rule), so
            // `Vec[fn() -> ref mut Pool[T, N]]` spelled in an
            // annotation is the same type the inferred literal
            // already produced. A borrow-capture closure type
            // is a view Fn, caught above.
            return false;
        }
        return std::any_of(candidate.params.begin(), candidate.params.end(), [&](const ResolvedType& param) {
            return self(self, param);
        });
    };
    // Maybe[ref T] / Maybe[ref mut T] is a tracked borrow
    // carrier: Maybe[ref Str] from a Str range view,
    // Maybe[ref V] from Map.get (ratified design decision, 2026-12-24), and
    // Maybe[ref mut V] from Map.get_mut (2026-12-26) all root
    // the payload borrow in the owner the value came from; it
    // is not stored payload, so the type may be spelled in a
    // binding or a return type and provenance is checked like
    // a plain view.
    const bool trackedMaybeStr = type.name == "Maybe" && type.params.size() == 1 &&
        type.params.front().isView() &&
        (type.params.front().viewKind == "ref" ||
         type.params.front().viewKind == "ref mut") &&
        type.params.front().scopeName.empty() && type.params.front().viewScope.empty();
    // Maybe[Span[T]] is the try_span result (PRD section 22 point
    // 4): the span inside is a tracked borrow rooted in the source
    // collection, exactly like Maybe[Str]; it is not stored payload.
    const bool trackedMaybeSpan = type.name == "Maybe" && type.params.size() == 1 &&
        type.params.front().name == "Span" && !type.params.front().isView() &&
        type.params.front().params.size() == 1 &&
        type.params.front().viewKind.empty() &&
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
    if (!trackedMaybeStr && !trackedMaybeSpan && !trackedArenaResult && !arenaTyped &&
        std::any_of(type.params.begin(), type.params.end(), [&](const ResolvedType& param) {
            return containsBorrowedPayload(containsBorrowedPayload, param);
        })) {
        if (diagnostics) {
            pushDiagnosticOnce(Diagnostic{
                "semantic",
                "Type `" + type.describeDiagnostic() + "` cannot store a borrowed view inside its payload. Hint: use `String` for owned text, or keep `Str` as a local view and pass it directly.",
                node->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0114"});
        }
        type.category = TypeCategory::Unknown;
    }

    // Collection elements are unrestricted (ratified design decision, 2026-12-19,
    // PRD section 22 point 5): Array[T, N], Vec[T], Span[T],
    // Set[T], Map[K, V] and Arena[T] admit owned/drop elements,
    // dropped per element in reverse order. The one element type
    // still staged everywhere is Float128 (v0.4 lowering); naming
    // it here keeps check from passing a type no backend can
    // materialize. Borrowed elements (Str, Span, ref views) stay
    // rejected by the borrowed-payload rule above: a collection
    // owns its elements, it does not borrow them.
    const auto containsFloat128 = [](const auto& self, const ResolvedType& candidate) -> bool {
        if (candidate.name == "Float128" && candidate.params.empty()) {
            return true;
        }
        return std::any_of(candidate.params.begin(), candidate.params.end(), [&](const ResolvedType& param) {
            return self(self, param);
        });
    };
    const bool collectionType = type.name == "Array" || type.name == "Vec" ||
        type.name == "Span" || type.name == "Set" || type.name == "Map" ||
        type.name == "Queue";
    if (collectionType && type.category != TypeCategory::Unknown &&
        std::any_of(type.params.begin(), type.params.end(), [&](const ResolvedType& param) {
            return containsFloat128(containsFloat128, param);
        })) {
        if (diagnostics) {
            pushDiagnosticOnce(Diagnostic{
                "semantic",
                type.name + " element type 'Float128' is staged: Float128 is "
                "planned for v0.4 and cannot be stored in a collection yet. "
                "Hint: use Float64 elements today.",
                node->params.empty() || !node->params.front() ? node->span
                                                              : node->params.front()->span, {}, DiagnosticSeverity::Error, {}, {}, "CAT0113"});
        }
        type.category = TypeCategory::Unknown;
    }

    // Unit is a storable value (PRD section 22 point 12) and a
    // collection element (point 5): Array[Unit, N], Vec[Unit],
    // Span[Unit], Queue[Unit] and a Map value of Unit are all
    // admitted. A Set element or Map key of Unit is rejected by
    // the Hash/Equal key gate at construction/use instead,
    // because Unit implements neither contract.

    // Set[T]/Map[K, V]/Queue[T] are frontend-tracked (type,
    // element rules, methods, literals, scan, HIR/MIR/LIR tags)
    // with no storage representation or native lowering yet;
    // backend admission rejects them by name. `check` admits
    // the types themselves so the frontend surface is fully
    // checked before that boundary.
    return type;
}

} // namespace claw::frontend
