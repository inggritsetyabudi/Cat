#include "ir/mir/oir_internal.h"

namespace claw::frontend {

using namespace oir_detail;

namespace oir_detail {

std::optional<size_t> lowerStmt(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const Stmt* stmt,
    FunctionLoweringContext& context,
    size_t currentBlockIndex,
    const OirEmitter& emitter) {
    if (auto* bind = dynamic_cast<const BindingStmt*>(stmt)) {
        if (bind->tuplePattern) {
            if (!bind->value) {
                return currentBlockIndex;
            }
            const auto* tupleType = sema.lookupExprType(bind->value.get());
            OirValue tupleValue = lowerExpr(sema, bind->value.get(), context, currentBlockIndex);
            if (tupleValue.terminates) {
                return std::nullopt;
            }
            if (tupleType) {
                lowerTupleBindingPattern(bind->tuplePattern.get(), tupleValue, *tupleType, context, currentBlockIndex);
            }
            return currentBlockIndex;
        }

        const auto bindingIt = sema.result().bindingTypes.find(bind);
        const std::string type = bindingIt != sema.result().bindingTypes.end()
            ? bindingIt->second.describe()
            : std::string("<unknown>");
        std::optional<OirValue> init;
        if (bind->value) {
            init = lowerExpr(sema, bind->value.get(), context, currentBlockIndex);
            if (init->terminates) {
                return std::nullopt;
            }
        }
        appendInst(context, currentBlockIndex, OirBindingInst{
            bind->isMutable, bind->name, type, init, bind->backendBindingKey});
        return currentBlockIndex;
    }

    if (auto* assign = dynamic_cast<const AssignStmt*>(stmt)) {
        OirValue value;
        std::optional<OirValue> compoundMemberObject;
        std::optional<OirValue> indexedObject;
        std::optional<OirValue> indexedIndex;
        if (assign->op == "=") {
            if (auto* index = dynamic_cast<const IndexExpr*>(assign->target.get())) {
                indexedObject = lowerExpr(sema, index->object.get(), context, currentBlockIndex);
                if (indexedObject->terminates) {
                    return std::nullopt;
                }
                indexedIndex = lowerExpr(sema, index->index.get(), context, currentBlockIndex);
                if (indexedIndex->terminates) {
                    return std::nullopt;
                }
            }
            value = lowerExpr(sema, assign->value.get(), context, currentBlockIndex);
            if (value.terminates) {
                return std::nullopt;
            }
        } else {
            const std::string binaryOperator = assign->op.substr(0, assign->op.size() - 1);
            OirValue oldValue;
            if (auto* ident = dynamic_cast<const IdentExpr*>(assign->target.get())) {
                oldValue = OirValue{
                    ident->name,
                    exprType(sema, assign->target.get()),
                    false,
                    false,
                    ident->backendBindingKey};
            } else if (auto* member = dynamic_cast<const MemberExpr*>(assign->target.get())) {
                compoundMemberObject = lowerExpr(sema, member->object.get(), context, currentBlockIndex);
                if (compoundMemberObject->terminates) {
                    return std::nullopt;
                }
                const std::string oldResult = context.tempName();
                appendInst(context, currentBlockIndex, OirFieldInst{
                    oldResult, *compoundMemberObject, member->member, exprType(sema, assign->target.get())});
                oldValue = OirValue{oldResult, exprType(sema, assign->target.get()), false};
            } else if (auto* index = dynamic_cast<const IndexExpr*>(assign->target.get())) {
                indexedObject = lowerExpr(sema, index->object.get(), context, currentBlockIndex);
                if (indexedObject->terminates) {
                    return std::nullopt;
                }
                indexedIndex = lowerExpr(sema, index->index.get(), context, currentBlockIndex);
                if (indexedIndex->terminates) {
                    return std::nullopt;
                }
                const std::string oldResult = context.tempName();
                appendInst(context, currentBlockIndex, OirIndexInst{
                    oldResult, *indexedObject, *indexedIndex, exprType(sema, assign->target.get())});
                oldValue = OirValue{oldResult, exprType(sema, assign->target.get()), false};
            } else {
                oldValue = OirValue{"<unsupported>", exprType(sema, assign->target.get()), false};
            }

            const OirValue right = lowerExpr(sema, assign->value.get(), context, currentBlockIndex);
            if (right.terminates) {
                return std::nullopt;
            }
            const std::string result = context.tempName();
            const std::string type = exprType(sema, assign->target.get());
            appendInst(context, currentBlockIndex, OirBinaryInst{result, binaryOpName(binaryOperator), oldValue, right, type});
            value = OirValue{result, type, false};
        }
        appendDropInsts(context, currentBlockIndex, dropsBeforeStmt(ownership, stmt));
        if (auto* ident = dynamic_cast<const IdentExpr*>(assign->target.get())) {
            // Assigning to a `ref mut` view writes through the borrow;
            // the view binding itself is never rebound (sema rejects
            // `a = ref mut y`), so mark the store explicitly instead of
            // letting backends guess from store order.
            const std::string targetType = exprType(sema, assign->target.get());
            const bool throughBorrow = targetType.rfind("ref mut ", 0) == 0;
            appendInst(context, currentBlockIndex, OirStoreInst{
                ident->name, value, ident->backendBindingKey, throughBorrow});
            return currentBlockIndex;
        }
        if (auto* member = dynamic_cast<const MemberExpr*>(assign->target.get())) {
            const OirValue object = compoundMemberObject.has_value()
                ? *compoundMemberObject
                : lowerExpr(sema, member->object.get(), context, currentBlockIndex);
            appendInst(context, currentBlockIndex, OirStoreFieldInst{object, member->member, value});
            return currentBlockIndex;
        }
        if (dynamic_cast<const IndexExpr*>(assign->target.get())) {
            appendInst(context, currentBlockIndex, OirStoreIndexInst{*indexedObject, *indexedIndex, value});
            return currentBlockIndex;
        }
        appendInst(context, currentBlockIndex, OirStoreInst{"<unsupported>", value});
        return currentBlockIndex;
    }

    if (auto* returnStmt = dynamic_cast<const ReturnStmt*>(stmt)) {
        const OirValue value = returnStmt->value
            ? lowerExpr(sema, returnStmt->value.get(), context, currentBlockIndex)
            : OirValue{"unit", "Unit", true};
        if (value.terminates) {
            return std::nullopt;
        }
        const auto* returnType = returnStmt->value ? sema.lookupExprType(returnStmt->value.get()) : nullptr;
        if (returnType && returnType->name == "Never") {
            return std::nullopt;
        }
        appendDropInsts(context, currentBlockIndex, dropsBeforeStmt(ownership, stmt));
        appendInst(context, currentBlockIndex, OirReturnInst{value});
        return std::nullopt;
    }

    if (auto* exprStmt = dynamic_cast<const ExprStmt*>(stmt)) {
        const OirValue value = lowerExpr(sema, exprStmt->expr.get(), context, currentBlockIndex);
        if (value.terminates) {
            return std::nullopt;
        }
        const auto* exprType = exprStmt->expr ? sema.lookupExprType(exprStmt->expr.get()) : nullptr;
        if (exprType && exprType->name == "Never") {
            return std::nullopt;
        }
        if (!value.isUnit) {
            appendInst(context, currentBlockIndex, OirDiscardInst{value});
            appendTemporaryDrops(context, currentBlockIndex, value.borrowedOwners);
            if (exprType && exprType->isOwned() && exprType->name == "Anchor" &&
                !sema.isPlaceExpression(exprStmt->expr.get())) {
                appendInst(context, currentBlockIndex, OirDropInst{value.text, exprType->describe()});
            }
        }
        return currentBlockIndex;
    }

    if (auto* ifStmt = dynamic_cast<const IfStmt*>(stmt)) {
        const OirValue condition = lowerExpr(sema, ifStmt->condition.get(), context, currentBlockIndex);
        if (condition.terminates) {
            return std::nullopt;
        }
        const std::string thenLabel = context.blockName("if_then");
        if (ifStmt->elseBlock) {
            const std::string elseLabel = context.blockName("if_else");
            const bool thenTerminates = emitter.blockDefinitelyTerminates(ifStmt->thenBlock.get());
            const bool elseTerminates = emitter.blockDefinitelyTerminates(ifStmt->elseBlock.get());
            const bool needsJoin = !thenTerminates || !elseTerminates;
            const std::string joinLabel = needsJoin ? context.blockName("if_join") : std::string{};
            appendInst(context, currentBlockIndex, OirBranchInst{condition, thenLabel, elseLabel});
            lowerBlock(sema, ownership, ifStmt->thenBlock.get(), thenLabel, context, needsJoin ? joinLabel : std::string{}, emitter);
            lowerBlock(sema, ownership, ifStmt->elseBlock.get(), elseLabel, context, needsJoin ? joinLabel : std::string{}, emitter);
            if (!needsJoin) {
                return std::nullopt;
            }
            return context.addBlock(joinLabel);
        }

        const std::string joinLabel = context.blockName("if_join");
        appendInst(context, currentBlockIndex, OirBranchInst{condition, thenLabel, joinLabel});
        lowerBlock(sema, ownership, ifStmt->thenBlock.get(), thenLabel, context, joinLabel, emitter);
        return context.addBlock(joinLabel);
    }

    if (auto* loop = dynamic_cast<const LoopStmt*>(stmt)) {
        const std::string headerLabel = context.blockName("loop_header");
        const std::string bodyLabel = context.blockName("loop_body");
        const std::string exitLabel = context.blockName("loop_exit");
        appendInst(context, currentBlockIndex, OirGotoInst{headerLabel});
        size_t headerIndex = context.addBlock(headerLabel);
        if (loop->condition) {
            const OirValue condition = lowerExpr(sema, loop->condition.get(), context, headerIndex);
            if (condition.terminates) {
                return std::nullopt;
            }
            appendInst(context, headerIndex, OirBranchInst{condition, bodyLabel, exitLabel});
        } else {
            appendInst(context, headerIndex, OirGotoInst{bodyLabel});
        }
        context.loopStack.push_back(LoopTargets{headerLabel, exitLabel});
        lowerBlock(sema, ownership, loop->body.get(), bodyLabel, context, headerLabel, emitter);
        context.loopStack.pop_back();
        return context.addBlock(exitLabel);
    }

    if (auto* scan = dynamic_cast<const ScanStmt*>(stmt)) {
        const OirValue iterable = lowerExpr(sema, scan->iterable.get(), context, currentBlockIndex);
        if (iterable.terminates) {
            return std::nullopt;
        }
        const auto itemTypeIt = sema.result().scanItemTypes.find(scan);
        const std::string itemType = itemTypeIt != sema.result().scanItemTypes.end()
            ? itemTypeIt->second.describe()
            : std::string("<unknown>");
        const std::string headerLabel = context.blockName("scan_header");
        const std::string bodyLabel = context.blockName("scan_body");
        const std::string exitLabel = context.blockName("scan_exit");
        // Every scan resets its iterator state on entry, so a scan inside
        // a loop or nested scan re-runs from the first item each time it
        // is reached instead of only on the first pass.
        appendInst(
            context,
            currentBlockIndex,
            OirScanInitInst{
                headerLabel + "::" + scan->itemName,
                scan->itemName,
                scan->indexName,
                itemType,
                iterable,
                scan->itemBindingKey,
                scan->indexBindingKey});
        appendInst(context, currentBlockIndex, OirGotoInst{headerLabel});
        const size_t headerIndex = context.addBlock(headerLabel);
        appendInst(
            context,
            headerIndex,
            OirScanInst{
                scan->itemName,
                scan->indexName,
                itemType,
                iterable,
                bodyLabel,
                exitLabel,
                scan->itemBindingKey,
                scan->indexBindingKey});
        context.loopStack.push_back(LoopTargets{headerLabel, exitLabel});
        lowerBlock(sema, ownership, scan->body.get(), bodyLabel, context, headerLabel, emitter);
        context.loopStack.pop_back();
        return context.addBlock(exitLabel);
    }

    if (auto* scope = dynamic_cast<const ScopeStmt*>(stmt)) {
        const std::string scopeLabel = context.blockName("scope_" + scope->name);
        const std::string contLabel = context.blockName("scope_cont");
        appendInst(context, currentBlockIndex, OirGotoInst{scopeLabel});
        lowerBlock(sema, ownership, scope->body.get(), scopeLabel, context, contLabel, emitter);
        return context.addBlock(contLabel);
    }

    if (auto* pick = dynamic_cast<const PickStmt*>(stmt)) {
        const OirValue value = lowerExpr(sema, pick->value.get(), context, currentBlockIndex);
        if (value.terminates) {
            return std::nullopt;
        }
        const auto* pickedType = sema.lookupExprType(pick->value.get());
        // A single irrefutable branch (binding branch rewritten by sema
        // to `_` + `val y = x`, or a lone wildcard) always runs: lower
        // it as a plain block, never as a switch over a non-choice.
        if (pick->branches.size() == 1 && pick->branches.front().tag == "_" &&
            !pick->branches.front().tuplePattern) {
            const auto& branch = pick->branches.front();
            const bool needsJoin = !emitter.blockDefinitelyTerminates(branch.body.get());
            const std::string branchLabel = context.blockName("pick_irrefutable");
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            appendInst(context, currentBlockIndex, OirGotoInst{branchLabel});
            lowerBlock(
                sema,
                ownership,
                branch.body.get(),
                branchLabel,
                context,
                needsJoin ? joinLabel : std::string{},
                emitter);
            if (!needsJoin) {
                return std::nullopt;
            }
            return context.addBlock(joinLabel);
        }
        if (pickedType && pickedType->name == "Tuple") {
            if (pick->branches.empty()) {
                return std::nullopt;
            }
            const auto& branch = pick->branches.front();
            if (branch.tuplePattern) {
                lowerTuplePickPattern(branch.tuplePattern.get(), value, *pickedType, context, currentBlockIndex);
            }

            const bool needsJoin = !emitter.blockDefinitelyTerminates(branch.body.get());
            const std::string branchLabel = context.blockName("pick_tuple");
            const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
            appendInst(context, currentBlockIndex, OirGotoInst{branchLabel});
            lowerBlock(
                sema,
                ownership,
                branch.body.get(),
                branchLabel,
                context,
                needsJoin ? joinLabel : std::string{},
                emitter);
            if (!needsJoin) {
                return std::nullopt;
            }
            return context.addBlock(joinLabel);
        }

        const bool needsJoin = [&]() {
            for (const auto& branch : pick->branches) {
                if (!emitter.blockDefinitelyTerminates(branch.body.get())) {
                    return true;
                }
            }
            return false;
        }();
        const std::string joinLabel = needsJoin ? context.blockName("pick_join") : std::string{};
        std::vector<OirPickCase> cases;
        cases.reserve(pick->branches.size());
        for (const auto& branch : pick->branches) {
            cases.push_back(OirPickCase{branch.tag, branch.bindings, context.blockName("pick_" + branch.tag), branch.bindingKeys});
        }
        appendInst(context, currentBlockIndex, OirPickInst{value, cases});
        for (size_t i = 0; i < pick->branches.size(); ++i) {
            lowerBlock(
                sema,
                ownership,
                pick->branches[i].body.get(),
                cases[i].targetLabel,
                context,
                needsJoin ? joinLabel : std::string{},
                emitter);
        }
        if (!needsJoin) {
            return std::nullopt;
        }
        return context.addBlock(joinLabel);
    }

    if (auto* tryStmt = dynamic_cast<const TryStmt*>(stmt)) {
        const OirValue value = lowerExpr(sema, tryStmt->expr.get(), context, currentBlockIndex);
        if (value.terminates) {
            return std::nullopt;
        }
        if (tryStmt->autoPropagate) {
            // Use the ordinary failure CFG so the implicit return performs the
            // same ownership cleanup as an explicit `else error { return Fail(error) }`.
            const std::string failLabel = context.blockName("try_fail");
            const std::string failName = context.tempName();
            appendInst(context, currentBlockIndex, OirTryInst{
                value, tryStmt->name, failName, failLabel, false, tryStmt->backendBindingKey, {}});
            const size_t failIndex = context.addBlock(failLabel);
            const auto* outcomeType = sema.lookupExprType(tryStmt->expr.get());
            const std::string failType = outcomeType->params[1].describe();
            const std::string result = context.tempName();
            appendInst(context, failIndex, OirChoiceMakeInst{
                result, context.function.returnType, "Fail", {OirValue{failName, failType, false}}});
            appendDropInsts(context, failIndex, dropsBeforeStmt(ownership, stmt));
            appendInst(context, failIndex, OirReturnInst{OirValue{result, context.function.returnType, false}});
            return currentBlockIndex;
        }

        const std::string failLabel = context.blockName("try_fail");
        appendInst(context, currentBlockIndex, OirTryInst{
            value, tryStmt->name, tryStmt->failName, failLabel, false, tryStmt->backendBindingKey, tryStmt->failBindingKey});
        lowerBlock(sema, ownership, tryStmt->failBlock.get(), failLabel, context, {}, emitter);
        return currentBlockIndex;
    }

    if (auto* raw = dynamic_cast<const RawStmt*>(stmt)) {
        const std::string rawLabel = context.blockName("raw");
        const std::string contLabel = context.blockName("raw_cont");
        const std::string rawRegion = context.rawRegionName();
        appendInst(context, currentBlockIndex, OirGotoInst{rawLabel});
        context.rawRegionStack.push_back(rawRegion);
        lowerBlock(sema, ownership, raw->body.get(), rawLabel, context, contLabel, emitter);
        context.rawRegionStack.pop_back();
        return context.addBlock(contLabel);
    }

    if (dynamic_cast<const StopStmt*>(stmt)) {
        appendDropInsts(context, currentBlockIndex, dropsBeforeStmt(ownership, stmt));
        const auto* loop = context.currentLoop();
        appendInst(context, currentBlockIndex, OirStopInst{loop ? loop->breakLabel : std::string{}});
        return std::nullopt;
    }

    if (dynamic_cast<const SkipStmt*>(stmt)) {
        appendDropInsts(context, currentBlockIndex, dropsBeforeStmt(ownership, stmt));
        const auto* loop = context.currentLoop();
        appendInst(context, currentBlockIndex, OirSkipInst{loop ? loop->continueLabel : std::string{}});
        return std::nullopt;
    }

    return currentBlockIndex;
}

} // namespace oir_detail

} // namespace claw::frontend
