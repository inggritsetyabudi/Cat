#include "claw_semantic/type_checking/sema/sema_internal.h"
#include "claw_semantic/type_checking/builtin_methods.h"
#include "claw_semantic/type_checking/choice_utils.h"
#include "claw_semantic/type_checking/numeric_literals.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/builtin_type_names.h"

#include <algorithm>
#include <cstddef>
#include <unordered_set>

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;

namespace {

// Full spelling of a parsed `as` cast target for diagnostics, so a
// rejected `value as ref Int64` names what was written instead of
// the bare type name the parser used to keep.
std::string castTargetSpelling(const TypeNode& target) {
    std::string text;
    if (!target.viewKind.empty()) {
        text += target.viewKind;
        if (!target.viewScope.empty()) {
            text += "[" + target.viewScope + "]";
        }
        text += " ";
    }
    if (target.isRawForeign) {
        text += "raw ";
    }
    if (target.isTuple) {
        text += "(";
        for (size_t i = 0; i < target.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += castTargetSpelling(*target.params[i]);
        }
        return text + ")";
    }
    if (target.isFnType) {
        text += "fn(";
        for (size_t i = 0; i < target.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += castTargetSpelling(*target.params[i]);
        }
        text += ")";
        if (target.fnReturnType) {
            text += " -> " + castTargetSpelling(*target.fnReturnType);
        }
        return text;
    }
    text += target.name;
    if (!target.params.empty()) {
        text += "[";
        for (size_t i = 0; i < target.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += castTargetSpelling(*target.params[i]);
        }
        text += "]";
    }
    return text;
}

} // namespace

