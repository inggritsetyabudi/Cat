#include "claw_semantic/type_checking/sema/sema_internal.h"
#include "claw_semantic/type_checking/builtin_methods.h"
#include "claw_semantic/type_checking/choice_utils.h"
#include "claw_semantic/type_checking/numeric_literals.h"

#include "claw_frontend/ast/ast.h"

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
                reportError(bind, "Tuple destructuring is currently supported only for immutable `val` bindings.", "CAT0112");
            }
            if (!bind->value) {
                reportError(bind, "Tuple destructuring requires an initializer.", "CAT0112");
                return;
            }

            const ResolvedType valueType = analyzeExpr(bind->value.get());
            if (valueType.isOpaqueExternal()) {
                reportError(bind->value.get(), opaqueExternalValueUseMessage(valueType, "tuple destructuring"), "CAT0115");
                return;
            }
            if (valueType.name != "Tuple") {
                reportError(bind, "Tuple destructuring requires a tuple value, got " + valueType.describeDiagnostic() + ".", "CAT0108");
                return;
            }
            if (valueType.isView() || !valueType.viewKind.empty()) {
                reportError(bind, "Tuple destructuring consumes the tuple value and cannot destructure a view tuple.", "CAT0114");
                return;
            }
            if (bind->tuplePattern->kind != PickPatternKind::Tuple) {
                reportError(bind, "Tuple destructuring requires a tuple pattern.", "CAT0108");
                return;
            }
            if (valueType.params.size() != bind->tuplePattern->elements.size()) {
                reportError(
                    bind,
                    "Tuple destructuring expects " + std::to_string(bind->tuplePattern->elements.size()) +
                        (bind->tuplePattern->elements.size() == 1 ? " binding, but the tuple has " : " bindings, but the tuple has ") +
                        std::to_string(valueType.params.size()) +
                        (valueType.params.size() == 1 ? " field." : " fields."), "CAT0108");
                return;
            }

            const bool nestedPattern = hasNestedTuplePattern(bind->tuplePattern.get());
            if (nestedPattern && !isPlainTupleDestructuringField(valueType)) {
                reportError(
                    bind,
                    "Nested tuple destructuring currently supports only plain, concrete, non-view tuple values; got " +
                        valueType.describeDiagnostic() + ".", "CAT0108");
                return;
            }

            std::function<void(PickPattern*, const ResolvedType&, const std::string&, bool)> bindPattern;
            bindPattern = [&](PickPattern* pattern, const ResolvedType& patternType, const std::string& path, bool root) {
                if (pattern->kind == PickPatternKind::Tuple) {
                    if (!root && patternType.name != "Tuple") {
                        reportError(
                            pattern->span,
                            "Nested tuple destructuring pattern at element " + path + " requires a tuple value, got " +
                                patternType.describeDiagnostic() + ".", "CAT0108");
                        return;
                    }
                    if (pattern->elements.size() != patternType.params.size()) {
                        reportError(
                            pattern->span,
                            "Tuple destructuring pattern at element " + path + " expects " +
                                std::to_string(pattern->elements.size()) +
                                (pattern->elements.size() == 1 ? " binding, but the tuple has " : " bindings, but the tuple has ") +
                                std::to_string(patternType.params.size()) +
                                (patternType.params.size() == 1 ? " field." : " fields."), "CAT0108");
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
                            path + " has type " + patternType.describeDiagnostic() + ".", "CAT0108");
                    return;
                }
                if (pattern->kind == PickPatternKind::Binding) {
                    // An extracted element carries the tuple
                    // value's whole provenance may-set, exactly
                    // as a pick/try payload carries its
                    // scrutinee's: returning the reassembled
                    // pair (or the element beside its sibling
                    // in a shape/Vec) forwards the parameter
                    // source instead of reading as an unproven
                    // escape. Returning one element alone while
                    // its sibling drops here stays rejected by
                    // the ownership sibling guard, whose root
                    // is the sibling binding, not this may-set.
                    defineVariable(
                        pattern->name,
                        patternType,
                        false,
                        "Duplicate variable declaration: " + pattern->name,
                        pattern->span,
                        typeMayCarryFnProvenance(patternType)
                            ? resolveViewSources(
                                  bind->value.get())
                            : std::nullopt,
                        bind,
                        &pattern->backendBindingKey,
                        BindingOrigin::Pattern);
                }
            };
            bindPattern(bind->tuplePattern.get(), valueType, "", true);
            return;
        }

        const ResolvedType declaredType = bind->type ? resolveTypeNode(bind->type.get(), {}) : makeUnknownType();
        ResolvedType valueType = makeUnknownType();
        bool bareWithoutContext = false;
        if (bind->value && !bind->type &&
            !bareCaseNamesInExpectedPosition(bind->value.get())
                 .empty() &&
            !bareCaseExprShadowed(bind->value.get())) {
            // An unannotated binding is no determining context:
            // a construct whose own context proves its type
            // (`green.show()`, `green == red`, a closure with a
            // concrete sibling return) analyzes plainly, every
            // other bare-case construct keeps one CAT0116 root
            // naming the annotation that would determine it,
            // instead of a cascade per nested case.
            const auto* valueCall =
                dynamic_cast<const CallExpr*>(bind->value.get());
            const bool anchorConstruct =
                valueCall &&
                isAnchorStaticConstructorCall(valueCall->callee.get());
            // A borrow, index, or closure construct carries its own
            // precise diagnostic (temporary borrow, element
            // ownership, undetermined element); an annotation
            // root on top of it would cascade and mislead.
            const bool ownDiagnostic =
                dynamic_cast<const BorrowExpr*>(bind->value.get()) ||
                dynamic_cast<const IndexExpr*>(bind->value.get()) ||
                dynamic_cast<const ClosureExpr*>(bind->value.get()) ||
                dynamic_cast<const IfExpr*>(bind->value.get()) ||
                dynamic_cast<const PickExpr*>(bind->value.get()) ||
                dynamic_cast<const TupleExpr*>(bind->value.get()) ||
                dynamic_cast<const ShapeInitExpr*>(bind->value.get()) ||
                dynamic_cast<const BinaryExpr*>(bind->value.get()) ||
                dynamic_cast<const UnaryExpr*>(bind->value.get()) ||
                dynamic_cast<const MemberExpr*>(bind->value.get()) ||
                dynamic_cast<const FStringExpr*>(bind->value.get());
            if (!ownDiagnostic &&
                (anchorConstruct ||
                 !deferredBareCaseSelfDetermining(bind->value.get()))) {
                bareWithoutContext =
                    analyzeBareConstructWithoutContext(
                        bind->value.get(), valueType);
            }
        }
        if (bind->value && !bareWithoutContext) {
            valueType = analyzeExpr(
                bind->value.get(),
                bind->type ? &declaredType : nullptr);
        }
        const bool opaqueInitializer = bind->value && valueType.isOpaqueExternal();
        ResolvedType finalType = bind->type ? declaredType : normalizeInferredLiteralType(valueType);
        if (bind->value) {
            // The slot's category is the initializer literal's
            // exact provenance, even under an fn type annotation
            // (whose own category is Plain): View for a borrow
            // capture so return/store escape checks see it,
            // Owned for a `move` capture, Plain for a
            // non-capturing closure. Assignment later restamps
            // it per literal (see the assignment path).
            copyFnCategories(finalType, valueType);
        }

        // Definite assignment (ratified design decision, 2026-12-22): both `var` and
        // `val` may be declared without an initializer. A `val`
        // must then be assigned exactly once on every path before
        // any use and is immutable afterwards; the ownership
        // dataflow enforces that, sema only records the binding.
        // Without a type annotation the first assignment infers
        // the type, exactly as for an uninitialized `var`.

        if (opaqueInitializer) {
            reportError(
                bind->value.get(),
                opaqueExternalValueUseMessage(valueType, "binding initializer for '" + bind->name + "'"), "CAT0115");
            if (!bind->type) {
                finalType = makeUnknownType();
            }
        }

        if (bind->value && typeStoresBorrowedCarrier(finalType)) {
            reportError(
                bind->value.get(),
                "Type `" + finalType.describeDiagnostic() +
                    "` stores a borrowed view inside another type, where its owner cannot be tracked. Hint: keep the view as a local `Span`/`Str`/`Maybe`/`Result` value, or store owned data instead.", "CAT0114");
        }
        if (bind->value && typeContainsBorrowedStorage(valueType)) {
            checkBorrowFromTemporary(
                bind->value.get(), bind->value.get(),
                "This view refers to a temporary value that is about to be destroyed. Hint: keep the owner in a local variable, then derive the view from it.");
        }
        const bool bindingTypeMatches = finalType.isView()
            ? canPassArgumentType(bind->value.get(), valueType, finalType)
            : canAssignType(valueType, finalType) ||
                  canCopyOutPlain(valueType, finalType);
        if (bind->type && bind->value && !opaqueInitializer && !bindingTypeMatches) {
            reportError(
                bind->value.get(),
                "Initializer type mismatch for '" + bind->name + "': expected " +
                    finalType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin() + "." +
                    mismatchHint(finalType, valueType,
                                 "change the declared type of '" + bind->name + "'"), "CAT0101");
        }

        if (!bind->type && bind->value && isIntegerLiteralType(valueType)) {
            validateInferredIntegerLiteral(bind->value.get(), finalType.name);
            analysisResult.exprTypes[bind->value.get()] = finalType;
        }

        if (rawDepth == 0 && isRawAddressType(finalType)) {
            reportError(bind, "Raw address values may only appear inside raw blocks.", "CAT0115");
        }
        validateScopedViewType(finalType, bind, "bindings");
        if (bind->value && finalType.isView() && !finalType.viewScope.empty()) {
            validateScopedBorrowSource(bind->value.get(), finalType, bind, "binding initializer");
        }
        if (bind->value && valueType.isView() && !valueType.viewScope.empty() &&
            (!finalType.isView() || finalType.viewScope.empty())) {
            reportError(
                bind,
                "Scoped ref `" + valueType.describeDiagnostic() + "` cannot be stored in binding '" + bind->name +
                    "'. Keep it inside `scope " + valueType.viewScope + "` or store an owned value instead.", "CAT0114");
        }

        std::vector<std::string> finalScopes;
        collectNamedScopeNames(finalType, finalScopes);
        for (const auto& scopeName : finalScopes) {
            if (!isNamedScopeActive(scopeName)) {
                reportError(bind, "Type " + finalType.describeDiagnostic() + " is only valid inside `scope " + scopeName + "`, which is not active here.", "CAT0114");
            }
        }
        std::vector<std::string> valueScopes;
        collectNamedScopeNames(valueType, valueScopes);
        for (const auto& scopeName : valueScopes) {
            if (!isNamedScopeActive(scopeName)) {
                reportError(bind, "Initializer value for '" + bind->name + "' uses scope `" + scopeName + "`, which is not active here.", "CAT0114");
            }
        }

        std::optional<ViewSourceExpr> viewSources;
        if (bind->value) {
            const auto resolved =
                resolveViewSources(bind->value.get());
            if (typeMayCarryFnProvenance(finalType) ||
                typeContainsScopeName(finalType)) {
                viewSources = resolved;
            } else if (resolved.has_value() &&
                       (!resolved->staticClaims.empty() ||
                        !resolved->params.empty() ||
                        !resolved->selfPaths.empty() ||
                        !resolved->localPaths.empty() ||
                        !resolved->calls.empty())) {
                // A static Pool claim handle (`var handle =
                // pool.take()`) carries the claim even though
                // its type is an owned container spelling.
                viewSources = resolved;
            }
        }

        analysisResult.bindingTypes[bind] = finalType;
        defineVariable(
            bind->name,
            finalType,
            bind->isMutable,
            "Duplicate variable declaration: " + bind->name,
            spanOr(bind->nameSpan, bind->span),
            std::move(viewSources),
            bind);
        return;
    }

    if (auto* tryStmt = dynamic_cast<TryStmt*>(stmt)) {
        const ResolvedType declaredType = tryStmt->type ? resolveTypeNode(tryStmt->type.get(), {}) : makeUnknownType();
        // A bare-case operand takes the Result type `try`
        // itself determines, bound by the declared binding
        // type, the propagated failure type, and the payload.
        const ResolvedType outcomeType = analyzeTryOperand(
            tryStmt->expr.get(),
            tryStmt->type ? &declaredType : nullptr,
            tryStmt->autoPropagate);
        ResolvedType okType = makeUnknownType();
        ResolvedType failType = makeUnknownType();

        if (tryStmt->isMutable) {
            reportError(
                tryStmt,
                "`try` is only allowed in a `val` initializer. Use `val t = try ...` and then `var x = t`.", "CAT0112");
        }

        if (outcomeType.isOpaqueExternal()) {
            reportError(tryStmt->expr.get(), opaqueExternalValueUseMessage(outcomeType, "try operand"), "CAT0115");
        } else if (!outcomeType.isUnknown()) {
            if (outcomeType.name != "Result" || outcomeType.params.size() != 2) {
                reportError(tryStmt->expr.get(), "`try` requires a Result value, got " + outcomeType.describeDiagnostic(), "CAT0101");
            } else {
                const auto* outcomeInfo = lookupChoiceForType(outcomeType);
                if (!outcomeInfo || !choice_utils::isOutcomeLikeChoice(*outcomeInfo)) {
                    reportError(tryStmt->expr.get(), "`try` requires Result to define Ok(T) and Fail(E) single-payload variants.", "CAT0112");
                }
                okType = outcomeType.params[0];
                failType = outcomeType.params[1];
            }
        }

        ResolvedType finalType = tryStmt->type ? declaredType : normalizeInferredLiteralType(okType);
        if (tryStmt->type && !okType.isUnknown()) {
            const bool matches = finalType.isView()
                ? canBorrowAsView(okType, finalType)
                : canAssignType(okType, finalType) ||
                      canCopyOutPlain(okType, finalType);
            if (!matches) {
                reportError(
                    tryStmt->expr.get(),
                    "`try` binding type mismatch for '" + tryStmt->name + "': expected " +
                        finalType.describeDiagnosticWithOrigin() + ", got " + okType.describeDiagnosticWithOrigin() + "." +
                        mismatchHint(finalType, okType,
                                     "change the declared type of '" + tryStmt->name + "'"), "CAT0101");
            }
        }

        if (tryStmt->autoPropagate) {
            if (!currentSignature || currentSignature->returnType.name != "Result" || currentSignature->returnType.params.size() != 2) {
                reportError(tryStmt, "`try` shorthand requires the current function to return Result[T, E].", "CAT0112");
            } else if (!failType.isUnknown()) {
                const ResolvedType& currentFailType = currentSignature->returnType.params[1];
                if (!sameType(failType, currentFailType)) {
                    reportError(
                        tryStmt->expr.get(),
                        "`try` shorthand error type mismatch: expected " +
                            currentFailType.describeDiagnosticWithOrigin() + ", got " + failType.describeDiagnosticWithOrigin() +
                            ". Hint: `try` propagates the Fail value unchanged, so "
                            "this function's error type must match it; change the "
                            "function's `Result[T, E]` error type, or handle the "
                            "failure here with `try ... else` instead.", "CAT0101");
                }
            }
        } else {
            if (!tryStmt->failBlock || tryStmt->failName.empty()) {
                reportError(tryStmt, "`try ... else` requires a failure binding and block.", "CAT0112");
            } else {
                if (!blockDefinitelyTerminates(tryStmt->failBlock.get())) {
                    reportError(tryStmt, "`try ... else` failure block must terminate the current control path.", "CAT0112");
                }

                // The fail block must terminate, so the
                // continuation is the success path alone:
                // assignments inside it never restamp a slot
                // category past the try.
                const FnCategoryState entryCategories =
                    snapshotFnCategories();
                enterSemanticScope();
                defineVariable(
                    tryStmt->failName,
                    failType,
                    false,
                    "Duplicate try failure binding: " + tryStmt->failName,
                    spanOr(tryStmt->failNameSpan, tryStmt->span),
                    std::nullopt,
                    nullptr,
                    &tryStmt->failBindingKey,
                    BindingOrigin::Try);
                ++conditionalDepth;
                analyzeBlock(tryStmt->failBlock.get());
                --conditionalDepth;
                exitSemanticScope();
                restoreFnCategories(entryCategories);
            }
        }

        if (rawDepth == 0 && isRawAddressType(finalType)) {
            reportError(tryStmt, "Raw address values may only appear inside raw blocks.", "CAT0115");
        }
        if (!finalType.scopeName.empty() && !isNamedScopeActive(finalType.scopeName)) {
            reportError(tryStmt, "Type " + finalType.describeDiagnostic() + " is only valid inside `scope " + finalType.scopeName + "`, which is not active here.", "CAT0114");
        }
        validateScopedViewType(finalType, tryStmt, "`try` bindings");
        if (finalType.isView() && !finalType.viewScope.empty()) {
            validateScopedBorrowSource(tryStmt->expr.get(), finalType, tryStmt, "`try` binding");
        }

        analysisResult.tryBindingTypes[tryStmt] = finalType;
        // The Ok payload borrows exactly what the Result
        // carrier borrows, so returning it (or re-wrapping
        // it) forwards the carrier's whole may-set.
        defineVariable(
            tryStmt->name,
            finalType,
            false,
            "Duplicate variable declaration: " + tryStmt->name,
            spanOr(tryStmt->nameSpan, tryStmt->span),
            typeMayCarryFnProvenance(finalType)
                ? resolveViewSources(tryStmt->expr.get())
                : std::nullopt,
            nullptr,
            &tryStmt->backendBindingKey,
            BindingOrigin::Try);
        return;
    }

    if (auto* assign = dynamic_cast<AssignStmt*>(stmt)) {
        if (currentSignature &&
            currentSignature->contractIdentity == "builtin::Drop" &&
            assign->op == "=") {
            if (const auto* ident =
                    dynamic_cast<const IdentExpr*>(assign->target.get());
                ident && ident->name == "self") {
                // Replacing the whole value inside its own drop
                // would drop the old value re-entrantly and
                // leave the replacement's user drop unrun (only
                // its fields would drop). Mutate fields to a
                // sentinel instead, as `std.fs` `File` does.
                reportError(
                    assign,
                    "The whole value cannot be replaced inside "
                    "its own `drop`: the replacement would never "
                    "be dropped. Hint: mutate the fields to a "
                    "sentinel instead, for example "
                    "`self.fd = -1`, and let the fields drop "
                    "after `drop` returns.", "CAT0109");
            }
        }
        const ResolvedType targetType = assign->target ? analyzeExpr(assign->target.get()) : makeUnknownType();
        // A field read through a `ref mut` owner carries the
        // adapted view type (`ref mut String`), which is the
        // right type for reading or borrowing the field, but
        // the slot itself holds the declared field type: the
        // stored value is checked against that, exactly like
        // a field store on a local `var` owner. A field whose
        // declared type is itself a view (a view shape field)
        // keeps the adapted type, so storing an owned value
        // into borrowed storage stays rejected.
        ResolvedType expectedValueType = targetType;
        if (auto* member = dynamic_cast<MemberExpr*>(assign->target.get())) {
            // Through a shared `ref` owner the store is
            // rejected for mutability below; checking the
            // value against the declared field type there too
            // keeps that the single diagnostic instead of
            // adding a spurious `expected ref String`.
            if (const auto* objectType = lookupExprType(member->object.get());
                objectType &&
                (objectType->viewKind == "ref mut" ||
                 objectType->viewKind == "ref") &&
                targetType.viewKind == objectType->viewKind) {
                if (const auto declared =
                        declaredFieldType(*objectType, member->member);
                    declared && !declared->isView() &&
                    declared->viewKind.empty()) {
                    expectedValueType = *declared;
                }
            }
        } else if (auto* ident = dynamic_cast<IdentExpr*>(assign->target.get());
                   ident && assign->op == "=" &&
                   (targetType.viewKind == "ref mut" ||
                    // An immutable `ref` binding assigned a
                    // pointee value is rejected for mutability
                    // below; checking the value against the
                    // pointee there too keeps that the single
                    // diagnostic instead of adding a spurious
                    // `expected ref Int32` for a plain pattern
                    // payload (`Some(v) { v = 2 }` over
                    // Map.get's Maybe[ref Int32]).
                    (targetType.viewKind == "ref" &&
                     [&] {
                         const auto sym = lookupSymbol(ident->name);
                         return sym && !sym->isMutable;
                     }()))) {
            // `a = value` with `a: ref mut T` writes through
            // into the owner's slot, so the value is checked
            // against `T`, not the carrier type -- the same
            // declared-slot rule as a field store through a
            // borrowed owner. The one exception is an
            // explicit `ref mut` borrow creation, which
            // acquires a deferred carrier (or is a rejected
            // rebind of a live one) and keeps the carrier
            // type as its expected type.
            const auto* borrow =
                dynamic_cast<const BorrowExpr*>(assign->value.get());
            if (!borrow || !borrow->isMutable) {
                ResolvedType carrier = targetType;
                carrier.viewKind = "ref mut";
                if (const auto pointee =
                        refMutPointeeType(carrier)) {
                    expectedValueType = *pointee;
                }
            }
        }
        const ResolvedType valueType = assign->value ? analyzeExpr(assign->value.get(), &expectedValueType) : makeUnknownType();
        if (assign->value && containsRawBorrowType(valueType) &&
            (assign->op != "=" ||
             dynamic_cast<MemberExpr*>(assign->target.get()) ||
             dynamic_cast<IndexExpr*>(assign->target.get()))) {
            reportError(
                assign->value.get(),
                rawBorrowConfinementMessage(
                    "be stored in a field or element"),
                "CAT0115");
        }
        if (valueType.name == "Fn" && valueType.isView() &&
            (dynamic_cast<MemberExpr*>(assign->target.get()) ||
             dynamic_cast<IndexExpr*>(assign->target.get()) ||
             (dynamic_cast<IdentExpr*>(assign->target.get()) &&
              targetType.viewKind == "ref mut"))) {
            reportError(
                assign->value.get(),
                "This closure captures by borrow, so it cannot be stored "
                "where it may outlive the captured variables. Hint: write "
                "`move |...| ...` to take ownership of the captures.", "CAT0114");
        }

        if (assign->op == "=" && assign->value &&
            (dynamic_cast<MemberExpr*>(assign->target.get()) ||
             dynamic_cast<IndexExpr*>(assign->target.get()) ||
             (dynamic_cast<IdentExpr*>(assign->target.get()) &&
              targetType.viewKind == "ref mut"))) {
            recordProvenanceStore(
                assign->target.get(), assign->value.get(),
                assign);
        }

        if (assign->op != "=") {
            const bool integerTarget =
                (isIntegerLikeTypeName(targetType.name) && targetType.name != "Char") ||
                isIntegerLiteralType(targetType);
            const bool numericTarget = isNumericTypeName(targetType.name) || isNumericLiteralType(targetType);
            const bool bitwiseCompound = assign->op == "&=" || assign->op == "|=" ||
                assign->op == "^=" || assign->op == "<<=" || assign->op == ">>=";
            if (targetType.name == "Char") {
                reportError(
                    assign,
                    "Compound assignment '" + assign->op +
                        "' on Char is not supported: Char is a Unicode scalar value, "
                        "not an integer (comparison and Char ranges remain supported).", "CAT0101");
            } else if (((assign->op == "%=" || bitwiseCompound) && !integerTarget) ||
                       (assign->op != "%=" && !bitwiseCompound && !numericTarget)) {
                reportError(
                    assign,
                    "Compound assignment '" + assign->op + "' requires " +
                        ((assign->op == "%=" || bitwiseCompound)
                             ? "an integer target."
                             : "a numeric target."), "CAT0101");
            }
        }

        if (rawDepth == 0 && (isRawAddressType(valueType) || isRawAddressType(targetType))) {
            reportError(assign, "Raw address values may only appear inside raw blocks.", "CAT0115");
        }

        const bool opaqueAssignedValue = assign->value && valueType.isOpaqueExternal();

        // Arena/Pool access calls (`arena.get_mut(id) = value`) are
        // not assignment targets today: whether assignment through a
        // `get_mut` result should be a place at all is an open
        // design conflict (spec/semantics/README.md, "Konflik
        // terbuka" 3), so this only names the rejection and tutors
        // the forms that already work -- a bound `ref mut` carrier
        // written through with `cell = value` (a plain pointee
        // copies in, an owned pointee -- Maybe/choice/Map/
        // String/shape payload alike -- is replaced in the
        // owner's slot with the old payload dropped exactly
        // once), a field/index store through `get_mut(...)`, and
        // `pick` for the `try_` forms.
        struct ArenaAccessCall {
            std::string method;
            std::string receiver;
            ResolvedType payload;
        };
        const auto arenaAccessCall = [&](const Expr* expr) -> std::optional<ArenaAccessCall> {
            const auto* call = dynamic_cast<const CallExpr*>(expr);
            const auto* callee = call ? dynamic_cast<const MemberExpr*>(call->callee.get()) : nullptr;
            if (!callee || (callee->member != "get" && callee->member != "get_mut" &&
                            callee->member != "try_get" && callee->member != "try_get_mut")) {
                return std::nullopt;
            }
            const ResolvedType* receiverType = lookupExprType(callee->object.get());
            if (!receiverType || (receiverType->name != "Arena" && receiverType->name != "Pool") ||
                receiverType->params.empty()) {
                return std::nullopt;
            }
            std::string receiver = receiverType->name == "Arena" ? "arena" : "pool";
            if (const auto* ident = dynamic_cast<const IdentExpr*>(callee->object.get())) {
                receiver = ident->name;
            }
            return ArenaAccessCall{callee->member, receiver, receiverType->params.front()};
        };
        const auto scalarPayload = [&](const ResolvedType& payload) {
            return isNumericTypeName(payload.name) || payload.name == "Bool" ||
                payload.name == "Char";
        };
        // The legal write for a payload, reached through `get_mut`
        // (bind first) or through the `Ok` carrier of `try_get_mut`.
        const auto arenaWriteHint = [&](const ArenaAccessCall& access, bool viaPick) {
            const std::string bind = "`val cell = " + access.receiver + ".get_mut(id)`";
            const std::string pick = "`pick " + access.receiver +
                ".try_get_mut(id) { Ok(cell) { ";
            const std::string pickTail = " } Fail(_) { ... } }`";
            if (scalarPayload(access.payload)) {
                const std::string write = "`cell " + assign->op + " value`";
                return viaPick ? "Hint: " + pick + "cell " + assign->op + " value" + pickTail + "."
                               : "Hint: bind the view first, for example " + bind +
                                     ", then write through it with " + write + ".";
            }
            if (lookupShapeForType(access.payload)) {
                return viaPick ? "Hint: " + pick + "cell.field = value" + pickTail +
                                     ", or replace the whole payload with `cell = value` "
                                     "inside the same branch."
                               : "Hint: assign a field instead, for example `" + access.receiver +
                                     ".get_mut(id).field = value`, or bind the view first (" + bind +
                                     ") and replace the whole payload with `cell = value`.";
            }
            if (access.payload.name == "Array") {
                return viaPick ? "Hint: " + pick + "cell[0] = value" + pickTail +
                                     ", or replace the whole payload with `cell = value` "
                                     "inside the same branch."
                               : "Hint: assign an element instead, for example `" + access.receiver +
                                     ".get_mut(id)[0] = value`, or bind the view first (" + bind +
                                     ") and replace the whole payload with `cell = value`.";
            }
            if (access.payload.name == "Map") {
                return viaPick ? "Hint: " + pick + "cell = value" + pickTail +
                                     " to replace the whole payload, or mutate it through "
                                     "`cell` -- `cell.insert(key, value)` replaces a Map "
                                     "value and returns the old one."
                               : "Hint: bind the view first, for example " + bind +
                                     ", then replace the whole payload with `cell = value`, "
                                     "or mutate it through `cell` -- `cell.insert(key, value)` "
                                     "replaces a Map value and returns the old one.";
            }
            return viaPick ? "Hint: " + pick + "cell = value" + pickTail +
                                 " to replace the whole payload, or mutate the payload "
                                 "through `cell`."
                           : "Hint: bind the view first, for example " + bind +
                                 ", then replace the whole payload with `cell = value`, "
                                 "or mutate the payload through `cell`.";
        };

        // Map access calls (`table.get_mut(ref key) = value`)
        // are likewise not assignment targets: direct
        // assignment through a call result is a separate
        // undecided surface (ratified design decision, 2026-12-26), so name the
        // rejection and tutor the legal forms -- bind the
        // `Maybe[ref mut V]` (or pick it directly) and write
        // through the `Some(cell)` binding, which replaces the
        // stored value in place with the old value dropped
        // exactly once. `get` tutors its mutable mirror.
        struct MapAccessCall {
            std::string method;
            std::string receiver;
            ResolvedType value;
        };
        const auto mapAccessCall = [&](const Expr* expr) -> std::optional<MapAccessCall> {
            const auto* call = dynamic_cast<const CallExpr*>(expr);
            const auto* callee = call ? dynamic_cast<const MemberExpr*>(call->callee.get()) : nullptr;
            if (!callee || (callee->member != "get" && callee->member != "get_mut")) {
                return std::nullopt;
            }
            const ResolvedType* receiverType = lookupExprType(callee->object.get());
            if (!receiverType || receiverType->name != "Map" ||
                receiverType->params.size() != 2) {
                return std::nullopt;
            }
            std::string receiver = "table";
            if (const auto* ident = dynamic_cast<const IdentExpr*>(callee->object.get())) {
                receiver = ident->name;
            }
            return MapAccessCall{callee->member, receiver, receiverType->params[1]};
        };
        const auto mapWriteHint = [&](const MapAccessCall& access,
                                      const std::string& write) {
            return "Hint: pick the mutable borrow and write "
                   "through its binding: `pick " + access.receiver +
                   ".get_mut(ref key) { Some(cell) { " + write +
                   " } None { ... } }`, or bind it first (`val "
                   "found = " + access.receiver +
                   ".get_mut(ref key)`) and pick `found` the same "
                   "way.";
        };

        if (assign->value &&
            (typeStoresBorrowedCarrier(valueType) ||
             typeStoresBorrowedCarrier(targetType))) {
            const ResolvedType& stored =
                typeStoresBorrowedCarrier(valueType) ? valueType : targetType;
            reportError(
                assign->value.get(),
                "Type `" + stored.describeDiagnostic() +
                    "` stores a borrowed view inside another type, where its owner cannot be tracked. Hint: keep the view as a local `Span`/`Str`/`Maybe`/`Result` value, or store owned data instead.", "CAT0114");
        }

        if (assign->value && typeContainsBorrowedStorage(valueType)) {
            checkBorrowFromTemporary(
                assign->value.get(), assign->value.get(),
                "This view refers to a temporary value that is about to be destroyed. Hint: keep the owner in a local variable, then derive the view from it.");
        }

        if (auto* ident = dynamic_cast<IdentExpr*>(assign->target.get())) {
            const auto sym = lookupSymbol(ident->name);
            // Assigning through a `ref mut` view writes to the
            // borrowed storage, exactly like `view.field = ...`
            // does for a `ref mut` shape; the binding itself is
            // not rebound. That covers a plain/owned `T` value
            // replacing the pointee (`a = "new".to_string()`)
            // and a plain value copying out of another borrow
            // (`a = b`, the swap form). An explicit `ref mut`
            // borrow creation is an acquisition/rebind, and an
            // owned value behind a borrow never copies out.
            const auto* rhsBorrow =
                dynamic_cast<const BorrowExpr*>(assign->value.get());
            const bool writeThroughRefMut = sym &&
                sym->kind == SymbolKind::Variable &&
                isRefMutWriteThrough(
                    sym->type, valueType,
                    rhsBorrow && rhsBorrow->isMutable);
            // A binding declared without an initializer (`val x: T`
            // or `var x: T`, ratified design decision 2026-12-22) is initialized by a
            // plain `=` assignment; for `val` that assignment must
            // happen exactly once on every path, which the
            // ownership dataflow proves. Compound assignment reads
            // the old value, so it stays rejected for `val`.
            const bool deferredBinding = sym && sym->bindingDecl &&
                !sym->bindingDecl->value && !sym->bindingDecl->tuplePattern;
            const bool deferredInit = deferredBinding && assign->op == "=";
            const bool refMutRebindShape = sym && sym->type.viewKind == "ref mut" &&
                valueType.viewKind == "ref mut";
            if (!sym) {
                if (ident->name != "_") {
                    reportError(ident, "Undefined variable: " + ident->name +
                                           undefinedNameHint(ident->name), "CAT0102");
                }
                // `_` was already reported by the target analysis above:
                // it never binds, so there is nothing to assign to.
            } else {
                if (sym->kind != SymbolKind::Variable) {
                    reportError(
                        assign,
                        "Assignment target '" + ident->name +
                            "' is not mutable storage. Hint: assign to a `var` variable or a "
                            "field of a `var` shape instead.", "CAT0112");
                } else if (!sym->isMutable && !writeThroughRefMut && !deferredInit &&
                           !refMutRebindShape) {
                    std::string hint;
                    // The tutor must name a form the user can
                    // actually write at this binding: only a
                    // local `val` can become `var` and only a
                    // local/parameter `ref` can become
                    // `ref mut`. A pattern, scan, or `try`
                    // binding has no such spelling, so it is
                    // tutored to the owner's mutable API
                    // instead.
                    if (sym->type.viewKind == "ref" &&
                        (sym->origin == BindingOrigin::Pattern ||
                         sym->origin == BindingOrigin::Scan ||
                         sym->origin == BindingOrigin::Try)) {
                        hint = " Hint: '" + ident->name +
                            "' is a read-only `ref` view bound here, and this binding "
                            "cannot be declared `var` or `ref mut`. To change the "
                            "value in place, mutate its owner through a mutable view "
                            "of the owner -- for example bind `val cell = "
                            "pool.get_mut(id)` and assign `cell = value` to replace "
                            "an Arena/Pool payload, or pick "
                            "`table.get_mut(ref key)` and assign through its "
                            "`Some(cell)` binding to change a Map value in "
                            "place (`table.insert(key, value)` also replaces "
                            "it and returns the old one).";
                    } else if (sym->type.viewKind == "ref" &&
                               sym->origin == BindingOrigin::Parameter) {
                        hint = " Hint: '" + ident->name +
                            "' is a read-only `ref` parameter; declare the parameter "
                            "`ref mut` in the signature if mutation through it is "
                            "intended.";
                    } else if (sym->type.viewKind == "ref") {
                        hint = " Hint: '" + ident->name +
                            "' is a read-only `ref` view; declare it `ref mut` at the source "
                            "if mutation through it is intended.";
                    } else if (sym->type.viewKind == "ref mut") {
                        hint = " Hint: mutate through the view instead, for example `" +
                            ident->name + ".field = ...`, or replace the whole "
                            "pointee with `" + ident->name + " = value`; the view "
                            "binding itself cannot be rebound.";
                    } else if (sym->origin == BindingOrigin::Pattern ||
                               sym->origin == BindingOrigin::Scan ||
                               sym->origin == BindingOrigin::Try) {
                        hint = " Hint: this binding is immutable and cannot be "
                            "declared `var`; bind the new value with a new `val`, "
                            "or replace the whole payload through a mutable view "
                            "of its owner (for example `val cell = "
                            "pool.get_mut(id)`, then `cell = value`).";
                    } else if (sym->origin == BindingOrigin::Parameter) {
                        hint = " Hint: parameters are immutable; bind a mutable "
                            "local first, for example `var next = " + ident->name +
                            "`, and change that instead.";
                    } else {
                        hint = " Hint: declare it with `var` instead of `val` if it must "
                            "change, or bind the new value with a new `val`.";
                    }
                    reportError(
                        assign, "Cannot assign to immutable binding: " + ident->name + "." + hint, "CAT0112");
                }

                if (opaqueAssignedValue) {
                    reportError(
                        assign->value.get(),
                        opaqueExternalValueUseMessage(valueType, "assignment to '" + ident->name + "'"), "CAT0115");
                } else {
                    std::vector<std::string> valueScopes;
                    collectNamedScopeNames(valueType, valueScopes);
                    for (const auto& scopeName : valueScopes) {
                        if (!symbolCanStoreNamedScope(*sym, scopeName)) {
                            reportError(
                                assign,
                                "Cannot store a value that is only valid inside `scope " + scopeName +
                                    "` in binding '" + ident->name +
                                    "' declared outside that scope. Move the binding inside the scope or return an owned value.", "CAT0114");
                        }
                    }

                    if (sym->type.isUnknown()) {
                        const ResolvedType inferredType = normalizeInferredLiteralType(valueType);
                        if (!inferredType.isUnknown()) {
                            if (isIntegerLiteralType(valueType)) {
                                validateInferredIntegerLiteral(assign->value.get(), inferredType.name);
                            }
                            sym->type = inferredType;
                            // The assignment target was analyzed before
                            // its type existed; record the inferred
                            // type on it too, so HIR/MIR never render
                            // the deferred binding as `<unknown>`.
                            analysisResult.exprTypes[assign->target.get()] = inferredType;
                            if (sym->bindingDecl) {
                                analysisResult.bindingTypes[sym->bindingDecl] = inferredType;
                            }
                            if (isNumericLiteralType(valueType)) {
                                analysisResult.exprTypes[assign->value.get()] = inferredType;
                            }
                            if (typeMayCarryFnProvenance(inferredType) ||
                                typeContainsScopeName(inferredType)) {
                                updateViewSource(*sym, assign->value.get());
                            } else {
                                sym->viewSources.reset();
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
                    // The first assignment to a deferred view
                    // binding (`val r: ref mut T; r = ref mut x`)
                    // acquires the borrow; it is not a rebind. A
                    // second one is rejected by ownership, which
                    // knows whether the binding is already live.
                    ResolvedType peeledType =
                        refMutPointeeType(sym->type).value_or(sym->type);
                    peeledType.viewKind.clear();
                    peeledType.viewScope.clear();
                    const bool viewRebind = !deferredBinding &&
                        !writeThroughRefMut &&
                        sym->type.isView() && valueType.isView() &&
                        sym->type.viewKind == "ref mut" && valueType.viewKind == "ref mut" &&
                        sym->type.describe() == valueType.describe();
                    // An immutable shared `ref` carrier assigned a
                    // value of the pointee type already drew the
                    // mutability error above; matching the value
                    // against the pointee there keeps that the
                    // single diagnostic. A `var` carrier keeps
                    // the strict carrier-type check, since
                    // rebinding it to a plain value is a real
                    // mismatch.
                    const bool sharedRefPointeeValue =
                        !sym->isMutable && sym->type.viewKind == "ref" &&
                        (canAssignType(valueType, peeledType) ||
                         canCopyOutPlain(valueType, peeledType));
                    const bool assignmentTypeMatches = viewRebind
                        ? false
                        : writeThroughRefMut
                        ? canAssignType(valueType, underlyingType) ||
                              canCopyOutPlain(valueType, peeledType)
                        : sharedRefPointeeValue
                        ? true
                        : sym->type.isView()
                            ? canPassArgumentType(assign->value.get(), valueType, sym->type)
                            : canAssignType(valueType, sym->type) ||
                                  canCopyOutPlain(valueType, sym->type);
                    if (!assignmentTypeMatches) {
                        if (viewRebind && !rhsBorrow &&
                            !isPlainCopyType(peeledType)) {
                            // `a = b` with both `ref mut String`:
                            // the plain swap form, but an owned
                            // value never copies out of a borrow.
                            reportError(
                                assign,
                                "Cannot copy owned `" + peeledType.describe() +
                                    "` out of a borrow into '" + ident->name +
                                    "': that would move out of borrowed storage. Hint: "
                                    "move an owned value in with `" +
                                    ident->name + " = value` instead.", "CAT0101");
                        } else if (viewRebind) {
                            reportError(
                                assign,
                                "Cannot rebind `ref mut` view binding '" + ident->name +
                                    "' to a different value. Hint: bind a new view with a new `val` in a narrower scope, or write through the existing view with `" +
                                    ident->name + " = value`.", "CAT0112");
                        } else {
                            const ResolvedType& expectedType =
                                sym->type.viewKind == "ref mut"
                                    ? expectedValueType
                                    : sym->type;
                            reportError(
                                assign->value.get(),
                                "Assigned value type mismatch for '" + ident->name + "': expected " +
                                    expectedType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin() + "." +
                                    mismatchHint(expectedType, valueType,
                                                 "bind the new value with a new `val` of the other type ('" +
                                                     ident->name + "' keeps its declared type)"), "CAT0101");
                        }
                    }
                    if (!writeThroughRefMut && sym->type.isView() && !sym->type.viewScope.empty()) {
                        validateScopedBorrowSource(assign->value.get(), sym->type, assign, "assignment");
                    }
                    if (valueType.isView() && !valueType.viewScope.empty() &&
                        (!sym->type.isView() || sym->type.viewScope.empty())) {
                        reportError(
                            assign,
                            "Scoped ref `" + valueType.describeDiagnostic() + "` cannot be stored in `" + ident->name +
                                "`. Keep it inside `scope " + valueType.viewScope + "` or store an owned value instead.", "CAT0114");
                    }

                    if (!writeThroughRefMut && assign->op == "=" &&
                        (typeMayCarryFnProvenance(sym->type) ||
                         typeContainsScopeName(sym->type))) {
                        updateViewSource(*sym, assign->value.get());
                    }
                    // A plain rebind restamps the slot's closure
                    // category to the new literal's provenance,
                    // after the type match above read the old
                    // one: a borrow slot rebound to a `move`
                    // literal may be stored, a `move` slot
                    // rebound to a borrow literal may not
                    // (CAT0114 at the store, not a stale
                    // declaration snapshot either way). A `ref`
                    // carrier views another slot and is never
                    // restamped; compound assignment never
                    // rebinds a closure.
                    if (assign->op == "=" && !writeThroughRefMut &&
                        assignmentTypeMatches &&
                        sym->kind == SymbolKind::Variable &&
                        sym->type.viewKind.empty() &&
                        (sym->isMutable || deferredInit)) {
                        copyFnCategories(sym->type, valueType);
                    }
                }
            }
        } else if (auto* member = dynamic_cast<MemberExpr*>(assign->target.get())) {
            bool canMutate = false;
            if (const auto* objectType = lookupExprType(member->object.get())) {
                if (objectType->viewKind == "ref mut") {
                    canMutate = true;
                }
            }

            {
                // A field path (`outer.inner.x = ...`,
                // `hs[0].s = ...`, `view[0].s = ...`) mutates
                // through every enclosing place, so mutability
                // comes from the root binding: a `var` owner or
                // a `ref mut` view of it. A read-only `ref`
                // root, a `val` owner, and a shared Span stay
                // rejected (the Span provenance proof itself
                // is ownership's: a `var` Span from a shared
                // borrow passes here and conflicts there,
                // exactly like a whole-element Span store).
                const std::function<bool(const Expr*)> placeMutable =
                    [&](const Expr* place) -> bool {
                    if (!place) {
                        return false;
                    }
                    if (const auto* placeType = lookupExprType(place)) {
                        if (placeType->viewKind == "ref mut") {
                            return true;
                        }
                        if (placeType->viewKind == "ref") {
                            return false;
                        }
                    }
                    if (auto* ident =
                            dynamic_cast<const IdentExpr*>(place)) {
                        const auto sym = lookupSymbol(ident->name);
                        return sym &&
                               sym->kind == SymbolKind::Variable &&
                               (sym->type.viewKind == "ref mut" ||
                                (sym->isMutable && !sym->type.isView()));
                    }
                    if (auto* nestedMember =
                            dynamic_cast<const MemberExpr*>(place)) {
                        return placeMutable(nestedMember->object.get());
                    }
                    if (auto* index =
                            dynamic_cast<const IndexExpr*>(place)) {
                        return placeMutable(index->object.get());
                    }
                    if (auto* borrow =
                            dynamic_cast<const BorrowExpr*>(place)) {
                        return borrow->isMutable &&
                               placeMutable(borrow->target.get());
                    }
                    return false;
                };
                canMutate = canMutate || placeMutable(member->object.get());
            }

            // Nested field stores
            // (`outer.inner.x = ...`, integrasi64
            // residual) and nested tuple
            // projection stores (`pair.1.0 = ...`,
            // `holder.pair.1 = ...`, integrasi65
            // residual) lower through the same
            // place-address path an element field
            // store (`hs[0].x = ...`) takes, so
            // both are admitted end to end on a
            // mutable root; mutability above is
            // judged from that root exactly as
            // for a direct field store.
            if (!canMutate) {
                if (const auto access = mapAccessCall(member->object.get())) {
                    // `table.get_mut(ref key).field = ...` /
                    // `table.get(ref key).field = ...`: the
                    // result is a `Maybe` borrow, not the
                    // stored value, so the field store goes
                    // through the picked binding.
                    reportError(
                        assign,
                        "Cannot assign a field through `" + access->method +
                            "(...)`: it returns `Maybe[" +
                            std::string(access->method == "get_mut"
                                            ? "ref mut "
                                            : "ref ") +
                            access->value.describeDiagnostic() +
                            "]`, not the stored value. " +
                            mapWriteHint(*access,
                                         "cell." + member->member +
                                             " = value"),
                        "CAT0112");
                } else if (const auto access = arenaAccessCall(member->object.get());
                    access && access->method != "get_mut") {
                    // `arena.get(id).field = ...` / the `try_` forms:
                    // the owner may already be a `var`, so the generic
                    // hint below would send the user the wrong way.
                    const bool tryForm = access->method.rfind("try_", 0) == 0;
                    const std::string reason = tryForm
                        ? "`" + access->method + "(...)` returns `Result[" +
                              std::string(access->method == "try_get_mut" ? "ref mut " : "ref ") +
                              access->payload.describeDiagnostic() + ", ArenaError]`, not the payload"
                        : "`get(...)` returns a read-only `ref` view";
                    const std::string hint = access->method == "try_get_mut"
                        ? "Hint: `pick " + access->receiver + ".try_get_mut(id) { Ok(cell) { cell." +
                              member->member + " = value } Fail(_) { ... } }`."
                        : access->method == "try_get"
                        ? "Hint: use `try_get_mut(...)` and pick it: `pick " + access->receiver +
                              ".try_get_mut(id) { Ok(cell) { cell." + member->member +
                              " = value } Fail(_) { ... } }`."
                        : "Hint: use `get_mut(...)` instead, for example `" + access->receiver +
                              ".get_mut(id)." + member->member + " = value`.";
                    reportError(
                        assign,
                        "Cannot assign a field through `" + access->method + "(...)`: " + reason +
                            ". " + hint,
                        "CAT0112");
                } else {
                    // A field store through a pattern/scan/try
                    // binding (`Some(node) { node.value = 2 }`
                    // over a borrowed payload, Map.get's
                    // Maybe[ref Node]) cannot be fixed by
                    // declaring that binding `var` or taking a
                    // `ref mut` view of it: neither spelling
                    // exists there. Tutor the owner's mutable
                    // API instead.
                    const auto* rootIdent =
                        dynamic_cast<const IdentExpr*>(member->object.get());
                    const auto rootSym = rootIdent
                        ? lookupSymbol(rootIdent->name)
                        : nullptr;
                    if (rootSym &&
                        (rootSym->origin == BindingOrigin::Pattern ||
                         rootSym->origin == BindingOrigin::Scan ||
                         rootSym->origin == BindingOrigin::Try)) {
                        reportError(
                            assign,
                            "Member assignment requires mutable storage or a ref mut view, "
                            "and '" + rootIdent->name +
                                "' is a read-only view bound here that cannot be declared "
                                "`var` or `ref mut`. Hint: mutate its owner through a "
                                "mutable view of the owner -- for example bind `val cell = "
                                "pool.get_mut(id)` and assign through `cell`, or pick "
                                "`table.get_mut(ref key)` and assign a field through "
                                "its `Some(cell)` binding.",
                            "CAT0112");
                    } else {
                        reportError(
                            assign,
                            "Member assignment requires mutable storage or a ref mut view. "
                            "Hint: declare the owner with `var` instead of `val`, or take a "
                            "`ref mut` view of it first.", "CAT0112");
                    }
                }
            }

            if (const auto* objectType = lookupExprType(member->object.get());
                objectType && objectType->name == "Tuple" &&
                expectedValueType.isOwned()) {
                reportError(
                    assign,
                    "Replacing an owned tuple field directly is unsupported; destructure the tuple and rebuild it instead.", "CAT0112");
            }

            if (opaqueAssignedValue) {
                reportError(assign->value.get(), opaqueExternalValueUseMessage(valueType, "member assignment"), "CAT0115");
            } else if (!canAssignType(valueType, expectedValueType) &&
                       !canCopyOutPlain(valueType, expectedValueType)) {
                reportError(
                    assign->value.get(),
                    "Assigned value type mismatch for member access: expected " +
                        expectedValueType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin() + "." +
                        mismatchHint(expectedValueType, valueType,
                                     "change the field's declared type in its shape"), "CAT0101");
            }
        } else if (auto* index = dynamic_cast<IndexExpr*>(assign->target.get())) {
            const auto* indexObjectType = lookupExprType(index->object.get());
            if (indexObjectType && (indexObjectType->name == "Str" || indexObjectType->name == "String")) {
                reportError(assign, "Indexed assignment is not supported for " + indexObjectType->name + ": text is UTF-8 and cannot be indexed by an integer.", "CAT0101");
            } else if (indexObjectType && indexObjectType->name == "Array") {
                // Compound forms (`a[i] += x`) share the plain store
                // rule: the numeric-target check above already rejects
                // owned/Char/Bool elements by name, and MIR evaluates
                // object and index once, loads bounds-checked, then
                // stores through the same index-store path.
                if (!isSupportedFixedArrayType(*indexObjectType)) {
                    reportError(assign, "Indexed assignment is supported only for a fixed Array[T, N] value.", "CAT0112");
                } else {
                    // Same rule as Vec below: mutability is judged on
                    // the owner place, so a `ref mut` parameter, an
                    // Array field of a `var` owner, and a `val`
                    // binding holding a `ref mut` view all store,
                    // while a shared `ref` or a `val` owner does not.
                    const bool arrayMutable = indexObjectType->viewKind == "ref mut" ||
                        canBorrowExprAsRefMut(index->object.get());
                    if (!arrayMutable) {
                        reportError(
                            assign,
                            "Array element assignment requires mutable storage or a ref mut view. "
                            "Hint: declare the owner with `var` instead of `val`, or take a "
                            "`ref mut` view of it first.", "CAT0112");
                    }
                }
            } else if (indexObjectType && indexObjectType->name == "Vec") {
                // Element stores write through the heap buffer; this
                // is not an element borrow (those still require a
                // Span), so mutability is judged on the owner place.
                const bool vecMutable = indexObjectType->viewKind == "ref mut" ||
                    canBorrowExprAsRefMut(index->object.get());
                if (!vecMutable) {
                    reportError(
                        assign,
                        "Vec element assignment requires mutable storage or a ref mut view. "
                        "Hint: declare the owner with `var` instead of `val`, or take a "
                        "`ref mut` view of it first.", "CAT0112");
                }
            } else if (const auto access = mapAccessCall(index->object.get())) {
                reportError(
                    assign,
                    "Cannot assign an element through `" + access->method +
                        "(...)`: it returns `Maybe[" +
                        std::string(access->method == "get_mut"
                                        ? "ref mut "
                                        : "ref ") +
                        access->value.describeDiagnostic() +
                        "]`, not the stored value. " +
                        mapWriteHint(*access, "cell[0] = value"),
                    "CAT0112");
            } else if (!canBorrowExprAsRefMut(index)) {
                reportError(
                    assign,
                    "Index assignment requires mutable storage or a ref mut view. "
                    "Hint: declare the owner with `var` instead of `val`, or take a "
                    "`ref mut` view of it first.", "CAT0112");
            }
            if (opaqueAssignedValue) {
                reportError(assign->value.get(), opaqueExternalValueUseMessage(valueType, "index assignment"), "CAT0115");
            } else if (!canAssignType(valueType, targetType) &&
                       !canCopyOutPlain(valueType, targetType)) {
                reportError(
                    assign->value.get(),
                    "Assigned value type mismatch for index access: expected " +
                        targetType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin() + "." +
                        mismatchHint(targetType, valueType,
                                     "use a collection of the other element type"), "CAT0101");
            }
        } else if (const auto access = arenaAccessCall(assign->target.get())) {
            const bool tryForm = access->method.rfind("try_", 0) == 0;
            const bool mutableForm = access->method == "get_mut" || access->method == "try_get_mut";
            std::string message;
            if (tryForm) {
                message = "Cannot assign directly to the result of `" + access->method +
                    "(...)`: it returns `Result[" + (mutableForm ? "ref mut " : "ref ") +
                    access->payload.describeDiagnostic() + ", ArenaError]`, not the payload. ";
            } else if (!mutableForm) {
                message = "Cannot assign through `get(...)`: it returns a read-only `ref` view. ";
            } else {
                message = "Cannot assign directly to the result of `get_mut(...)`. ";
            }
            // `get`/`try_get` tutor the mutable counterpart; the
            // mutable forms tutor their own legal write.
            message += arenaWriteHint(*access, tryForm);
            reportError(assign, message, "CAT0112");
        } else if (const auto access = mapAccessCall(assign->target.get())) {
            const bool mutableForm = access->method == "get_mut";
            reportError(
                assign,
                std::string("Cannot assign directly to the result of `") +
                    access->method + "(...)`: it returns `Maybe[" +
                    (mutableForm ? "ref mut " : "ref ") +
                    access->value.describeDiagnostic() +
                    "]`, not the stored value" +
                    (mutableForm
                         ? ", and assigning through a call result "
                           "is not part of Cat today. "
                         : ", and that borrow is read-only. ") +
                    mapWriteHint(*access,
                                 "cell " + assign->op + " value"),
                "CAT0112");
        } else if (dynamic_cast<CallExpr*>(assign->target.get())) {
            reportError(
                assign,
                "Cannot assign to a call result. Hint: assign to a `var` variable, a field "
                "of a mutable owner, or an index instead.",
                "CAT0112");
        } else {
            reportError(
                assign,
                "Unsupported assignment target. Hint: assign to a `var` variable, a field "
                "of a mutable owner, or an index instead.",
                "CAT0112");
        }
        return;
    }

    if (auto* returnStmt = dynamic_cast<ReturnStmt*>(stmt)) {
        const ResolvedType valueType = returnStmt->value
            ? analyzeExpr(returnStmt->value.get(), currentSignature ? &currentSignature->returnType : nullptr)
            : makePlainType("Unit");
        if (returnStmt->value && containsRawBorrowType(valueType)) {
            reportError(
                returnStmt->value.get(),
                rawBorrowConfinementMessage("be returned from a function"),
                "CAT0115");
        }
        if (valueType.name == "Fn" && valueType.isView()) {
            reportError(
                returnStmt->value.get(),
                "This closure captures by borrow, so it cannot be returned "
                "where it may outlive the captured variables. Hint: write "
                "`move |...| ...` to take ownership of the captures.", "CAT0114");
        }
        if (returnStmt->value && typeStoresBorrowedCarrier(valueType)) {
            reportError(
                returnStmt->value.get(),
                "Type `" + valueType.describeDiagnostic() +
                    "` stores a borrowed view inside another type, where its owner cannot be tracked. Hint: return the view as a `Span`/`Str`/`Maybe`/`Result` value, or return owned data instead.", "CAT0114");
        }
        const bool temporaryBorrow =
            returnStmt->value &&
            typeContainsBorrowedStorage(valueType) &&
            checkBorrowFromTemporary(
                returnStmt->value.get(), returnStmt->value.get(),
                "This view refers to a temporary value that is about to be destroyed. Hint: keep the owner in a local variable, then derive the view from it.",
                returnStmt);
        if (temporaryBorrow) {
            // The verdict is deferred until specialization
            // proves whether the temporary is a source; the
            // return equation is recorded either way so a
            // proven non-source temporary stays legal and a
            // proven source reports exactly once.
            if (currentSignature &&
                typeMayCarryFnProvenance(currentSignature->returnType)) {
                recordViewReturnSources(returnStmt->value.get(),
                                        returnStmt);
            }
        } else if (valueType.isOpaqueExternal()) {
            reportError(returnStmt->value.get(), opaqueExternalValueUseMessage(valueType, "return value"), "CAT0115");
        } else if (typeContainsScopeName(valueType) &&
                   !(currentSignature && typeContainsScopeName(currentSignature->returnType))) {
            std::vector<std::string> valueScopes;
            collectNamedScopeNames(valueType, valueScopes);
            const std::string scopeName = valueScopes.empty() ? std::string{} : valueScopes.front();
            if (!valueType.viewScope.empty()) {
                reportError(
                    returnStmt,
                    "Scoped ref `" + valueType.describeDiagnostic() + "` cannot leave `scope " + valueType.viewScope +
                        "`. Return an owned value instead or keep the view inside that scope.", "CAT0114");
            } else if (!valueType.scopeName.empty()) {
                reportError(
                    returnStmt,
                    "Cannot return value `" + valueType.describeDiagnostic() + "` because it is only valid inside `scope " +
                        valueType.scopeName + "`. Return owned data or keep the borrowed value inside that scope.", "CAT0114");
            } else {
                reportError(
                    returnStmt,
                    "Cannot return value `" + valueType.describeDiagnostic() +
                        "` because it contains a view that is only valid inside `scope " + scopeName + "`.", "CAT0114");
            }
        } else if (currentSignature &&
                   typeMayCarryFnProvenance(currentSignature->returnType)) {
            const bool returnTypeMatches = valueType.isUnknown() ||
                (currentSignature->returnType.isView()
                     ? canBorrowAsView(valueType, currentSignature->returnType)
                     : canAssignType(valueType, currentSignature->returnType));
            if (!returnTypeMatches) {
                reportError(
                    returnStmt->value ? static_cast<const AstNode*>(returnStmt->value.get())
                                      : static_cast<const AstNode*>(returnStmt),
                    "Return type mismatch in function '" + currentFunction->name + "': expected " +
                        currentSignature->returnType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin() + "." +
                        mismatchHint(currentSignature->returnType, valueType,
                                     "change the return type of '" + currentFunction->name + "'"), "CAT0101");
            }
            // Several returns may name several parameters:
            // the equation unions them all into the return
            // may-set instead of rejecting the second source.
            recordViewReturnSources(returnStmt->value.get(),
                                    returnStmt);
        } else if (currentSignature && currentFunction &&
                   !valueType.isUnknown() &&
                   !canAssignType(valueType, currentSignature->returnType) &&
                   !canCopyOutPlain(valueType, currentSignature->returnType)) {
            reportError(
                returnStmt->value ? static_cast<const AstNode*>(returnStmt->value.get())
                                  : static_cast<const AstNode*>(returnStmt),
                "Return type mismatch in function '" + currentFunction->name + "': expected " +
                    currentSignature->returnType.describeDiagnosticWithOrigin() + ", got " + valueType.describeDiagnosticWithOrigin() + "." +
                    mismatchHint(currentSignature->returnType, valueType,
                                 "change the return type of '" + currentFunction->name + "'"), "CAT0101");
        }

        if (rawDepth == 0 && isRawAddressType(valueType)) {
            reportError(returnStmt, "Raw address values may only appear inside raw blocks.", "CAT0115");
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
            // An empty `set()` / `map{}` tail likewise needs the
            // declared Set/Map return type.
            const auto* tailArray =
                dynamic_cast<ArrayExpr*>(exprStmt->expr.get());
            const bool needsCollectionReturnContext = valueTail &&
                tailArray != nullptr &&
                ((tailArray->isSet &&
                  currentSignature->returnType.name == "Set") ||
                 (tailArray->isMap &&
                  currentSignature->returnType.name == "Map")) &&
                currentSignature->returnType.viewKind.empty();
            const ResolvedType* expectedType = valueTail && (isControlValue || needsTupleReturnContext || needsChoiceReturnContext || needsVecReturnContext || needsCollectionReturnContext)
                ? &currentSignature->returnType
                : nullptr;
            const bool savedStatementCallPending = statementCallPending;
            statementCallPending = !valueTail &&
                dynamic_cast<CallExpr*>(exprStmt->expr.get()) != nullptr;
            const ResolvedType exprType = analyzeExpr(exprStmt->expr.get(), expectedType, false, valueTail);
            statementCallPending = savedStatementCallPending;
            if (rawDepth == 0 && isRawAddressType(exprType)) {
                reportError(exprStmt, "Raw address values may only appear inside raw blocks.", "CAT0115");
            }
            if (valueTail && containsRawBorrowType(exprType)) {
                reportError(
                    exprStmt->expr.get(),
                    rawBorrowConfinementMessage(
                        "be returned from a function"),
                    "CAT0115");
            }
            if (!isImplicitTailExpr(exprStmt) && typeIsMustUse(exprType)) {
                std::string arenaMustUse;
                if (const auto* call = dynamic_cast<const CallExpr*>(exprStmt->expr.get())) {
                    if (const auto* index = dynamic_cast<const IndexExpr*>(call->callee.get())) {
                        const auto* toMember =
                            dynamic_cast<const MemberExpr*>(index->object.get());
                        const auto* target =
                            dynamic_cast<const IdentExpr*>(index->index.get());
                        if (toMember && toMember->member == "to" && target) {
                            arenaMustUse =
                                "the `Maybe` from `to[" + target->name +
                                "]()` must be used; handle `None` for a "
                                "value outside the `" +
                                target->name +
                                "` range with `pick`, or bind it to `_` "
                                "explicitly if you intend to ignore it.";
                        }
                    }
                    if (const auto* member = dynamic_cast<const MemberExpr*>(call->callee.get())) {
                        const ResolvedType* receiverType = lookupExprType(member->object.get());
                        if (receiverType && (receiverType->name == "Arena" ||
                                              receiverType->name == "Pool")) {
                            if (member->member == "try_alloc") {
                                arenaMustUse =
                                    "the `Maybe` from `try_alloc` must be used; handle "
                                    "`None` for allocation failure (or a full pool) "
                                    "with `pick`, or bind "
                                    "it to `_` explicitly if you intend to ignore it.";
                            } else if (member->member == "try_get" ||
                                       member->member == "try_get_mut") {
                                arenaMustUse =
                                    "the `Result` from `" + member->member +
                                    "` must be used; handle `Fail(ArenaError)` for a "
                                    "stale or foreign id with `pick` or `try`, or bind "
                                    "it to `_` explicitly if you intend to ignore it.";
                            }
                        }
                        if (receiverType &&
                            (receiverType->name == "Str" ||
                             receiverType->name == "String") &&
                            member->member == "as_c_str") {
                            arenaMustUse =
                                "the `Result` from `as_c_str` must be used; "
                                "handle `Fail(CStrError)` for an interior "
                                "NUL or an unterminated view with `pick` "
                                "or `try`, or bind it to `_` explicitly "
                                "if you intend to ignore it.";
                        }
                        if (receiverType &&
                            (receiverType->name == "Vec" ||
                             receiverType->name == "Array") &&
                            member->member == "try_span") {
                            arenaMustUse =
                                "the `Maybe` from `try_span` must be used; handle "
                                "`None` for an out-of-range span with `pick`, or bind "
                                "it to `_` explicitly if you intend to ignore it.";
                        }
                        if (receiverType && member->member.starts_with("checked_")) {
                            arenaMustUse =
                                "the `Maybe` from `" + member->member +
                                "` must be used; handle `None` for overflow with "
                                "`pick`, or bind it to `_` explicitly if you "
                                "intend to ignore it.";
                        }
                        if (receiverType && receiverType->name == "Map" &&
                            (member->member == "insert" ||
                             member->member == "remove" ||
                             member->member == "get" ||
                             member->member == "get_mut")) {
                            arenaMustUse =
                                member->member == "insert"
                                    ? "the `Maybe` from `insert` must be "
                                      "used; it carries the replaced "
                                      "value (`None` when the key is "
                                      "new), so handle it with `pick`, "
                                      "or bind it to `_` explicitly if "
                                      "you intend to ignore it."
                                : member->member == "remove"
                                    ? "the `Maybe` from `remove` must be "
                                      "used; it carries the removed "
                                      "value (`None` when the key was "
                                      "absent), so handle it with "
                                      "`pick`, or bind it to `_` "
                                      "explicitly if you intend to "
                                      "ignore it."
                                    : member->member == "get_mut"
                                    ? "the `Maybe` from `get_mut` must "
                                      "be used; handle `None` for an "
                                      "absent key with `pick` and "
                                      "write through the `Some(cell)` "
                                      "binding, or bind it to `_` "
                                      "explicitly if you intend to "
                                      "ignore it."
                                    : "the `Maybe` from `get` must be "
                                      "used; handle `None` for an "
                                      "absent key with `pick`, or bind "
                                      "it to `_` explicitly if you "
                                      "intend to ignore it.";
                        }
                        if (receiverType &&
                            (receiverType->name == "Vec" ||
                             receiverType->name == "Set" ||
                             receiverType->name == "Map" ||
                             receiverType->name == "Queue") &&
                            member->member == "try_reserve") {
                            arenaMustUse =
                                "the `Maybe` from `try_reserve` must be "
                                "used; handle `None` for allocation "
                                "failure (the container is unchanged) "
                                "with `pick`, or bind it to `_` "
                                "explicitly if you intend to ignore it.";
                        }
                        if (receiverType && receiverType->name == "Queue" &&
                            member->member == "pop") {
                            arenaMustUse =
                                "the `Maybe` from `pop` must be used; "
                                "handle `None` for an empty Queue "
                                "with `pick`, or bind it to `_` "
                                "explicitly if you intend to ignore it.";
                        }
                        if (receiverType && receiverType->name == "Vec") {
                            if (member->member == "pop") {
                                arenaMustUse =
                                    "the `Maybe` from `pop` must be used; handle "
                                    "`None` for an empty Vec with `pick`, or bind "
                                    "it to `_` explicitly if you intend to ignore it.";
                            } else if (member->member == "try_push") {
                                arenaMustUse =
                                    "the `Maybe` from `try_push` must be used; handle "
                                    "`Some(value)` for allocation failure with `pick`, "
                                    "or bind it to `_` explicitly if you intend to "
                                    "ignore it.";
                            }
                        }
                    }
                }
                reportError(
                    exprStmt->expr.get(),
                    arenaMustUse.empty()
                        ? "Unused " + exprType.describeDiagnostic() +
                              " value. Hint: handle it with `try` or `pick`, "
                              "or bind it to `_` explicitly if you intend to "
                              "ignore it; a `Result`/`Maybe` carries a failure "
                              "that must not be dropped silently."
                        : arenaMustUse, "CAT0106");
            }
        }
        return;
    }

    if (auto* ifStmt = dynamic_cast<IfStmt*>(stmt)) {
        const ResolvedType conditionType = analyzeConditionExpr(ifStmt->condition.get());
        if (conditionType.isOpaqueExternal()) {
            reportError(ifStmt->condition.get(), opaqueExternalValueUseMessage(conditionType, "'if' condition"), "CAT0115");
        } else if (!isConditionLike(conditionType)) {
            reportError(ifStmt->condition.get(), "'if' condition must be Bool, got " + conditionType.describeDiagnostic() + ". Hint: write a comparison such as `x > 0`, or use a Bool value directly; Cat does not treat numbers or text as conditions.", "CAT0101");
        }

        ++conditionalDepth;
        const FnCategoryState entryCategories = snapshotFnCategories();
        std::vector<FnCategoryState> branchEnds;
        enterSemanticScope();
        analyzeBlock(ifStmt->thenBlock.get());
        if (!blockDefinitelyTerminates(ifStmt->thenBlock.get())) {
            branchEnds.push_back(snapshotFnCategories());
        }
        exitSemanticScope();

        if (ifStmt->elseBlock) {
            restoreFnCategories(entryCategories);
            enterSemanticScope();
            analyzeBlock(ifStmt->elseBlock.get());
            if (!blockDefinitelyTerminates(ifStmt->elseBlock.get())) {
                branchEnds.push_back(snapshotFnCategories());
            }
            exitSemanticScope();
        }
        // One branch keeping the borrow literal keeps the slot
        // View at the merge; both rebinding to `move` leaves it
        // Owned. Without an else, the entry path joins too.
        joinFnCategories(
            entryCategories, branchEnds, !ifStmt->elseBlock);
        --conditionalDepth;
        return;
    }

    if (auto* loop = dynamic_cast<LoopStmt*>(stmt)) {
        if (loop->condition) {
            const ResolvedType conditionType = analyzeConditionExpr(loop->condition.get());
            if (conditionType.isOpaqueExternal()) {
                reportError(loop->condition.get(), opaqueExternalValueUseMessage(conditionType, "'loop' condition"), "CAT0115");
            } else if (!isConditionLike(conditionType)) {
                reportError(loop->condition.get(), "'loop' condition must be Bool, got " + conditionType.describeDiagnostic() + ". Hint: write a comparison such as `x > 0`, or use a Bool value directly; Cat does not treat numbers or text as conditions.", "CAT0101");
            }
        }

        const FnCategoryState entryCategories = snapshotFnCategories();
        enterSemanticScope();
        ++loopDepth;
        ++conditionalDepth;
        analyzeBlock(loop->body.get());
        --conditionalDepth;
        --loopDepth;
        const FnCategoryState bodyEnd = snapshotFnCategories();
        exitSemanticScope();
        // The body may run zero times or many: the slot
        // category after the loop joins entry and body end, so
        // a borrow literal rebound at the tail is View at a
        // store on the next iteration and after the loop.
        joinFnCategories(entryCategories, {bodyEnd}, true);
        return;
    }

    if (auto* scan = dynamic_cast<ScanStmt*>(stmt)) {
        ResolvedType iterableType;
        // A collection literal's bare element is not determined
        // by scanning it (`scan vec[green]` keeps its CAT0116
        // from the literal); any other bare-case iterable is
        // analyzed as its sole candidate so the scan mismatch
        // names that type, and an ambiguous one keeps one root.
        if (dynamic_cast<ArrayExpr*>(scan->iterable.get()) ||
            !analyzeBareCaseOperand(
                scan->iterable.get(), iterableType,
                "scan requires an iterable type, which selects "
                "none of the candidates")) {
            iterableType = analyzeExpr(scan->iterable.get());
        }
        if (iterableType.isOpaqueExternal()) {
            reportError(scan->iterable.get(), opaqueExternalValueUseMessage(iterableType, "scan iterable"), "CAT0115");
        }
        if (containsRawBorrowType(iterableType)) {
            reportError(
                scan->iterable.get(),
                rawBorrowConfinementMessage("be scanned"),
                "CAT0115");
        }
        const bool supportedFixedArray = isSupportedFixedArrayType(iterableType);
        // Scan whitelist: Range, Str, and the collections
        // Array[T, N] / Vec[T] / Span[T] / Set[T] / Map[K, V] /
        // Queue[T] with unrestricted element types (PRD section
        // 22 point 5; Set/Map/Queue insertion order, ratified design decision
        // 2026-12-24). A parameterized type is not iterable
        // merely because it has a first type argument; Maybe,
        // Result, Anchor and shapes are rejected here with a
        // span. General element drop glue is staged by name at
        // admission, not by rejecting the scan in check.
        const bool supportedSpan = iterableType.name == "Span" &&
            iterableType.params.size() == 1;
        const bool supportedArrayScan = supportedFixedArray;
        const bool supportedVecScan = iterableType.name == "Vec" &&
            iterableType.params.size() == 1;
        const bool supportedSetScan = iterableType.name == "Set" &&
            iterableType.params.size() == 1;
        const bool supportedMapScan = iterableType.name == "Map" &&
            iterableType.params.size() == 2;
        const bool supportedQueueScan = iterableType.name == "Queue" &&
            iterableType.params.size() == 1;
        const bool supportedIterable = iterableType.isUnknown() ||
            iterableType.name == "Str" || supportedSpan || supportedArrayScan ||
            supportedVecScan || supportedSetScan || supportedMapScan ||
            supportedQueueScan ||
            (iterableType.name == "Range" && iterableType.params.size() == 1 &&
             isSupportedRangeElementType(iterableType.params.front()));
        if (!supportedIterable && !iterableType.isOpaqueExternal()) {
            reportError(
                scan->iterable.get(),
                "scan iterable type '" + iterableType.describeDiagnostic() +
                    "' is not a supported iterable (only Range, Array[T, N], "
                    "Vec[T], Span[T], Set[T], Map[K, V], Queue[T], and Str)." +
                    builtin_methods::collectionUseHint(iterableType.name), "CAT0101");
        }
        if (supportedSetScan || supportedMapScan) {
            // Scanning reads keys through Hash/Equal storage, so
            // the key gate applies here as at construction.
            validateCollectionKeyType(
                iterableType.params.front(), scan->iterable.get(),
                supportedMapScan ? "a Map key" : "a Set element");
        }
        ResolvedType itemType = makeUnknownType();
        if (iterableType.name == "Str") {
            itemType = makePlainType("UInt8");
        } else if (supportedMapScan) {
            // Each entry binds as `ref (K, V)`: `entry.0` is
            // `ref K` and `entry.1` is `ref V`, borrowed from
            // the map for the whole scan body.
            itemType.name = "Tuple";
            itemType.params = iterableType.params;
            itemType = asViewType(itemType, "ref");
        } else if (supportedIterable && !iterableType.params.empty()) {
            itemType = iterableType.params.front();
            // Scanning borrows each element, like indexing: an
            // owned element binds as `ref T`, never as a moved-out
            // copy that would drop twice. Plain Vec/Array/Span
            // elements keep binding by value, as before; Set and
            // Queue items are always `ref T` (ratified design decision, 2026-12-24),
            // plain elements included, so the scan never copies
            // an element out of its storage.
            // A plain (non-capturing) closure literal
            // carries Plain category, and an aggregate
            // of only plain closures (`vec[(|| 7, 1)]`,
            // `vec[|| 7]`) inherits it, but the element
            // type still has drop glue: binding it by
            // value would copy the fat pointer and
            // drop the environment twice. The backend
            // admission owned-drop test already reads
            // the type, not the category, so the scan
            // binding mirrors it for Fn/Anchor-deep
            // elements (integrasi53 residual).
            const std::function<bool(const ResolvedType&)>
                dropDeep = [&](const ResolvedType& type) {
                    if (type.name == "Fn" ||
                        type.name == "Anchor") {
                        return true;
                    }
                    return std::any_of(
                        type.params.begin(),
                        type.params.end(), dropDeep);
                };
            if (((itemType.isOwned() ||
                  dropDeep(itemType)) &&
                 (iterableType.name == "Array" || iterableType.name == "Vec" ||
                  iterableType.name == "Span")) ||
                supportedSetScan || supportedQueueScan) {
                itemType = asViewType(itemType, "ref");
            }
        }
        analysisResult.scanItemTypes[scan] = itemType;

        const FnCategoryState entryCategories = snapshotFnCategories();
        enterSemanticScope();
        ++loopDepth;
        scan->itemBindingKey = "$scan.binding." + std::to_string(nextScanBindingIdentity++);
        // A scan item borrows from the iterable, so
        // returning it forwards the iterable's sources.
        defineVariable(scan->itemName, itemType, false, "Duplicate scan variable: " + scan->itemName, spanOr(scan->itemSpan, scan->span),
                       typeMayCarryFnProvenance(itemType)
                           ? resolveViewSources(scan->iterable.get())
                           : std::nullopt,
                       nullptr,
                       nullptr,
                       BindingOrigin::Scan);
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
                reportError(scan, "An indexed scan is supported only over supported Range values or a fixed Array[T, N].", "CAT0112");
            }
            defineVariable(
                scan->indexName,
                indexType,
                false,
                "Duplicate scan variable: " + scan->indexName,
                spanOr(scan->indexSpan, scan->span),
                std::nullopt,
                nullptr,
                nullptr,
                BindingOrigin::Scan);
            if (auto* currentScope = scopes.currentScope()) {
                if (const auto indexSymbol = currentScope->lookupLocal(scan->indexName)) {
                    indexSymbol->backendBindingKey = scan->indexBindingKey;
                }
            }
        }
        ++conditionalDepth;
        analyzeBlock(scan->body.get());
        --conditionalDepth;
        --loopDepth;
        const FnCategoryState bodyEnd = snapshotFnCategories();
        exitSemanticScope();
        joinFnCategories(entryCategories, {bodyEnd}, true);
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
        const ResolvedType valueType =
            analyzePickScrutinee(pick->value.get(), pick->branches);
        if (pick->branches.empty()) {
            reportError(
                pick,
                "A `pick` needs at least one branch. Hint: add a branch for each "
                "case, or the '_' catch-all branch to handle every value.", "CAT0108");
        }
        if (valueType.isOpaqueExternal()) {
            reportError(pick->value.get(), opaqueExternalValueUseMessage(valueType, "pick value"), "CAT0115");
        }
        if (valueType.name == "Tuple" && valueType.isOwned() &&
            !dynamic_cast<IdentExpr*>(pick->value.get())) {
            reportError(pick->value.get(), "Pick over a temporary owned tuple is unsupported; bind it to a local first.", "CAT0108");
        }
        ++conditionalDepth;
        analyzePickBranches(pick->branches, pick->value.get(), pick->span, valueType, nullptr, false);
        --conditionalDepth;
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
            reportError(stmt, "'stop' is only valid inside loops.", "CAT0112");
        }
        return;
    }

    if (dynamic_cast<SkipStmt*>(stmt)) {
        if (loopDepth == 0) {
            reportError(stmt, "'skip' is only valid inside loops.", "CAT0112");
        }
        return;
    }
}

} // namespace claw::frontend
