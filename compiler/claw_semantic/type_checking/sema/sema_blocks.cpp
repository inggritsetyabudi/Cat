#include "claw_semantic/type_checking/sema/sema_internal.h"
#include "claw_semantic/type_checking/numeric_literals.h"

#include "claw_frontend/ast/ast.h"

#include <cstddef>

namespace claw::frontend {

using namespace numeric_literals;
using namespace sema_detail;

void SemanticAnalyzer::analyzeBlock(BlockStmt* block, bool tailIsDiscarded) {
    for (size_t i = 0; i < block->statements.size(); ++i) {
        Stmt* stmt = block->statements[i].get();
        analyzeStmt(stmt);
        if (i + 1 < block->statements.size()) {
            warnNonTailValueExpression(stmt);
        } else if (tailIsDiscarded) {
            // A statement block (if/pick/loop/scan/scope branch) throws
            // its tail value away, and no drop is scheduled for it:
            // an owned temporary there leaked. Reject it exactly like
            // a bare-statement discard instead of dropping silently.
            warnNonTailValueExpression(stmt, true);
        }
    }
}

ResolvedType SemanticAnalyzer::analyzeBlockValue(BlockStmt* block, const ResolvedType* expectedType) {
    if (!block) {
        return makePlainType("Unit");
    }

    for (size_t i = 0; i < block->statements.size(); ++i) {
        Stmt* stmt = block->statements[i].get();
        if (i + 1 == block->statements.size()) {
            if (auto* tail = dynamic_cast<ExprStmt*>(stmt)) {
                return tail->expr
                    ? analyzeExpr(tail->expr.get(), expectedType, false, true)
                    : makePlainType("Unit");
            }
        }

        analyzeStmt(stmt);
        warnNonTailValueExpression(stmt);
        if (stmtDefinitelyTerminates(stmt)) {
            return makePlainType("Never");
        }
    }

    return makePlainType("Unit");
}

void SemanticAnalyzer::validateInferredIntegerLiteral(const Expr* expr, const std::string& targetName) {
    const auto* integerExpr = dynamic_cast<const IntExpr*>(expr);
    if (!integerExpr) {
        return;
    }

    const auto literal = parseIntegerLiteralText(integerExpr->value);
    if (literal.valid && literal.suffix.empty() &&
        !integerLiteralFitsTarget(literal.magnitude, targetName, target)) {
        reportError(
            integerExpr,
            "Integer literal '" + displayIntegerMagnitude(literal) + "' does not fit target type " + targetName + "." +
                integerRangeHint(targetName), "CAT0107");
    }
}

ResolvedType SemanticAnalyzer::unifyBranchTypes(
    const AstNode* owner,
    const std::vector<ResolvedType>& branchTypes,
    const ResolvedType* expectedType,
    std::string_view construct) {
    bool hasValueBranch = false;
    ResolvedType commonType = makeUnknownType();

    const auto branchValue = [&](size_t index) -> const Expr* {
        const BlockStmt* block = nullptr;
        if (const auto* ifExpr = dynamic_cast<const IfExpr*>(owner)) {
            block = index == 0 ? ifExpr->thenBlock.get() : ifExpr->elseBlock.get();
        } else if (const auto* pickExpr = dynamic_cast<const PickExpr*>(owner)) {
            if (index < pickExpr->branches.size()) {
                block = pickExpr->branches[index].body.get();
            }
        }
        if (!block || block->statements.empty()) {
            return nullptr;
        }
        const auto* tail = dynamic_cast<const ExprStmt*>(block->statements.back().get());
        return tail ? tail->expr.get() : nullptr;
    };

    for (size_t branchIndex = 0; branchIndex < branchTypes.size(); ++branchIndex) {
        const auto& branchType = branchTypes[branchIndex];
        if (!expectedType && isIntegerLiteralType(branchType)) {
            validateInferredIntegerLiteral(branchValue(branchIndex), "Int32");
        }
        if (branchType.name == "Never") {
            continue;
        }
        if (branchType.isOpaqueExternal()) {
            return makeUnknownType();
        }

        if (expectedType) {
            const bool compatible = expectedType->isView()
                ? canBorrowAsView(branchType, *expectedType)
                : canAssignType(branchType, *expectedType) ||
                      canCopyOutPlain(branchType, *expectedType);
            if (!compatible) {
                const Expr* branchTail = branchValue(branchIndex);
                reportError(
                    branchTail ? static_cast<const AstNode*>(branchTail) : owner,
                    "Branch type mismatch in " + std::string(construct) + ": expected " +
                        expectedType->describeDiagnosticWithOrigin() + ", got " + branchType.describeDiagnosticWithOrigin() + "." +
                        mismatchHint(*expectedType, branchType,
                                     "change the type this " + std::string(construct) +
                                         " is checked against"), "CAT0101");
            }
            commonType = *expectedType;
            hasValueBranch = true;
            continue;
        }

        ResolvedType candidate = normalizeInferredLiteralType(branchType);
        if (!hasValueBranch || commonType.isUnknown()) {
            commonType = candidate;
            hasValueBranch = true;
            continue;
        }

        if (sameType(commonType, candidate)) {
            continue;
        }
        if (canAssignType(candidate, commonType)) {
            continue;
        }
        if (canAssignType(commonType, candidate)) {
            commonType = candidate;
            continue;
        }

        const Expr* branchTail = branchValue(branchIndex);
        reportError(
            branchTail ? static_cast<const AstNode*>(branchTail) : owner,
            "Incompatible branch types in " + std::string(construct) + ": " +
                commonType.describeDiagnostic() + " and " + candidate.describeDiagnostic() +
                ". Hint: every branch of a value " + std::string(construct) +
                " must produce the same type; make this branch `" +
                commonType.describeDiagnostic() + "`, or change the other branches to `" +
                candidate.describeDiagnostic() + "`.", "CAT0101");

        commonType = makeUnknownType();
    }

    if (hasValueBranch && !commonType.isUnknown()) {
        // The merged value may be any branch's literal: its Fn
        // category joins every branch (a mixed move/borrow if
        // expression is View and cannot be stored, in either
        // branch order; move/move stays Owned under an
        // annotation whose own category is Plain).
        for (const ResolvedType& branchType : branchTypes) {
            if (branchType.name != "Never") {
                joinFnCategoryTree(
                    commonType,
                    normalizeInferredLiteralType(branchType));
            }
        }
    }
    return hasValueBranch ? commonType : makePlainType("Never");
}

void SemanticAnalyzer::applyBlockTailType(BlockStmt* block, const ResolvedType& type) {
    if (!block || block->statements.empty() || type.name == "Never" || type.isUnknown()) {
        return;
    }
    auto* tail = dynamic_cast<ExprStmt*>(block->statements.back().get());
    if (!tail || !tail->expr) {
        return;
    }
    const auto* actualType = lookupExprType(tail->expr.get());
    if (actualType && (isNumericLiteralType(*actualType) || canAssignType(*actualType, type))) {
        // The tail keeps its own literal's Fn category: the
        // unified type carries the branch join for the merged
        // value, but this branch's tail is exactly the literal
        // it produced.
        ResolvedType stamped = type;
        copyFnCategories(stamped, *actualType);
        analysisResult.exprTypes[tail->expr.get()] = stamped;
    }
}

bool SemanticAnalyzer::preparePickBindingBranch(
    PickBranch& branch,
    Expr* scrutinee,
    const ResolvedType& pickedType) {
    if (!branch.pattern || branch.pattern->kind == PickPatternKind::Wildcard ||
        branch.pattern->kind == PickPatternKind::Tuple) {
        return false;
    }
    if (pickedType.isUnknown() || pickedType.isOpaqueExternal()) {
        return false;
    }
    if (lookupChoiceForType(pickedType) != nullptr) {
        // Choice scrutinee: the tag names a variant, handled by the
        // ordinary variant path (including unknown-variant errors).
        return false;
    }
    if (branch.pattern->kind == PickPatternKind::Variant) {
        reportError(
            branch.span,
            "Pick branch '" + branch.tag + "(...)' is a choice variant pattern, but the "
            "picked value has type " + pickedType.describeDiagnosticWithOrigin() +
                ", whose variants are not visible here. Hint: if it is a choice from "
                "another module, import that choice type by name first; otherwise bind "
                "the whole value with a lowercase name, "
                "for example `value { ... }`, or use the '_' catch-all.", "CAT0108");
        return true;
    }
    if (branch.tag == "true" || branch.tag == "false") {
        reportError(
            branch.span,
            "'" + branch.tag + "' is a Bool literal and cannot be used as a name. "
            "Choose a different binding name, for example 'is_" + branch.tag + "'.", "CAT0111");
        return true;
    }
    if (!startsWithLowercase(branch.tag)) {
        reportError(
            branch.span,
            "Pick branch '" + branch.tag + "' is a choice variant pattern, but the picked "
            "value has type " + pickedType.describeDiagnosticWithOrigin() +
                ", whose variants are not visible here. Hint: if it is a choice from "
                "another module, import that choice type by name first; otherwise bind "
                "the whole value with a lowercase name, "
                "for example `value { ... }`, or use the '_' catch-all.", "CAT0108");
        return true;
    }
    const auto* scrutineeIdent = dynamic_cast<const IdentExpr*>(scrutinee);
    if (!scrutineeIdent) {
        reportError(
            branch.span,
            "Binding pick branch '" + branch.tag +
                "' needs the picked value in a named variable so it can be moved or copied "
                "exactly once. Hint: bind the picked value to a local first, for example "
                "`val value = ...` then `pick value { " +
                branch.tag + " { ... } }`.", "CAT0108");
        return true;
    }
    if (!branch.body) {
        return true;
    }
    // Rewrite `pick x { y { body } }` to the catch-all branch with
    // `val y = x` first in the body: plain values copy, owned values
    // move, and every later pass (ownership, MIR, admission) sees the
    // ordinary binding it already knows how to handle.
    auto binding = std::make_unique<BindingStmt>();
    binding->span = branch.span;
    binding->isMutable = false;
    binding->name = branch.tag;
    auto source = std::make_unique<IdentExpr>();
    source->span = branch.span;
    source->name = scrutineeIdent->name;
    binding->value = std::move(source);
    branch.body->statements.insert(
        branch.body->statements.begin(), std::move(binding));
    branch.tag = "_";
    return true;
}

} // namespace claw::frontend