ResolvedType SemanticAnalyzer::analyzeExpr(
    Expr* expr,
    const ResolvedType* expectedType,
    bool allowNegativeIntegerMagnitude,
    bool valueRequired,
    SourceSpan negatedSpan) {
    // An unknown parameter (notably the intentionally dynamic `print`/`println`
    // prelude parameter) is not a contextual type. Passing it into branch
    // analysis makes an otherwise inferable inline if/pick collapse to Unknown,
    // which later lowers as a void runtime argument. Preserve normal inference
    // whenever the caller has no concrete expected type.
    if (expectedType && expectedType->isUnknown()) {
        // One exception: an expected choice type that was itself
        // rejected (for example `W[Span[Int32]]`, CAT0114 at the
        // annotation) still identifies its cases, so constructing
        // one here is not a second undefined-name cascade. The
        // ident/call paths below suppress that cascade; every
        // other expression keeps normal inference.
        const IdentExpr* caseIdent = dynamic_cast<IdentExpr*>(expr);
        if (!caseIdent) {
            if (const auto* call = dynamic_cast<CallExpr*>(expr)) {
                caseIdent = dynamic_cast<IdentExpr*>(call->callee.get());
            }
        }
        const ChoiceInfo* expectedChoice =
            caseIdent ? lookupChoiceForType(*expectedType) : nullptr;
        // A collection literal under a rejected element type
        // (`Vec[W[Span[Int32]]]`) likewise keeps its expected
        // type so each element case reaches the suppression
        // above instead of cascading as a bare case.
        const bool collectionLiteral =
            dynamic_cast<ArrayExpr*>(expr) &&
            (expectedType->name == "Vec" ||
             expectedType->name == "Array" ||
             expectedType->name == "Set" ||
             expectedType->name == "Map" ||
             expectedType->name == "Queue");
        if (!collectionLiteral &&
            (!expectedChoice ||
             !expectedChoice->variants.contains(caseIdent->name))) {
            expectedType = nullptr;
        }
    }
    // A registered branch tail / generic argument holding a
    // bare case defers until its sibling branches or generic
    // binding determine the expected type (see
    // registerDeferredBareCase); the frame resolves it once.
    if (tryDeferBareCaseExpr(expr, expectedType, valueRequired)) {
        return makeUnknownType();
    }
    ResolvedType type = makeUnknownType();

    if (dynamic_cast<BoolExpr*>(expr)) {
        type = makePlainType("Bool");
    } else if (dynamic_cast<CharExpr*>(expr)) {
        type = makePlainType("Char");
    } else if (auto* intExpr = dynamic_cast<IntExpr*>(expr)) {
        const auto literal = parseIntegerLiteralText(intExpr->value);
        if (!literal.valid) {
            reportError(intExpr, "Malformed integer literal '" + intExpr->value + "'.", "CAT0107");
        } else {
            const auto fitsTarget = [&](const std::string& targetName) {
                return allowNegativeIntegerMagnitude
                    ? integerLiteralFitsNegatedTarget(literal.magnitude, targetName, target)
                    : integerLiteralFitsTarget(literal.magnitude, targetName, target);
            };
            if (!literal.suffix.empty()) {
                const auto suffixType = resolveNumericLiteralSuffixType(literal.suffix);
                if (!suffixType.has_value()) {
                    reportError(intExpr, "Unknown numeric literal suffix: " + literal.suffix, "CAT0107");
                } else {
                    type = *suffixType;
                    if (!fitsTarget(type.name)) {
                        reportError(
                            spanOr(negatedSpan, intExpr->span),
                            "Integer literal '" +
                                std::string(allowNegativeIntegerMagnitude ? "-" : "") +
                                displayIntegerMagnitude(literal) + "' does not fit target type " + type.name + "." +
                                integerRangeHint(type.name), "CAT0107");
                    }
                }
            } else if (shouldUseExpectedIntegerType(expectedType) || shouldUseExpectedFloatType(expectedType)) {
                type = *expectedType;
                if (!fitsTarget(type.name)) {
                    const std::string detail = shouldUseExpectedFloatType(expectedType)
                        ? "does not fit exactly in target type "
                        : "does not fit target type ";
                    reportError(
                        spanOr(negatedSpan, intExpr->span),
                        "Integer literal '" +
                            std::string(allowNegativeIntegerMagnitude ? "-" : "") +
                            displayIntegerMagnitude(literal) + "' " + detail + type.name + "." +
                            integerRangeHint(type.name), "CAT0107");
                }
            } else {
                type = makeIntegerLiteralType();
            }
        }
    } else if (auto* floatExpr = dynamic_cast<FloatExpr*>(expr)) {
        const auto literal = splitNumericLiteralText(floatExpr->value);
        if (!isValidFloatLiteralText(floatExpr->value)) {
            reportError(floatExpr, "Malformed float literal '" + floatExpr->value + "'.", "CAT0107");
        } else if (!literal.suffix.empty()) {
            const auto suffixType = resolveNumericLiteralSuffixType(literal.suffix);
            if (!suffixType.has_value()) {
                reportError(floatExpr, "Unknown numeric literal suffix: " + literal.suffix, "CAT0107");
            } else if (!isFloatTypeName(suffixType->name)) {
                reportError(floatExpr, "Float literal suffix must be Float32 or Float64, got " + literal.suffix + ".", "CAT0107");
                type = *suffixType;
            } else {
                type = *suffixType;
                if (!floatLiteralFitsTarget(literal.magnitude, type.name)) {
                    reportError(floatExpr, "Float literal '" + literal.magnitude + "' does not fit target type " + type.name + ".", "CAT0107");
                }
            }
        } else if (shouldUseExpectedFloatType(expectedType)) {
            type = *expectedType;
            if (!floatLiteralFitsTarget(literal.magnitude, type.name)) {
                reportError(floatExpr, "Float literal '" + literal.magnitude + "' does not fit target type " + type.name + ".", "CAT0107");
            }
        } else {
            type = makeFloatLiteralType();
        }
    } else if (dynamic_cast<StringExpr*>(expr)) {
        type = makeStrViewType();
    } else if (auto* closureExpr = dynamic_cast<ClosureExpr*>(expr)) {
        type = analyzeClosureExpr(closureExpr, expectedType);
    } else if (auto* fstringExpr = dynamic_cast<FStringExpr*>(expr)) {
        type = analyzeFStringExpr(fstringExpr);
    } else if (auto* tupleExpr = dynamic_cast<TupleExpr*>(expr)) {
        if (tupleExpr->elements.empty()) {
            type = makePlainType("Unit");
        } else {
            ResolvedType tupleType;
            tupleType.name = "Tuple";
            tupleType.category = TypeCategory::Plain;
            const bool expectedTuple = expectedType && expectedType->name == "Tuple" && expectedType->viewKind.empty();
            const bool expectedArityMatches = expectedTuple && expectedType->params.size() == tupleExpr->elements.size();
            if (expectedTuple && !expectedArityMatches) {
                reportError(
                    tupleExpr,
                    "Tuple literal has " + std::to_string(tupleExpr->elements.size()) +
                        (tupleExpr->elements.size() == 1 ? " element, but the expected tuple type has " : " elements, but the expected tuple type has ") +
                        std::to_string(expectedType->params.size()) + ".", "CAT0101");
            }

            bool hasUnsupportedElement = false;
            bool hasOwnedElement = false;
            for (size_t i = 0; i < tupleExpr->elements.size(); ++i) {
                const ResolvedType* expectedElement = expectedArityMatches ? &expectedType->params[i] : nullptr;
                ResolvedType elementType = analyzeExpr(tupleExpr->elements[i].get(), expectedElement);
                if (isNumericLiteralType(elementType)) {
                    if (isIntegerLiteralType(elementType)) {
                        validateInferredIntegerLiteral(tupleExpr->elements[i].get(), "Int32");
                    }
                    elementType = normalizeInferredLiteralType(elementType);
                    analysisResult.exprTypes[tupleExpr->elements[i].get()] = elementType;
                }
                if (!isSupportedTupleDestructuringField(elementType)) {
                    reportError(
                        tupleExpr->elements[i].get(),
                        "Tuple fields must be concrete plain values or Anchor[T] with concrete plain T; views, Span, generic fields, and other owned types are not supported.", "CAT0111");
                    hasUnsupportedElement = true;
                }
                hasOwnedElement = elementType.isOwned() || hasOwnedElement;
                tupleType.params.push_back(std::move(elementType));
            }
            if (hasUnsupportedElement || hasOwnedElement) {
                tupleType.category = TypeCategory::Owned;
            }
            type = std::move(tupleType);
        }
    } else if (auto* arrayExpr = dynamic_cast<ArrayExpr*>(expr)) {
        if (arrayExpr->isSet || arrayExpr->isMap) {
            // `set(...)` / `map{k: v}` literals (Setya,
            // 2026-12-24): insertion-ordered; a duplicate set
            // element keeps the first (the incoming value is
            // dropped once), a duplicate map key replaces the
            // value at its first position (the incoming key is
            // dropped once). Elements/keys/values are owned
            // values evaluated left to right; the key type must
            // implement `Hash` + `Equal`.
            const bool isMap = arrayExpr->isMap;
            const std::string collectionName = isMap ? "Map" : "Set";
            const bool expectedCollection = expectedType &&
                expectedType->name == collectionName &&
                expectedType->params.size() == (isMap ? 2u : 1u) &&
                expectedType->viewKind.empty();
            if (arrayExpr->elements.empty() && !expectedCollection) {
                reportError(
                    arrayExpr,
                    "Empty `" + std::string(isMap ? "map{}" : "set()") +
                        "` needs a type from context. Hint: annotate "
                        "it, for example `val values: " +
                        std::string(isMap ? "Map[Int32, Int32] = map{}"
                                          : "Set[Int32] = set()") +
                        "`, pass it where a " + collectionName +
                        " parameter or return type is expected, or "
                        "construct the empty collection with `" +
                        std::string(isMap ? "Map[K, V].default()"
                                          : "Set[T].default()") +
                        "`.",
                    "CAT0117");
            }
            std::vector<ResolvedType> elementTypes;
            elementTypes.reserve(arrayExpr->elements.size());
            for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
                const ResolvedType* expectedElement = nullptr;
                if (expectedCollection) {
                    expectedElement = &expectedType->params[isMap && i % 2 == 1 ? 1 : 0];
                } else {
                    // No expected element type: a bare-case
                    // element defers to its sibling elements in
                    // the same position pool (map keys and
                    // values determine separately).
                    registerDeferredBareCase(
                        arrayExpr->elements[i].get(), i);
                }
                elementTypes.push_back(
                    analyzeExpr(arrayExpr->elements[i].get(), expectedElement));
                if (expectedCollection) {
                    reportBorrowClosureStore(
                        arrayExpr->elements[i].get(), elementTypes.back(),
                        isMap ? (i % 2 == 1 ? "as a Map value"
                                            : "as a Map key")
                              : "in a Set literal");
                }
            }
            if (!expectedCollection) {
                const auto resolvePool = [&](bool valuePosition) {
                    std::vector<Expr*> pool;
                    std::vector<ResolvedType> poolTypes;
                    for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
                        if (isMap && (i % 2 == 1) != valuePosition) {
                            continue;
                        }
                        pool.push_back(arrayExpr->elements[i].get());
                        poolTypes.push_back(elementTypes[i]);
                    }
                    resolveDeferredBranchTails(pool, poolTypes,
                                               "collection");
                    size_t at = 0;
                    for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
                        if (isMap && (i % 2 == 1) != valuePosition) {
                            continue;
                        }
                        elementTypes[i] = poolTypes[at++];
                    }
                };
                resolvePool(false);
                if (isMap) {
                    resolvePool(true);
                }
            }
            // One key type (and, for a map, one value type):
            // from context when given, else inferred from the
            // first concrete element in each position, exactly
            // like the vec literal.
            const auto inferPosition = [&](bool valuePosition) {
                if (expectedCollection) {
                    return expectedType->params[valuePosition ? 1 : 0];
                }
                ResolvedType inferred = makeUnknownType();
                for (size_t i = 0; i < elementTypes.size(); ++i) {
                    if (isMap && (i % 2 == 1) != valuePosition) {
                        continue;
                    }
                    const ResolvedType& candidate = elementTypes[i];
                    if (isIntegerLiteralType(candidate)) {
                        // Tentative Int32: a later concrete
                        // element type still wins and the literal
                        // adapts to it, but `set(1, "two")` is an
                        // element mismatch, not a String set with
                        // an ill-fitting literal.
                        continue;
                    }
                    if (candidate.isUnknown() ||
                        candidate.name == "Float128" ||
                        (candidate.name != "FloatLiteral" &&
                         typeContainsBorrowedStorage(candidate))) {
                        continue; // reported per element below
                    }
                    const ResolvedType normalized =
                        candidate.name == "FloatLiteral"
                            ? makePlainType("Float64")
                            : candidate;
                    if (inferred.isUnknown()) {
                        inferred = normalized;
                    }
                }
                return inferred.isUnknown() ? makePlainType("Int32")
                                            : inferred;
            };
            const ResolvedType keyType = inferPosition(false);
            const ResolvedType valueType =
                isMap ? inferPosition(true) : keyType;
            for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
                const bool valuePosition = isMap && i % 2 == 1;
                const ResolvedType& targetType =
                    valuePosition ? valueType : keyType;
                const std::string role = isMap
                    ? (valuePosition ? "Map literal values"
                                     : "Map literal keys")
                    : "Set literal elements";
                ResolvedType& actualType = elementTypes[i];
                if (!expectedCollection &&
                    actualType.name == "Float128") {
                    reportError(
                        arrayExpr->elements[i].get(),
                        collectionName +
                            " element type 'Float128' is staged: "
                            "Float128 is planned for v0.4. Hint: use "
                            "Float64 elements today.",
                        "CAT0113");
                    continue;
                }
                if (!expectedCollection &&
                    actualType.name != "FloatLiteral" &&
                    !actualType.isUnknown() &&
                    typeContainsBorrowedStorage(actualType)) {
                    reportError(
                        arrayExpr->elements[i].get(),
                        collectionName +
                            " stores owned values; borrowed type '" +
                            actualType.describe() +
                            "' cannot be stored. Hint: store owned "
                            "values instead, for example "
                            "`view.to_string()` for text.",
                        "CAT0114");
                    continue;
                }
                if (isIntegerLiteralType(actualType) &&
                    (isIntegerLikeTypeName(targetType.name) ||
                     targetType.name == "Float32" ||
                     targetType.name == "Float64")) {
                    validateInferredIntegerLiteral(
                        arrayExpr->elements[i].get(), targetType.name);
                    actualType = targetType;
                    analysisResult.exprTypes[arrayExpr->elements[i].get()] =
                        actualType;
                }
                if (actualType.name == "FloatLiteral" &&
                    (targetType.name == "Float32" ||
                     targetType.name == "Float64")) {
                    actualType = targetType;
                    analysisResult.exprTypes[arrayExpr->elements[i].get()] =
                        actualType;
                }
                if (!actualType.isUnknown() &&
                    !canAssignType(actualType, targetType)) {
                    reportError(
                        arrayExpr->elements[i].get(),
                        role + " must have type " +
                            targetType.describe() + "; got " +
                            actualType.describe() + ".",
                        "CAT0101");
                }
            }
            validateCollectionKeyType(
                keyType, arrayExpr,
                isMap ? "a Map key" : "a Set element");
            type = makeOwnedType(collectionName);
            type.params.push_back(keyType);
            if (isMap) {
                type.params.push_back(valueType);
            }
        } else if (arrayExpr->isVec) {
            // `vec[...]` with unrestricted element T (PRD section
            // 22 point 5), including drop types. Borrowed elements
            // and Float128 stay rejected by name below; general
            // element drop glue is staged at admission.
            const bool expectedVec = expectedType && expectedType->name == "Vec" &&
                expectedType->params.size() == 1 && expectedType->viewKind.empty();
            if (arrayExpr->elements.empty() && !expectedVec) {
                reportError(
                    arrayExpr,
                    "Empty `vec[]` needs a type from context. Hint: annotate it, for "
                    "example `val values: Vec[Int32] = vec[]`, or pass it where a "
                    "Vec parameter or return type is expected.", "CAT0117");
            }
            std::vector<ResolvedType> elementTypes;
            elementTypes.reserve(arrayExpr->elements.size());
            for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
                if (!expectedVec) {
                    // A bare-case element defers to the sibling
                    // elements that determine the element type.
                    registerDeferredBareCase(
                        arrayExpr->elements[i].get(), i);
                }
                elementTypes.push_back(analyzeExpr(
                    arrayExpr->elements[i].get(),
                    expectedVec ? &expectedType->params.front() : nullptr));
            }
            if (!expectedVec) {
                std::vector<Expr*> pool;
                pool.reserve(arrayExpr->elements.size());
                for (const auto& element : arrayExpr->elements) {
                    pool.push_back(element.get());
                }
                resolveDeferredBranchTails(pool, elementTypes,
                                           "collection");
            }
            ResolvedType elementType = expectedVec ? expectedType->params.front()
                                                   : makeUnknownType();
            if (expectedVec) {
                for (size_t i = 0; i < elementTypes.size(); ++i) {
                    reportBorrowClosureStore(
                        arrayExpr->elements[i].get(), elementTypes[i],
                        "in a Vec literal");
                }
            }
            std::vector<bool> elementReported(elementTypes.size(), false);
            if (!expectedVec) {
                for (size_t i = 0; i < elementTypes.size(); ++i) {
                    const ResolvedType& candidate = elementTypes[i];
                    if (isIntegerLiteralType(candidate) || candidate.isUnknown()) {
                        continue;
                    }
                    if (candidate.name == "Float128") {
                        reportError(
                            arrayExpr->elements[i].get(),
                            "Vec element type 'Float128' is staged: Float128 is "
                            "planned for v0.4. Hint: use Float64 elements today.", "CAT0113");
                        elementReported[i] = true;
                        continue;
                    }
                    if (candidate.name != "FloatLiteral" &&
                        typeContainsBorrowedStorage(candidate)) {
                        reportError(
                            arrayExpr->elements[i].get(),
                            "Vec elements are owned values; borrowed element type '" +
                                candidate.describe() +
                                "' cannot be stored. Hint: store owned values "
                                "instead, for example `view.to_string()` for text.", "CAT0114");
                        elementReported[i] = true;
                        continue;
                    }
                    const ResolvedType normalizedCandidate =
                        candidate.name == "FloatLiteral" ? makePlainType("Float64") : candidate;
                    if (elementType.isUnknown()) {
                        elementType = normalizedCandidate;
                    } else if (normalizedCandidate.describe() != elementType.describe()) {
                        reportError(
                            arrayExpr,
                            "Vec literal elements must have one matching element type; expected " +
                                elementType.describe() + ", got " + normalizedCandidate.describe() + ".", "CAT0101");
                        elementReported[i] = true;
                    }
                }
                if (elementType.isUnknown()) {
                    elementType = makePlainType("Int32");
                }
            }
            for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
                auto& element = arrayExpr->elements[i];
                ResolvedType& actualType = elementTypes[i];
                // An unknown element type (a rejected annotation,
                // or a generic parameter the scrutinee patterns
                // have not bound yet) is not an integer target:
                // leave the literal's own type for the binding
                // that determines it instead of cascading a
                // range error against the unknown name.
                if (isIntegerLiteralType(actualType) &&
                    (isIntegerLikeTypeName(elementType.name) ||
                     elementType.name == "Float32" ||
                     elementType.name == "Float64")) {
                    validateInferredIntegerLiteral(element.get(), elementType.name);
                    actualType = elementType;
                    analysisResult.exprTypes[element.get()] = actualType;
                }
                if (actualType.name == "FloatLiteral" &&
                    (elementType.name == "Float32" || elementType.name == "Float64")) {
                    actualType = elementType;
                    analysisResult.exprTypes[element.get()] = actualType;
                }
                if (!elementReported[i] && !actualType.isUnknown() &&
                    !canAssignType(actualType, elementType)) {
                    reportError(
                        element.get(),
                        "Vec literal elements must have type " + elementType.describe() +
                            "; got " + actualType.describe() + ".", "CAT0101");
                }
            }
            type = makeOwnedType("Vec");
            type.params.push_back(elementType);
        } else {
            if (arrayExpr->elements.empty()) {
                reportError(arrayExpr, "Array literal must contain at least one element; zero-length arrays are not supported.", "CAT0111");
            }

            const bool expectedArray = expectedType && expectedType->name == "Array" &&
                expectedType->params.size() == 2 && expectedType->viewKind.empty();
            std::vector<ResolvedType> elementTypes;
            elementTypes.reserve(arrayExpr->elements.size());
            for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
                if (!expectedArray) {
                    // A bare-case element defers to the sibling
                    // elements that determine the element type.
                    registerDeferredBareCase(
                        arrayExpr->elements[i].get(), i);
                }
                elementTypes.push_back(analyzeExpr(
                    arrayExpr->elements[i].get(),
                    expectedArray ? &expectedType->params.front() : nullptr));
            }
            if (!expectedArray) {
                std::vector<Expr*> pool;
                pool.reserve(arrayExpr->elements.size());
                for (const auto& element : arrayExpr->elements) {
                    pool.push_back(element.get());
                }
                resolveDeferredBranchTails(pool, elementTypes,
                                           "collection");
            }

            ResolvedType elementType = expectedArray ? expectedType->params.front() : makeUnknownType();
            if (expectedArray) {
                for (size_t i = 0; i < elementTypes.size(); ++i) {
                    reportBorrowClosureStore(
                        arrayExpr->elements[i].get(), elementTypes[i],
                        "in an Array literal");
                }
            }
            if (!expectedArray) {
                for (size_t i = 0; i < elementTypes.size(); ++i) {
                    const ResolvedType& candidate = elementTypes[i];
                    if (typeContainsBorrowedStorage(candidate)) {
                        reportError(
                            arrayExpr->elements[i].get(),
                            "Array elements are owned values; borrowed element type '" +
                                candidate.describe() +
                                "' cannot be stored. Hint: store owned values "
                                "instead, for example `view.to_string()` for text.", "CAT0114");
                    } else if (candidate.name == "Float128") {
                        reportError(
                            arrayExpr->elements[i].get(),
                            "Array element type 'Float128' is staged: Float128 is "
                            "planned for v0.4. Hint: use Float64 elements today.", "CAT0113");
                    }
                }
                for (const auto& candidate : elementTypes) {
                    if (isIntegerLiteralType(candidate) || candidate.isUnknown() ||
                        typeContainsBorrowedStorage(candidate) ||
                        candidate.name == "Float128") {
                        // Already reported above; do not let a
                        // rejected element type become the inferred
                        // element type for the remaining elements.
                        continue;
                    }
                    if (elementType.isUnknown()) {
                        elementType = candidate;
                    } else if (candidate.describe() != elementType.describe()) {
                        reportError(
                            arrayExpr,
                            "Fixed Array literal elements must have one matching element type; expected " +
                                elementType.describe() + ", got " + candidate.describe() + ".", "CAT0101");
                    }
                }
                if (elementType.isUnknown()) {
                    elementType = makePlainType("Int32");
                }
            }

            for (size_t i = 0; i < arrayExpr->elements.size(); ++i) {
                auto& element = arrayExpr->elements[i];
                ResolvedType& actualType = elementTypes[i];
                // An unknown element type (a rejected annotation,
                // or a generic parameter the scrutinee patterns
                // have not bound yet) is not an integer target:
                // leave the literal's own type for the binding
                // that determines it instead of cascading a
                // range error against the unknown name.
                if (isIntegerLiteralType(actualType) &&
                    (isIntegerLikeTypeName(elementType.name) ||
                     elementType.name == "Float32" ||
                     elementType.name == "Float64")) {
                    validateInferredIntegerLiteral(element.get(), elementType.name);
                    actualType = elementType;
                    analysisResult.exprTypes[element.get()] = actualType;
                }
                const bool alreadyReported = !expectedArray &&
                    (actualType.isView() || actualType.name == "Span" ||
                     actualType.name == "Float128");
                if (!alreadyReported && !actualType.isUnknown() &&
                    !canAssignType(actualType, elementType)) {
                    reportError(
                        element.get(),
                        "Fixed Array literal elements must have type " + elementType.describe() +
                            "; got " + actualType.describe() + ".", "CAT0101");
                }
            }

            if (expectedArray) {
                const std::string expectedLength = expectedType->params[1].name;
                if (expectedLength != std::to_string(arrayExpr->elements.size())) {
                    reportError(
                        arrayExpr,
                        "Array literal has " + std::to_string(arrayExpr->elements.size()) +
                            (arrayExpr->elements.size() == 1 ? " element, but the expected type is " : " elements, but the expected type is ") + expectedType->describe() + ".", "CAT0101");
                }
                type = *expectedType;
            } else {
                type.name = "Array";
                // Owned when elements drop, plain otherwise; the
                // literal is evaluated fully before the array forms.
                type.category = elementType.isOwned() ? TypeCategory::Owned
                                                      : TypeCategory::Plain;
                type.params.push_back(elementType);
                ResolvedType length;
                length.name = std::to_string(std::max<size_t>(1, arrayExpr->elements.size()));
                length.category = TypeCategory::Plain;
                type.params.push_back(std::move(length));
            }
        }
    } else if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        type = analyzeIfExpr(ifExpr, expectedType, valueRequired);
    } else if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
        type = analyzePickExpr(pickExpr, expectedType, valueRequired);
    } else if (auto* shapeInit = dynamic_cast<ShapeInitExpr*>(expr)) {
        if (shapeInit->name == "Arena" || shapeInit->name == "Pool" ||
            shapeInit->name == "Id" || shapeInit->name == "ArenaError") {
            reportError(
                shapeInit,
                shapeInit->name == "Arena"
                    ? "`Arena[T]` cannot be constructed with a shape literal; use "
                      "`Arena[T].new()`."
                    : shapeInit->name == "Pool"
                          ? "`Pool[T, N]` cannot be constructed with a shape "
                            "literal; use `Pool[T, N].new()`."
                    : shapeInit->name == "ArenaError"
                          ? "`ArenaError` is a choice, not a shape; its cases are "
                            "`StaleId`, `ForeignId` and `OutOfBounds`, handled with `pick`."
                          : "`" + shapeInit->name +
                                "` cannot be constructed directly; handles only come from "
                                "`arena.alloc(...)` or `arena.try_alloc(...)`.", "CAT0104");
            analysisResult.exprTypes[expr] = type;
            return type;
        }
        const ShapeInfo* shapeInfo = lookupShape(shapeInit->name);
        if (!shapeInfo) {
            reportError(
                shapeInit,
                "Unknown shape constructor: " + shapeInit->name +
                    ". Hint: check the spelling and case (shape names "
                    "start with an uppercase letter); a shape from "
                    "another module must be `share shape` there and "
                    "imported by name, for example `import ...{ " +
                    shapeInit->name + " }`, and is then constructed "
                    "with `" + shapeInit->name + ".new(...)`.", "CAT0103");

            analysisResult.exprTypes[expr] = type;
            return type;
        }
        // Shape-literal locality (PRD section 1): a literal is only
        // valid in the module that defines the shape, view shapes
        // included (Setya, 2026-12-22: rejected outright, no view
        // exemption). From another module the one construction
        // path is `Point.new(...)` for an ordinary shape, or a
        // shared factory function for a view shape, which has no
        // `@constructor` yet.
        if (shapeInfo->isForeign) {
            reportError(
                shapeInit,
                "Shape '" + shapeInit->name +
                    "' cannot be constructed with a literal outside its "
                    "defining module. Hint: " +
                    (shapeInfo->isViewShape
                         ? "call a shared factory function from its "
                           "defining module that returns the view."
                         : "use `" + shapeInit->name +
                               ".new(...)`, or a shared factory function "
                               "from its module."), "CAT0110");
        }

        ResolvedType shapeType = makeOwnedType(shapeInit->name);
        // The literal's type is the declaration the name resolved to,
        // alias included: LeftPoint { ... } is src.left::Point, so it
        // matches a Point parameter from that module and no other.
        shapeType.nominalIdentity = typeCatalog.nominalIdentityFor(shapeInit->name);
        std::unordered_map<std::string, ResolvedType> genericBindings;
        if (!shapeInfo->typeParams.empty()) {
            // The expected type supplies the type arguments. It may
            // name type parameters (`Box[T]` as the return type of a
            // generic `fn`/`implements` method, a nested field type,
            // an assignment target): the literal is then checked
            // against the bounds at the definition, field types are
            // substituted with the parameters themselves, and
            // monomorphization rewrites the object/store-field type
            // spellings per concrete instantiation, exactly like a
            // choice constructor payload. An unknown or opaque
            // expected argument still cannot build the literal.
            bool unusableExpectedType = false;
            if (expectedType) {
                std::vector<const ResolvedType*> pendingTypes{expectedType};
                while (!pendingTypes.empty()) {
                    const ResolvedType* current = pendingTypes.back();
                    pendingTypes.pop_back();
                    if (current->isUnknown() || current->isOpaqueExternal()) {
                        unusableExpectedType = true;
                        break;
                    }
                    for (const auto& param : current->params) {
                        pendingTypes.push_back(&param);
                    }
                }
            }
            const bool expectedIsThisShape = expectedType &&
                ((!expectedType->nominalIdentity.empty() &&
                  !shapeType.nominalIdentity.empty())
                     ? expectedType->nominalIdentity == shapeType.nominalIdentity
                     : expectedType->name == shapeInit->name);
            if (!expectedType || !expectedIsThisShape ||
                expectedType->params.size() != shapeInfo->typeParams.size() || unusableExpectedType) {
                // Two different mistakes share this rejection, and
                // each has a different fix, so name the one that
                // happened instead of one generic requirement:
                // (1) type arguments spelled on the literal itself
                //     (`Box[Int32] { ... }`, parsed as a named scope),
                // (2) no expected type naming the type arguments to
                //     build the literal from. The headline names the
                // same cause as the hint: a generic "requires
                // `Box[SomeType]`" first line contradicted the hint
                // below it, which correctly moves the type arguments
                // onto the binding or the expected type.
                std::string headline;
                std::string hint;
                if (!shapeInit->scopeName.empty() && !shapeInfo->isViewShape) {
                    headline = "Generic shape literal '" + shapeInit->name +
                               "[" + shapeInit->scopeName +
                               "]' cannot be built with type arguments "
                               "on the literal.";
                    hint = "type arguments do not go on the literal; "
                           "annotate the binding with the concrete type "
                           "instead, for example `val value: " +
                           shapeInit->name + "[" + shapeInit->scopeName +
                           "] = " + shapeInit->name + " { ... }`.";
                } else {
                    headline = "Generic shape literal '" + shapeInit->name +
                               "' cannot be built without a type for "
                               "its type arguments.";
                    hint = "annotate the binding with the concrete "
                           "type, for example `val value: " +
                           shapeInit->name + "[Int32] = " +
                           shapeInit->name + " { ... }`, or build the "
                           "literal where the expected type names the "
                           "type arguments: as the returned value of a "
                           "function returning `" + shapeInit->name +
                           "[T]`, in a field of that type, or as an "
                           "argument with explicit type arguments, for "
                           "example `take[T](" + shapeInit->name +
                           " { ... })`.";
                }
                reportError(shapeInit, headline + " Hint: " + hint, "CAT0117");
                analysisResult.exprTypes[expr] = type;
                return type;
            }
            shapeType = *expectedType;
            genericBindings = buildTypeBindingsChecked(
                shapeInfo->typeParams,
                shapeType.params,
                "shape literal '" + shapeInit->name + "'");
        }

        if (!shapeInfo->isViewShape && !shapeInit->scopeName.empty()) {
            reportError(shapeInit, "Shape '" + shapeInit->name + "' is not a view shape and cannot take a named scope.", "CAT0114");
        }
        if (!shapeInit->scopeName.empty() && !isNamedScopeActive(shapeInit->scopeName)) {
            reportError(shapeInit, "Scope `" + shapeInit->scopeName + "` is not active here.", "CAT0114");
        }

        std::unordered_set<std::string> seenFields;
        std::vector<std::pair<const ShapeInitField*, ResolvedType>> fieldValueTypes;
        fieldValueTypes.reserve(shapeInit->fields.size());
        std::string actualScopeName = shapeInit->scopeName;

        for (const auto& field : shapeInit->fields) {
            if (!seenFields.insert(field.name).second) {
                reportError(field.span, "Duplicate field in shape literal '" + shapeInit->name + "': " + field.name +
                                            ". Hint: each field is set once; remove one '" +
                                            field.name + ": ...' entry.", "CAT0105");
                continue;
            }

            const auto fieldIt = shapeInfo->fields.find(field.name);
            if (fieldIt == shapeInfo->fields.end()) {
                reportError(field.span, "Unknown field '" + field.name + "' in shape literal '" + shapeInit->name + "'." +
                                            memberListHint(shapeInit->name, "fields", shapeInfo->fieldOrder,
                                                           "add a '" + field.name + "' field to '" + shapeInit->name + "'"), "CAT0103");
                continue;
            }

            ResolvedType expectedFieldType = substituteType(fieldIt->second, genericBindings);
            const ResolvedType valueType = analyzeExpr(field.value.get(), &expectedFieldType);
            fieldValueTypes.push_back({&field, valueType});

            if (shapeInfo->isViewShape && typeContainsBorrowedStorage(expectedFieldType)) {
                if (valueType.viewScope.empty()) {
                    reportError(
                        field.value.get(),
                        "Field '" + field.name + "' of view shape '" + shapeInit->name +
                            "' must be initialized from a scoped view like ref[s] ...", "CAT0114");
                } else if (actualScopeName.empty()) {
                    actualScopeName = valueType.viewScope;
                } else if (actualScopeName != valueType.viewScope) {
                    reportError(
                        field.value.get(),
                        "All borrowed fields of view shape '" + shapeInit->name +
                            "' must come from the same named scope. Saw `" + actualScopeName +
                            "` and `" + valueType.viewScope + "`.", "CAT0114");
                }
            }
        }

        for (const auto& fieldName : shapeInfo->fieldOrder) {
            if (!seenFields.contains(fieldName)) {
                const auto missingIt = shapeInfo->fields.find(fieldName);
                reportError(shapeInit, "Missing field '" + fieldName + "' in shape literal '" + shapeInit->name +
                                           "'. Hint: a shape literal sets every field; add '" +
                                           fieldName + ": " +
                                           (missingIt != shapeInfo->fields.end()
                                                ? substituteType(missingIt->second, genericBindings).describe()
                                                : std::string("...")) +
                                           "' to the literal.", "CAT0103");
            }
        }

        if (shapeInfo->isViewShape && actualScopeName.empty()) {
            reportError(
                shapeInit,
                "View shape '" + shapeInit->name + "' requires borrowed fields tied to an active scope. Use `scope s { ... }` and initialize with `ref[s] ...`.", "CAT0114");
        }

        for (const auto& [field, valueType] : fieldValueTypes) {
            const auto fieldIt = shapeInfo->fields.find(field->name);
            if (fieldIt == shapeInfo->fields.end()) {
                continue;
            }
            ResolvedType expectedFieldType = substituteType(fieldIt->second, genericBindings);
            if (shapeInfo->isViewShape) {
                expectedFieldType = bindFormalScopeName(expectedFieldType, shapeInfo->scopeParamName, actualScopeName);
            }
            const bool matches = expectedFieldType.isView()
                ? canPassArgumentType(field->value.get(), valueType, expectedFieldType)
                : canAssignType(valueType, expectedFieldType);
            if (!valueType.isOpaqueExternal() && !matches) {
                reportError(
                    field->value.get(),
                    "Shape literal field type mismatch for '" + field->name + "': expected " +
                        expectedFieldType.describeWithOrigin() + ", got " + valueType.describeWithOrigin() + "." +
                        mismatchHint(expectedFieldType, valueType,
                                     "change the declared type of field '" + field->name + "'"), "CAT0101");
            }
            if (valueType.name == "Fn" && valueType.isView()) {
                reportError(
                    field->value.get(),
                    "This closure captures by borrow, so it cannot be stored "
                    "in field '" + field->name + "' where it may outlive the "
                    "captured variables. Hint: write `move |...| ...` to "
                    "take ownership of the captures.", "CAT0114");
            }
        }

        type = shapeType;
        if (shapeInfo->isViewShape) {
            type.scopeName = actualScopeName;
        }
    } else if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const ChoiceInfo* expectedChoiceInfo = nullptr;
        // A local variable of the same name keeps its meaning
        // in expected-type position too (the comparison-operand
        // rule): `val green: Color = red` then `val c: Color =
        // green` reads the variable, never constructs the case.
        const auto identSymbol = lookupSymbol(ident->name);
        const bool shadowedByVariable =
            identSymbol && identSymbol->kind == SymbolKind::Variable;
        if (!shadowedByVariable && expectedType &&
            expectedType->isUnknown() &&
            !expectedType->isOpaqueExternal()) {
            // The expected choice type itself was already rejected
            // (for example `W[Span[Int32]]` storing a borrowed
            // payload, CAT0114 at the annotation): a case of that
            // choice here is not a second, undefined-name error.
            if (const auto* choiceInfo = lookupChoiceForType(*expectedType);
                choiceInfo &&
                choiceInfo->variants.contains(ident->name)) {
                type = makeUnknownType(ident->name);
                analysisResult.exprTypes[expr] = type;
                return type;
            }
        }
        if (!shadowedByVariable && expectedType &&
            !expectedType->isUnknown() &&
            !expectedType->isOpaqueExternal()) {
            if (const auto* choiceInfo = lookupChoiceForType(*expectedType)) {
                expectedChoiceInfo = choiceInfo;
                if (const auto variantInfo = choice_utils::resolveChoiceVariantInfo(*choiceInfo, *expectedType, ident->name)) {
                    if (!variantInfo->payloadTypes.empty()) {
                        reportError(
                            ident,
                            "Constructor '" + ident->name + "' requires " +
                                std::to_string(variantInfo->payloadTypes.size()) +
                                (variantInfo->payloadTypes.size() == 1 ? " argument. Use call syntax." : " arguments. Use call syntax."), "CAT0104");
                        type = makeUnknownType(ident->name);
                        analysisResult.exprTypes[expr] = type;
                        return type;
                    } else {
                        ChoiceConstructorInfo constructorInfo;
                        constructorInfo.resultType = *expectedType;
                        constructorInfo.variantName = choice_utils::findChoiceVariantName(*choiceInfo, ident->name).value_or(ident->name);
                        analysisResult.choiceConstructors[ident] = std::move(constructorInfo);
                        type = *expectedType;
                        analysisResult.exprTypes[expr] = type;
                        return type;
                    }
                }
            }
        }

        ident->backendBindingKey.clear();
        if (ident->name == "_") {
            // `_` is a discard pattern, never a binding (PRD): it cannot
            // be read back. Name the rule instead of "undefined variable".
            reportError(
                ident,
                "'_' does not bind a value and cannot be read. Hint: bind the value to a name "
                "if you need it later, for example `val value = ...`; keep `_` only for values "
                "you intend to discard.", "CAT0116");
            analysisResult.exprTypes[expr] = type;
            return type;
        }
        const auto sym = identSymbol;
        if (canonicalTypeName(ident->name) == "ArenaError" &&
            (!sym || sym->kind == SymbolKind::Choice)) {
            // The injected builtin choice declaration makes the name
            // resolve; as a value it is still a type, not a case.
            reportError(
                ident,
                "`ArenaError` is a type, not a value; it only appears as the "
                "failure payload of `try_get` / `try_get_mut`, and its cases "
                "(`StaleId`, `ForeignId`, `OutOfBounds`) are handled with `pick`.", "CAT0116");
            type = makeUnknownType(ident->name);
        } else if (!sym && (canonicalTypeName(ident->name) == "Arena" ||
                            canonicalTypeName(ident->name) == "Pool" ||
                            canonicalTypeName(ident->name) == "Id")) {
            ident->name = canonicalTypeName(ident->name);
            reportError(
                ident,
                ident->name == "Pool"
                    ? "`Pool` needs a payload type and a compile-time capacity, "
                      "for example `Pool[Node, 4]`; construct one with "
                      "`Pool[Node, 4].new()`."
                    : "`" + ident->name +
                          "` needs a payload type, for example `" + ident->name +
                          "[Node]`" +
                          (ident->name == "Arena"
                               ? "; construct one with `Arena[Node].new()`."
                               : "; handles only come from `arena.alloc(...)` or "
                                 "`arena.try_alloc(...)`."), "CAT0111");
            type = makeUnknownType(ident->name);
        } else if (!sym && (canonicalTypeName(ident->name) == "Set" ||
                            canonicalTypeName(ident->name) == "Map" ||
                            canonicalTypeName(ident->name) == "Queue")) {
            ident->name = canonicalTypeName(ident->name);
            // A known collection type spelled as a value is not
            // an undefined variable: name the type and the one
            // construction form it has. `.new()` is not the way
            // out for any of the three.
            reportError(
                ident,
                "`" + ident->name + "` is a type, not a value; write `" +
                    ident->name +
                    (ident->name == "Map" ? "[K, V]` as a type. "
                                          : "[T]` as a type. ") +
                    (ident->name == "Queue"
                         ? "Hint: construct an empty queue with "
                           "`Queue[T].default()` and grow it with "
                           "`push`; a Queue literal is staged."
                         : "Hint: construct one with the `" +
                               std::string(ident->name == "Set"
                                               ? "set(...)"
                                               : "map{...}") +
                               "` literal, or empty with `" +
                               ident->name +
                               (ident->name == "Map" ? "[K, V]"
                                                     : "[T]") +
                               ".default()`."), "CAT0116");
            type = makeUnknownType(ident->name);
        } else if (!sym) {
            if (!rejectBareNameValue(ident, sym, type)) {
                if (expectedChoiceInfo) {
                    reportError(
                        ident,
                        "Unknown choice variant '" + ident->name + "' for type '" + expectedType->name + "'." +
                            memberListHint(expectedType->name, "variants",
                                           expectedChoiceInfo->variantOrder,
                                           "add a '" + ident->name + "' variant to '" + expectedType->name + "'"), "CAT0103");
                } else if (!rejectBareVariantValue(ident, type)) {
                    reportError(ident, "Undefined variable: " + ident->name +
                                           undefinedNameHint(ident->name), "CAT0102");
                }
            }
        } else if (sym->kind == SymbolKind::Variable) {
            type = sym->type;
            ident->backendBindingKey = sym->backendBindingKey;
            if (sym->isStatic && sym->type.name == "Pool" &&
                sym->type.viewKind.empty() && staticTakeReceiver != ident) {
                // Sole exclusive-access path (Setya static
                // decision): the static pool itself is never a
                // value to copy, borrow, or move out.
                reportError(
                    ident,
                    "Static pool `" + ident->name +
                        "` cannot be used directly: a static is shared, and "
                        "the pool needs one exclusive owner. Hint: claim it "
                        "once with `var pool = " + ident->name +
                        ".take()`, then use `pool`; a second `take()` panics.", "CAT0114");
            }
        } else {
            // Choice, contract, shape, module, and function
            // names name declarations, not values; each is
            // rejected with the one legal spelling as tutor.
            rejectBareNameValue(ident, sym, type);
        }
    } else if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        // `Arena[T]` / `Pool[T, N]` / `Id[T]` spelled as a value (not
        // a constructor call) reaches here through the parser type
        // encoding. The collections `Set[T]` / `Map[K, V]` /
        // `Queue[T]` reach here the same way; without this they were
        // misread as indexing an undefined variable.
        if (auto* headIdent = dynamic_cast<IdentExpr*>(index->object.get());
            headIdent && (canonicalTypeName(headIdent->name) == "Arena" ||
                          canonicalTypeName(headIdent->name) == "Pool" ||
                          canonicalTypeName(headIdent->name) == "Id" ||
                          canonicalTypeName(headIdent->name) == "Set" ||
                          canonicalTypeName(headIdent->name) == "Map" ||
                          canonicalTypeName(headIdent->name) == "Queue") &&
            !lookupSymbol(headIdent->name)) {
            headIdent->name = canonicalTypeName(headIdent->name);
            std::string spelled = headIdent->name + "[T]";
            if (headIdent->name == "Pool" || headIdent->name == "Map") {
                spelled = headIdent->name == "Pool" ? "Pool[T, N]" : "Map[K, V]";
                if (const auto* tuple =
                        dynamic_cast<const TupleExpr*>(index->index.get());
                    tuple && tuple->elements.size() == 2) {
                    auto poolNode = std::make_unique<TypeNode>();
                    poolNode->span = index->span;
                    poolNode->name = headIdent->name;
                    bool decoded = true;
                    for (const auto& element : tuple->elements) {
                        auto param = decodeTypeExpr(element.get());
                        if (!param) {
                            decoded = false;
                            break;
                        }
                        poolNode->params.push_back(std::move(param));
                    }
                    if (decoded) {
                        spelled = resolveTypeNode(poolNode.get(), {}).describe();
                    }
                }
            } else if (auto payloadNode = decodeTypeExpr(index->index.get())) {
                spelled = headIdent->name + "[" +
                    resolveTypeNode(payloadNode.get(), {}).describe() + "]";
            }
            // `.new()` is the way out only for Arena/Pool:
            // Set/Map construct from their literals or
            // `default()`, and a Queue literal is staged behind
            // `Queue[T].default()` + `push`.
            const bool collectionType = headIdent->name == "Set" ||
                headIdent->name == "Map" || headIdent->name == "Queue";
            reportError(
                index,
                collectionType
                    ? "`" + spelled +
                          "` is a type, not a value; " +
                          (headIdent->name == "Queue"
                               ? "construct an empty queue with `" +
                                     spelled +
                                     ".default()` and grow it with "
                                     "`push`; a Queue literal is "
                                     "staged."
                               : "construct one with the `" +
                                     std::string(headIdent->name == "Set"
                                                     ? "set(...)"
                                                     : "map{...}") +
                                     "` literal, or empty with `" +
                                     spelled + ".default()`.")
                    : headIdent->name != "Id"
                    ? "`" + spelled + "` is a type, not a value; construct one with `" +
                          spelled + ".new()`."
                    : "`" + spelled +
                          "` cannot be constructed directly; handles only come from " +
                          "`arena.alloc(...)` or `arena.try_alloc(...)`.", "CAT0116");
            type = makeUnknownType(headIdent->name);
            analysisResult.exprTypes[expr] = type;
            return type;
        }
        // A spelled instantiation (`Packet[Int32]`, `Vec[Int32]`)
        // or a function name indexed as a value is still not a
        // value; a variable head indexes normally below.
        if (rejectBareIndexValue(index, type)) {
            return type;
        }
        // `arena[int32]` with variables named `arena` and
        // `int32` is an ordinary index: the parser encoded the
        // bracket group as a type argument (canonical `Int32`),
        // so restore the variable spelling when both names are
        // bindings in scope. Without the bindings the type
        // reading above already reported the staged boundary.
        if (auto* headIdent = dynamic_cast<IdentExpr*>(index->object.get());
            headIdent && lookupSymbol(headIdent->name) &&
            lookupSymbol(headIdent->name)->kind == SymbolKind::Variable) {
            if (auto* indexIdent = dynamic_cast<IdentExpr*>(index->index.get());
                indexIdent && typeCatalog.isBuiltinTypeName(indexIdent->name)) {
                if (const auto surface = builtinTypeSurfaceName(
                        canonicalTypeName(indexIdent->name));
                    surface && lookupSymbol(*surface) &&
                    lookupSymbol(*surface)->kind == SymbolKind::Variable) {
                    indexIdent->name = *surface;
                }
            }
        }
        const ResolvedType objectType = analyzeExpr(index->object.get());
        if (objectType.name == "Arena" || objectType.name == "Pool" ||
            objectType.name == "Id") {
            analyzeExpr(index->index.get());
            reportError(
                index,
                objectType.name != "Id"
                    ? "indexing `" +
                          (objectType.name == "Pool" ? std::string("pool")
                                                     : std::string("arena")) +
                          "[id]` is not supported; read the payload with `" +
                          (objectType.name == "Pool" ? std::string("pool")
                                                     : std::string("arena")) +
                          ".get(id)` or `" +
                          (objectType.name == "Pool" ? std::string("pool")
                                                     : std::string("arena")) +
                          ".try_get(id)`."
                    : "`" + objectType.describe() +
                          "` is an opaque handle and cannot be indexed; pass it to "
                          "`arena.get(id)` or `arena.try_get(id)`.", "CAT0101");
            type = makeUnknownType();
            analysisResult.exprTypes[expr] = type;
            return type;
        }
        const ResolvedType expectedIndexType = makePlainType("USize");
        const ResolvedType indexType = analyzeExpr(index->index.get(), &expectedIndexType);
        const bool strRangeIndex = objectType.name == "Str" && isInt32RangeType(indexType);
        if (objectType.name == "Array") {
            const auto* unaryIndex = dynamic_cast<const UnaryExpr*>(index->index.get());
            if (unaryIndex && unaryIndex->op == "-" && dynamic_cast<const IntExpr*>(unaryIndex->operand.get())) {
                reportError(index->index.get(), "Fixed Array index cannot be a negative integer literal.", "CAT0107");
            }
        }

        if (objectType.isOpaqueExternal()) {
            reportError(index->object.get(), opaqueExternalValueUseMessage(objectType, "index receiver"), "CAT0115");
        }
        if (indexType.isOpaqueExternal()) {
            reportError(index->index.get(), opaqueExternalValueUseMessage(indexType, "index value"), "CAT0115");
        }
        if (!indexType.isUnknown() && !strRangeIndex && !canAssignType(indexType, expectedIndexType)) {
            if (indexType.name == "Range" &&
                (objectType.name == "Array" || objectType.name == "Vec" ||
                 objectType.name == "Span")) {
                // One way to make a Span (PRD section 22 point 4);
                // range indexing a collection is not that way. The
                // Str byte-range view is a separate surface.
                reportError(
                    index,
                    "Indexing a collection with a range does not make a Span. "
                    "Hint: use `values.span(start, end)` (panics out of range) or "
                    "`values.try_span(start, end)` (returns `Maybe[Span[T]]`).", "CAT0101");
            } else {
                reportError(index->index.get(), "Index expression must have type USize, got " + indexType.describe(), "CAT0101");
            }
        }

        if (!objectType.isUnknown() && !objectType.isOpaqueExternal()) {
            if (objectType.name == "Str" || objectType.name == "String") {
                if (strRangeIndex) {
                    type = asViewType(makeOwnedType("Str"), "ref");
                    type.viewScope = objectType.viewScope;
                } else {
                    // Text is UTF-8 and cannot be indexed by an
                    // integer (PRD section 22 point 12): a byte
                    // position is not a character position. The
                    // explicit byte surfaces stay: scan over Str
                    // yields UInt8 bytes, and a Range[Int32] index
                    // on Str is a byte-range view.
                    reportError(
                        index,
                        "`" + objectType.name +
                            "` cannot be indexed by an integer: text is UTF-8, so a byte "
                            "position is not a character position. Hint: walk the "
                            "bytes with `scan byte over text`, or take a byte-range "
                            "view with `text[a..b]`" +
                            (objectType.name == "String"
                                 ? " through `text.as_str()` first."
                                 : "."), "CAT0101");
                    type = makeUnknownType();
                }
            } else if ((objectType.name == "Span" || objectType.name == "Vec") && !objectType.params.empty()) {
                type = objectType.params.front();
            } else if (isSupportedFixedArrayType(objectType)) {
                type = objectType.params.front();
            } else {
                reportError(
                    index,
                    "Type '" + objectType.describe() +
                        "' does not support index access." +
                        builtin_methods::collectionUseHint(objectType.name), "CAT0101");
            }
        }
    } else if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        const ResolvedType targetType = analyzeExpr(borrow->target.get());
        const bool addressable =
            dynamic_cast<IdentExpr*>(borrow->target.get()) ||
            dynamic_cast<MemberExpr*>(borrow->target.get()) ||
            dynamic_cast<IndexExpr*>(borrow->target.get());

        if (!addressable) {
            reportError(
                borrow,
                "Borrow target must be a named variable, field, or element, not a temporary or "
                "computed value. Hint: bind the value to a local variable first, then borrow "
                "that variable.", "CAT0114");
        }
        if (targetType.isOpaqueExternal()) {
            reportError(borrow->target.get(), opaqueExternalValueUseMessage(targetType, "borrow target"), "CAT0115");
        }
        if (auto* index = dynamic_cast<IndexExpr*>(borrow->target.get())) {
            if (const auto* objectType = lookupExprType(index->object.get())) {
                if (objectType->name == "Vec") {
                    reportError(borrow, "Direct element borrows from Vec are forbidden. Borrow through `.span()` first.", "CAT0114");
                }
            }
        }
        if (borrow->isMutable && !canBorrowExprAsRefMut(borrow->target.get())) {
            // Name the actual reason: an immutable `val`, a read-only
            // `ref` view that cannot be upgraded, or non-mutable storage.
            std::string message;
            const auto* targetIdent = dynamic_cast<const IdentExpr*>(borrow->target.get());
            const auto targetSym = targetIdent ? lookupSymbol(targetIdent->name) : nullptr;
            if (targetSym && targetSym->type.isView() && targetSym->type.viewKind == "ref") {
                message = "Cannot create `ref mut` borrow of '" + targetIdent->name +
                    "' because '" + targetIdent->name +
                    "' is a read-only `ref` view. Hint: declare the parameter or binding as "
                    "`ref mut` at the source if mutation through it is intended.";
            } else if (targetSym && targetSym->kind == SymbolKind::Variable && !targetSym->isMutable) {
                message = "Cannot create `ref mut` borrow of '" + targetIdent->name +
                    "' because '" + targetIdent->name +
                    "' is immutable (`val`). Hint: declare it with `var` if it must be mutated "
                    "through a borrow, or use `ref` for read-only access.";
            } else if (targetType.name == "Tuple" || targetType.name == "Array" ||
                       targetType.name == "Range") {
                message = "Cannot create `ref mut` borrow of a " + targetType.describe() +
                    " value yet. Hint: borrow a field or element instead, wrap the value in "
                    "a shape and borrow `ref mut` of the shape, or return the updated value.";
            } else {
                message = "Cannot create `ref mut` borrow here because the target is not mutable "
                    "storage. Hint: borrow a `var` variable, a field of a `var` shape, or pass "
                    "an existing `ref mut` view along.";
            }
            reportError(borrow, message, "CAT0114");
        }
        if (!borrow->scopeName.empty() && !isNamedScopeActive(borrow->scopeName)) {
            reportError(borrow, "Scope `" + borrow->scopeName + "` is not active here.", "CAT0114");
        }
        if (!borrow->scopeName.empty()) {
            ResolvedType scopedType = targetType;
            scopedType.viewKind = "ref";
            scopedType.viewScope = borrow->scopeName;
            scopedType.category = TypeCategory::View;
            validateScopedViewType(scopedType, borrow, "borrow expressions");
            validateScopedBorrowSource(borrow->target.get(), scopedType, borrow, "borrow expression");
        }

        type = targetType;
        type.viewKind = borrow->isMutable ? "ref mut" : "ref";
        type.viewScope = borrow->scopeName;
        type.category = TypeCategory::View;
    } else if (auto* unary = dynamic_cast<UnaryExpr*>(expr)) {
        const auto* negatedIntegerLiteral = dynamic_cast<IntExpr*>(unary->operand.get());
        const bool allowNegativeMagnitude = unary->op == "-" && negatedIntegerLiteral;
        // Auto-deref: `-value`, `~value`, `not flag` read through a
        // plain-scalar borrow; there is no `*` operator in Cat.
        SourceSpan negatedSpan;
        if (allowNegativeMagnitude && unary->span.line == negatedIntegerLiteral->span.line &&
            negatedIntegerLiteral->span.column >= unary->span.column) {
            negatedSpan = unary->span;
            negatedSpan.length = negatedIntegerLiteral->span.column -
                                 unary->span.column + negatedIntegerLiteral->span.length;
        }
        const ResolvedType operandType = autoDerefScalarType(
            analyzeExpr(unary->operand.get(), expectedType, allowNegativeMagnitude,
                        true, negatedSpan));
        if (unary->op == "-") {
            if (operandType.name == "Char" && negatedIntegerLiteral == nullptr) {
                reportError(unary, "Unary operator '-' on Char is not supported: Char is a Unicode scalar value, not an integer.", "CAT0101");
                type = makeUnknownType();
            } else if (operandType.isUnknown() || isNumericTypeName(operandType.name) || isNumericLiteralType(operandType)) {
                type = isNumericLiteralType(operandType) ? normalizeInferredLiteralType(operandType) : operandType;
                if (allowNegativeMagnitude && isIntegerLiteralType(operandType)) {
                    const auto literal = parseIntegerLiteralText(negatedIntegerLiteral->value);
                    if (literal.suffix.empty() && !shouldUseExpectedIntegerType(expectedType) && !shouldUseExpectedFloatType(expectedType)) {
                        if (!integerLiteralFitsNegatedTarget(literal.magnitude, "Int32", target)) {
                            reportError(
                                spanOr(negatedSpan, negatedIntegerLiteral->span),
                                "Integer literal '-" + displayIntegerMagnitude(literal) +
                                    "' does not fit target type Int32." +
                                    integerRangeHint("Int32"), "CAT0107");
                        }
                        type = defaultIntegerLiteralType();
                        analysisResult.exprTypes[unary->operand.get()] = type;
                    }
                }
            } else {
                reportError(unary, "Unary operator '-' requires a numeric operand, got " + operandType.describe() + ".", "CAT0101");
                type = makeUnknownType();
            }
        } else if (unary->op.rfind("as:", 0) == 0) {
            const std::string targetName = unary->op.substr(3);
            // The target must be a plain numeric type name: a borrow
            // view (`as ref Int64`), type arguments
            // (`as Int64[Int32]`), tuple/fn/raw spellings are not
            // casts, and none of them may be dropped silently down
            // to the bare name.
            const TypeNode* target = unary->castTarget.get();
            const bool plainTarget = target == nullptr ||
                (target->viewKind.empty() && target->params.empty() &&
                 !target->isTuple && !target->isFnType &&
                 !target->isRawForeign && !target->isIntegerConst);
            const bool targetNumeric = plainTarget &&
                isNumericTypeName(targetName) && targetName != "Char";
            const bool sourceNumeric = operandType.isUnknown() || isNumericTypeName(operandType.name) ||
                isNumericLiteralType(operandType) || operandType.name=="Char";
            if (!targetNumeric) {
                const std::string spelling =
                    target != nullptr ? castTargetSpelling(*target) : targetName;
                std::string hint =
                    "cast between integer/float types, e.g. `value as Int64`; "
                    "use `Char.from(n)` for Char.";
                if (target != nullptr && !target->viewKind.empty()) {
                    hint = "`as` never creates a borrow; write `ref value` / "
                           "`ref mut value` to borrow, or cast to the plain "
                           "numeric type, e.g. `value as Int64`.";
                } else if (target != nullptr && !target->params.empty() &&
                           isNumericTypeName(targetName)) {
                    hint = "numeric types take no type arguments; write the "
                           "plain target, e.g. `value as " + targetName + "`.";
                }
                reportError(unary, "`as` casting target must be a numeric type, got " + spelling + ". Hint: " + hint, "CAT0101");
                type = makeUnknownType();
            } else if (!sourceNumeric) {
                reportError(unary, "`as` casting requires a numeric operand, got " + operandType.describe() + ". Hint: only integer, float, and Char values can be cast with `as`.", "CAT0101");
                type = makeUnknownType();
            } else {
                type = makePlainType(targetName);
            }
        } else if (unary->op == "~") {
            if (!operandType.isUnknown() &&
                !((isIntegerLikeTypeName(operandType.name) &&
                   operandType.name != "Char") ||
                  isIntegerLiteralType(operandType))) {
                reportError(
                    unary,
                    "Bitwise operator '~' requires an integer operand, got " +
                        operandType.describe() +
                        ". Hint: '~' flips every bit of an integer; use `not` "
                        "for Bool negation.", "CAT0101");
                type = makeUnknownType();
            } else {
                type = isNumericLiteralType(operandType)
                    ? normalizeInferredLiteralType(operandType)
                    : operandType;
            }
        } else if (unary->op == "not") {
            if (!operandType.isUnknown() && operandType.name != "Bool") {
                reportError(unary, "Unary operator 'not' requires Bool, got " + operandType.describe() + ".", "CAT0101");
                type = makeUnknownType();
            } else {
                type = makePlainType("Bool");
            }
        }
    } else if (auto* binary = dynamic_cast<BinaryExpr*>(expr)) {
        if (binary->op == ".." || binary->op == "..=") {
            const ResolvedType int32Type = makePlainType("Int32");
            const ResolvedType charType = makePlainType("Char");
            const ResolvedType* endpointExpected = nullptr;
            if (expectedType && expectedType->name == "Range" && expectedType->params.size() == 1 &&
                isSupportedRangeElementType(expectedType->params.front())) {
                endpointExpected = &expectedType->params.front();
            }
            ResolvedType leftType = analyzeExpr(binary->left.get(), endpointExpected);
            ResolvedType rightType;
            bool rightAnalyzed = false;
            if (!endpointExpected) {
                if (isIntegerLiteralType(leftType)) {
                    rightType = analyzeExpr(binary->right.get());
                    rightAnalyzed = true;
                    if (isSupportedRangeElementType(rightType)) {
                        endpointExpected = &rightType;
                    } else if (isIntegerLiteralType(rightType)) {
                        endpointExpected = &int32Type;
                    }
                    leftType = analyzeExpr(binary->left.get(), endpointExpected);
                    if (isIntegerLiteralType(rightType) && endpointExpected) {
                        rightType = analyzeExpr(binary->right.get(), endpointExpected);
                    }
                } else if (isSupportedRangeElementType(leftType)) {
                    endpointExpected = &leftType;
                }
            }
            if (!rightAnalyzed) {
                rightType = analyzeExpr(binary->right.get(), endpointExpected);
            }
            if (isSupportedRangeElementType(leftType) && isSupportedRangeElementType(rightType) &&
                sameType(leftType, rightType)) {
                type = makePlainType("Range");
                type.params.push_back(leftType);
            } else {
                if (!leftType.isUnknown() && !rightType.isUnknown()) {
                    reportError(
                        binary,
                        "Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char with matching types, got " +
                            leftType.describe() + " and " + rightType.describe() + ".", "CAT0101");
                }
                type = makeUnknownType();
            }
            analysisResult.exprTypes[expr] = type;
            return type;
        }

        if (binary->op == "in") {
            const ResolvedType rightType = analyzeExpr(binary->right.get());
            const ResolvedType leftType = isSupportedRangeType(rightType)
                ? analyzeExpr(binary->left.get(), &rightType.params.front())
                : analyzeExpr(binary->left.get());
            if (isSupportedRangeType(rightType) && isSupportedRangeElementType(leftType) &&
                sameType(leftType, rightType.params.front())) {
                type = makePlainType("Bool");
            } else {
                if (!leftType.isUnknown() && !rightType.isUnknown()) {
                    reportError(
                        binary,
                        "Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair, got " +
                            leftType.describe() + " and " + rightType.describe() + "." +
                            builtin_methods::collectionUseHint(rightType.name), "CAT0101");
                }
                type = makeUnknownType();
            }
            analysisResult.exprTypes[expr] = type;
            return type;
        }

        if (binary->op == "is") {
            // `value is variant` (Setya, 2026-12-19): tests which
            // variant a choice value holds and yields Bool. It
            // binds nothing and does not consume the value; payload
            // binding stays with `pick`. The right side is a bare
            // variant tag, never an expression.
            const ResolvedType leftType = analyzeExpr(binary->left.get());
            const auto* variantIdent =
                dynamic_cast<const IdentExpr*>(binary->right.get());
            const std::string variantName =
                variantIdent ? variantIdent->name : std::string{};
            if (!leftType.isUnknown()) {
                const ChoiceInfo* choice = lookupChoiceForType(leftType);
                if (choice == nullptr) {
                    reportError(
                        binary,
                        "Operator `is` only tests a choice variant, but the "
                        "left side has type " + leftType.describe() +
                            ". Hint: write `value is variant` where `value` is "
                            "a choice (or Result/Maybe), for example "
                            "`shape is circle`; use `==` to compare plain values.", "CAT0101");
                } else if (choice->variants.find(variantName) ==
                           choice->variants.end()) {
                    std::string known;
                    for (const auto& tag : choice->variantOrder) {
                        if (!known.empty()) {
                            known += ", ";
                        }
                        known += "`" + tag + "`";
                    }
                    reportError(
                        binary->right.get(),
                        "Unknown choice variant '" + variantName + "' for type '" +
                            leftType.name + "'. Hint: `" + leftType.name +
                            "` declares " + known + ".", "CAT0103");
                }
            }
            type = makePlainType("Bool");
            analysisResult.exprTypes[expr] = type;
            return type;
        }

        const bool isLogical = binary->op == "and" || binary->op == "or";
        const bool isComparison = binary->op == "==" || binary->op == "!=" || binary->op == "<" || binary->op == "<=" ||
            binary->op == ">" || binary->op == ">=";
        const ResolvedType* operandExpected = (expectedType && isConcreteNumericType(*expectedType)) ? expectedType : nullptr;
        // A bare case name in comparison position (`color ==
        // green`, `green == color`) takes its expected type from
        // the other operand when that operand is a choice: the
        // comparison is exactly a place where the expected type
        // is known, like an annotated binding. Only a name with
        // no binding of its own is a case candidate; a local
        // variable of the same name keeps its meaning.
        const auto bareCaseCandidate = [this](Expr* operand) {
            const IdentExpr* ident = dynamic_cast<IdentExpr*>(operand);
            if (!ident) {
                if (const auto* call = dynamic_cast<CallExpr*>(operand)) {
                    ident = dynamic_cast<IdentExpr*>(call->callee.get());
                }
            }
            return ident && !lookupSymbol(ident->name);
        };
        const auto choiceOperandExpected =
            [this](const ResolvedType& other) -> std::optional<ResolvedType> {
            if (other.isUnknown() || !lookupChoiceForType(other)) {
                return std::nullopt;
            }
            ResolvedType expected = other;
            expected.viewKind.clear();
            expected.viewScope.clear();
            expected.scopeName.clear();
            return expected;
        };
        // Auto-deref plain-scalar borrows in operator position:
        // `value + 1`, `value & 3`, `a + b` over `ref` operands
        // read through the borrow. Owned aggregates keep their
        // view type, so operator methods and comparisons on them
        // are unchanged.
        ResolvedType leftType;
        ResolvedType rightType;
        if (isComparison && bareCaseCandidate(binary->left.get()) &&
            !bareCaseCandidate(binary->right.get())) {
            rightType = autoDerefScalarType(
                analyzeExpr(binary->right.get(), operandExpected));
            const auto expected = choiceOperandExpected(rightType);
            leftType = autoDerefScalarType(analyzeExpr(
                binary->left.get(),
                expected ? &*expected : operandExpected));
        } else {
            leftType = autoDerefScalarType(
                analyzeExpr(binary->left.get(), operandExpected));
            const auto expected =
                isComparison && bareCaseCandidate(binary->right.get())
                    ? choiceOperandExpected(leftType)
                    : std::nullopt;
            // The right operand of `and`/`or` may not execute, so a
            // carrier assignment inside it merges borrow sources
            // and slot categories alike: join the entry state
            // with the right operand's end state.
            const FnCategoryState entryCategories =
                isLogical ? snapshotFnCategories() : FnCategoryState{};
            if (isLogical) ++conditionalDepth;
            rightType = autoDerefScalarType(analyzeExpr(
                binary->right.get(),
                expected ? &*expected : operandExpected));
            if (isLogical) {
                --conditionalDepth;
                joinFnCategories(
                    entryCategories, {snapshotFnCategories()}, true);
            }
        }

        const auto preferredType = numericLiteralContextType(operandExpected, leftType, rightType);
        if (preferredType.has_value()) {
            if (isNumericLiteralType(leftType)) {
                leftType = analyzeExpr(binary->left.get(), &*preferredType);
            }
            if (isNumericLiteralType(rightType)) {
                rightType = analyzeExpr(binary->right.get(), &*preferredType);
            }
        }

        if (leftType.isOpaqueExternal()) {
            reportError(binary->left.get(), opaqueExternalValueUseMessage(leftType, isComparison ? "comparison operand" : "arithmetic operand"), "CAT0115");
        }
        if (rightType.isOpaqueExternal()) {
            reportError(binary->right.get(), opaqueExternalValueUseMessage(rightType, isComparison ? "comparison operand" : "arithmetic operand"), "CAT0115");
        }

        auto getOpMethod = [](const std::string& op) -> std::string {
            if (op == "+") return "add";
            if (op == "-") return "sub";
            if (op == "*") return "mul";
            if (op == "/") return "div";
            if (op == "==" || op == "!=") return "equal";
            if (op == "<" || op == ">" || op == "<=" || op == ">=") return "compare";
            return "";
        };

        std::string opMethod = getOpMethod(binary->op);
        const FunctionSignature* opMethodSig = nullptr;
        std::optional<MethodSignature> boundOpMethod;
        if (!opMethod.empty() && !leftType.isUnknown()) {
            if (leftType.isGeneric) {
                // An operator on a type parameter is available only
                // when a bound contract provides the operator method
                // (`add`/`equal`/`compare`); the definition is
                // checked against the bound, not a concrete type.
                boundOpMethod = contractMethodSignature(leftType, opMethod);
                if (boundOpMethod.has_value()) {
                    opMethodSig = &boundOpMethod->function;
                }
            } else {
                opMethodSig = lookupFunctionSignature(leftType.name + "." + opMethod);
                if (opMethodSig && !leftType.nominalIdentity.empty() &&
                    opMethodSig->receiverType.has_value() &&
                    !opMethodSig->receiverType->nominalIdentity.empty() &&
                    leftType.nominalIdentity !=
                        opMethodSig->receiverType->nominalIdentity) {
                    opMethodSig = nullptr;
                }
            }
        }

        if (isLogical) {
            if (!leftType.isUnknown() && leftType.name != "Bool") {
                reportError(binary->left.get(), "Logical operator '" + binary->op + "' requires Bool operands, got " + leftType.describe() + ". Hint: write a comparison such as `x > 0` on each side; Cat does not treat numbers or text as conditions.", "CAT0101");
            }
            if (!rightType.isUnknown() && rightType.name != "Bool") {
                reportError(binary->right.get(), "Logical operator '" + binary->op + "' requires Bool operands, got " + rightType.describe() + ". Hint: write a comparison such as `x > 0` on each side; Cat does not treat numbers or text as conditions.", "CAT0101");
            }
            type = makePlainType("Bool");
        } else if (leftType.isOpaqueExternal() || rightType.isOpaqueExternal()) {
            type = makeUnknownType();
        } else if (opMethodSig != nullptr) {
            // Right operand must match the method's other parameter
            // (paramTypes excludes the receiver).
            if (!opMethodSig->paramTypes.empty() && !rightType.isUnknown()) {
                const ResolvedType& other = opMethodSig->paramTypes.back();
                ResolvedType otherReferent = other;
                otherReferent.viewKind.clear();
                otherReferent.viewScope.clear();
                if (!canAssignType(rightType, other) && !sameType(rightType, other) &&
                    !sameType(rightType, otherReferent)) {
                    reportError(binary->right.get(),
                        "Operator '" + binary->op + "' on '" + leftType.describe() +
                            "' expects '" + other.describe() + "', got '" +
                            rightType.describe() + "'. Hint: make the right operand `" +
                            other.describe() + "` to match the operator method.", "CAT0101");
                }
            }
            if (isComparison) {
                // equal -> Bool (!= negates); compare -> Int32 (ordering
                // compares the result against zero).
                const std::string want = opMethod == "compare" ? "Int32" : "Bool";
                if (opMethodSig->returnType.name != want) {
                    reportError(
                        binary,
                        "Operator method '" + leftType.name + "." + opMethod +
                            "' must return " + want + " for comparison '" + binary->op +
                            "', got " + opMethodSig->returnType.describe() + ".", "CAT0101");
                    type = makeUnknownType();
                } else {
                    type = makePlainType("Bool");
                }
            } else {
                type = opMethodSig->returnType;
            }
        } else if (isComparison && (leftType.name == "Range" || rightType.name == "Range")) {
            reportError(binary, "Range values support `in` membership only; range comparisons are not supported.", "CAT0101");
            type = makeUnknownType();
        } else if (isComparison) {
            // Comparison whitelist (maturity K11/K12): numeric scalars
            // (including Char) support every comparison; Bool and Str
            // support equality only, as does Unit (one value, so ==
            // is always true). Aggregates, String, Span and
            // collections have no ratified comparison semantics and no
            // backend lowering, so they are rejected here with a span
            // instead of passing check and failing (or, for Span in the
            // text backend, silently comparing bytes) later. A custom
            // equal/compare operator method remains the extension path.
            const bool equality = binary->op == "==" || binary->op == "!=";
            const auto comparableScalar = [](const ResolvedType& t) {
                return isNumericTypeName(t.name) || isNumericLiteralType(t);
            };
            const bool supportedComparison =
                (comparableScalar(leftType) && comparableScalar(rightType) &&
                 canCompareTypes(leftType, rightType)) ||
                (equality && leftType.name == "Unit" && rightType.name == "Unit") ||
                (equality && leftType.name == "Bool" && rightType.name == "Bool") ||
                (equality && leftType.name == "Str" && rightType.name == "Str") ||
                (equality && leftType.name == "Id" && sameType(leftType, rightType));
            if (!leftType.isUnknown() && !rightType.isUnknown() && !supportedComparison) {
                if (!canAssignType(rightType, leftType) && !canAssignType(leftType, rightType) &&
                    !canCompareTypes(leftType, rightType)) {
                    const std::string hintType = isNumericLiteralType(leftType)
                        ? normalizeInferredLiteralType(leftType).describe()
                        : leftType.describe();
                    reportError(binary->right.get(), "Incompatible comparison operands: " + leftType.describe() + " and " + rightType.describe() +
                                                          ". Hint: both sides of '" + binary->op +
                                                          "' must have the same type; make this side `" +
                                                          hintType +
                                                          "`, or cast a numeric value with `as`.", "CAT0101");
                } else if (leftType.name == "Id" || rightType.name == "Id") {
                    reportError(
                        binary,
                        "`" + (leftType.name == "Id" ? leftType : rightType).describe() +
                            "` handles support `==` and `!=` only; ordering, arithmetic "
                            "and conversion to an integer are not supported. Hint: keep "
                            "the `Id` and read the payload through `arena.get(id)`.", "CAT0101");
                } else {
                    reportError(
                        binary,
                        "Comparison '" + binary->op + "' on type '" + leftType.describe() +
                            "' is not supported (numeric scalars and Char support all comparisons; "
                            "Bool, Str and Unit support == and != only).", "CAT0101");
                }
            }
            type = makePlainType("Bool");
        } else if (!leftType.isUnknown() && !rightType.isUnknown() &&
                   (binary->op == "&" || binary->op == "|" ||
                    binary->op == "^" || binary->op == "<<" ||
                    binary->op == ">>")) {
            // Bitwise operators (PRD section 6; Setya, 2026-12-19):
            // integer operands of one type, result that type. A
            // shift count at or beyond the type width (or negative)
            // is a runtime defect in every mode, checked in both
            // backends; `>>` is arithmetic on signed types and
            // logical on unsigned types.
            const auto integerOperand = [](const ResolvedType& t) {
                return (isIntegerLikeTypeName(t.name) && t.name != "Char") ||
                    isIntegerLiteralType(t);
            };
            if (integerOperand(leftType) && integerOperand(rightType) &&
                (sameType(leftType, rightType) ||
                 isIntegerLiteralType(leftType) ||
                 isIntegerLiteralType(rightType))) {
                type = isNumericLiteralType(leftType)
                    ? normalizeInferredLiteralType(leftType)
                    : leftType;
                if (isNumericLiteralType(leftType) &&
                    !isNumericLiteralType(rightType)) {
                    type = rightType;
                }
            } else {
                reportError(
                    binary,
                    "Bitwise operator '" + binary->op +
                        "' requires integer operands of the same type, got " +
                        leftType.describe() + " and " + rightType.describe() +
                        ". Hint: bitwise operators work on one integer type; "
                        "cast with `as` first if the widths differ, and use "
                        "`and`/`or` for Bool logic.", "CAT0101");
                type = makeUnknownType();
            }
        } else if (!leftType.isUnknown() && !rightType.isUnknown() &&
                   (leftType.name == "Char" || rightType.name == "Char")) {
            // Char arithmetic could produce a non-scalar value (negative,
            // surrogate, above U+10FFFF), violating the Char invariant;
            // no ratified semantics exist, so reject honestly (K13,
            // escalated to Setya) instead of wrapping silently.
            reportError(
                binary,
                "Arithmetic operator '" + binary->op +
                    "' on Char is not supported: Char is a Unicode scalar value, "
                    "not an integer (comparison and Char ranges remain supported).", "CAT0101");
            type = makeUnknownType();
        } else if (!leftType.isUnknown() && !rightType.isUnknown() && binary->op == "%") {
            const bool integerOperands = sameType(leftType, rightType) &&
                (isIntegerLikeTypeName(leftType.name) || isIntegerLiteralType(leftType)) &&
                (isIntegerLikeTypeName(rightType.name) || isIntegerLiteralType(rightType));
            if (integerOperands) {
                type = leftType;
            } else {
                reportError(
                    binary->right.get(),
                    "Modulo operator '%' requires integer operands of the same type, got " +
                        leftType.describe() + " and " + rightType.describe() +
                        ". Hint: make both operands one integer type, casting with `as` if the widths differ.", "CAT0101");
                type = makeUnknownType();
            }
        } else if (!leftType.isUnknown() && !rightType.isUnknown()) {
            if (sameType(leftType, rightType) && isNumericTypeName(leftType.name)) {
                type = leftType;
            } else {
                const std::string hintType = isNumericLiteralType(leftType)
                    ? normalizeInferredLiteralType(leftType).describe()
                    : leftType.describe();
                reportError(binary->right.get(), "Incompatible arithmetic operands: " + leftType.describe() + " and " + rightType.describe() +
                                                      ". Hint: both operands of '" + binary->op +
                                                      "' must have the same type; make this side `" +
                                                      hintType +
                                                      "`, or cast a numeric value with `as` (for example `value as " +
                                                      hintType + "`).", "CAT0101");
                type = makeUnknownType();
            }
        }
    } else if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        if (analyzeCallExpr(call, expectedType, type)) {
            return type;
        }
    } else if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        // A member read through a type, contract, or builtin
        // name (`Point.new`, `Signal.on`, `Char.from`) is not
        // a value read; reject it before the object name itself
        // is analyzed as a value. A module head is handled
        // below, also before object analysis.
        if (rejectBareMemberValue(member, type)) {
            return type;
        }

        if (auto* objectIdent = dynamic_cast<IdentExpr*>(member->object.get())) {
            const auto sym = lookupSymbol(objectIdent->name);
            if (sym && sym->kind == SymbolKind::Module) {
                // A module alias exposes shared functions to call and
                // shared types to import by name; it is not a value
                // namespace. In particular a `static` stays private to
                // its module (there is no `share static`), so reading
                // `left.secret` must fail here with a tutor diagnostic
                // instead of typing as an unknown value that only the
                // backend rejects.
                const auto exported = sym->moduleInfo
                    ? sym->moduleInfo->exportedItems.find(member->member)
                    : std::unordered_map<std::string, ImportedBinding>::const_iterator{};
                const bool isExported = sym->moduleInfo &&
                    exported != sym->moduleInfo->exportedItems.end();
                if (isExported && exported->second.kind == SymbolKind::Function) {
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Module member '" + objectIdent->name + "." + member->member +
                            "' is a function, not a value. Call it, for example `" +
                            objectIdent->name + "." + member->member + "(...)`.", "CAT0116");
                } else if (isExported &&
                           (exported->second.kind == SymbolKind::Shape ||
                            exported->second.kind == SymbolKind::Choice ||
                            exported->second.kind == SymbolKind::Contract)) {
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Module member '" + objectIdent->name + "." + member->member +
                            "' is a type, not a value. Import it by name, for example "
                            "`import ...{ " + member->member + " }`, then use it as a type.", "CAT0116");
                } else {
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Module '" + objectIdent->name + "' does not expose a value member '" +
                            member->member + "'. A `static` stays private to its module; "
                            "expose it through a shared function if other modules need it, "
                            "for example `share fn get_" + member->member + "() ...`.", "CAT0110");
                }
                type = makeUnknownType(member->member);
                analysisResult.exprTypes[expr] = type;
                return type;
            }
        }

        const ResolvedType objectType = analyzeExpr(member->object.get());
        if (!objectType.isUnknown()) {
            if (objectType.name == "Id" || objectType.name == "ArenaError") {
                reportError(
                    spanOr(member->memberSpan, member->span),
                    "`" + objectType.describe() +
                        "` is opaque and has no fields or methods; " +
                        (objectType.name == "Id"
                             ? "pass the handle to `arena.get(id)`, `arena.get_mut(id)`, "
                               "`arena.try_get(id)` or `arena.try_get_mut(id)`."
                             : "discriminate it with `pick` (`StaleId`, `ForeignId`, `OutOfBounds`)."), "CAT0103");
                type = makeUnknownType(member->member);
            } else if (objectType.isOpaqueExternal()) {
                reportError(member->object.get(), opaqueExternalValueUseMessage(objectType, "member access"), "CAT0115");
            } else if (const ShapeInfo* fieldShape = lookupShapeForType(objectType);
                       fieldShape != nullptr &&
                       fieldShape->fields.find(member->member) != fieldShape->fields.end()) {
                // Field visibility (PRD section 17): `share` is the
                // only visibility rule, so a field without `share`
                // is private to its defining module, exactly like a
                // non-shared method. View shapes stay exempt here
                // for now: the 2026-12-22 decision closed view
                // literals cross-module, not view field reads, so
                // that surface remains Setya's separate decision.
                // The field type is still returned below so one
                // private access does not cascade into follow-on
                // type errors.
                if (fieldShape->isForeign && !fieldShape->isViewShape &&
                    !fieldShape->sharedFields.contains(member->member)) {
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Field '" + member->member + "' of " +
                            objectType.describeWithOrigin() +
                            " is private to its defining module: only "
                            "`share` fields are visible here. Hint: use a "
                            "`share fn` method from its module, or declare "
                            "the field `share " +
                            member->member + ": ...` there.", "CAT0110");
                }
                // A field and a method may share a name: a plain member
                // access reads the field, while `value.name(...)` still
                // resolves the method through the call path. Preferring
                // the method here typed the field access as an unknown
                // method placeholder and failed only in the backend.
                ResolvedType fieldType = instantiateGenericType(
                    fieldShape->fields.at(member->member),
                    fieldShape->typeParams,
                    objectType.params,
                    "shape '" + objectType.name + "'");
                if (fieldShape->isViewShape) {
                    fieldType = bindFormalScopeName(fieldType, fieldShape->scopeParamName, objectType.scopeName);
                }
                type = adaptMemberType(objectType, fieldType);
            } else if (const auto methodSignature = lookupMethodSignature(objectType, member->member);
                       methodSignature.has_value()) {
                if (methodSignature->isUnratifiedBuiltin) {
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        builtin_methods::unratifiedBuiltinMethodMessage(
                            objectType.name, member->member), "CAT0103");
                } else {
                    // A method is not a value: Cat has no method
                    // tear-off, so reading `values.insert` without
                    // calling it cannot type as an unknown binding
                    // that only fails later.
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "`" + member->member + "` is a method of `" +
                            objectType.describe() +
                            "`, not a value. Hint: call it on the "
                            "receiver, for example `value." +
                            member->member +
                            "(...)`; to pass behaviour around, wrap "
                            "the call in a closure.",
                        "CAT0116");
                }
                type = makeUnknownType(member->member);
            } else if (objectType.name == "Tuple") {
                const auto index = parseTupleProjectionIndex(member->member);
                if (!index.has_value()) {
                    reportError(spanOr(member->memberSpan, member->span), "Tuple projection requires a numeric index such as `.0`. Hint: tuple elements have no names; write `.0`, `.1`, and so on, or destructure with `val (a, b) = pair`.", "CAT0103");
                } else if (*index >= objectType.params.size()) {
                    reportError(
                        spanOr(member->memberSpan, member->span),
                        "Tuple projection index " + std::to_string(*index) + " is out of range for a tuple with " +
                            std::to_string(objectType.params.size()) +
                            (objectType.params.size() == 1 ? " element." : " elements."), "CAT0107");
                } else {
                    member->member = std::to_string(*index);
                    type = adaptMemberType(objectType, objectType.params[*index]);
                }
            } else {
                const ShapeInfo* shape = lookupShapeForType(objectType);
                if (!shape) {
                    if (objectType.isGeneric) {
                        reportError(
                            spanOr(member->memberSpan, member->span),
                            "Type parameter '" + objectType.name +
                                "' has no field '" + member->member +
                                "': a generic parameter only offers what "
                                "its bounds promise. Hint: add a bound "
                                "contract with a method for this access, "
                                "for example `with " + objectType.name +
                                ": Show` and `" + objectType.name +
                                "` value `.show()`.", "CAT0109");
                    } else if (!objectType.nominalIdentity.empty() &&
                        lookupChoiceForType(objectType) == nullptr) {
                        reportError(
                            spanOr(member->memberSpan, member->span),
                            "Type " + objectType.describeWithOrigin() +
                                " does not expose its fields here because its declaration "
                                "is not imported in this module. Hint: import the type by "
                                "name, for example `import ...{ " + objectType.name +
                                " }`, or use a shared function from its module.", "CAT0110");
                    } else {
                        // The type is fully visible here and simply
                        // has no such field/member (a builtin, a
                        // choice, a scalar): unknown member, not a
                        // visibility rule. The not-imported branch
                        // above stays CAT0110 because its fields
                        // exist but are not exposed in this module.
                        reportError(
                            spanOr(member->memberSpan, member->span),
                            "Type '" + objectType.name +
                                "' does not expose fields." +
                                builtin_methods::nearMissMethodHint(
                                    objectType.name, member->member), "CAT0103");
                    }
                } else {
                    const auto fieldIt = shape->fields.find(member->member);
                    if (fieldIt == shape->fields.end()) {
                        reportError(spanOr(member->memberSpan, member->span),
                                    "Unknown field '" + member->member + "' on type " + objectType.describeWithOrigin() + "." +
                                        memberListHint(objectType.name, "fields", shape->fieldOrder,
                                                       "add a '" + member->member + "' field to '" + objectType.name + "'"), "CAT0103");
                    } else {
                        ResolvedType fieldType = instantiateGenericType(
                            fieldIt->second,
                            shape->typeParams,
                            objectType.params,
                            "shape '" + objectType.name + "'");
                        if (shape->isViewShape) {
                            fieldType = bindFormalScopeName(fieldType, shape->scopeParamName, objectType.scopeName);
                        }
                        type = adaptMemberType(objectType, fieldType);
                    }
                }
            }
        }
    }

    analysisResult.exprTypes[expr] = type;
    return type;
}

} // namespace claw::frontend
