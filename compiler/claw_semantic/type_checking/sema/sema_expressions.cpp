#include "claw_semantic/type_checking/sema/sema_internal.h"
#include "claw_semantic/type_checking/builtin_methods.h"
#include "claw_semantic/type_checking/choice_utils.h"
#include "claw_semantic/type_checking/numeric_literals.h"

#include "claw_frontend/ast/ast.h"
#include "claw_frontend/ast/builtin_type_names.h"

#include <algorithm>
#include <functional>
#include <cstddef>
#include <functional>
#include <unordered_set>

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;
// Per-node-kind expression analysis, split out of
// analyzeExpr so each recursion level carries only the
// locals of the node kind it is analyzing. The
// monolithic function's -O0 frame held every branch's
// locals at once (~99 KB measured), so a legal
// 100-deep unary/binary chain overflowed the default
// 8 MB stack in Debug/no-LLVM builds while Release
// passed. Each helper returns true when it took the
// early return the branch used to take (exprTypes
// already recorded); false falls through to the
// shared tail in analyzeExpr exactly as before.
bool SemanticAnalyzer::analyzeTupleExpr(
    TupleExpr* tupleExpr, Expr* expr,
    const ResolvedType* expectedType,
    ResolvedType& type) {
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
            if (expectedElement &&
                canCopyOutPlain(elementType, *expectedElement)) {
                // A plain element copies out of the borrow
                // into the tuple slot; the slot holds the
                // plain type, not the view.
                elementType = *expectedElement;
            }
            if (!isSupportedTupleDestructuringField(elementType)) {
                reportError(
                    tupleExpr->elements[i].get(),
                    "Tuple fields must be concrete plain values, Anchor[T] with concrete plain T, or an owned `fn(A) -> R` closure; views, Span, generic fields, and other owned types are not supported. Hint: keep an owned value in a shape field or a Vec element, or capture it in a `move` closure stored in the tuple.", "CAT0111");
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
    return false;
}

bool SemanticAnalyzer::analyzeArrayExpr(
    ArrayExpr* arrayExpr, Expr* expr,
    const ResolvedType* expectedType,
    ResolvedType& type) {
    if (arrayExpr->isSet || arrayExpr->isMap) {
        // `set(...)` / `map{k: v}` literals (ratified design decision,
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
                        actualType.describeDiagnostic() +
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
                !canAssignType(actualType, targetType) &&
                !canCopyOutPlain(actualType, targetType)) {
                reportError(
                    arrayExpr->elements[i].get(),
                    role + " must have type " +
                        targetType.describeDiagnostic() + "; got " +
                        actualType.describeDiagnostic() + ".",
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
                            candidate.describeDiagnostic() +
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
                            elementType.describeDiagnostic() + ", got " + normalizedCandidate.describeDiagnostic() + ".", "CAT0101");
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
                !canAssignType(actualType, elementType) &&
                !canCopyOutPlain(actualType, elementType)) {
                reportError(
                    element.get(),
                    "Vec literal elements must have type " + elementType.describeDiagnostic() +
                        "; got " + actualType.describeDiagnostic() + ".", "CAT0101");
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
                            candidate.describeDiagnostic() +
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
                            elementType.describeDiagnostic() + ", got " + candidate.describeDiagnostic() + ".", "CAT0101");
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
                !canAssignType(actualType, elementType) &&
                !canCopyOutPlain(actualType, elementType)) {
                reportError(
                    element.get(),
                    "Fixed Array literal elements must have type " + elementType.describeDiagnostic() +
                        "; got " + actualType.describeDiagnostic() + ".", "CAT0101");
            }
        }

        if (expectedArray) {
            const std::string expectedLength = expectedType->params[1].name;
            if (expectedLength != std::to_string(arrayExpr->elements.size())) {
                reportError(
                    arrayExpr,
                    "Array literal has " + std::to_string(arrayExpr->elements.size()) +
                        (arrayExpr->elements.size() == 1 ? " element, but the expected type is " : " elements, but the expected type is ") + expectedType->describeDiagnostic() + ".", "CAT0101");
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
    return false;
}

bool SemanticAnalyzer::analyzeShapeInitExpr(
    ShapeInitExpr* shapeInit, Expr* expr,
    const ResolvedType* expectedType,
    ResolvedType& type) {
    if (shapeInit->name == "Arena" || shapeInit->name == "Pool" ||
        shapeInit->name == "Id" || shapeInit->name == "ArenaError" ||
        shapeInit->name == "CStrError") {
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
                : shapeInit->name == "CStrError"
                      ? "`CStrError` is a choice, not a shape; its cases are "
                        "`InteriorNul` and `NotTerminated`, handled with `pick`."
                      : "`" + shapeInit->name +
                            "` cannot be constructed directly; handles only come from "
                            "`arena.alloc(...)` or `arena.try_alloc(...)`.", "CAT0104");
        analysisResult.exprTypes[expr] = type;
        return true;
    }
    const ShapeInfo* shapeInfo = lookupShape(shapeInit->name);
    if (!shapeInfo) {
        // `set{}`/`vec{}` are collection-literal guesses,
        // not shape constructors: the import tutor sent
        // the reader hunting for a `set` shape to import
        // (Koda release-alpha friction). Name the literal
        // forms that exist instead.
        if (shapeInit->name == "set" || shapeInit->name == "vec") {
            reportError(
                shapeInit,
                "Unknown shape constructor: " + shapeInit->name +
                    ". Hint: `" + shapeInit->name +
                    "{}` is not a collection literal in C@; " +
                    (shapeInit->name == "set"
                         ? "write `set(1, 2)` for a Set with "
                           "elements, `set()` with an annotated "
                           "binding such as `var values: "
                           "Set[Int32] = set()` for an empty one, "
                           "or `Set[Int32].default()`."
                         : "write `vec[1, 2]` for a Vec with "
                           "elements, or `Vec[Int32].default()` "
                           "for an empty one."),
                "CAT0103");
            analysisResult.exprTypes[expr] = type;
            return true;
        }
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
        return true;
    }
    // Constructing a dated shape is a use of it, with or
    // without a type annotation naming it on the same line
    // (the line-keyed dedupe keeps that to one report).
    checkCompatUse(shapeInit->span, shapeInit->name,
                   shapeInfo->compat);
    // Shape-literal locality (PRD section 1): a literal is only
    // valid in the module that defines the shape, view shapes
    // included (ratified design decision, 2026-12-22: rejected outright, no view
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
            return true;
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
                                            ? substituteType(missingIt->second, genericBindings).describeDiagnostic()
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
            : canAssignType(valueType, expectedFieldType) ||
                  canCopyOutPlain(valueType, expectedFieldType);
        if (!valueType.isOpaqueExternal() && !matches) {
            reportError(
                field->value.get(),
                "Shape literal field type mismatch for '" + field->name + "': expected " +
                    expectedFieldType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin() + "." +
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
    return false;
}

bool SemanticAnalyzer::analyzeIdentExpr(
    IdentExpr* ident, Expr* expr,
    const ResolvedType* expectedType,
    ResolvedType& type) {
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
            return true;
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
                    return true;
                } else {
                    checkCompatUse(ident->span, expectedType->name,
                                   choiceInfo->compat);
                    ChoiceConstructorInfo constructorInfo;
                    constructorInfo.resultType = *expectedType;
                    constructorInfo.variantName = choice_utils::findChoiceVariantName(*choiceInfo, ident->name).value_or(ident->name);
                    analysisResult.choiceConstructors[ident] = std::move(constructorInfo);
                    type = *expectedType;
                    analysisResult.exprTypes[expr] = type;
                    return true;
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
        return true;
    }
    const auto sym = identSymbol;
    if ((canonicalTypeName(ident->name) == "ArenaError" ||
         canonicalTypeName(ident->name) == "CStrError") &&
        (!sym || sym->kind == SymbolKind::Choice)) {
        // The injected builtin choice declaration makes the name
        // resolve; as a value it is still a type, not a case.
        reportError(
            ident,
            canonicalTypeName(ident->name) == "ArenaError"
                ? "`ArenaError` is a type, not a value; it only appears as the "
                  "failure payload of `try_get` / `try_get_mut`, and its cases "
                  "(`StaleId`, `ForeignId`, `OutOfBounds`) are handled with `pick`."
                : "`CStrError` is a type, not a value; it only appears as the "
                  "failure payload of `as_c_str()`, and its cases "
                  "(`InteriorNul`, `NotTerminated`) are handled with `pick`.",
            "CAT0116");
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
                const auto owners = bareCaseOwners(ident->name);
                if (!owners.empty()) {
                    // A case of another choice against a
                    // known expected choice is a type
                    // mismatch naming both sides, not an
                    // unknown variant of the expected type.
                    std::string ownerPhrase;
                    for (size_t i = 0; i < owners.size(); ++i) {
                        if (i != 0) {
                            ownerPhrase +=
                                i + 1 == owners.size() ? " and " : ", ";
                        }
                        ownerPhrase += "`" + owners[i].first + "`";
                    }
                    reportError(
                        ident,
                        "`" + ident->name + "` is a case of " +
                            ownerPhrase +
                            ", but the expected type here is `" +
                            expectedType->describeDiagnostic() +
                            "`. Hint: use one of its cases, or "
                            "change the expected type to " +
                            ownerPhrase + ".",
                        "CAT0101");
                    type = makeUnknownType(ident->name);
                } else {
                    reportError(
                        ident,
                        "Unknown choice variant '" + ident->name + "' for type '" + expectedType->name + "'." +
                            memberListHint(expectedType->name, "variants",
                                           expectedChoiceInfo->variantOrder,
                                           "add a '" + ident->name + "' variant to '" + expectedType->name + "'"), "CAT0103");
                }
            } else if (!rejectBareVariantValue(ident, type)) {
                reportError(ident, "Undefined variable: " + ident->name +
                                       undefinedNameHint(ident->name), "CAT0102");
            }
        }
    } else if (sym->kind == SymbolKind::Variable) {
        type = sym->type;
        ident->backendBindingKey = sym->backendBindingKey;
        if (sym->isStatic) {
            // Reading a dated static is a use of it (the
            // `take()` receiver read included).
            checkCompatUse(ident->span, ident->name, sym->compat);
        }
        if (sym->isStatic && sym->type.name == "Pool" &&
            sym->type.viewKind.empty() && staticTakeReceiver != ident) {
            // Sole exclusive-access path (ratified design decision, static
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
    return false;
}

bool SemanticAnalyzer::analyzeIndexExpr(
    IndexExpr* index, Expr* expr,
    const ResolvedType* expectedType,
    ResolvedType& type) {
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
                    spelled = resolveTypeNode(poolNode.get(), {}).describeDiagnostic();
                }
            }
        } else if (auto payloadNode = decodeTypeExpr(index->index.get())) {
            spelled = headIdent->name + "[" +
                resolveTypeNode(payloadNode.get(), {}).describeDiagnostic() + "]";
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
        return true;
    }
    // A spelled instantiation (`Packet[Int32]`, `Vec[Int32]`)
    // or a function name indexed as a value is still not a
    // value; a variable head indexes normally below.
    if (rejectBareIndexValue(index, type)) {
        return true;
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
    ResolvedType objectType;
    {
        bool handledObject = false;
        if (!bareCaseNamesInExpectedPosition(index->object.get())
                 .empty() &&
            !bareCaseExprShadowed(index->object.get())) {
            const std::vector<ResolvedType> candidates =
                bareCaseConstructCandidates(index->object.get());
            std::vector<ResolvedType> selected;
            if (expectedType && !expectedType->isUnknown() &&
                !expectedType->isOpaqueExternal()) {
                for (const ResolvedType& candidate : candidates) {
                    if ((candidate.name == "Vec" ||
                         candidate.name == "Array" ||
                         candidate.name == "Span") &&
                        !candidate.params.empty() &&
                        sameType(candidate.params.front(),
                                 *expectedType)) {
                        selected.push_back(candidate);
                    }
                }
            }
            if (selected.size() == 1) {
                // The expected element type determines the
                // collection literal's element:
                // `val c: Color = vec[green][0]`.
                objectType = analyzeExpr(index->object.get(),
                                         &selected.front());
                handledObject = true;
            } else if (selected.size() > 1) {
                reportBareCaseAmbiguous(
                    index->object.get(), selected,
                    "the expected element type `" +
                        expectedType->describeDiagnostic() +
                        "` selects none of the candidates");
                analyzeExpr(index->object.get(),
                            &selected.front());
                objectType = makeUnknownType();
                handledObject = true;
            } else if (candidates.size() == 1 &&
                       !dynamic_cast<ArrayExpr*>(
                           index->object.get())) {
                // A sole non-collection candidate is analyzed
                // as its type so the index diagnostic names
                // it (`green[0]`). A collection literal
                // without an expected element type keeps its
                // CAT0116: indexing alone does not determine
                // the element type.
                objectType = analyzeExpr(index->object.get(),
                                         &candidates.front());
                handledObject = true;
            } else if (expectedType &&
                       !expectedType->isUnknown() &&
                       candidates.size() > 1) {
                reportBareCaseAmbiguous(
                    index->object.get(), candidates,
                    "the expected element type `" +
                        expectedType->describeDiagnostic() +
                        "` selects none of the candidates");
                analyzeExpr(index->object.get(),
                            &candidates.front());
                objectType = makeUnknownType();
                handledObject = true;
            }
        }
        if (!handledObject) {
            objectType = analyzeExpr(index->object.get());
        }
    }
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
                : "`" + objectType.describeDiagnostic() +
                      "` is an opaque handle and cannot be indexed; pass it to "
                      "`arena.get(id)` or `arena.try_get(id)`.", "CAT0101");
        type = makeUnknownType();
        analysisResult.exprTypes[expr] = type;
        return true;
    }
    const ResolvedType expectedIndexType = makePlainType("USize");
    // A byte-range view on Str takes Range[USize] (0.4
    // ratification: endpoints share len()'s unit, so a literal
    // range and text[0..text.len()] type without casts). Only
    // the range-literal form gets that expectation; text[0]
    // keeps the integer-index tutor below.
    ResolvedType expectedRangeType = makePlainType("Range");
    expectedRangeType.params.push_back(makePlainType("USize"));
    const auto* rangeLiteral =
        dynamic_cast<const BinaryExpr*>(index->index.get());
    const bool strRangeLiteral = objectType.name == "Str" &&
        rangeLiteral &&
        (rangeLiteral->op == ".." || rangeLiteral->op == "..=");
    ResolvedType indexType;
    if (!analyzeBareCaseOperand(
            index->index.get(), indexType,
            "an index must be `USize`, which selects none of "
            "the candidates")) {
        indexType = analyzeExpr(
            index->index.get(),
            strRangeLiteral ? &expectedRangeType
                            : &expectedIndexType);
    }
    const bool strRangeIndex = objectType.name == "Str" && isUSizeRangeType(indexType);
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
        } else if (objectType.name == "Str" &&
                   indexType.name == "Range") {
            reportError(
                index->index.get(),
                "A byte-range view on `Str` takes `Range[USize]` "
                "(endpoints in the same unit as `len()`), got " +
                    indexType.describeDiagnostic() +
                    ". Hint: cast the endpoints with `as USize` or "
                    "store the range as `Range[USize]`.",
                "CAT0101");
        } else {
            reportError(index->index.get(), "Index expression must have type USize, got " + indexType.describeDiagnostic(), "CAT0101");
        }
    }

    if (!objectType.isUnknown() && !objectType.isOpaqueExternal()) {
        if (objectType.name == "Str" || objectType.name == "String") {
            if (strRangeIndex) {
                type = asViewType(makeOwnedType("Str"), "ref");
                type.viewScope = objectType.viewScope;
            } else if (indexType.name == "Range") {
                // Wrong-endpoint range: the Range[USize] tutor
                // above is the one error; do not stack the
                // integer-index tutor on the same form.
                type = makeUnknownType();
            } else {
                // Text is UTF-8 and cannot be indexed by an
                // integer (PRD section 22 point 12): a byte
                // position is not a character position. The
                // explicit byte surfaces stay: scan over Str
                // yields UInt8 bytes, and a Range[USize] index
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
                "Type '" + objectType.describeDiagnostic() +
                    "' does not support index access." +
                    builtin_methods::collectionUseHint(objectType.name), "CAT0101");
        }
    }
    return false;
}

} // namespace claw::frontend
