#include "analysis/ownership/ownership_internal.h"

#include "analysis/sema.h"
#include "ast/ast.h"

#include <algorithm>

namespace claw::frontend {

using namespace ownership_detail;

void OwnershipChecker::checkStmt(Stmt* stmt) {
    if (!pathReachable) {
        return;
    }

    if (auto* bind = dynamic_cast<BindingStmt*>(stmt)) {
        if (bind->tuplePattern) {
            const ResolvedType tupleType = bind->value ? typeOfExpr(bind->value.get()) : makeUnknownType();
            const auto* identifierSource = bind->value ? dynamic_cast<IdentExpr*>(bind->value.get()) : nullptr;
            const bool projectedSource = bind->value &&
                (dynamic_cast<MemberExpr*>(bind->value.get()) || dynamic_cast<IndexExpr*>(bind->value.get()));
            if (tupleType.name == "Tuple" && tupleType.isOwned() && projectedSource) {
                reportError(
                    bind->value.get(),
                    "Cannot destructure an owned tuple projection; move the whole tuple into a local first.");
            }
            if (bind->value) {
                checkExpr(bind->value.get(), tupleType.name == "Tuple" && tupleType.isOwned() &&
                    !identifierSource && !projectedSource);
                if (!pathReachable) {
                    return;
                }
            }

            if (tupleType.name == "Tuple") {
                if (identifierSource) {
                    auto* source = identifierSource;
                    const auto sourceIt = varStates.find(source->name);
                    if (sourceIt != varStates.end() && isDefinitelyInitialized(sourceIt->second.storageState)) {
                        auto& sourceState = sourceIt->second;
                        if (hasActiveBorrow(sourceState)) {
                            if (const auto* borrow = firstActiveBorrow(sourceState)) {
                                const auto origin = borrowOrigin(*borrow);
                                if (origin.has_value() && origin->isValid()) {
                                    reportError(source->span, ownerMutationConflictMessage(source->name, *borrow, "move"),
                                        "move occurs here", {DiagnosticLabel{*origin, "borrow starts here", {}}});
                                } else {
                                    reportError(source, ownerMutationConflictMessage(source->name, *borrow, "move"));
                                }
                            } else {
                                reportError(source, "Cannot move value while it is borrowed -> " + source->name);
                            }

                        } else {
                            sourceState.storageState = StorageState::Moved;
                            sourceState.activeBorrows.clear();
                        }
                    }
                }
            }

            registerTuplePatternBindings(bind->tuplePattern.get(), tupleType);
            return;
        }

const auto bindingTypeIt = semantic->result().bindingTypes.find(bind);
        const ResolvedType bindingType = bindingTypeIt != semantic->result().bindingTypes.end()
            ? bindingTypeIt->second
            : makeUnknownType();

        if (bind->value) {
            const bool consumeInitializer = !bindingType.isView() && typeOfExpr(bind->value.get()).isOwned();
            checkExpr(bind->value.get(), consumeInitializer);
            if (!pathReachable) {
                return;
            }
        }

        TrackedVar state;
        state.type = bindingType;
        state.isMutableStorage = bind->isMutable;
        state.storageState = bind->value ? StorageState::Initialized : StorageState::Uninitialized;
        state.backendBindingKey = bind->backendBindingKey;
        state.isStaticBorrow = bind->value && isStaticBorrowExpr(bind->value.get());
        if (isBorrowCarrierType(bindingType) && bind->value) {
            if (const auto token = resolveBorrowToken(bind->value.get(), bindingType)) {
                std::optional<std::pair<size_t, size_t>> targetPosition;
                if (!scopeStack.empty()) {
                    targetPosition = std::make_pair(scopeStack.size() - 1, scopeStack.back().bindings.size());
                }
                if (!targetPosition.has_value() || !borrowFitsBindingScope(*token, *targetPosition)) {
                    reportError(
                        bind,
                        "Borrowed view `" + bindingType.describe() + "` would outlive the value it refers to. Hint: keep the view in the same or a narrower scope than its owner, or return a view only from a ref parameter.");
                } else if (acquireBorrowToken(*token, bind->value.get())) {
                    state.lexicalBorrow = token;
                }
            }
        }

        const auto priorBinding = varStates.find(bind->name);
        if (priorBinding != varStates.end() && hasActiveBorrow(priorBinding->second)) {
            if (const auto* borrow = firstActiveBorrow(priorBinding->second)) {
                reportError(
                    bind,
                    "Cannot shadow `" + bind->name + "` while a view of `" + formatBorrowTarget(*borrow) +
                        "` is still live. Hint: use a different variable name or end the view's scope first.");
            }
        }

        defineTrackedVar(bind->name, state);
        return;
    }

    if (auto* assign = dynamic_cast<AssignStmt*>(stmt)) {
        if (assign->op != "=") {
            checkExpr(assign->target.get(), false);
        } else if (auto* index = dynamic_cast<IndexExpr*>(assign->target.get())) {
            checkExpr(index->object.get(), false);
            checkExpr(index->index.get(), false);
        }
        if (auto* ident = dynamic_cast<IdentExpr*>(assign->target.get())) {
            const ResolvedType assignedValueType = assign->value ? typeOfExpr(assign->value.get()) : makeUnknownType();
            const auto it = varStates.find(ident->name);
            if (it != varStates.end() && assign->value) {
                if (it->second.type.isUnknown() && !assignedValueType.isUnknown() && !assignedValueType.isOpaqueExternal()) {
                    it->second.type = assignedValueType;
                }
                const bool consumeValue = !isBorrowCarrierType(it->second.type) && assignedValueType.isOwned();
                checkExpr(assign->value.get(), consumeValue);
            } else if (assign->value) {
                checkExpr(assign->value.get(), assignedValueType.isOwned());
            }

            if (!pathReachable) {
                return;
            }

            if (it != varStates.end()) {
                auto& state = it->second;
                if (hasActiveBorrow(state)) {
                    if (const auto* borrow = firstActiveBorrow(state)) {
                        reportError(assign, ownerMutationConflictMessage(ident->name, *borrow, "assign to"));
                    } else {
                        reportError(assign, "Cannot assign to value while it is borrowed -> " + ident->name);
                    }
                }

                if (isBorrowCarrierType(state.type)) {
                    releaseLexicalBorrow(state);
                    state.lexicalBorrow.reset();
                    if (assign->value) {
                        if (const auto token = resolveBorrowToken(assign->value.get(), state.type)) {
                            const auto targetPosition = findBindingPosition(state.bindingIdentity);
                            if (!targetPosition.has_value() || !borrowFitsBindingScope(*token, *targetPosition)) {
                                reportError(
                                    assign,
                                    "Borrowed view `" + state.type.describe() + "` would outlive the value it refers to. Hint: keep the view in the same or a narrower scope than its owner, or return a view only from a ref parameter.");
                            } else if (acquireBorrowToken(*token, assign->value.get())) {
                                state.lexicalBorrow = token;
                            }
                        }
                    }
                } else {
                    if (shouldScheduleDrop(state)) {
                        recordDropBeforeStmt(assign, ident->name, state.type, ident->backendBindingKey);
                    }
                    state.activeBorrows.clear();
                }
                state.storageState = StorageState::Initialized;
                state.isStaticBorrow = isStaticBorrowExpr(assign->value.get());
            }
            return;
        }

        if (assign->value) {
            checkExpr(assign->value.get(), typeOfExpr(assign->value.get()).isOwned());
        }
        if (!pathReachable) {
            return;
        }

        if (auto* member = dynamic_cast<MemberExpr*>(assign->target.get())) {
            if (assign->op == "=") {
                checkExpr(member->object.get(), false);
            }

            const ResolvedType objectType = typeOfExpr(member->object.get());
            const auto objectPath = resolveBorrowPath(member->object.get());
            if (const auto targetPath = resolveBorrowPath(assign->target.get())) {
                const auto it = varStates.find(targetPath->rootName);
                if (it != varStates.end() && isBorrowRootType(it->second.type)) {
                    BorrowToken mutationTarget = *targetPath;
                    mutationTarget.viewKind = "edit";

                    std::optional<BorrowToken> authorizingBorrow;
                    if (objectType.isView() && objectType.viewKind == "edit" && objectPath.has_value()) {
                        for (const auto& active : it->second.activeBorrows) {
                            if (active.viewKind == "edit" && borrowPathIsPrefix(active, *objectPath)) {
                                authorizingBorrow = active;
                                break;
                            }
                        }
                    }

                    for (const auto& active : it->second.activeBorrows) {
                        if (authorizingBorrow.has_value() && active == *authorizingBorrow) {
                            continue;
                        }
                        if (borrowTokensConflict(active, mutationTarget)) {
                            reportError(assign, pathMutationConflictMessage(formatBorrowTarget(mutationTarget), active));
                            break;
                        }
                    }
                }
            }
        } else if (auto* index = dynamic_cast<IndexExpr*>(assign->target.get())) {
            const ResolvedType objectType = typeOfExpr(index->object.get());
            const auto objectPath = resolveBorrowPath(index->object.get());
            if (const auto targetPath = resolveBorrowPath(index)) {
                const auto it = varStates.find(targetPath->rootName);
                if (it != varStates.end() && isBorrowRootType(it->second.type)) {
                    BorrowToken mutationTarget = *targetPath;
                    mutationTarget.viewKind = "edit";

                    std::optional<BorrowToken> authorizingBorrow;
                    if (objectType.isView() && objectType.viewKind == "edit" && objectPath.has_value()) {
                        for (const auto& active : it->second.activeBorrows) {
                            if (active.viewKind == "edit" && borrowPathIsPrefix(active, *objectPath)) {
                                authorizingBorrow = active;
                                break;
                            }
                        }
                    }

                    for (const auto& active : it->second.activeBorrows) {
                        if (authorizingBorrow.has_value() && active == *authorizingBorrow) {
                            continue;
                        }
                        if (borrowTokensConflict(active, mutationTarget)) {
                            reportError(assign, pathMutationConflictMessage(formatBorrowTarget(mutationTarget), active));
                            break;
                        }
                    }
                }
            }
        }
        return;
    }
    if (auto* returnStmt = dynamic_cast<ReturnStmt*>(stmt)) {
        if (returnStmt->value) {
            checkExpr(returnStmt->value.get(), typeOfExpr(returnStmt->value.get()).isOwned());
            if (!pathReachable) {
                return;
            }
        }
        for (const auto& drop : collectUnwindDrops(std::nullopt)) {
            recordDropBeforeStmt(returnStmt, drop.name, drop.type, drop.bindingKey);
        }
        pathReachable = false;
        return;
    }

    if (auto* exprStmt = dynamic_cast<ExprStmt*>(stmt)) {
        if (exprStmt->expr) {
            checkExpr(exprStmt->expr.get(), false);
        }
        return;
    }

    if (auto* ifStmt = dynamic_cast<IfStmt*>(stmt)) {
        checkExpr(ifStmt->condition.get(), false);

        const auto baseline = varStates;
        const bool baselineReachable = pathReachable;
        pathReachable = baselineReachable;
        enterScope(ifStmt->thenBlock.get(), ScopeKind::Normal);
        for (auto& stmtInBlock : ifStmt->thenBlock->statements) {
            checkStmt(stmtInBlock.get());
        }
        exitScope();
        const auto thenState = retainExistingStates(baseline, varStates);
        const bool thenReachable = pathReachable;

        std::unordered_map<std::string, TrackedVar> elseState = baseline;
        bool elseReachable = baselineReachable;
        if (ifStmt->elseBlock) {
            varStates = baseline;
            pathReachable = baselineReachable;
            enterScope(ifStmt->elseBlock.get(), ScopeKind::Normal);
            for (auto& stmtInBlock : ifStmt->elseBlock->statements) {
                checkStmt(stmtInBlock.get());
            }
            exitScope();
            elseState = retainExistingStates(baseline, varStates);
            elseReachable = pathReachable;
        }

        if (thenReachable && elseReachable) {
            auto merged = baseline;
            for (auto& [name, state] : merged) {
                state = thenState.at(name);
                mergeTrackedState(state, elseState.at(name));
            }
            varStates = std::move(merged);
        } else if (thenReachable) {
            varStates = thenState;
        } else if (elseReachable) {
            varStates = elseState;
        } else {
            varStates = baseline;
        }
        pathReachable = thenReachable || elseReachable;
        return;
    }

    if (auto* loop = dynamic_cast<LoopStmt*>(stmt)) {
        if (loop->condition) {
            checkExpr(loop->condition.get(), false);
        }

        const auto baseline = varStates;
        const bool baselineReachable = pathReachable;
        enterScope(loop->body.get(), ScopeKind::LoopBoundary);
        for (auto& stmtInBlock : loop->body->statements) {
            checkStmt(stmtInBlock.get());
        }
        exitScope();
        const auto bodyState = retainExistingStates(baseline, varStates);
        const bool bodyReachable = pathReachable;

        if (bodyReachable) {
            auto merged = baseline;
            for (auto& [name, state] : merged) {
                mergeTrackedState(state, bodyState.at(name));
            }
            varStates = std::move(merged);
        } else {
            varStates = baseline;
        }
        pathReachable = baselineReachable;
        return;
    }

    if (auto* scan = dynamic_cast<ScanStmt*>(stmt)) {
        checkExpr(scan->iterable.get(), false);

        const auto baseline = varStates;
        const bool baselineReachable = pathReachable;
        const auto itemTypeIt = semantic->result().scanItemTypes.find(scan);
        const ResolvedType itemType = itemTypeIt != semantic->result().scanItemTypes.end()
            ? itemTypeIt->second
            : makeUnknownType();

        enterScope(scan->body.get(), ScopeKind::LoopBoundary);
        TrackedVar itemState{itemType, false, StorageState::Initialized, {}, std::nullopt};
        itemState.backendBindingKey = scan->itemBindingKey;
        defineTrackedVar(scan->itemName, itemState);
        if (!scan->indexName.empty()) {
            const auto indexTypeIt = semantic->result().scanIndexTypes.find(scan);
            const ResolvedType indexType = indexTypeIt != semantic->result().scanIndexTypes.end()
                ? indexTypeIt->second
                : makeUnknownType();
            TrackedVar indexState{indexType, false, StorageState::Initialized, {}, std::nullopt};
            indexState.backendBindingKey = scan->indexBindingKey;
            defineTrackedVar(scan->indexName, indexState);
        }
        for (auto& stmtInBlock : scan->body->statements) {
            checkStmt(stmtInBlock.get());
        }
        exitScope();
        const auto bodyState = retainExistingStates(baseline, varStates);
        const bool bodyReachable = pathReachable;

        if (bodyReachable) {
            auto merged = baseline;
            for (auto& [name, state] : merged) {
                mergeTrackedState(state, bodyState.at(name));
            }
            varStates = std::move(merged);
        } else {
            varStates = baseline;
        }
        pathReachable = baselineReachable;
        return;
    }

    if (auto* scoped = dynamic_cast<ScopeStmt*>(stmt)) {
        enterScope(scoped->body.get(), ScopeKind::Normal);
        for (auto& stmtInBlock : scoped->body->statements) {
            checkStmt(stmtInBlock.get());
        }
        exitScope();
        return;
    }

    if (auto* pick = dynamic_cast<PickStmt*>(stmt)) {
        checkExpr(pick->value.get(), false);

        const ResolvedType pickedType = typeOfExpr(pick->value.get());
        if (pickedType.name == "Tuple" && std::any_of(pick->branches.begin(), pick->branches.end(), [](const PickBranch& branch) {
                return static_cast<bool>(branch.tuplePattern);
            })) {
            consumePatternSource(pick->value.get());
        }
        const ChoiceInfo* choiceInfo = pickedType.isUnknown() ? nullptr : semantic->lookupChoice(pickedType.name);
        const auto choiceBindings = choiceInfo
            ? buildTypeBindings(choiceInfo->typeParams, pickedType.params)
            : std::unordered_map<std::string, ResolvedType>{};
        if (choiceInfo) {
            const bool hasOwnedPayload = std::any_of(
                choiceInfo->variants.begin(),
                choiceInfo->variants.end(),
                [&](const auto& entry) {
                    return std::any_of(entry.second.payloadTypes.begin(), entry.second.payloadTypes.end(), [&](const ResolvedType& payloadType) {
                        return substituteType(payloadType, choiceBindings).isOwned();
                    });
                });
            if (hasOwnedPayload) {
                if (!dynamic_cast<IdentExpr*>(pick->value.get())) {
                    reportError(
                        pick->value.get(),
                        "Cannot pick an owned choice payload from a temporary or projected value. Hint: move the choice into a local variable first.");
                } else {
                    consumePatternSource(pick->value.get());
                }
            }
        }
        const auto baseline = varStates;
        const bool baselineReachable = pathReachable;

        std::optional<std::unordered_map<std::string, TrackedVar>> mergedState;
        for (const auto& branch : pick->branches) {
            varStates = baseline;
            pathReachable = baselineReachable;
            enterScope(branch.body.get(), ScopeKind::Normal);

            if (pickedType.name == "Tuple" && branch.tuplePattern) {
                registerTuplePatternBindings(branch.tuplePattern.get(), pickedType);
            }
            if (choiceInfo) {
                const auto variantIt = choiceInfo->variants.find(branch.tag);
                if (variantIt != choiceInfo->variants.end()) {
                    const auto& payloadTypes = variantIt->second.payloadTypes;
                    for (size_t i = 0; i < branch.bindings.size(); ++i) {
                        const ResolvedType payloadType = i < payloadTypes.size()
                            ? substituteType(payloadTypes[i], choiceBindings)
                            : makeUnknownType();
                        defineTrackedVar(
                            branch.bindings[i],
                            TrackedVar{
                                payloadType,
                                false,
                                StorageState::Initialized,
                                {},
                                std::nullopt,
                                i < branch.bindingKeys.size() ? branch.bindingKeys[i] : std::string{}});
                    }
                }
            }

            for (auto& stmtInBlock : branch.body->statements) {
                checkStmt(stmtInBlock.get());
            }
            exitScope();

            const auto branchState = retainExistingStates(baseline, varStates);
            const bool branchReachable = pathReachable;
            if (!branchReachable) {
                continue;
            }
            if (!mergedState.has_value()) {
                mergedState = branchState;
            } else {
                for (auto& [name, state] : *mergedState) {
                    mergeTrackedState(state, branchState.at(name));
                }
            }
        }

        pathReachable = mergedState.has_value() || (pick->branches.empty() && baselineReachable);
        varStates = mergedState.has_value() ? std::move(*mergedState) : baseline;
        return;
    }

    if (auto* tryStmt = dynamic_cast<TryStmt*>(stmt)) {
        checkExpr(tryStmt->expr.get(), true);
        if (!pathReachable) {
            return;
        }

        const ResolvedType outcomeType = typeOfExpr(tryStmt->expr.get());
        ResolvedType okType = makeUnknownType();
        ResolvedType failType = makeUnknownType();
        if (outcomeType.name == "Result" && outcomeType.params.size() == 2) {
            okType = outcomeType.params[0];
            failType = outcomeType.params[1];
        }

        if (semantic != nullptr) {
            const auto typeIt = semantic->result().tryBindingTypes.find(tryStmt);
            if (typeIt != semantic->result().tryBindingTypes.end()) {
                okType = typeIt->second;
            }
        }

        if (tryStmt->failBlock) {
            const auto baseline = varStates;
            const bool baselineReachable = pathReachable;
            pathReachable = baselineReachable;
            enterScope(tryStmt->failBlock.get(), ScopeKind::Normal);
            defineTrackedVar(
                tryStmt->failName,
                TrackedVar{failType, false, StorageState::Initialized, {}, std::nullopt, tryStmt->failBindingKey});
            for (auto& stmtInBlock : tryStmt->failBlock->statements) {
                checkStmt(stmtInBlock.get());
            }
            exitScope();
            varStates = baseline;
            pathReachable = baselineReachable;
        }

        if (tryStmt->autoPropagate) {
            // The implicit Fail return exits the entire function. Collect after
            // consuming the Result, but before introducing its Ok-only binding.
            // These actions belong to the failure edge, not the success path.
            for (const auto& drop : collectUnwindDrops(std::nullopt)) {
                recordDropBeforeStmt(tryStmt, drop.name, drop.type, drop.bindingKey);
            }
        }

        defineTrackedVar(
            tryStmt->name,
            TrackedVar{okType, false, StorageState::Initialized, {}, std::nullopt, tryStmt->backendBindingKey});
        return;
    }

    if (auto* raw = dynamic_cast<RawStmt*>(stmt)) {
        enterScope(raw->body.get(), ScopeKind::Normal);
        for (auto& stmtInBlock : raw->body->statements) {
            checkStmt(stmtInBlock.get());
        }
        exitScope();
        return;
    }

    if (auto* stop = dynamic_cast<StopStmt*>(stmt)) {
        for (const auto& drop : collectUnwindDrops(ScopeKind::LoopBoundary)) {
            recordDropBeforeStmt(stop, drop.name, drop.type, drop.bindingKey);
        }
        pathReachable = false;
        return;
    }

    if (auto* skip = dynamic_cast<SkipStmt*>(stmt)) {
        for (const auto& drop : collectUnwindDrops(ScopeKind::LoopBoundary)) {
            recordDropBeforeStmt(skip, drop.name, drop.type, drop.bindingKey);
        }
        pathReachable = false;
        return;
    }
}

} // namespace claw::frontend
