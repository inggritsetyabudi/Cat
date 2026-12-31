#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>

namespace claw::frontend {

using namespace ownership_detail;

// Per-node-kind helpers split out of checkExpr so a
// recursion level carries only that kind's locals;
// the monolithic -O0 frame (~20 KB measured) plus the
// sema/MIR frames overflowed the stack on legal deep
// chains in Debug builds.
void OwnershipChecker::checkIfExpr(
    IfExpr* ifExpr, Expr* expr, bool isConsume) {
    checkExpr(ifExpr->condition.get(), false);
    const auto baseline = varStates;
    const bool baselineReachable = pathReachable;
    const auto baselineExecuted =
        snapshotRepeatedExecuted();
    const auto literalCondition =
        literalBoolCondition(ifExpr->condition.get());
    const auto checkBranch = [&](BlockStmt* block, bool dead) {
        varStates = baseline;
        restoreRepeatedExecuted(baselineExecuted);
        pathReachable = baselineReachable;
        const bool guarded =
            block &&
            onceGuardBlocks.count(block) != 0;
        if (guarded) {
            onceGuardStack.push_back(OnceGuardContext{
                nextRepeatedClaimFrameId - 1,
                closureBodyDepth});
        }
        if (dead) {
            ++deadBranchDepth;
        }
        enterScope(block, ScopeKind::Normal);
        if (block) {
            for (size_t i = 0; i < block->statements.size(); ++i) {
                Stmt* stmt = block->statements[i].get();
                if (i + 1 == block->statements.size()) {
                    if (auto* tail = dynamic_cast<ExprStmt*>(stmt); tail && tail->expr) {
                        // Branch tail bypasses checkStmt; release dead carriers as a statement would.
                        releaseDeadLexicalBorrows(stmt);
                        const ResolvedType resultType = typeOfExpr(tail->expr.get());
                        checkExpr(tail->expr.get(), isConsume && resultType.isOwned());
                        if (branchLocalViewEscapes(tail->expr.get(), resultType, scopeStack.size() - 1)) {
                            reportError(
                                tail->expr.get(),
                                "Cannot return a borrowed view from this branch because its owner is destroyed when the branch ends. Hint: keep the owner outside the `if`/`pick` block, or return an owned `String` copy.");
                        }
                        if (isBorrowCarrierType(resultType)) {
                            // Recorded while the branch
                            // state is live, so candidate
                            // owners that are branch-local
                            // bindings or tagged carrier
                            // tokens resolve exactly.
                            borrowProvenance[tail->expr.get()] =
                                borrowProvenanceOf(tail->expr.get());
                        }
                        continue;
                    }
                }
                checkStmt(stmt);
            }
        }
        const bool branchReachable = pathReachable;
        exitScope();
        if (guarded) {
            onceGuardStack.pop_back();
        }
        if (dead) {
            --deadBranchDepth;
        }
        return std::tuple{
            retainExistingStates(baseline, varStates),
            branchReachable,
            snapshotRepeatedExecuted()};
    };

    const auto thenResult = checkBranch(
        ifExpr->thenBlock.get(),
        literalCondition == std::optional<bool>(false));
    const auto elseResult = ifExpr->elseBlock
        ? checkBranch(
              ifExpr->elseBlock.get(),
              literalCondition == std::optional<bool>(true))
        : std::tuple{baseline, baselineReachable,
                     baselineExecuted};

    const auto branchTail = [](const BlockStmt* block) -> Expr* {
        if (!block || block->statements.empty()) return nullptr;
        auto* tail = dynamic_cast<ExprStmt*>(block->statements.back().get());
        return tail ? tail->expr.get() : nullptr;
    };
    const auto thenExpr = branchTail(ifExpr->thenBlock.get());
    const auto elseExpr = branchTail(ifExpr->elseBlock.get());
    const auto thenToken = resolveBorrowPath(thenExpr);
    const auto elseToken = resolveBorrowPath(elseExpr);
    const bool thenStatic = isStaticBorrowExpr(thenExpr);
    const bool elseStatic = isStaticBorrowExpr(elseExpr);
    const ResolvedType resultType = typeOfExpr(ifExpr);
    // Definite assignment (ratified design decision, 2026-12-22): a literal
    // condition means only one branch's state flows out, so
    // `if true { x = 1; 0 } else { 0 }` initializes `x`, and
    // the dead branch's borrow token cannot trigger a merge
    // error. Both branches were still checked above.
    const auto literal = literalBoolCondition(ifExpr->condition.get());
    const bool thenFlows = std::get<1>(thenResult) && literal != std::optional<bool>(false);
    const bool elseFlows = std::get<1>(elseResult) && literal != std::optional<bool>(true);
    // A branch merge is legal when the union of the
    // branches' proven candidate may-sets is complete,
    // however many owners it names: two different owners,
    // an unproven call whose borrow-typed inputs name
    // several owners (the set the MIR gate stamps), and a
    // payload-less branch (`None`, `Fail(...)`,
    // `Some("static")`, a static `Str`, which adds no
    // owner) all merge, and the receiving binding,
    // assignment, argument, or scrutinee acquires one
    // token per candidate, so mutating or moving any
    // candidate while the carrier is live conflicts at
    // `check`. Only a branch whose provenance is not
    // proven (a foreign/closure result, an unknown input)
    // stays rejected instead of collapsing to one root.
    const BorrowProvenance thenProvenance = thenExpr
        ? borrowProvenanceOf(thenExpr)
        : BorrowProvenance{};
    const BorrowProvenance elseProvenance = elseExpr
        ? borrowProvenanceOf(elseExpr)
        : BorrowProvenance{};
    const bool candidatesKnown =
        thenProvenance.candidatesKnown &&
        elseProvenance.candidatesKnown;
    std::vector<BorrowToken> mergedCandidates;
    if (candidatesKnown) {
        mergedCandidates = thenProvenance.candidates;
        for (const BorrowToken& token :
             elseProvenance.candidates) {
            const bool present = std::any_of(
                mergedCandidates.begin(),
                mergedCandidates.end(),
                [&](const BorrowToken& existing) {
                    return existing.rootBindingIdentity ==
                            token.rootBindingIdentity &&
                        existing.accessPath ==
                            token.accessPath;
                });
            if (!present) mergedCandidates.push_back(token);
        }
    }
    const bool provenMerge = candidatesKnown;
    const bool payloadLessMerge =
        (thenToken.has_value() && !elseToken.has_value() && elseStatic &&
         borrowProvenanceIsExact(thenExpr)) ||
        (elseToken.has_value() && !thenToken.has_value() && thenStatic &&
         borrowProvenanceIsExact(elseExpr));
    const bool legacyMismatch =
        (thenToken.has_value() && elseToken.has_value() &&
         thenToken != elseToken) ||
        (thenToken.has_value() != elseToken.has_value() &&
         !payloadLessMerge) ||
        (!thenToken.has_value() && !elseToken.has_value() &&
         thenStatic != elseStatic);
    const bool mergeMismatch =
        legacyMismatch && !provenMerge;
    if (isBorrowCarrierType(resultType) && thenFlows && elseFlows &&
        mergeMismatch) {
        reportError(ifExpr, "Cannot merge borrowed views from different branch owners. Hint: use one owner that exists across all branches, or return an owned `String` copy.");
    }
    if (isBorrowCarrierType(resultType)) {
        if (thenFlows && elseFlows) {
            BorrowProvenance merged;
            merged.candidatesKnown = candidatesKnown;
            merged.candidates = mergedCandidates;
            merged.isStaticBorrow =
                (candidatesKnown &&
                 mergedCandidates.empty()) ||
                (thenStatic && elseStatic);
            if (!mergeMismatch) {
                merged.token =
                    mergedCandidates.size() == 1
                        ? std::optional<BorrowToken>(
                              mergedCandidates.front())
                        : (thenToken.has_value() ? thenToken
                                                 : elseToken);
                if (merged.token.has_value()) {
                    merged.isStaticBorrow = false;
                }
            }
            borrowProvenance[ifExpr] = merged;
        } else if (!thenFlows && elseFlows) {
            borrowProvenance[ifExpr] = elseProvenance;
        } else if (thenFlows && !elseFlows) {
            borrowProvenance[ifExpr] = thenProvenance;
        }
    }
    if (thenFlows && elseFlows) {
        auto merged = std::get<0>(thenResult);
        for (auto& [name, state] : merged) {
            mergeTrackedState(state, std::get<0>(elseResult).at(name));
        }
        varStates = std::move(merged);
    } else if (thenFlows) {
        varStates = std::get<0>(thenResult);
    } else if (elseFlows) {
        varStates = std::get<0>(elseResult);
    } else {
        varStates = baseline;
    }
    pathReachable = thenFlows || elseFlows;
    {
        std::vector<RepeatedExecutedSnapshot> flowing;
        if (thenFlows) {
            flowing.push_back(std::get<2>(thenResult));
        }
        if (elseFlows) {
            flowing.push_back(std::get<2>(elseResult));
        }
        if (flowing.empty()) {
            flowing.push_back(baselineExecuted);
        }
        mergeRepeatedExecuted(flowing);
    }
    return;
}

void OwnershipChecker::checkPickExpr(
    PickExpr* pickExpr, Expr* expr, bool isConsume) {
    const size_t pickClosureFrameDepth =
        pendingClosureCaptureFrames.size();
    const auto savedPickStoredGuards =
        pendingPickStoredGuards;
    pendingPickStoredGuards.clear();
    // Temporary owned-payload scrutinee: the tutor
    // diagnostic alone, as in the pick statement
    // (integrasi61 residual).
    std::vector<const Expr*> pickBoundCalls;
    {
        const ResolvedType scrutineeType =
            typeOfExpr(pickExpr->value.get());
        std::unordered_set<std::string> visiting;
        if (!dynamic_cast<IdentExpr*>(
                 pickExpr->value.get()) &&
            !scrutineeType.isUnknown() &&
            !scrutineeType.isView() &&
            semantic->lookupChoiceForType(
                scrutineeType) &&
            pickTypeContainsOwned(scrutineeType,
                                  visiting)) {
            pickBoundCalls =
                registerBoundStoreTargets(
                    pickExpr->value.get(),
                    "\x1fpick");
        }
    }
    checkExpr(pickExpr->value.get(), false);
    if (!pickBoundCalls.empty()) {
        unregisterBoundStoreTargets(pickBoundCalls,
                                    "\x1fpick");
        pendingBoundStoreTransfers.erase(
            std::remove_if(
                pendingBoundStoreTransfers.begin(),
                pendingBoundStoreTransfers.end(),
                [&](const BoundStoreTransfer&
                        transfer) {
                    return std::find(
                               pickBoundCalls.begin(),
                               pickBoundCalls.end(),
                               transfer.call) !=
                        pickBoundCalls.end();
                }),
            pendingBoundStoreTransfers.end());
    }
    const ResolvedType pickedType = typeOfExpr(pickExpr->value.get());
    if (pickedType.name == "Tuple" && std::any_of(pickExpr->branches.begin(), pickExpr->branches.end(), [](const PickBranch& branch) {
            return static_cast<bool>(branch.tuplePattern);
        })) {
        consumePatternSource(pickExpr->value.get());
    }
    const ChoiceInfo* choiceInfo = pickedType.isUnknown() ? nullptr : semantic->lookupChoiceForType(pickedType);
    // Pre-pick scrutinee state for branches whose variant
    // carries no owned payload; see the pick statement.
    std::optional<std::pair<std::string, TrackedVar>>
        prePickScrutinee;
    if (choiceInfo) {
        std::unordered_set<std::string> visiting;
        const bool hasOwnedPayload = pickTypeContainsOwned(pickedType, visiting);
        if (hasOwnedPayload && !pickedType.isView()) {
            // Borrowed scrutinee: owned payloads bind as
            // read-only `ref payload` views; see the pick
            // statement path. Only an owned scrutinee is
            // consumed by the pick.
            if (!dynamic_cast<IdentExpr*>(pickExpr->value.get())) {
                reportError(
                    pickExpr->value.get(),
                    "Cannot pick an owned choice payload from a temporary or projected value. Hint: move the choice into a local variable first.");
            } else {
                if (auto* ident = dynamic_cast<IdentExpr*>(
                        pickExpr->value.get())) {
                    const auto it = varStates.find(ident->name);
                    if (it != varStates.end() &&
                        !it->second.isClosureCapture &&
                        isDefinitelyInitialized(
                            it->second.storageState)) {
                        prePickScrutinee =
                            std::make_pair(ident->name, it->second);
                    }
                }
                consumePatternSource(pickExpr->value.get());
            }
        }
    }
    // Same carrier-borrow rule as the pick statement: a direct
    // try_get scrutinee borrows the arena for the whole pick.
    // A temporary scrutinee carrier guards every
    // candidate owner for the whole pick (a merge of two
    // owners, an unproven call with two borrow inputs):
    // mutating any candidate inside a branch while the
    // payload binding is live conflicts at `check`. The
    // tokens carry a synthetic scrutinee key so the
    // branch payload binding clones the whole set (see
    // registerPickPatternBindings) and a re-wrapped
    // payload keeps every candidate. A named carrier
    // already holds its tagged tokens; its key is the
    // scrutinee key.
    std::vector<BorrowToken> pickBorrows;
    std::optional<BorrowToken> carrierBorrow;
    std::string scrutineeCarrierKey;
    if (isBorrowCarrierType(pickedType)) {
        if (auto* ident = dynamic_cast<IdentExpr*>(pickExpr->value.get())) {
            const auto it = varStates.find(ident->name);
            if (it != varStates.end()) {
                if (it->second.lexicalBorrow.has_value()) {
                    carrierBorrow =
                        *it->second.lexicalBorrow;
                }
                if (!carrierBorrow.has_value() &&
                    it->second.isParameter) {
                    BorrowToken token;
                    token.rootName = ident->name;
                    token.viewKind = "ref";
                    token.rootBindingIdentity =
                        it->second.bindingIdentity;
                    token.carrierBindingKey =
                        ident->backendBindingKey;
                    carrierBorrow = token;
                }
            }
            scrutineeCarrierKey = ident->backendBindingKey;
            if (pickBindsBorrowedPayload(
                    pickExpr->branches, pickedType)) {
                std::vector<BorrowToken> guards =
                    acquirePickGuardBorrows(
                        pickExpr->value.get(), scrutineeCarrierKey,
                        carrierBorrow);
                pickBorrows.insert(
                    pickBorrows.end(), guards.begin(), guards.end());
            }
        } else {
            scrutineeCarrierKey = "$pick-scrutinee-" +
                std::to_string(nextBorrowId);
            // A proven single-candidate scrutinee keeps
            // the legacy resolved token exactly, including
            // a mutable Span proof (`try_span` on a
            // `ref mut` receiver) the candidate set does
            // not carry. A wider may-set or an unproven
            // call acquires every candidate.
            if (!carrierNeedsCandidateTokens(pickExpr->value.get())) {
                if (auto token = resolveBorrowToken(
                        pickExpr->value.get(), pickedType)) {
                    token->borrowId = nextBorrowId++;
                    token->carrierBindingKey =
                        scrutineeCarrierKey;
                    if (acquireBorrowToken(
                            *token, pickExpr->value.get())) {
                        pickBorrows.push_back(*token);
                    }
                }
            } else {
                pickBorrows = acquireCarrierCandidateTokens(
                    pickExpr->value.get(), pickedType,
                    scrutineeCarrierKey, pickExpr->value.get(),
                    scopeStack.empty() ? 0
                                       : scopeStack.size() - 1,
                    false);
                if (pickBorrows.empty() &&
                    !borrowCandidateSet(pickExpr->value.get())
                         .has_value()) {
                    if (auto token = resolveBorrowToken(
                            pickExpr->value.get(), pickedType)) {
                        token->borrowId = nextBorrowId++;
                        token->carrierBindingKey =
                            scrutineeCarrierKey;
                        if (acquireBorrowToken(
                                *token, pickExpr->value.get())) {
                            pickBorrows.push_back(*token);
                        }
                    }
                }
            }
            if (!pickBorrows.empty()) {
                carrierBorrow = pickBorrows.front();
            }
        }
    }
    // Same scrutinee tagging as the pick statement: a
    // closure literal inside a temporary scrutinee
    // guards its owner for the whole pick, the payload
    // binding clones the guard, and the scrutinee's own
    // clone ends with the pick (a carrier/Fn result
    // re-acquires its guard at the receiving binding
    // through provenance/adoption).
    if (!scrutineeCarrierKey.empty() &&
        scrutineeCarrierKey.rfind("$pick-scrutinee-", 0) == 0) {
        tagPendingClosureCaptures(scrutineeCarrierKey,
                                  pickClosureFrameDepth);
    } else if (scrutineeCarrierKey.empty() &&
               typeContainsFnDeep(pickedType)) {
        // A named Fn-deep scrutinee (`Maybe[fn]`) is not a
        // borrow carrier type, so the carrier branch above
        // never named its key: the payload binding cloned
        // a synthetic key with no tokens, and the
        // scrutinee's capture guard released at the pick
        // while the payload closure was still callable
        // (mutating its captured owner inside the branch
        // or after storing the payload outward passed).
        // Name the scrutinee binding itself so the
        // payload clones its guard; only a temporary
        // scrutinee takes the synthetic key.
        if (auto* ident =
                dynamic_cast<IdentExpr*>(pickExpr->value.get())) {
            scrutineeCarrierKey = ident->backendBindingKey;
        } else {
            scrutineeCarrierKey = "$pick-scrutinee-" +
                std::to_string(nextBorrowId);
            tagPendingClosureCaptures(scrutineeCarrierKey,
                                      pickClosureFrameDepth);
        }
    }
    const auto baseline = varStates;
    const bool baselineReachable = pathReachable;

    const std::function<bool(const PickPattern*, bool)> hasNestedPattern =
        [&](const PickPattern* pattern, bool topLevel) -> bool {
        if (!pattern) {
            return false;
        }
        if (!topLevel && pattern->kind == PickPatternKind::Variant) {
            return true;
        }
        for (const auto& element : pattern->elements) {
            if (pattern->kind == PickPatternKind::Variant &&
                element->kind == PickPatternKind::Tuple) {
                return true;
            }
            if (hasNestedPattern(element.get(), false)) {
                return true;
            }
        }
        return false;
    };
    std::unordered_set<std::string> ownedVisiting;
    const bool pickUsesDecisionTree = std::any_of(
        pickExpr->branches.begin(), pickExpr->branches.end(), [&](const PickBranch& branch) {
            return hasNestedPattern(branch.pattern.get(), true) ||
                (branch.pattern && branch.pattern->kind == PickPatternKind::Wildcard &&
                 !pickedType.isView() &&
                 pickTypeContainsOwned(pickedType, ownedVisiting));
        });
    std::optional<std::unordered_map<std::string, TrackedVar>> mergedState;
    std::vector<Expr*> reachableTails;
    const auto baselineExecuted =
        snapshotRepeatedExecuted();
    std::vector<RepeatedExecutedSnapshot> flowingExecuted;
    for (size_t branchIndex = 0; branchIndex < pickExpr->branches.size(); ++branchIndex) {
        const auto& branch = pickExpr->branches[branchIndex];
        varStates = baseline;
        restoreRepeatedExecuted(baselineExecuted);
        if (prePickScrutinee.has_value() &&
            !pickBranchConsumesScrutinee(
                pickExpr->branches, branchIndex, pickedType)) {
            varStates[prePickScrutinee->first] =
                prePickScrutinee->second;
        }
        pathReachable = baselineReachable;
        enterScope(branch.body.get(), ScopeKind::Normal);

        if (branch.pattern &&
            !(branch.pattern->kind == PickPatternKind::Binding && branch.tag == "_")) {
            // A rewritten binding branch defines its name through
            // the inserted `val` in the body instead. Nested
            // patterns lower through the decision tree, which
            // drops discarded payload temporaries itself.
            const FnClaimSummary scrutineeSummary =
                claimSummaryOf(pickExpr->value.get());
            registerPickPatternBindings(
                branch.pattern.get(), pickedType, 0,
                !pickUsesDecisionTree,
                carrierBorrow.has_value() ? &*carrierBorrow : nullptr,
                scrutineeCarrierKey, pickedType.isView(),
                &scrutineeSummary, {},
                exprProvenWritableSpan(pickExpr->value.get()));
        }

        if (branch.body) {
            for (size_t i = 0; i < branch.body->statements.size(); ++i) {
                Stmt* stmt = branch.body->statements[i].get();
                if (i + 1 == branch.body->statements.size()) {
                    if (auto* tail = dynamic_cast<ExprStmt*>(stmt); tail && tail->expr) {
                        // Branch tail bypasses checkStmt; release dead carriers as a statement would.
                        releaseDeadLexicalBorrows(stmt);
                        const ResolvedType resultType = typeOfExpr(tail->expr.get());
                        checkExpr(tail->expr.get(), isConsume && resultType.isOwned());
                        if (branchLocalViewEscapes(tail->expr.get(), resultType, scopeStack.size() - 1)) {
                            reportError(
                                tail->expr.get(),
                                "Cannot return a borrowed view from this branch because its owner is destroyed when the branch ends. Hint: keep the owner outside the `if`/`pick` block, or return an owned `String` copy.");
                        }
                        if (isBorrowCarrierType(resultType)) {
                            borrowProvenance[tail->expr.get()] =
                                borrowProvenanceOf(tail->expr.get());
                        }
                        continue;
                    }
                }
                checkStmt(stmt);
            }
        }
        exitScope();
        const auto branchState = retainExistingStates(baseline, varStates);
        const bool branchReachable = pathReachable;
        if (!branchReachable) {
            continue;
        }
        flowingExecuted.push_back(
            snapshotRepeatedExecuted());
        if (branch.body && !branch.body->statements.empty()) {
            if (auto* tailStmt = dynamic_cast<ExprStmt*>(
                    branch.body->statements.back().get());
                tailStmt && tailStmt->expr) {
                reachableTails.push_back(tailStmt->expr.get());
            }
        }
        if (!mergedState.has_value()) {
            mergedState = branchState;
        } else {
            for (auto& [name, state] : *mergedState) {
                mergeTrackedState(state, branchState.at(name));
            }
        }
    }
    if (mergedState.has_value() && pickExpr->branches.size() > 1) {
        const ResolvedType resultType = typeOfExpr(pickExpr);
        std::optional<BorrowToken> commonToken;
        bool tokenMismatch = false;
        bool sawPayloadLess = false;
        bool sawUnknown = false;
        bool tokenBranchesExact = true;
        bool candidatesKnown = !reachableTails.empty();
        std::vector<BorrowToken> mergedCandidates;
        for (Expr* tail : reachableTails) {
            const auto provenanceIt = borrowProvenance.find(tail);
            if (provenanceIt == borrowProvenance.end()) {
                candidatesKnown = false;
                continue;
            }
            const BorrowProvenance& provenance =
                provenanceIt->second;
            if (!provenance.candidatesKnown) {
                candidatesKnown = false;
            } else {
                for (const BorrowToken& token :
                     provenance.candidates) {
                    const bool present = std::any_of(
                        mergedCandidates.begin(),
                        mergedCandidates.end(),
                        [&](const BorrowToken& existing) {
                            return existing
                                       .rootBindingIdentity ==
                                    token.rootBindingIdentity &&
                                existing.accessPath ==
                                    token.accessPath;
                        });
                    if (!present) {
                        mergedCandidates.push_back(token);
                    }
                }
            }
            const auto token = provenance.token;
            const bool isStatic = provenance.isStaticBorrow;
            if (token.has_value()) {
                tokenBranchesExact = tokenBranchesExact &&
                    borrowProvenanceIsExact(tail);
                if (!commonToken.has_value()) commonToken = token;
                else if (*commonToken != *token) tokenMismatch = true;
            } else if (isStatic) {
                // Payload-less branch (`None`, `Fail(...)`, a
                // static payload): it adds no owner, so it
                // merges with the view branches exactly as
                // in the `if` merge above.
                sawPayloadLess = true;
            } else {
                sawUnknown = true;
            }
        }
        // As in the `if` merge: a proven candidate union
        // is legal however many owners it names, and the
        // receiving binding/assignment/argument/scrutinee
        // acquires one token per candidate; only an
        // unknown-provenance branch keeps the legacy
        // rejection.
        const bool provenMerge = candidatesKnown;
        const bool legacyMismatch = tokenMismatch ||
            (commonToken.has_value() && sawUnknown) ||
            (commonToken.has_value() && sawPayloadLess &&
             !tokenBranchesExact) ||
            (!commonToken.has_value() && sawPayloadLess && sawUnknown);
        const bool mergeMismatch =
            legacyMismatch && !provenMerge;
        if (isBorrowCarrierType(resultType) && mergeMismatch) {
            reportError(pickExpr, "Cannot merge borrowed views from different branch owners. Hint: use one owner that exists across all branches, or return an owned `String` copy.");
        }
        if (isBorrowCarrierType(resultType) &&
            (commonToken.has_value() || sawPayloadLess ||
             provenMerge)) {
            BorrowProvenance merged;
            merged.candidatesKnown = candidatesKnown;
            merged.candidates = mergedCandidates;
            merged.isStaticBorrow =
                (candidatesKnown &&
                 mergedCandidates.empty()) ||
                (!commonToken.has_value() && sawPayloadLess);
            if (!mergeMismatch) {
                merged.token =
                    mergedCandidates.size() == 1
                        ? std::optional<BorrowToken>(
                              mergedCandidates.front())
                        : commonToken;
                if (merged.token.has_value()) {
                    merged.isStaticBorrow = false;
                }
            }
            borrowProvenance[pickExpr] = merged;
        }
    }
    pathReachable = mergedState.has_value() || (pickExpr->branches.empty() && baselineReachable);
    varStates = mergedState.has_value() ? std::move(*mergedState) : baseline;
    if (flowingExecuted.empty()) {
        flowingExecuted.push_back(baselineExecuted);
    }
    mergeRepeatedExecuted(flowingExecuted);
    // The pick result may itself carry the borrow out (a
    // branch tail returning the payload); provenance
    // recorded above lets the receiving binding
    // re-acquire every candidate.
    for (const BorrowToken& token : pickBorrows) {
        releaseBorrowTokenById(token);
    }
    if (!scrutineeCarrierKey.empty() &&
        scrutineeCarrierKey.rfind("$pick-scrutinee-", 0) == 0) {
        releaseClosureCaptureTokens(scrutineeCarrierKey);
    }
    pendingPickStoredGuards = savedPickStoredGuards;
    return;
}

void OwnershipChecker::checkClosureExpr(
    ClosureExpr* closure, Expr* expr, bool isConsume) {
    // Captures were resolved by semantic analysis. A move capture
    // consumes the owner here; a borrow capture holds a shared
    // borrow token on the owner. A binding/assignment that
    // receives the closure tags those tokens with its own key
    // (the pending frame below), making the closure binding
    // the borrow carrier: the capture borrow then ends at the
    // closure's last use, like a `ref` carrier, unless the
    // closure escapes. An untagged capture (a closure stored
    // or passed where no binding adopts it) stays lexical.
    pendingClosureCaptureFrames.push_back(
        PendingClosureCaptureFrame{{}, closure->isMove});
    std::vector<std::pair<std::string, TrackedVar>> captureStates;
    for (const ClosureCapture& capture : closure->captures) {
        const std::string& name = capture.name;
        const auto it = varStates.find(name);
        if (it == varStates.end()) {
            continue;
        }
        captureStates.push_back({name, it->second});
        const std::string captureSourceIdentity =
            it->second.bindingIdentity;
        const size_t captureTokenStart =
            pendingClosureCaptureFrames.back().borrowIds.size();
        if (!isDefinitelyInitialized(it->second.storageState)) {
            reportError(
                closure,
                unavailableValueMessage(it->second.storageState, name));
            continue;
        }
        if (closure->isMove) {
            // Moving a carrier/view/Fn capture into the
            // environment transfers its borrow guard to
            // the closure: clone the capture's lexical and
            // tagged tokens into the pending frame (tagged
            // with the adopting binding, killed by its
            // rebind, seen by the return-escape check),
            // then release the moved binding's own tokens.
            // An alias carrier made before the capture keeps
            // its own token and still guards the owner.
            // Without the transfer the lexical token stayed
            // bound forever (rebind release false-reject)
            // and a returned closure holding a Span of a
            // local passed `check`.
            bool synthesizeCarrierGuard = false;
            std::string synthesizeRootIdentity;
            size_t synthesizeRootDepth = 0;
            // A view-shape capture (`Parser[borrow]`) is
            // not a top-level carrier spelling, but it
            // carries borrowed fields exactly like one:
            // without the transfer, moving it into the
            // environment dropped its guard and the owner
            // could change while the closure still read
            // the viewed bits (the borrow spelling was
            // guarded, the `move` spelling was not). The
            // general typeCarriesBorrow gate covers it and
            // every other aggregate carrier the frontend
            // admits.
            if (it->second.lexicalBorrow.has_value() ||
                isBorrowCarrierType(it->second.type) ||
                typeCarriesBorrow(it->second.type) ||
                typeContainsFnDeep(it->second.type)) {
                std::vector<BorrowToken> sourceTokens;
                std::unordered_set<size_t> seenIds;
                const auto addSourceToken =
                    [&](const BorrowToken& token) {
                        if (token.borrowId != 0 &&
                            seenIds.insert(token.borrowId).second) {
                            sourceTokens.push_back(token);
                        }
                    };
                if (it->second.lexicalBorrow.has_value()) {
                    addSourceToken(*it->second.lexicalBorrow);
                }
                if (!it->second.backendBindingKey.empty()) {
                    for (const auto& [ownerName, ownerState] :
                         varStates) {
                        (void)ownerName;
                        for (const BorrowToken& active :
                             ownerState.activeBorrows) {
                            if (active.carrierBindingKey ==
                                it->second.backendBindingKey) {
                                addSourceToken(active);
                            }
                        }
                    }
                }
                for (const BorrowToken& sourceToken :
                     sourceTokens) {
                    BorrowToken clone = sourceToken;
                    clone.borrowId = nextBorrowId++;
                    clone.carrierBindingKey.clear();
                    clone.moveCarrierCapture = true;
                    clone.originSpan = closure->span;
                    if (std::find(
                            clone.reborrowAncestorIds.begin(),
                            clone.reborrowAncestorIds.end(),
                            sourceToken.borrowId) ==
                        clone.reborrowAncestorIds.end()) {
                        clone.reborrowAncestorIds.push_back(
                            sourceToken.borrowId);
                    }
                    if (acquireBorrowToken(clone, closure)) {
                        pendingClosureCaptureFrames.back().borrowIds
                            .push_back(clone.borrowId);
                    }
                }
                // A carrier parameter (`s: Span[T]`,
                // `s: Str`, `m: Maybe[Str]`) carries no
                // lexical token of its own: nothing was
                // cloned above, so a returned or
                // parameter-stored closure viewing the
                // caller's owner passed `check` and
                // called through freed storage. Root a
                // guard token at the capture binding
                // itself (after the capture use below, so
                // the move does not conflict with its own
                // guard), exactly like a borrow capture,
                // so the return/store escape checks see
                // it. Local use stays legal: the adopting
                // binding tags the token and it releases
                // at its last use.
                synthesizeCarrierGuard =
                    sourceTokens.empty() &&
                    typeCarriesBorrow(it->second.type);
                synthesizeRootIdentity =
                    it->second.bindingIdentity;
                if (const auto position = findBindingPosition(
                        synthesizeRootIdentity)) {
                    synthesizeRootDepth = position->first;
                }
                for (auto& [ownerName, ownerState] : varStates) {
                    (void)ownerName;
                    auto& borrows = ownerState.activeBorrows;
                    borrows.eraseIf([&](const BorrowToken& active) {
                                return seenIds.count(
                                    active.borrowId);
                            });
                }
            }
            recordDropFlagClear(closure, name, it->second);
            IdentExpr captureUse;
            captureUse.span = closure->span;
            captureUse.name = name;
            inSyntheticCaptureCheck = true;
            checkExpr(&captureUse, true);
            inSyntheticCaptureCheck = false;
            if (synthesizeCarrierGuard) {
                // The guard lives with the orphaned capture
                // tokens, not on the capture binding: the
                // move above already consumed an owned
                // carrier (`Span`, `Maybe[Str]`), so
                // acquiring on it would fail and the escape
                // would pass, and rooting it there would
                // also block rebinding the carrier slot
                // while the closure lives even though the
                // environment copied the view bits. The
                // return/store scope checks read orphans
                // exactly like active tokens, and adopting
                // bindings tag the orphan with their key.
                BorrowToken token;
                token.rootName = name;
                token.viewKind = "ref";
                token.rootBindingIdentity =
                    synthesizeRootIdentity;
                token.borrowId = nextBorrowId++;
                token.moveCarrierCapture = true;
                token.originSpan = closure->span;
                pendingClosureCaptureFrames.back()
                    .borrowIds.push_back(token.borrowId);
                orphanedCaptureTokens.emplace_back(
                    std::move(token), synthesizeRootDepth);
            }
        } else {
            BorrowToken token;
            token.rootName = name;
            token.viewKind = "ref";
            token.rootBindingIdentity = it->second.bindingIdentity;
            token.borrowId = nextBorrowId++;
            token.originSpan = closure->span;
            if (acquireBorrowToken(token, closure)) {
                pendingClosureCaptureFrames.back().borrowIds.push_back(
                    token.borrowId);
                // Capturing a static `take()` handle (or a
                // view derived from it): the capture token
                // roots at the handle binding, while
                // `reset`/`alloc` through the handle borrow
                // the static root. A second token on the
                // static root, nested under the handle's own
                // borrow, keeps those mutations conflicting
                // with the capture exactly as they did when
                // the handle itself was the root.
                // Capturing a carrier (Span/Str/ref/Maybe
                // carrier, a closure, a container holding
                // one) also clones the carrier's own guard
                // tokens onto the ultimate owners, nested
                // under the source tokens and downgraded to
                // a shared borrow. The original token above
                // roots at the carrier name, so without the
                // clone the carrier's lexical token was the
                // only guard on its owner and could never
                // release early: mutating the owner after
                // the closure's last call stayed a false
                // CAT0202. With the clone tagged by the
                // adopting closure binding (or released at
                // a transient call), the owner stays guarded
                // exactly while the closure may still run,
                // and the carrier's own token releases at
                // its direct last use. A static root keeps
                // the dedicated handle token below instead.
                {
                    std::vector<BorrowToken> sourceTokens;
                    std::unordered_set<size_t> seenIds;
                    const auto addSourceToken =
                        [&](const BorrowToken& source) {
                            if (source.borrowId != 0 &&
                                source.rootBindingIdentity
                                        .rfind("static:", 0) != 0 &&
                                seenIds.insert(source.borrowId)
                                    .second) {
                                sourceTokens.push_back(source);
                            }
                        };
                    if (it->second.lexicalBorrow.has_value()) {
                        addSourceToken(*it->second.lexicalBorrow);
                    }
                    if (!it->second.backendBindingKey.empty()) {
                        for (const auto& [ownerName, ownerState] :
                             varStates) {
                            (void)ownerName;
                            for (const BorrowToken& active :
                                 ownerState.activeBorrows) {
                                if (active.carrierBindingKey ==
                                    it->second.backendBindingKey) {
                                    addSourceToken(active);
                                }
                            }
                        }
                    }
                    std::unordered_set<std::string> clonedPlaces;
                    for (const BorrowToken& source : sourceTokens) {
                        std::string place =
                            source.rootBindingIdentity;
                        for (const std::string& step :
                             source.accessPath) {
                            place += "/" + step;
                        }
                        if (!clonedPlaces.insert(place).second) {
                            continue;
                        }
                        BorrowToken clone = source;
                        clone.borrowId = nextBorrowId++;
                        clone.viewKind = "ref";
                        clone.carrierBindingKey.clear();
                        clone.originSpan = closure->span;
                        clone.reborrowAncestorIds =
                            source.reborrowAncestorIds;
                        if (std::find(
                                clone.reborrowAncestorIds.begin(),
                                clone.reborrowAncestorIds.end(),
                                source.borrowId) ==
                            clone.reborrowAncestorIds.end()) {
                            clone.reborrowAncestorIds.push_back(
                                source.borrowId);
                        }
                        if (acquireBorrowToken(clone, closure)) {
                            pendingClosureCaptureFrames.back()
                                .borrowIds.push_back(clone.borrowId);
                        }
                    }
                }
                if (it->second.lexicalBorrow.has_value() &&
                    it->second.lexicalBorrow->rootBindingIdentity
                            .rfind("static:", 0) == 0) {
                    BorrowToken rootToken =
                        *it->second.lexicalBorrow;
                    rootToken.viewKind = "ref";
                    rootToken.borrowId = nextBorrowId++;
                    rootToken.reborrowAncestorIds = {
                        it->second.lexicalBorrow->borrowId};
                    rootToken.carrierBindingKey.clear();
                    rootToken.originSpan = closure->span;
                    if (acquireBorrowToken(rootToken, closure)) {
                        pendingClosureCaptureFrames.back().borrowIds
                            .push_back(rootToken.borrowId);
                    }
                }
            }
        }
        // Stamp this capture's guard tokens with the
        // binding they were captured from: the token root
        // is the ultimate owner, but a pick-pattern or
        // carrier binding nested inside a branch dies at
        // the branch end even when the owner (and a
        // container the closure is stored into) lives in
        // the outer scope, so the escape scope check must
        // measure the capture binding's depth, not only
        // the owner's (`Map.get`/`get_mut` Some(cell)
        // move capture stored into an outer Vec, then
        // insert/remove on the Map).
        {
            const auto& frameIds =
                pendingClosureCaptureFrames.back().borrowIds;
            std::unordered_set<size_t> captureIds;
            for (size_t i = captureTokenStart;
                 i < frameIds.size(); ++i) {
                captureIds.insert(frameIds[i]);
            }
            if (!captureIds.empty()) {
                for (auto& [ownerName, ownerState] : varStates) {
                    (void)ownerName;
                    ownerState.activeBorrows.updateIf(
                        [&](const BorrowToken& active) {
                            return captureIds.count(
                                       active.borrowId) != 0;
                        },
                        [&](BorrowToken& active) {
                            active.captureSourceName = name;
                            active.captureSourceBindingIdentity =
                                captureSourceIdentity;
                        });
                }
                for (auto& [orphan, ownerDepth] :
                     orphanedCaptureTokens) {
                    (void)ownerDepth;
                    if (captureIds.count(orphan.borrowId)) {
                        orphan.captureSourceName = name;
                        orphan.captureSourceBindingIdentity =
                            captureSourceIdentity;
                    }
                }
            }
        }
    }

    // Check the body once, in its own state snapshot: moves
    // inside the body must not consume outer bindings, and the
    // parameters/captures are the body's tracked variables.
    const auto outerStates = varStates;
    const bool outerReachable = pathReachable;
    enterScope(closure->bodyBlock.get(), ScopeKind::FunctionBoundary);
    const ResolvedType closureType = typeOfExpr(expr);
    for (size_t i = 0; i < closure->params.size(); ++i) {
        TrackedVar paramState;
        paramState.type = i + 1 < closureType.params.size()
            ? closureType.params[i]
            : makeUnknownType();
        paramState.storageState = StorageState::Initialized;
        paramState.backendBindingKey = closure->params[i].backendBindingKey;
        defineTrackedVar(closure->params[i].name, paramState);
    }
    for (const auto& [name, state] : captureStates) {
        TrackedVar captureState = state;
        captureState.storageState = StorageState::Initialized;
        captureState.activeBorrows.clear();
        captureState.lexicalBorrow.reset();
        captureState.isClosureCapture = true;
        defineTrackedVar(name, captureState);
    }
    // The tail expression is the closure's return value, so it is
    // a consume context exactly like a function tail/return:
    // owned projections (index/field) cannot move out, whole
    // captures cannot move out (the closure can be called again),
    // while whole parameters and fresh locals move freely.
    const ResolvedType returnType = closureType.params.size() > closure->params.size()
        ? closureType.params.back()
        : (closure->bodyExpr ? typeOfExpr(closure->bodyExpr.get()) : makeUnknownType());
    ++closureBodyDepth;
    if (closure->bodyExpr) {
        const size_t closureFrameDepth =
            pendingClosureCaptureFrames.size();
        markSelfGuardedTransfer(closure->bodyExpr.get());
        const auto returnBoundCalls =
            registerReturnBoundStores(
                closure->bodyExpr.get());
        checkExpr(closure->bodyExpr.get(), returnType.isOwned());
        checkReturnClosureEscape(
            closure, closure->bodyExpr.get(), closureFrameDepth);
        unregisterReturnBoundStores(returnBoundCalls);
    }
    if (closure->bodyBlock) {
        for (size_t i = 0; i < closure->bodyBlock->statements.size(); ++i) {
            Stmt* statement = closure->bodyBlock->statements[i].get();
            if (i + 1 == closure->bodyBlock->statements.size() && returnType.isOwned()) {
                if (auto* tail = dynamic_cast<ExprStmt*>(statement); tail && tail->expr) {
                    const ResolvedType tailType = typeOfExpr(tail->expr.get());
                    if (tailType.isOwned()) {
                        const size_t closureFrameDepth =
                            pendingClosureCaptureFrames.size();
                        const auto returnBoundCalls =
                            registerReturnBoundStores(
                                tail->expr.get());
                        checkExpr(tail->expr.get(), true);
                        checkReturnClosureEscape(
                            tail, tail->expr.get(),
                            closureFrameDepth);
                        unregisterReturnBoundStores(
                            returnBoundCalls);
                        continue;
                    }
                }
            }
            checkStmt(statement);
        }
    }
    --closureBodyDepth;
    exitScope();
    varStates = outerStates;
    pathReachable = outerReachable;
    return;
}

void OwnershipChecker::checkBinaryExpr(
    BinaryExpr* binary, Expr* expr, bool isConsume) {
    std::string opMethod;
    if (binary->op == "+") opMethod = "add";
    else if (binary->op == "-") opMethod = "sub";
    else if (binary->op == "*") opMethod = "mul";
    else if (binary->op == "/") opMethod = "div";
    else if (binary->op == "==" || binary->op == "!=") opMethod = "equal";
    else if (binary->op == "<" || binary->op == ">" || binary->op == "<=" || binary->op == ">=") opMethod = "compare";

    const ResolvedType leftType = typeOfExpr(binary->left.get());
    const FunctionSignature* operatorSignature = nullptr;
    if (!opMethod.empty() && !leftType.isUnknown()) {
        operatorSignature = semantic->lookupFunctionSignature(leftType.name + "." + opMethod);
    }

    if (binary->op == "and" || binary->op == "or") {
        checkExpr(binary->left.get(), false);
        if (const auto literal = literalBoolCondition(binary->left.get())) {
            const bool evaluatesRight = binary->op == "and" ? *literal : !*literal;
            if (evaluatesRight) {
                checkExpr(binary->right.get(), false);
            }
            return;
        }

        // The right operand may never evaluate, so the state
        // after the operator is the join of the skipped path
        // (state before the right operand) and the evaluated
        // path (state after it) -- the same merge an `if`
        // without `else` performs. Keeping only the evaluated
        // state treated an assignment in the right operand as
        // definite, so a read of a still-uninitialized `var`
        // or deferred `val` after the operator passed `check`
        // and only failed in the backend. The join makes it
        // maybe-uninitialized (CAT0200 at the read) and makes
        // an owned value assigned only there drop
        // conditionally at scope exit.
        const auto beforeRight = varStates;
        const bool beforeReachable = pathReachable;
        checkExpr(binary->right.get(), false);
        const bool rightReachable = pathReachable;
        bool hasConditionalMove = false;
        for (const auto& [name, before] : beforeRight) {
            const auto after = varStates.find(name);
            if (after != varStates.end() && isTrackedOwned(before.type) &&
                before.storageState == StorageState::Initialized && after->second.storageState == StorageState::Moved) {
                reportError(
                    binary,
                    "Short-circuit right operand may conditionally move owned value -> " + name +
                        "; use an explicit `if` for this ownership transfer.");
                hasConditionalMove = true;
            }
        }
        if (hasConditionalMove || !rightReachable) {
            // A conditional move is already an error; a right
            // operand that never falls through (every evaluated
            // path returns/stops) leaves only the skipped path.
            varStates = beforeRight;
        } else {
            auto merged = retainExistingStates(beforeRight, varStates);
            for (auto& [name, state] : merged) {
                mergeTrackedState(state, beforeRight.at(name));
            }
            varStates = std::move(merged);
        }
        // The skipped path always flows out of a non-literal
        // short-circuit, even when the evaluated path diverges.
        pathReachable = beforeReachable;
        return;
    }

    if (operatorSignature != nullptr) {
        // Plain-`fn` provenance alias between the
        // operands, recorded before either evaluates.
        const ProvParamCallFrame provFrame =
            provParamScanBinary(binary);
        if (!provFrame.aliases.empty()) {
            provParamDeferStack.push_back(provFrame.aliases);
        }
        // Binary operator lowering is an implicit method call. Apply the
        // same receiver/argument ownership contract as checkCallExpr so
        // an owned shape field cannot bypass the projection guard, and a
        // by-value operand is consumed when its signature requires it.
        const ResolvedType receiverType = operatorSignature->receiverType.value_or(makeUnknownType());
        if (isBorrowCarrierType(receiverType)) {
            // Same evaluation order as call arguments: the
            // operand borrow exists only after the operand
            // evaluates (a nested downgrade temporary ends
            // its `ref mut` source first), then stays live
            // across the other operand and the implicit call.
            checkExpr(binary->left.get(), false);
            acquireView(binary->left.get(), receiverType);
        } else {
            checkExpr(binary->left.get(), receiverType.isOwned());
        }

        const ResolvedType parameterType = operatorSignature->paramTypes.empty()
            ? makeUnknownType()
            : operatorSignature->paramTypes.front();
        if (isBorrowCarrierType(parameterType)) {
            checkExpr(binary->right.get(), false);
            acquireView(binary->right.get(), parameterType);
            releaseView(binary->right.get(), parameterType);
        } else {
            checkExpr(binary->right.get(), parameterType.isOwned());
        }
        // Both operands remain live for the implicit call. In particular,
        // the right operand must not move or mutably borrow the receiver
        // while the left operand's view is still required by the callee.
        if (isBorrowCarrierType(receiverType)) {
            releaseView(binary->left.get(), receiverType);
        }
        provParamCheckBinary(binary, provFrame);
        if (!provFrame.aliases.empty()) {
            provParamDeferStack.pop_back();
        }
        // The implicit operator call claims through
        // its implementation (integrasi44 audit).
        checkImplicitClaimExpr(
            binary,
            {binary->left.get(), binary->right.get()});
        return;
    }

    checkExpr(binary->left.get(), false);
    if (binary->op != "is") {
        // `value is variant`: the right side is a variant tag,
        // not a value, and the test does not consume the choice.
        checkExpr(binary->right.get(), false);
    }
    // A bound-generic or derived operator method is
    // still an implicit call (integrasi44 audit).
    checkImplicitClaimExpr(
        binary,
        {binary->left.get(), binary->right.get()});
    return;
}
void OwnershipChecker::checkExpr(Expr* expr, bool isConsume) {
    if (!pathReachable) {
        return;
    }

    if (auto* ifExpr = dynamic_cast<IfExpr*>(expr)) {
        checkIfExpr(ifExpr, expr, isConsume);
        return;
    }
    if (auto* pickExpr = dynamic_cast<PickExpr*>(expr)) {
        checkPickExpr(pickExpr, expr, isConsume);
        return;
    }
    if (auto* fstring = dynamic_cast<FStringExpr*>(expr)) {
        // Interpolation borrows each value for its Show conversion;
        // it never consumes the interpolated owner.
        std::vector<const Expr*> inputs;
        for (auto& part : fstring->parts) {
            if (part.expr) {
                checkExpr(part.expr.get(), false);
                inputs.push_back(part.expr.get());
            }
        }
        // The Show conversion runs user code and may
        // claim a static Pool (integrasi44 audit).
        checkImplicitClaimExpr(fstring, inputs);
        return;
    }

    if (auto* closure = dynamic_cast<ClosureExpr*>(expr)) {
        checkClosureExpr(closure, expr, isConsume);
        return;
    }
    if (auto* tuple = dynamic_cast<TupleExpr*>(expr)) {
        const ResolvedType tupleType = typeOfExpr(expr);
        const bool consumeElements = isConsume && tupleType.isOwned();
        if (consumeElements) {
            std::vector<Expr*> elements;
            for (auto& element : tuple->elements) {
                elements.push_back(element.get());
            }
            markAggregateTransfers(elements);
        }
        for (auto& element : tuple->elements) {
            const ResolvedType elementType = typeOfExpr(element.get());
            checkExpr(element.get(), consumeElements && elementType.isOwned());
        }
        return;
    }

    if (auto* array = dynamic_cast<ArrayExpr*>(expr)) {
        {
            std::vector<Expr*> elements;
            for (auto& element : array->elements) {
                elements.push_back(element.get());
            }
            markAggregateTransfers(elements);
        }
        std::vector<const Expr*> inputs;
        for (auto& element : array->elements) {
            const ResolvedType elementType = typeOfExpr(element.get());
            checkExpr(element.get(), elementType.isOwned());
            inputs.push_back(element.get());
        }
        // A Set/Map literal hashes and compares its
        // keys as it builds (integrasi44 audit).
        if (array->isSet || array->isMap) {
            checkImplicitClaimExpr(array, inputs);
        }
        return;
    }

    if (auto* ident = dynamic_cast<IdentExpr*>(expr)) {
        const auto it = varStates.find(ident->name);
        if (it == varStates.end()) {
            return;
        }

        auto& state = it->second;
        if (!isDefinitelyInitialized(state.storageState)) {
            reportError(ident, unavailableValueMessage(state.storageState, ident->name));
            return;
        }

        if (isConsume && isTrackedOwned(state.type)) {
            recordDropFlagClear(ident, ident->name, state);
            rejectCaptureMove(ident, ident->name, state);
            // A plain closure binding extracted from an
            // aggregate holds a copy of the handle while
            // the aggregate owns the environment
            // (envguard/aggregate root naming another
            // binding): transferring the copy out would
            // drop that environment under the aggregate.
            // Moving a whole aggregate is exempt: its
            // elements travel together.
            if (state.type->name == "Fn") {
                const std::string carrierKey =
                    ident->backendBindingKey.empty()
                        ? state.backendBindingKey.str()
                        : ident->backendBindingKey;
                bool extracted = false;
                for (const auto& [ownerName, ownerState] :
                     varStates) {
                    (void)ownerName;
                    for (const BorrowToken& active :
                         ownerState.activeBorrows) {
                        if (active.carrierBindingKey !=
                                carrierKey ||
                            carrierKey.empty()) {
                            continue;
                        }
                        const std::string& root =
                            active.rootBindingIdentity;
                        if ((root.rfind("envguard:", 0) == 0 &&
                             root != "envguard:" + carrierKey) ||
                            (root.rfind("aggregate:", 0) == 0 &&
                             root !=
                                 "aggregate:" + carrierKey)) {
                            extracted = true;
                        }
                    }
                }
                if (extracted) {
                    reportError(
                        ident,
                        "Cannot transfer a closure extracted "
                        "from its aggregate: the copy shares "
                        "the environment the aggregate owns, "
                        "so consuming the copy could drop "
                        "that environment while the "
                        "aggregate is still alive. Hint: "
                        "call the closure through the "
                        "aggregate, or move the whole "
                        "aggregate.");
                }
            }
            // The aggregate's own envguard/maker-pair stamp
            // travels with a whole-aggregate move; only a
            // real view borrow blocks it.
            const BorrowToken* moveBorrow = nullptr;
            for (const BorrowToken& active :
                 state.activeBorrows) {
                const std::string& root =
                    active.rootBindingIdentity;
                if (active.carrierBindingKey ==
                        state.backendBindingKey &&
                    (root == "envguard:" +
                                 state.backendBindingKey ||
                     root == "aggregate:" +
                                 state.backendBindingKey)) {
                    continue;
                }
                moveBorrow = &active;
                break;
            }
            if (moveBorrow &&
                !consumeAggregateTransfer(ident) &&
                !provParamDeferMove(ident->name,
                                    state.bindingIdentity,
                                    state.activeBorrows) &&
                claimStoredGuardReport(state)) {
                if (const auto* borrow = moveBorrow) {
                    const auto origin = borrowOrigin(*borrow);
                    if (origin.has_value()) {
                        reportError(ident->span, ownerConflictMessage(ident->name, *borrow, "move"),
                            "move occurs here", {DiagnosticLabel{*origin, "borrow starts here", {}}});
                    } else {
                        reportError(ident, ownerConflictMessage(ident->name, *borrow, "move"));
                    }
                } else {
                    reportError(ident, "Cannot move `" + ident->name + "` while a view of it is still in use. Hint: finish using the view first, move a `clone()` instead, or restructure so the move happens after the view's scope ends.");
                }
            }
            state.storageState = StorageState::Moved;
            state.activeBorrows.clear();
        }
        return;
    }

    if (auto* unary = dynamic_cast<UnaryExpr*>(expr)) {
        checkExpr(unary->operand.get(), false);
        return;
    }

    if (auto* binary = dynamic_cast<BinaryExpr*>(expr)) {
        checkBinaryExpr(binary, expr, isConsume);
        return;
    }
    if (auto* index = dynamic_cast<IndexExpr*>(expr)) {
        // Indexing borrows the element (PRD section 22 point 5);
        // it never moves it out. Consuming an owned element
        // through an index would leave a dropped hole behind, so
        // it is rejected with the one way out: replace.
        const ResolvedType elementType = typeOfExpr(expr);
        // A closure element copies its handle out of the
        // container; the container keeps its own handle and
        // the provenance guard clones to the new binding.
        if (isConsume && elementType.isOwned() &&
            elementType.name != "Fn") {
            reportError(
                index,
                "Indexing borrows the element; it does not move it out. "
                "Hint: borrow it with `ref values[i]`, or take it out with "
                "`values.replace(i, new_value)`, which returns the old element.");
        }
        if (isConsume && elementType.name == "Fn") {
            rejectFnExtractionTransfer(expr,
                                       index->object.get());
        }
        checkExpr(index->object.get(), false);
        checkExpr(index->index.get(), false);
        return;
    }

    if (auto* borrow = dynamic_cast<BorrowExpr*>(expr)) {
        checkExpr(borrow->target.get(), false);
        return;
    }

    if (auto* call = dynamic_cast<CallExpr*>(expr)) {
        checkCallExpr(call);
        return;
    }

    if (auto* shapeInit = dynamic_cast<ShapeInitExpr*>(expr)) {
        {
            std::vector<Expr*> elements;
            for (auto& field : shapeInit->fields) {
                elements.push_back(field.value.get());
            }
            markAggregateTransfers(elements);
        }
        for (auto& field : shapeInit->fields) {
            const ResolvedType fieldType = typeOfExpr(field.value.get());
            checkExpr(field.value.get(), fieldType.isOwned());
        }
        return;
    }

    if (auto* member = dynamic_cast<MemberExpr*>(expr)) {
        const ResolvedType memberType = typeOfExpr(expr);
        const ResolvedType objectType = typeOfExpr(member->object.get());
        if (isConsume && memberType.isOwned() &&
            memberType.name != "Fn" && objectType.name == "Tuple") {
            reportError(
                member,
                "Cannot move an owned tuple field through numeric projection; destructure the tuple instead.");
            checkExpr(member->object.get(), false);
            return;
        }
        // Ownership and drop scheduling track whole bindings, not field paths.
        // Consuming the root here would suppress drops for its other fields;
        // projecting from a temporary can instead drop the extracted payload.
        // A closure field copies its handle out of the
        // shape; the shape keeps its own handle and the
        // provenance guard clones to the new binding
        // (integration batch 34).
        if (isConsume && memberType.isOwned() &&
            memberType.name != "Fn") {
            reportError(
                member,
                "Cannot move an owned shape field through projection; partial moves are not supported. "
                "Hint: borrow the field, call `clone()` for an explicit copy, or move the complete shape.");
            checkExpr(member->object.get(), false);
            return;
        }
        if (isConsume && memberType.name == "Fn") {
            rejectFnExtractionTransfer(expr,
                                       member->object.get());
        }
        checkExpr(member->object.get(),
                  isConsume && memberType.isOwned() &&
                      memberType.name != "Fn");
        return;
    }
}

} // namespace claw::frontend
