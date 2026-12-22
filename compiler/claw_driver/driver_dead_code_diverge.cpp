#include "claw_driver/driver_dead_code_diverge.h"

namespace claw::driver::driver_detail {

using namespace claw::frontend;

std::optional<bool> literalBool(const Expr* expr) {
    if (const auto* literal = dynamic_cast<const BoolExpr*>(expr)) {
        return literal->value;
    }
    if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
        if (unary->op == "not") {
            if (const auto inner = literalBool(unary->operand.get())) {
                return !*inner;
            }
        }
    }
    return std::nullopt;
}

bool blockDiverges(const BlockStmt* block);
bool stmtDiverges(const Stmt* stmt);
bool exprDiverges(const Expr* expr);

// True when a `stop` inside `stmt` would leave the loop whose body
// is being examined (stops inside nested loops/scans target those).
bool containsTargetedStop(const Stmt* stmt);
bool containsTargetedStopInExpr(const Expr* expr);
bool containsTargetedStopInBlock(const BlockStmt* block) {
    if (!block) return false;
    for (const auto& stmt : block->statements) {
        if (containsTargetedStop(stmt.get())) return true;
    }
    return false;
}
bool containsTargetedStopInExpr(const Expr* expr) {
    if (!expr) return false;
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        return containsTargetedStopInExpr(ifExpr->condition.get()) ||
               containsTargetedStopInBlock(ifExpr->thenBlock.get()) ||
               containsTargetedStopInBlock(ifExpr->elseBlock.get());
    }
    if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
        if (containsTargetedStopInExpr(pick->value.get())) return true;
        for (const auto& branch : pick->branches) {
            if (containsTargetedStopInBlock(branch.body.get())) return true;
        }
        return false;
    }
    if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        return containsTargetedStopInExpr(binary->left.get()) ||
               containsTargetedStopInExpr(binary->right.get());
    }
    if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
        return containsTargetedStopInExpr(unary->operand.get());
    }
    if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
        if (containsTargetedStopInExpr(call->callee.get())) return true;
        for (const auto& arg : call->args) {
            if (containsTargetedStopInExpr(arg.get())) return true;
        }
        return false;
    }
    if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return containsTargetedStopInExpr(member->object.get());
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return containsTargetedStopInExpr(index->object.get()) ||
               containsTargetedStopInExpr(index->index.get());
    }
    if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return containsTargetedStopInExpr(borrow->target.get());
    }
    if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        for (const auto& element : tuple->elements) {
            if (containsTargetedStopInExpr(element.get())) return true;
        }
    }
    if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        for (const auto& element : array->elements) {
            if (containsTargetedStopInExpr(element.get())) return true;
        }
    }
    if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
        for (const auto& field : shape->fields) {
            if (containsTargetedStopInExpr(field.value.get())) return true;
        }
    }
    return false;
}
bool containsTargetedStop(const Stmt* stmt) {
    if (!stmt) return false;
    if (dynamic_cast<const StopStmt*>(stmt)) return true;
    if (const auto* block = dynamic_cast<const BlockStmt*>(stmt)) {
        return containsTargetedStopInBlock(block);
    }
    if (const auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
        return containsTargetedStopInExpr(ifStmt->condition.get()) ||
               containsTargetedStopInBlock(ifStmt->thenBlock.get()) ||
               containsTargetedStopInBlock(ifStmt->elseBlock.get());
    }
    if (const auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
        if (containsTargetedStopInExpr(pick->value.get())) return true;
        for (const auto& branch : pick->branches) {
            if (containsTargetedStopInBlock(branch.body.get())) return true;
        }
        return false;
    }
    if (const auto* tryStmt = dynamic_cast<const TryStmt*>(stmt)) {
        return containsTargetedStopInExpr(tryStmt->expr.get()) ||
               containsTargetedStopInBlock(tryStmt->failBlock.get());
    }
    if (const auto* scope = dynamic_cast<const ScopeStmt*>(stmt)) {
        return containsTargetedStopInBlock(scope->body.get());
    }
    if (const auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
        return containsTargetedStopInBlock(raw->body.get());
    }
    // Nested loop/scan bodies own their stops; other statements can
    // only hide a stop inside an if/pick expression.
    if (const auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
        return containsTargetedStopInExpr(exprStmt->expr.get());
    }
    if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt)) {
        return containsTargetedStopInExpr(binding->value.get());
    }
    if (const auto* assign = dynamic_cast<const AssignStmt*>(stmt)) {
        return containsTargetedStopInExpr(assign->value.get());
    }
    if (const auto* ret = dynamic_cast<const ReturnStmt*>(stmt)) {
        return containsTargetedStopInExpr(ret->value.get());
    }
    return false;
}

bool pickDiverges(const std::vector<PickBranch>& branches) {
    // Only a '_' catch-all proves coverage without type information;
    // a bare binding pattern may still be a choice variant tag here
    // (semantic analysis rewrites it later), so it proves nothing.
    bool hasCatchAll = false;
    for (const auto& branch : branches) {
        if (branch.pattern && branch.pattern->kind == PickPatternKind::Wildcard) {
            hasCatchAll = true;
        }
        if (!blockDiverges(branch.body.get())) return false;
    }
    return hasCatchAll && !branches.empty();
}

bool exprDiverges(const Expr* expr) {
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        if (const auto condition = literalBool(ifExpr->condition.get())) {
            return blockDiverges(*condition ? ifExpr->thenBlock.get()
                                            : ifExpr->elseBlock.get());
        }
        return ifExpr->elseBlock && blockDiverges(ifExpr->thenBlock.get()) &&
               blockDiverges(ifExpr->elseBlock.get());
    }
    if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
        return pickDiverges(pick->branches);
    }
    return false;
}

bool stmtDiverges(const Stmt* stmt) {
    if (!stmt) return false;
    if (dynamic_cast<const ReturnStmt*>(stmt) ||
        dynamic_cast<const StopStmt*>(stmt) ||
        dynamic_cast<const SkipStmt*>(stmt)) {
        return true;
    }
    if (const auto* block = dynamic_cast<const BlockStmt*>(stmt)) {
        return blockDiverges(block);
    }
    if (const auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
        if (const auto condition = literalBool(ifStmt->condition.get())) {
            return blockDiverges(*condition ? ifStmt->thenBlock.get()
                                            : ifStmt->elseBlock.get());
        }
        return ifStmt->elseBlock && blockDiverges(ifStmt->thenBlock.get()) &&
               blockDiverges(ifStmt->elseBlock.get());
    }
    if (const auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
        return pickDiverges(pick->branches);
    }
    if (const auto* loop = dynamic_cast<const LoopStmt*>(stmt)) {
        const bool endless = !loop->condition ||
            literalBool(loop->condition.get()) == std::optional<bool>(true);
        return endless && !containsTargetedStopInBlock(loop->body.get());
    }
    if (const auto* scope = dynamic_cast<const ScopeStmt*>(stmt)) {
        return blockDiverges(scope->body.get());
    }
    if (const auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
        return exprDiverges(exprStmt->expr.get());
    }
    if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt)) {
        return exprDiverges(binding->value.get());
    }
    if (const auto* assign = dynamic_cast<const AssignStmt*>(stmt)) {
        return exprDiverges(assign->value.get());
    }
    return false;
}

bool blockDiverges(const BlockStmt* block) {
    if (!block) return false;
    for (const auto& stmt : block->statements) {
        if (stmtDiverges(stmt.get())) return true;
    }
    return false;
}

} // namespace claw::driver::driver_detail
