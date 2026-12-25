#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstddef>
#include <unordered_set>

namespace claw::frontend {

using namespace sema_detail;

namespace {

Expr* blockTailExpr(BlockStmt* block) {
    if (!block || block->statements.empty()) {
        return nullptr;
    }
    auto* tail = dynamic_cast<ExprStmt*>(block->statements.back().get());
    return tail ? tail->expr.get() : nullptr;
}

} // namespace

ResolvedType SemanticAnalyzer::analyzeIfExpr(IfExpr* ifExpr, const ResolvedType* expectedType, bool valueRequired) {
    ResolvedType type = makeUnknownType();
    const ResolvedType conditionType = analyzeConditionExpr(ifExpr->condition.get());
    if (conditionType.isOpaqueExternal()) {
        reportError(ifExpr->condition.get(), opaqueExternalValueUseMessage(conditionType, "'if' condition"), "CAT0115");
    } else if (!isConditionLike(conditionType)) {
        reportError(ifExpr->condition.get(), "'if' condition must be Bool, got " + conditionType.describeDiagnostic() + ". Hint: write a comparison such as `x > 0`, or use a Bool value directly; Cat does not treat numbers or text as conditions.", "CAT0101");
    }

    if (!ifExpr->elseBlock && valueRequired) {
        reportError(ifExpr, "'if' as a value requires an 'else' branch.", "CAT0112");
    }

    std::vector<ResolvedType> branchTypes;
    ++conditionalDepth;
    const FnCategoryState entryCategories = snapshotFnCategories();
    std::vector<FnCategoryState> branchEnds;
    if (!valueRequired) {
        enterSemanticScope();
        analyzeBlock(ifExpr->thenBlock.get());
        if (!blockDefinitelyTerminates(ifExpr->thenBlock.get())) {
            branchEnds.push_back(snapshotFnCategories());
        }
        exitSemanticScope();
        if (ifExpr->elseBlock) {
            restoreFnCategories(entryCategories);
            enterSemanticScope();
            analyzeBlock(ifExpr->elseBlock.get());
            if (!blockDefinitelyTerminates(ifExpr->elseBlock.get())) {
                branchEnds.push_back(snapshotFnCategories());
            }
            exitSemanticScope();
        }
        joinFnCategories(
            entryCategories, branchEnds, !ifExpr->elseBlock);
        type = makePlainType("Unit");
    } else {
        // Without an expected type from outside, a branch tail
        // holding a bare case takes its expected type from the
        // sibling branch when that branch's type already
        // determines it (deferred, then resolved once below);
        // with an expected type the tails already receive it.
        std::vector<Expr*> deferredTails;
        if (!expectedType || expectedType->isUnknown()) {
            deferredTails.push_back(blockTailExpr(ifExpr->thenBlock.get()));
            if (ifExpr->elseBlock) {
                deferredTails.push_back(
                    blockTailExpr(ifExpr->elseBlock.get()));
            }
            for (size_t i = 0; i < deferredTails.size(); ++i) {
                if (deferredTails[i]) {
                    registerDeferredBareCase(deferredTails[i], i);
                }
            }
        }
        enterSemanticScope();
        branchTypes.push_back(analyzeBlockValue(ifExpr->thenBlock.get(), expectedType));
        if (branchTypes.back().name != "Never") {
            branchEnds.push_back(snapshotFnCategories());
        }
        exitSemanticScope();
        if (ifExpr->elseBlock) {
            restoreFnCategories(entryCategories);
            enterSemanticScope();
            branchTypes.push_back(analyzeBlockValue(ifExpr->elseBlock.get(), expectedType));
            if (branchTypes.back().name != "Never") {
                branchEnds.push_back(snapshotFnCategories());
            }
            exitSemanticScope();
        }
        // Join before deferred tails resolve: a deferred tail
        // carries its own branch's category state in its record
        // and restores it for its analysis, so the merged state
        // is what the continuation after the if expression
        // reads.
        joinFnCategories(
            entryCategories, branchEnds, !ifExpr->elseBlock);
        resolveDeferredBranchTails(deferredTails, branchTypes);
    }
    --conditionalDepth;
    if (valueRequired) {
        type = ifExpr->elseBlock
            ? unifyBranchTypes(ifExpr, branchTypes, expectedType, "if expression")
            : branchTypes.front();
        applyBlockTailType(ifExpr->thenBlock.get(), type);
        applyBlockTailType(ifExpr->elseBlock.get(), type);
        if (hasBorrowedStorageType(type) &&
            (blockTailReturnsBorrowFromOwnedTemporary(*this, ifExpr->thenBlock.get()) ||
             blockTailReturnsBorrowFromOwnedTemporary(*this, ifExpr->elseBlock.get()))) {
            reportError(
                ifExpr,
                "Borrowed view from a temporary owner cannot cross an `if` expression branch. Hint: keep the owner in a local variable before the branch, or use the view only inside each branch.", "CAT0114");
        }
    }
    return type;
}

ResolvedType SemanticAnalyzer::analyzePickExpr(PickExpr* pickExpr, const ResolvedType* expectedType, bool valueRequired) {
    // A bare-case scrutinee takes its expected choice type
    // from the branch patterns when they determine it.
    const ResolvedType pickedType =
        analyzePickScrutinee(pickExpr->value.get(), pickExpr->branches);
    if (pickExpr->branches.empty()) {
        reportError(
            pickExpr,
            "A `pick` needs at least one branch. Hint: add a branch for each "
            "case, or the '_' catch-all branch to handle every value.", "CAT0108");
    }
    if (pickedType.isOpaqueExternal()) {
        reportError(pickExpr->value.get(), opaqueExternalValueUseMessage(pickedType, "pick value"), "CAT0115");
    }
    if (pickedType.name == "Tuple" && pickedType.isOwned() &&
        !dynamic_cast<IdentExpr*>(pickExpr->value.get())) {
        reportError(pickExpr->value.get(), "Pick over a temporary owned tuple is unsupported; bind it to a local first.", "CAT0108");
    }

    // Same sibling rule as the value `if`: without an outside
    // expected type, a branch tail holding a bare case is
    // deferred and resolved against the sibling branch types.
    std::vector<Expr*> deferredTails;
    if (valueRequired && (!expectedType || expectedType->isUnknown())) {
        for (size_t i = 0; i < pickExpr->branches.size(); ++i) {
            deferredTails.push_back(
                blockTailExpr(pickExpr->branches[i].body.get()));
            if (deferredTails.back()) {
                registerDeferredBareCase(deferredTails.back(), i);
            }
        }
    }
    std::vector<ResolvedType> branchTypes = analyzePickBranches(
        pickExpr->branches, pickExpr->value.get(), pickExpr->span, pickedType, expectedType, valueRequired);
    if (valueRequired) {
        resolveDeferredBranchTails(deferredTails, branchTypes);
    }

    ResolvedType type = makePlainType("Unit");
    if (valueRequired) {
        type = unifyBranchTypes(pickExpr, branchTypes, expectedType, "pick expression");
        for (const auto& branch : pickExpr->branches) {
            applyBlockTailType(branch.body.get(), type);
        }
    }
    if (valueRequired && hasBorrowedStorageType(type) &&
        std::any_of(pickExpr->branches.begin(), pickExpr->branches.end(), [&](const PickBranch& branch) {
            return blockTailReturnsBorrowFromOwnedTemporary(*this, branch.body.get());
        })) {
        reportError(
            pickExpr,
            "Borrowed view from a temporary owner cannot cross a `pick` expression branch. Hint: keep the owner in a local variable before the `pick`, or use the view only within each branch.", "CAT0114");
    }
    return type;
}

} // namespace claw::frontend
