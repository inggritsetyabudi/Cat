#include "semantic/type_checking/sema/sema_internal.h"
#include "semantic/type_checking/choice_utils.h"
#include "semantic/type_checking/numeric_literals.h"

#include "frontend/ast/ast.h"

#include <cstddef>
#include <functional>
#include <unordered_set>

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;

void SemanticAnalyzer::analyzeStmt(Stmt* stmt) {
    if (auto* bind = dynamic_cast<BindingStmt*>(stmt)) {
        if (bind->tuplePattern) {
            if (bind->isMutable) {
                reportError(bind, "Tuple destructuring is currently supported only for immutable `val` bindings.");
            }
            if (!bind->value) {
                reportError(bind, "Tuple destructuring requires an initializer.");
                return;
            }

            const ResolvedType valueType = analyzeExpr(bind->value.get());
            if (valueType.isOpaqueExternal()) {
                reportError(bind->value.get(), opaqueExternalValueUseMessage(valueType, "tuple destructuring"));
                return;
            }
            if (valueType.name != "Tuple") {
                reportError(bind, "Tuple destructuring requires a tuple value, got " + valueType.describe() + ".");
                return;
            }
            if (valueType.isView() || !valueType.viewKind.empty()) {
                reportError(bind, "Tuple destructuring consumes the tuple value and cannot destructure a view tuple.");
                return;
            }
            if (bind->tuplePattern->kind != PickPatternKind::Tuple) {
                reportError(bind, "Tuple destructuring requires a tuple pattern.");
                return;
            }
            if (valueType.params.size() != bind->tuplePattern->elements.size()) {
                reportError(
                    bind,
                    "Tuple destructuring expects " + std::to_string(bind->tuplePattern->elements.size()) +
                        (bind->tuplePattern->elements.size() == 1 ? " binding, but the tuple has " : " bindings, but the tuple has ") +
                        std::to_string(valueType.params.size()) +
                        (valueType.params.size() == 1 ? " field." : " fields."));
                return;
            }

            const bool nestedPattern = hasNestedTuplePattern(bind->tuplePattern.get());
            if (nestedPattern && !isPlainTupleDestructuringField(valueType)) {
                reportError(
                    bind,
                    "Nested tuple destructuring currently supports only plain, concrete, non-view tuple values; got " +
                        valueType.describe() + ".");
                return;
            }

            std::function<void(PickPattern*, const ResolvedType&, const std::string&, bool)> bindPattern;
            bindPattern = [&](PickPattern* pattern, const ResolvedType& patternType, const std::string& path, bool root) {
                if (pattern->kind == PickPatternKind::Tuple) {
                    if (!root && patternType.name != "Tuple") {
                        reportError(
                            pattern->span,
                            "Nested tuple destructuring pattern at element " + path + " requires a tuple value, got " +
                                patternType.describe() + ".");
                        return;
                    }
                    if (pattern->elements.size() != patternType.params.size()) {
                        reportError(
                            pattern->span,
                            "Tuple destructuring pattern at element " + path + " expects " +
                                std::to_string(pattern->elements.size()) +
                                (pattern->elements.size() == 1 ? " binding, but the tuple has " : " bindings, but the tuple has ") +
                                std::to_string(patternType.params.size()) +
                                (patternType.params.size() == 1 ? " field." : " fields."));
                        return;
                    }
                    for (size_t i = 0; i < pattern->elements.size(); ++i) {
                        const std::string childPath = root
                            ? std::to_string(i)
                            : path + "." + std::to_string(i);
                        bindPattern(pattern->elements[i].get(), patternType.params[i], childPath, false);
                    }
                    return;
                }

                if (!isSupportedTupleDestructuringField(patternType)) {
                    reportError(
                        pattern->span,
                        "Tuple destructuring currently supports plain fields and Anchor[T] fields with plain T; element " +
                            path + " has type " + patternType.describe() + ".");
                    return;
                }
                if (pattern->kind == PickPatternKind::Binding) {
                    defineVariable(
                        pattern->name,
                        patternType,
                        false,
                        "Duplicate variable declaration: " + pattern->name,
                        pattern->span,
                        std::nullopt,
                        bind,
                        &pattern->backendBindingKey);
                }
            };
            bindPattern(bind->tuplePattern.get(), valueType, "", true);
            return;
        }

        const ResolvedType declaredType = bind->type ? resolveTypeNode(bind->type.get(), {}) : makeUnknownType();
        const ResolvedType valueType = bind->value
            ? analyzeExpr(bind->value.get(), bind->type ? &declaredType : nullptr)
            : makeUnknownType();
        const bool opaqueInitializer = bind->value && valueType.isOpaqueExternal();
        ResolvedType finalType = bind->type ? declaredType : normalizeInferredLiteralType(valueType);

        if (!bind->type && !bind->value && !bind->isMutable) {
            reportError(bind, "Binding requires a type or an initializer: " + bind->name);
            finalType = makeUnknownType();
        }

        if (!bind->isMutable && !bind->value) {
            reportError(bind, "Immutable binding requires an initializer: " + bind->name);
        }

        if (finalType.name == "Unit") {
            reportError(
                bind,
                "Binding '" + bind->name +
                    "' cannot hold a Unit value yet; Unit is supported only as a "
                    "function return type. Call the function as a statement instead.");
        }

        if (opaqueInitializer) {
            reportError(
                bind->value.get(),
                opaqueExternalValueUseMessage(valueType, "binding initializer for '" + bind->name + "'"));
            if (!bind->type) {
                finalType = makeUnknownType();
            }
        }

        if (bind->value && typeContainsBorrowedStorage(valueType) &&
            expressionReturnsBorrowFromOwnedTemporary(*this, bind->value.get())) {
            reportError(
                bind->value.get(),
                "This view refers to a temporary value that is about to be destroyed. Hint: keep the owner in a local variable, then derive the view from it.");
        }
        const bool bindingTypeMatches = finalType.isView()
            ? canPassArgumentType(bind->value.get(), valueType, finalType)
            : canAssignType(valueType, finalType);
        if (bind->type && bind->value && !opaqueInitializer && !bindingTypeMatches) {
            reportError(
                bind,
                "Initializer type mismatch for '" + bind->name + "': expected " +
                    finalType.describeWithOrigin() + ", got " + valueType.describeWithOrigin());
        }

        if (!bind->type && bind->value && isIntegerLiteralType(valueType)) {
            validateInferredIntegerLiteral(bind->value.get(), finalType.name);
            analysisResult.exprTypes[bind->value.get()] = finalType;
        }

        if (rawDepth == 0 && isRawAddressType(finalType)) {
            reportError(bind, "Raw address values may only appear inside raw blocks.");
        }
        validateScopedViewType(finalType, bind, "bindings");
        if (bind->value && finalType.isView() && !finalType.viewScope.empty()) {
            validateScopedBorrowSource(bind->value.get(), finalType, bind, "binding initializer");
        }
        if (bind->value && valueType.isView() && !valueType.viewScope.empty() &&
            (!finalType.isView() || finalType.viewScope.empty())) {
            reportError(
                bind,
                "Scoped ref `" + valueType.describe() + "` cannot be stored in binding '" + bind->name +
                    "'. Keep it inside `scope " + valueType.viewScope + "` or store an owned value instead.");
        }

        std::vector<std::string> finalScopes;
        collectNamedScopeNames(finalType, finalScopes);
        for (const auto& scopeName : finalScopes) {
            if (!isNamedScopeActive(scopeName)) {
                reportError(bind, "Type " + finalType.describe() + " is only valid inside `scope " + scopeName + "`, which is not active here.");
            }
        }
        std::vector<std::string> valueScopes;
        collectNamedScopeNames(valueType, valueScopes);
        for (const auto& scopeName : valueScopes) {
            if (!isNamedScopeActive(scopeName)) {
                reportError(bind, "Initializer value for '" + bind->name + "' uses scope `" + scopeName + "`, which is not active here.");
            }
        }

        const std::optional<size_t> viewSourceParamIndex =
            ((finalType.isView() || finalType.name == "Span" || typeContainsScopeName(finalType) ||
              isBorrowedStrMaybeType(finalType)) && bind->value)
            ? resolveViewSourceParam(bind->value.get())
            : std::nullopt;

        analysisResult.bindingTypes[bind] = finalType;
        defineVariable(
            bind->name,
            finalType,
            bind->isMutable,
            "Duplicate variable declaration: " + bind->name,
            bind->span,
            viewSourceParamIndex,
            bind);
        return;
    }

    if (auto* tryStmt = dynamic_cast<TryStmt*>(stmt)) {
        const ResolvedType declaredType = tryStmt->type ? resolveTypeNode(tryStmt->type.get(), {}) : makeUnknownType();
        const ResolvedType outcomeType = analyzeExpr(tryStmt->expr.get());
        ResolvedType okType = makeUnknownType();
        ResolvedType failType = makeUnknownType();

        if (tryStmt->isMutable) {
            reportError(
                tryStmt,
                "`try` is only allowed in a `val` initializer. Use `val t = try ...` and then `var x = t`.");
        }

        if (outcomeType.isOpaqueExternal()) {
            reportError(tryStmt->expr.get(), opaqueExternalValueUseMessage(outcomeType, "try operand"));
        } else if (!outcomeType.isUnknown()) {
            if (outcomeType.name != "Result" || outcomeType.params.size() != 2) {
                reportError(tryStmt->expr.get(), "`try` requires a Result value, got " + outcomeType.describe());
            } else {
                const auto* outcomeInfo = lookupChoiceForType(outcomeType);
                if (!outcomeInfo || !choice_utils::isOutcomeLikeChoice(*outcomeInfo)) {
                    reportError(tryStmt->expr.get(), "`try` requires Result to define Ok(T) and Fail(E) single-payload variants.");
                }
                okType = outcomeType.params[0];
                failType = outcomeType.params[1];
            }
        }

        ResolvedType finalType = tryStmt->type ? declaredType : normalizeInferredLiteralType(okType);
        if (tryStmt->type && !okType.isUnknown()) {
            const bool matches = finalType.isView()
                ? canBorrowAsView(okType, finalType)
                : canAssignType(okType, finalType);
            if (!matches) {
                reportError(
                    tryStmt,
                    "`try` binding type mismatch for '" + tryStmt->name + "': expected " +
                        finalType.describeWithOrigin() + ", got " + okType.describeWithOrigin());
            }
        }

        if (tryStmt->autoPropagate) {
            if (!currentSignature || currentSignature->returnType.name != "Result" || currentSignature->returnType.params.size() != 2) {
                reportError(tryStmt, "`try` shorthand requires the current function to return Result[T, E].");
            } else if (!failType.isUnknown()) {
                const ResolvedType& currentFailType = currentSignature->returnType.params[1];
                if (!sameType(failType, currentFailType)) {
                    reportError(
                        tryStmt,
                        "`try` shorthand error type mismatch: expected " +
                            currentFailType.describeWithOrigin() + ", got " + failType.describeWithOrigin());
                }
            }
        } else {
            if (!tryStmt->failBlock || tryStmt->failName.empty()) {
                reportError(tryStmt, "`try ... else` requires a failure binding and block.");
            } else {
                if (!blockDefinitelyTerminates(tryStmt->failBlock.get())) {
                    reportError(tryStmt, "`try ... else` failure block must terminate the current control path.");
                }

                enterSemanticScope();
                defineVariable(
                    tryStmt->failName,
                    failType,
                    false,
                    "Duplicate try failure binding: " + tryStmt->failName,
                    tryStmt->span,
                    std::nullopt,
                    nullptr,
                    &tryStmt->failBindingKey);
                analyzeBlock(tryStmt->failBlock.get());
                exitSemanticScope();
            }
        }

        if (rawDepth == 0 && isRawAddressType(finalType)) {
            reportError(tryStmt, "Raw address values may only appear inside raw blocks.");
        }
        if (!finalType.scopeName.empty() && !isNamedScopeActive(finalType.scopeName)) {
            reportError(tryStmt, "Type " + finalType.describe() + " is only valid inside `scope " + finalType.scopeName + "`, which is not active here.");
        }
        validateScopedViewType(finalType, tryStmt, "`try` bindings");
        if (finalType.isView() && !finalType.viewScope.empty()) {
            validateScopedBorrowSource(tryStmt->expr.get(), finalType, tryStmt, "`try` binding");
        }

        analysisResult.tryBindingTypes[tryStmt] = finalType;
        defineVariable(
            tryStmt->name,
            finalType,
            false,
            "Duplicate variable declaration: " + tryStmt->name,
            tryStmt->span,
            std::nullopt,
            nullptr,
            &tryStmt->backendBindingKey);
        return;
    }

    if (auto* assign = dynamic_cast<AssignStmt*>(stmt)) {
        const ResolvedType targetType = assign->target ? analyzeExpr(assign->target.get()) : makeUnknownType();
        const ResolvedType valueType = assign->value ? analyzeExpr(assign->value.get(), &targetType) : makeUnknownType();

        if (assign->op != "=") {
            const bool integerTarget = isIntegerLikeTypeName(targetType.name) || isIntegerLiteralType(targetType);
            const bool numericTarget = isNumericTypeName(targetType.name) || isNumericLiteralType(targetType);
            if (targetType.name == "Char") {
                reportError(
                    assign,
                    "Compound assignment '" + assign->op +
                        "' on Char is not supported: Char is a Unicode scalar value, "
                        "not an integer (comparison and Char ranges remain supported).");
            } else if ((assign->op == "%=" && !integerTarget) || (assign->op != "%=" && !numericTarget)) {
                reportError(
                    assign,
                    "Compound assignment '" + assign->op + "' requires " +
                        (assign->op == "%=" ? "an integer target." : "a numeric target."));
            }
        }

        if (rawDepth == 0 && (isRawAddressType(valueType) || isRawAddressType(targetType))) {
            reportError(assign, "Raw address values may only appear inside raw blocks.");
        }

        const bool opaqueAssignedValue = assign->value && valueType.isOpaqueExternal();

        if (assign->value && typeContainsBorrowedStorage(valueType) &&
            expressionReturnsBorrowFromOwnedTemporary(*this, assign->value.get())) {
            reportError(
                assign->value.get(),
                "This view refers to a temporary value that is about to be destroyed. Hint: keep the owner in a local variable, then derive the view from it.");
        }

        if (auto* ident = dynamic_cast<IdentExpr*>(assign->target.get())) {
            const auto sym = lookupSymbol(ident->name);
            // Assigning through a `ref mut` scalar view writes to the
            // borrowed storage, exactly like `view.field = ...` does for
            // a `ref mut` shape; the binding itself is not rebound.
            const bool writeThroughEditScalar = sym && sym->kind == SymbolKind::Variable &&
                sym->type.viewKind == "edit" &&
                (isNumericTypeName(sym->type.name) || sym->type.name == "Bool" ||
                 sym->type.name == "Char");
            if (!sym) {
                if (ident->name != "_") {
                    reportError(ident, "Undefined variable: " + ident->name);
                }
                // `_` was already reported by the target analysis above:
                // it never binds, so there is nothing to assign to.
            } else {
                if (sym->kind != SymbolKind::Variable) {
                    reportError(
                        assign,
                        "Assignment target '" + ident->name +
                            "' is not mutable storage. Hint: assign to a `var` variable or a "
                            "field of a `var` shape instead.");
                } else if (!sym->isMutable && !writeThroughEditScalar) {
                    std::string hint;
                    if (sym->type.viewKind == "look") {
                        hint = " Hint: '" + ident->name +
                            "' is a read-only `ref` view; declare it `ref mut` at the source "
                            "if mutation through it is intended.";
                    } else if (sym->type.viewKind == "edit") {
                        hint = " Hint: mutate through the view instead, for example `" +
                            ident->name + ".field = ...`; the view binding itself cannot "
                            "be rebound.";
                    } else {
                        hint = " Hint: declare it with `var` instead of `val` if it must "
                            "change, or bind the new value with a new `val`.";
                    }
                    reportError(
                        assign, "Cannot assign to immutable binding: " + ident->name + "." + hint);
                }

                if (opaqueAssignedValue) {
                    reportError(
                        assign->value.get(),
                        opaqueExternalValueUseMessage(valueType, "assignment to '" + ident->name + "'"));
                } else {
                    std::vector<std::string> valueScopes;
                    collectNamedScopeNames(valueType, valueScopes);
                    for (const auto& scopeName : valueScopes) {
                        if (!symbolCanStoreNamedScope(*sym, scopeName)) {
                            reportError(
                                assign,
                                "Cannot store a value that is only valid inside `scope " + scopeName +
                                    "` in binding '" + ident->name +
                                    "' declared outside that scope. Move the binding inside the scope or return an owned value.");
                        }
                    }

                    if (sym->type.isUnknown()) {
                        const ResolvedType inferredType = normalizeInferredLiteralType(valueType);
                        if (!inferredType.isUnknown()) {
                            if (isIntegerLiteralType(valueType)) {
                                validateInferredIntegerLiteral(assign->value.get(), inferredType.name);
                            }
                            sym->type = inferredType;
                            if (sym->bindingDecl) {
                                analysisResult.bindingTypes[sym->bindingDecl] = inferredType;
                            }
                            if (isNumericLiteralType(valueType)) {
                                analysisResult.exprTypes[assign->value.get()] = inferredType;
                            }
                            if (inferredType.isView() || typeContainsScopeName(inferredType)) {
                                sym->viewSourceParamIndex = resolveViewSourceParam(assign->value.get());
                            } else {
                                sym->viewSourceParamIndex.reset();
                            }
                        }
                    }

                    ResolvedType underlyingType = sym->type;
                    underlyingType.viewKind.clear();
                    underlyingType.viewScope.clear();
                    underlyingType.category = TypeCategory::Plain;
                    // Rebinding a `ref mut` view (`r = ref mut y`) is not
                    // a write through the old view (`r = 42`), and the
                    // backend contract is that a `ref mut` binding is
                    // never retargeted: MIR stores through the borrow.
                    // Reject it by name instead of the old diagnostic,
                    // which claimed a mismatch between identical types.
                    // Read-only `ref` rebinding stays supported.
                    const bool viewRebind = sym->type.isView() && valueType.isView() &&
                        sym->type.viewKind == "edit" && valueType.viewKind == "edit" &&
                        sym->type.describe() == valueType.describe();
                    const bool assignmentTypeMatches = viewRebind
                        ? false
                        : writeThroughEditScalar
                        ? canAssignType(valueType, underlyingType)
                        : sym->type.isView()
                            ? canPassArgumentType(assign->value.get(), valueType, sym->type)
                            : canAssignType(valueType, sym->type);
                    if (!assignmentTypeMatches) {
                        if (viewRebind) {
                            reportError(
                                assign,
                                "Cannot rebind `ref mut` view binding '" + ident->name +
                                    "' to a different value. Hint: bind a new view with a new `val` in a narrower scope, or write through the existing view with `" +
                                    ident->name + " = value`.");
                        } else {
                            reportError(
                                assign,
                                "Assigned value type mismatch for '" + ident->name + "': expected " +
                                    sym->type.describeWithOrigin() + ", got " + valueType.describeWithOrigin());
                        }
                    }
                    if (!writeThroughEditScalar && sym->type.isView() && !sym->type.viewScope.empty()) {
                        validateScopedBorrowSource(assign->value.get(), sym->type, assign, "assignment");
                    }
                    if (valueType.isView() && !valueType.viewScope.empty() &&
                        (!sym->type.isView() || sym->type.viewScope.empty())) {
                        reportError(
                            assign,
                            "Scoped ref `" + valueType.describe() + "` cannot be stored in `" + ident->name +
                                "`. Keep it inside `scope " + valueType.viewScope + "` or store an owned value instead.");
                    }

                    if (!writeThroughEditScalar &&
                        (sym->type.isView() || typeContainsScopeName(sym->type))) {
                        sym->viewSourceParamIndex = resolveViewSourceParam(assign->value.get());
                    }
                }
            }
        } else if (auto* member = dynamic_cast<MemberExpr*>(assign->target.get())) {
            bool canMutate = false;
            if (const auto* objectType = lookupExprType(member->object.get())) {
                if (objectType->viewKind == "edit") {
                    canMutate = true;
                }
            }

            {
                // A nested field path (`outer.inner.x = ...`) mutates
                // through every enclosing field, so mutability comes from
                // the root binding: a `var` owner or a `ref mut` view of
                // it. A read-only `ref` root stays rejected.
                const Expr* root = member->object.get();
                while (const auto* nested = dynamic_cast<const MemberExpr*>(root)) {
                    root = nested->object.get();
                }
                if (auto* objectIdent = dynamic_cast<const IdentExpr*>(root)) {
                    const auto sym = lookupSymbol(objectIdent->name);
                    if (sym && sym->kind == SymbolKind::Variable &&
                        (sym->type.viewKind == "edit" ||
                         (sym->isMutable && !sym->type.isView()))) {
                        canMutate = true;
                    }
                }
            }

            if (canMutate && dynamic_cast<MemberExpr*>(member->object.get())) {
                // Nested field stores have no address path in either
                // backend yet: the default admission rejects them and
                // the legacy path would store into a loaded copy and
                // silently lose the write. Reject honestly in sema.
                reportError(
                    assign,
                    "Nested field assignment is not supported yet. "
                    "Hint: borrow the inner value first, for example `val inner = ref mut outer.inner` then `inner.field = ...`, or replace the whole inner field.");
            } else if (!canMutate) {
                reportError(
                    assign,
                    "Member assignment requires mutable storage or a ref mut view. "
                    "Hint: declare the owner with `var` instead of `val`, or take a "
                    "`ref mut` view of it first.");
            }

            if (const auto* objectType = lookupExprType(member->object.get());
                objectType && objectType->name == "Tuple" && targetType.isOwned()) {
                reportError(
                    assign,
                    "Replacing an owned tuple field directly is unsupported; destructure the tuple and rebuild it instead.");
            }

            if (opaqueAssignedValue) {
                reportError(assign->value.get(), opaqueExternalValueUseMessage(valueType, "member assignment"));
            } else if (!canAssignType(valueType, targetType)) {
                reportError(
                    assign,
                    "Assigned value type mismatch for member access: expected " +
                        targetType.describeWithOrigin() + ", got " + valueType.describeWithOrigin());
            }
        } else if (auto* index = dynamic_cast<IndexExpr*>(assign->target.get())) {
            const auto* indexObjectType = lookupExprType(index->object.get());
            if (indexObjectType && indexObjectType->name == "Str") {
                reportError(assign, "Indexed assignment is not supported for Str; string indexing is read-only.");
            } else if (indexObjectType && indexObjectType->name == "Array") {
                if (assign->op != "=") {
                    reportError(assign, "Compound assignment to fixed Array elements is out of scope; use plain indexed assignment.");
                } else if (!isSupportedFixedArrayType(*indexObjectType)) {
                    reportError(assign, "Indexed assignment is supported only for fixed Array[Int32, N] and Array[UInt8, N].");
                } else {
                    const auto* arrayIdent = dynamic_cast<const IdentExpr*>(index->object.get());
                    const auto arraySymbol = arrayIdent ? lookupSymbol(arrayIdent->name) : nullptr;
                    if (!arraySymbol || arraySymbol->kind != SymbolKind::Variable || !arraySymbol->isMutable ||
                        arraySymbol->isStatic || arraySymbol->bindingDecl == nullptr) {
                        reportError(assign, "Fixed Array element assignment requires a local mutable `var` binding.");
                    }
                }
            } else if (indexObjectType && indexObjectType->name == "Vec") {
                // Element stores write through the heap buffer; this
                // is not an element borrow (those still require a
                // Span), so mutability is judged on the owner place.
                const bool vecMutable = indexObjectType->viewKind == "edit" ||
                    canBorrowExprAsEdit(index->object.get());
                if (!vecMutable) {
                    reportError(
                        assign,
                        "Vec element assignment requires mutable storage or a ref mut view. "
                        "Hint: declare the owner with `var` instead of `val`, or take a "
                        "`ref mut` view of it first.");
                }
            } else if (!canBorrowExprAsEdit(index)) {
                reportError(
                    assign,
                    "Index assignment requires mutable storage or a ref mut view. "
                    "Hint: declare the owner with `var` instead of `val`, or take a "
                    "`ref mut` view of it first.");
            }
            if (opaqueAssignedValue) {
                reportError(assign->value.get(), opaqueExternalValueUseMessage(valueType, "index assignment"));
            } else if (!canAssignType(valueType, targetType)) {
                reportError(
                    assign,
                    "Assigned value type mismatch for index access: expected " +
                        targetType.describeWithOrigin() + ", got " + valueType.describeWithOrigin());
            }
        } else {
            reportError(assign, "Unsupported assignment target.");
        }
        return;
    }

    if (auto* returnStmt = dynamic_cast<ReturnStmt*>(stmt)) {
        const ResolvedType valueType = returnStmt->value
            ? analyzeExpr(returnStmt->value.get(), currentSignature ? &currentSignature->returnType : nullptr)
            : makePlainType("Unit");
        if (returnStmt->value && typeContainsBorrowedStorage(valueType) &&
            expressionReturnsBorrowFromOwnedTemporary(*this, returnStmt->value.get())) {
            reportError(
                returnStmt->value.get(),
                "This view refers to a temporary value that is about to be destroyed. Hint: keep the owner in a local variable, then derive the view from it.");
        } else if (valueType.isOpaqueExternal()) {
            reportError(returnStmt->value.get(), opaqueExternalValueUseMessage(valueType, "return value"));
        } else if (typeContainsScopeName(valueType) &&
                   !(currentSignature && typeContainsScopeName(currentSignature->returnType))) {
            std::vector<std::string> valueScopes;
            collectNamedScopeNames(valueType, valueScopes);
            const std::string scopeName = valueScopes.empty() ? std::string{} : valueScopes.front();
            if (!valueType.viewScope.empty()) {
                reportError(
                    returnStmt,
                    "Scoped ref `" + valueType.describe() + "` cannot leave `scope " + valueType.viewScope +
                        "`. Return an owned value instead or keep the view inside that scope.");
            } else if (!valueType.scopeName.empty()) {
                reportError(
                    returnStmt,
                    "Cannot return value `" + valueType.describe() + "` because it is only valid inside `scope " +
                        valueType.scopeName + "`. Return owned data or keep the borrowed value inside that scope.");
            } else {
                reportError(
                    returnStmt,
                    "Cannot return value `" + valueType.describe() +
                        "` because it contains a view that is only valid inside `scope " + scopeName + "`.");
            }
        } else if (currentSignature &&
                   (currentSignature->returnType.isView() || isBorrowedStrMaybeType(currentSignature->returnType) ||
                            currentSignature->returnType.name == "Span")) {
            const bool returnTypeMatches = currentSignature->returnType.isView()
                ? canBorrowAsView(valueType, currentSignature->returnType)
                : canAssignType(valueType, currentSignature->returnType);
            if (!returnTypeMatches) {
                reportError(
                    returnStmt,
                    "Return type mismatch in function '" + currentFunction->name + "': expected " +
                        currentSignature->returnType.describeWithOrigin() + ", got " + valueType.describeWithOrigin());
            }
            const auto sourceParamIndex = returnStmt->value ? resolveViewSourceParam(returnStmt->value.get()) : std::nullopt;
            if (!sourceParamIndex.has_value()) {
                reportError(returnStmt, "Returned ref value must come from one of the function's ref parameters. Hint: return a view derived from a ref parameter, or return an owned `String`/`String.from(...)` copy instead.");
            } else if (sourceParamIndex.value() != SIZE_MAX) {
                if (!currentViewReturnSourceParam.has_value() || currentViewReturnSourceParam.value() == SIZE_MAX) {
                    currentViewReturnSourceParam = sourceParamIndex;
                    currentViewReturnSeen = true;
                } else if (currentViewReturnSourceParam != sourceParamIndex) {
                    reportError(returnStmt, "All returned ref values in a function must come from the same parameter.");
                }
            } else if (!currentViewReturnSeen) {
                currentViewReturnSourceParam = sourceParamIndex;
                currentViewReturnSeen = true;
            }
        } else if (currentSignature && currentFunction && !canAssignType(valueType, currentSignature->returnType)) {
            reportError(
                returnStmt,
                "Return type mismatch in function '" + currentFunction->name + "': expected " +
                    currentSignature->returnType.describeWithOrigin() + ", got " + valueType.describeWithOrigin());
        }

        if (rawDepth == 0 && isRawAddressType(valueType)) {
            reportError(returnStmt, "Raw address values may only appear inside raw blocks.");
        }
        return;
    }

    if (auto* exprStmt = dynamic_cast<ExprStmt*>(stmt)) {
        if (exprStmt->expr) {
            const bool isTail = isImplicitTailExpr(exprStmt);
            const bool valueTail = isTail && currentSignature && currentSignature->returnType.name != "Unit";
            const bool isControlValue = dynamic_cast<IfExpr*>(exprStmt->expr.get()) ||
                                        dynamic_cast<PickExpr*>(exprStmt->expr.get());
            const bool isTupleReturn = currentSignature && currentSignature->returnType.name == "Tuple" &&
                                       currentSignature->returnType.viewKind.empty();
            const bool isTupleLiteral = dynamic_cast<TupleExpr*>(exprStmt->expr.get()) != nullptr;
            const bool needsTupleReturnContext = valueTail && isTupleReturn && isTupleLiteral;
            // Choice constructors need the declared return type, just as they
            // do in an explicit return. Preserve other tail inference paths.
            const bool needsChoiceReturnContext = valueTail && currentSignature->returnType.viewKind.empty() &&
                                                  lookupChoiceForType(currentSignature->returnType) != nullptr;
            // An empty `vec[]` tail needs the declared Vec return
            // type, exactly as an explicit return provides it.
            const bool needsVecReturnContext = valueTail &&
                currentSignature->returnType.name == "Vec" &&
                currentSignature->returnType.viewKind.empty() &&
                dynamic_cast<ArrayExpr*>(exprStmt->expr.get()) != nullptr &&
                dynamic_cast<ArrayExpr*>(exprStmt->expr.get())->isVec;
            const ResolvedType* expectedType = valueTail && (isControlValue || needsTupleReturnContext || needsChoiceReturnContext || needsVecReturnContext)
                ? &currentSignature->returnType
                : nullptr;
            const bool savedStatementCallPending = statementCallPending;
            statementCallPending = !valueTail &&
                dynamic_cast<CallExpr*>(exprStmt->expr.get()) != nullptr;
            const ResolvedType exprType = analyzeExpr(exprStmt->expr.get(), expectedType, false, valueTail);
            statementCallPending = savedStatementCallPending;
            if (rawDepth == 0 && isRawAddressType(exprType)) {
                reportError(exprStmt, "Raw address values may only appear inside raw blocks.");
            }
            if (!isImplicitTailExpr(exprStmt) && typeIsMustUse(exprType)) {
                reportError(
                    exprStmt,
                    "Unused " + exprType.describe() + " value. Handle it with `try`, `pick`, or bind it to `_` explicitly if you intend to ignore it.");
            }
        }
        return;
    }

    if (auto* ifStmt = dynamic_cast<IfStmt*>(stmt)) {
        const ResolvedType conditionType = analyzeExpr(ifStmt->condition.get());
        if (conditionType.isOpaqueExternal()) {
            reportError(ifStmt->condition.get(), opaqueExternalValueUseMessage(conditionType, "'if' condition"));
        } else if (!isConditionLike(conditionType)) {
            reportError(ifStmt->condition.get(), "'if' condition must be Bool, got " + conditionType.describe());
        }

        enterSemanticScope();
        analyzeBlock(ifStmt->thenBlock.get());
        exitSemanticScope();

        if (ifStmt->elseBlock) {
            enterSemanticScope();
            analyzeBlock(ifStmt->elseBlock.get());
            exitSemanticScope();
        }
        return;
    }

    if (auto* loop = dynamic_cast<LoopStmt*>(stmt)) {
        if (loop->condition) {
            const ResolvedType conditionType = analyzeExpr(loop->condition.get());
            if (conditionType.isOpaqueExternal()) {
                reportError(loop->condition.get(), opaqueExternalValueUseMessage(conditionType, "'loop' condition"));
            } else if (!isConditionLike(conditionType)) {
                reportError(loop->condition.get(), "'loop' condition must be Bool, got " + conditionType.describe());
            }
        }

        enterSemanticScope();
        ++loopDepth;
        analyzeBlock(loop->body.get());
        --loopDepth;
        exitSemanticScope();
        return;
    }

    if (auto* scan = dynamic_cast<ScanStmt*>(stmt)) {
        const ResolvedType iterableType = analyzeExpr(scan->iterable.get());
        if (iterableType.isOpaqueExternal()) {
            reportError(scan->iterable.get(), opaqueExternalValueUseMessage(iterableType, "scan iterable"));
        }
        const bool supportedFixedArray = isSupportedFixedArrayType(iterableType);
        // Scan whitelist (maturity K10): only the iterable forms the
        // native backends actually lower. A parameterized type is not
        // iterable merely because it has a first type argument; Maybe,
        // Result, Anchor, collections and shapes are rejected here with
        // a span instead of passing check and failing in a backend.
        const bool supportedSpan = iterableType.name == "Span" &&
            iterableType.params.size() == 1 &&
            (iterableType.params.front().name == "Int32" ||
             iterableType.params.front().name == "UInt8");
        const bool supportedArrayScan = iterableType.name == "Array" &&
            iterableType.params.size() == 2 &&
            (iterableType.params.front().name == "Int32" ||
             iterableType.params.front().name == "UInt8");
        const bool supportedVecScan = iterableType.name == "Vec" &&
            iterableType.params.size() == 1 &&
            (iterableType.params.front().name == "Int32" ||
             iterableType.params.front().name == "UInt8");
        const bool supportedIterable = iterableType.isUnknown() ||
            iterableType.name == "Str" || supportedSpan || supportedArrayScan ||
            supportedVecScan ||
            (iterableType.name == "Range" && iterableType.params.size() == 1 &&
             isSupportedRangeElementType(iterableType.params.front()));
        if (!supportedIterable && !iterableType.isOpaqueExternal()) {
            reportError(
                scan->iterable.get(),
                "scan iterable type '" + iterableType.describe() +
                    "' is not a supported iterable (only Range, Array[Int32/UInt8, N], "
                    "Vec[Int32/UInt8], Span[Int32/UInt8] and Str).");
        }
        ResolvedType itemType = makeUnknownType();
        if (iterableType.name == "Str") {
            itemType = makePlainType("UInt8");
        } else if (supportedIterable && !iterableType.params.empty()) {
            itemType = iterableType.params.front();
        }
        analysisResult.scanItemTypes[scan] = itemType;

        enterSemanticScope();
        ++loopDepth;
        scan->itemBindingKey = "$scan.binding." + std::to_string(nextScanBindingIdentity++);
        defineVariable(scan->itemName, itemType, false, "Duplicate scan variable: " + scan->itemName, scan->span);
        if (auto* currentScope = scopes.currentScope()) {
            if (const auto itemSymbol = currentScope->lookupLocal(scan->itemName)) {
                itemSymbol->backendBindingKey = scan->itemBindingKey;
            }
        }
        if (!scan->indexName.empty()) {
            const ResolvedType indexType = makePlainType("USize");
            scan->indexBindingKey = "$scan.binding." + std::to_string(nextScanBindingIdentity++);
            analysisResult.scanIndexTypes[scan] = indexType;
            if (!isSupportedRangeType(iterableType) && !supportedFixedArray) {
                reportError(scan, "An indexed scan is supported only over supported Range values or fixed Array[Int32, N] and Array[UInt8, N].");
            }
            defineVariable(
                scan->indexName,
                indexType,
                false,
                "Duplicate scan variable: " + scan->indexName,
                scan->span);
            if (auto* currentScope = scopes.currentScope()) {
                if (const auto indexSymbol = currentScope->lookupLocal(scan->indexName)) {
                    indexSymbol->backendBindingKey = scan->indexBindingKey;
                }
            }
        }
        analyzeBlock(scan->body.get());
        --loopDepth;
        exitSemanticScope();
        return;
    }

    if (auto* scopeStmt = dynamic_cast<ScopeStmt*>(stmt)) {
        enterSemanticScope();
        const bool namedScopeActive = enterNamedBorrowScope(scopeStmt->name, scopeStmt->span);
        if (namedScopeActive) {
            activeNamedScopes.push_back(scopeStmt->name);
        }
        analyzeBlock(scopeStmt->body.get());
        if (namedScopeActive) {
            activeNamedScopes.pop_back();
            exitNamedBorrowScope();
        }
        exitSemanticScope();
        return;
    }

    if (auto* pick = dynamic_cast<PickStmt*>(stmt)) {
        const ResolvedType valueType = analyzeExpr(pick->value.get());
        if (pick->branches.empty()) {
            reportError(
                pick,
                "A `pick` needs at least one branch. Hint: add a branch for each "
                "case, or the '_' catch-all branch to handle every value.");
        }
        if (valueType.isOpaqueExternal()) {
            reportError(pick->value.get(), opaqueExternalValueUseMessage(valueType, "pick value"));
        }
        if (valueType.name == "Tuple" && valueType.isOwned() &&
            !dynamic_cast<IdentExpr*>(pick->value.get())) {
            reportError(pick->value.get(), "Pick over a temporary owned tuple is unsupported; bind it to a local first.");
        }
        const bool tupleValue = valueType.name == "Tuple";
        if (tupleValue) {
            bool tuplePatternSeen = false;
            bool wildcardSeen = false;
            bool bindingSeen = false;
            for (size_t branchIndex = 0; branchIndex < pick->branches.size(); ++branchIndex) {
                auto& branch = pick->branches[branchIndex];
                const bool bindingBranch =
                    preparePickBindingBranch(branch, pick->value.get(), valueType);
                const bool isWildcard = branch.tag == "_";

                if (tuplePatternSeen) {
                    reportError(branch.span, "Unreachable pick branch after an irrefutable tuple pattern.");
                }
                if (wildcardSeen) {
                    if (bindingBranch || bindingSeen) {
                        reportError(branch.span, "Unreachable pick branch after an irrefutable binding or '_' catch-all branch.");
                    } else if (isWildcard) {
                        reportError(branch.span, "Duplicate pick branch: _");
                    } else {
                        reportError(branch.span, "Unreachable pick branch after the '_' catch-all branch.");
                    }
                }

                if (isWildcard) {
                    if (!bindingBranch && branchIndex + 1 != pick->branches.size()) {
                        reportError(branch.span, "The '_' catch-all branch must be the last branch in a pick.");
                    }
                    if (!branch.bindings.empty()) {
                        reportError(branch.span, "The '_' catch-all branch cannot bind payload values.");
                    }
                    wildcardSeen = true;
                    bindingSeen = bindingSeen || bindingBranch;
                }

                enterSemanticScope();
                if (branch.tuplePattern && !wildcardSeen) {
                    if (analyzeTuplePickPattern(branch.tuplePattern.get(), valueType, "value")) {
                        bindTuplePickPattern(branch.tuplePattern.get(), valueType);
                    } else {
                        for (const auto& binding : branch.bindings) {
                            defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
                        }
                    }
                    tuplePatternSeen = true;
                } else if (branch.tuplePattern) {
                    for (const auto& binding : branch.bindings) {
                        defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
                    }
                } else if (!isWildcard && !branch.tuplePattern && !wildcardSeen) {
                    reportError(branch.span, "A pick over a tuple must use a tuple pattern, a binding name, or the '_' catch-all.");
                }
                analyzeBlock(branch.body.get());
                exitSemanticScope();
            }

            if (!wildcardSeen && !tuplePatternSeen) {
                reportError(pick, "Non-exhaustive pick for tuple type '" + valueType.describe() + "'.");
            }
            return;
        }
        const ChoiceInfo* choiceInfo = (valueType.isUnknown() || valueType.isOpaqueExternal()) ? nullptr : lookupChoiceForType(valueType);
        std::unordered_set<std::string> seenTags;
        bool wildcardSeen = false;
        bool bindingSeen = false;

        std::unordered_map<std::string, ResolvedType> choiceBindings;
        if (choiceInfo) {
            choiceBindings = buildTypeBindingsChecked(
                choiceInfo->typeParams,
                valueType.params,
                "choice '" + valueType.name + "'");
        }

        for (size_t branchIndex = 0; branchIndex < pick->branches.size(); ++branchIndex) {
            auto& branch = pick->branches[branchIndex];
            const bool bindingBranch =
                preparePickBindingBranch(branch, pick->value.get(), valueType);
            const bool isWildcard = branch.tag == "_";
            if (isWildcard) {
                if (wildcardSeen && (bindingBranch || bindingSeen)) {
                    reportError(branch.span, "Unreachable pick branch after an irrefutable binding or '_' catch-all branch.");
                } else if (wildcardSeen) {
                    reportError(branch.span, "Duplicate pick branch: _");
                }
                if (!bindingBranch && branchIndex + 1 != pick->branches.size()) {
                    reportError(branch.span, "The '_' catch-all branch must be the last branch in a pick.");
                }
                if (!branch.bindings.empty()) {
                    reportError(branch.span, "The '_' catch-all branch cannot bind payload values.");
                }
                wildcardSeen = true;
                bindingSeen = bindingSeen || bindingBranch;
            } else if (wildcardSeen) {
                reportError(branch.span, "Unreachable pick branch after the '_' catch-all branch.");
            } else if (!seenTags.insert(branch.tag).second) {
                reportError(branch.span, "Duplicate pick branch: " + branch.tag);
            }

            enterSemanticScope();

            if (branch.tuplePattern) {
                analyzeTuplePickPattern(branch.tuplePattern.get(), valueType, "value");
                for (const auto& binding : branch.bindings) {
                    defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
                }
            } else if (choiceInfo && isWildcard) {
                for (const auto& binding : branch.bindings) {
                    defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
                }
            } else if (choiceInfo && !wildcardSeen) {
                const auto variantIt = choiceInfo->variants.find(branch.tag);
                if (variantIt == choiceInfo->variants.end()) {
                    reportError(branch.span, "Unknown choice variant '" + branch.tag + "' for type '" + valueType.name + "'. Hint: a name in a choice `pick` must be a variant of '" + valueType.name + "'; use the '_' catch-all branch to handle every remaining value.");
                } else {
                    const auto& payloadTypes = variantIt->second.payloadTypes;
                    branch.bindingKeys.resize(branch.bindings.size());
                    if (payloadTypes.size() != branch.bindings.size()) {
                        reportError(
                            branch.span,
                            "Branch '" + branch.tag + "' expects " + std::to_string(payloadTypes.size()) +
                                (payloadTypes.size() == 1 ? " binding, got " : " bindings, got ") + std::to_string(branch.bindings.size()));
                    }
                    for (size_t i = 0; i < branch.bindings.size(); ++i) {
                        const ResolvedType payloadType = i < payloadTypes.size()
                            ? substituteType(payloadTypes[i], choiceBindings)
                            : makeUnknownType();
                        defineVariable(
                            branch.bindings[i],
                            payloadType,
                            false,
                            "Duplicate pick binding: " + branch.bindings[i],
                            branch.span,
                            std::nullopt,
                            nullptr,
                            &branch.bindingKeys[i]);
                    }
                }
            } else {
                for (const auto& binding : branch.bindings) {
                    defineVariable(binding, makeUnknownType(), false, "Duplicate pick binding: " + binding, branch.span);
                }
            }

            analyzeBlock(branch.body.get());
            exitSemanticScope();
        }

        if (choiceInfo && !wildcardSeen && seenTags.size() != choiceInfo->variantOrder.size()) {
            reportError(pick, "Non-exhaustive pick for choice type '" + valueType.name + "'.");
        }
        return;
    }

    if (auto* raw = dynamic_cast<RawStmt*>(stmt)) {
        enterSemanticScope();
        ++rawDepth;
        analyzeBlock(raw->body.get());
        --rawDepth;
        exitSemanticScope();
        return;
    }

    if (dynamic_cast<StopStmt*>(stmt)) {
        if (loopDepth == 0) {
            reportError(stmt, "'stop' is only valid inside loops.");
        }
        return;
    }

    if (dynamic_cast<SkipStmt*>(stmt)) {
        if (loopDepth == 0) {
            reportError(stmt, "'skip' is only valid inside loops.");
        }
        return;
    }
}

} // namespace claw::frontend
