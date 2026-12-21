#include "claw_ir/mir/mir_internal.h"

#include <algorithm>

namespace claw::frontend {

using namespace mir_detail;

namespace mir_detail {

bool blockDefinitelyTerminatesImpl(const MirEmitter& emitter, const BlockStmt* block) {
    if (!block) {
        return false;
    }

    for (const auto& stmt : block->statements) {
        if (emitter.stmtDefinitelyTerminates(stmt.get())) {
            return true;
        }
    }
    return false;
}

bool stmtDefinitelyTerminatesImpl(const MirEmitter& emitter, const Stmt* stmt) {
    if (dynamic_cast<const ReturnStmt*>(stmt) || dynamic_cast<const StopStmt*>(stmt) || dynamic_cast<const SkipStmt*>(stmt)) {
        return true;
    }

    if (const auto* binding = dynamic_cast<const BindingStmt*>(stmt)) {
        return binding->value && emitter.exprDefinitelyTerminates(binding->value.get());
    }

    if (const auto* assignment = dynamic_cast<const AssignStmt*>(stmt)) {
        return assignment->value && emitter.exprDefinitelyTerminates(assignment->value.get());
    }

    if (auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
        if (auto* ifExpr = dynamic_cast<const IfExpr*>(exprStmt->expr.get())) {
            return ifExpr->elseBlock && emitter.blockDefinitelyTerminates(ifExpr->thenBlock.get()) &&
                   emitter.blockDefinitelyTerminates(ifExpr->elseBlock.get());
        }
        if (auto* pickExpr = dynamic_cast<const PickExpr*>(exprStmt->expr.get())) {
            return !pickExpr->branches.empty() && std::all_of(
                pickExpr->branches.begin(),
                pickExpr->branches.end(),
                [&](const PickBranch& branch) { return emitter.blockDefinitelyTerminates(branch.body.get()); });
        }
        return emitter.exprDefinitelyTerminates(exprStmt->expr.get());
    }

    if (auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
        return ifStmt->elseBlock && emitter.blockDefinitelyTerminates(ifStmt->thenBlock.get()) &&
               emitter.blockDefinitelyTerminates(ifStmt->elseBlock.get());
    }

    if (auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
        if (pick->branches.empty()) {
            return false;
        }
        for (const auto& branch : pick->branches) {
            if (!emitter.blockDefinitelyTerminates(branch.body.get())) {
                return false;
            }
        }
        return true;
    }

    if (auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
        return emitter.blockDefinitelyTerminates(raw->body.get());
    }

    if (auto* scopeStmt = dynamic_cast<const ScopeStmt*>(stmt)) {
        return emitter.blockDefinitelyTerminates(scopeStmt->body.get());
    }

    return false;
}

} // namespace mir_detail

} // namespace claw::frontend
