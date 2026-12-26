#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>


namespace claw::frontend {

using namespace ownership_detail;

void OwnershipChecker::enterScope(const BlockStmt* block, ScopeKind kind) {
    ScopeFrame frame;
    frame.block = block;
    frame.kind = kind;
    scopeStack.push_back(std::move(frame));
}

void OwnershipChecker::exitScope() {
    if (scopeStack.empty()) {
        return;
    }

    auto frame = std::move(scopeStack.back());
    const size_t frameDepth = scopeStack.size() - 1;
    scopeStack.pop_back();

    // Preserve still-pending capture tokens rooted at bindings
    // of this frame: their owner is gone, but the closure value
    // may still flow to an outer carrier or a return, and that
    // escape must stay visible (see orphanedCaptureTokens).
    {
        std::unordered_set<size_t> pendingIds;
        for (const auto& pending : pendingClosureCaptureFrames) {
            pendingIds.insert(pending.borrowIds.begin(),
                              pending.borrowIds.end());
        }
        if (!pendingIds.empty()) {
            for (const auto& binding : frame.bindings) {
                const auto current = varStates.find(binding.name);
                if (current == varStates.end() ||
                    current->second.bindingIdentity !=
                        binding.bindingIdentity) {
                    continue;
                }
                for (const BorrowToken& active :
                     current->second.activeBorrows) {
                    if (pendingIds.count(active.borrowId) &&
                        active.carrierBindingKey.empty()) {
                        orphanedCaptureTokens.emplace_back(
                            active, frameDepth);
                    }
                }
            }
        }
    }

    std::vector<DropAction> drops;
    for (auto it = frame.bindings.rbegin(); it != frame.bindings.rend(); ++it) {
        auto current = varStates.find(it->name);
        if (current != varStates.end()) {
            // A closure capture lives in the closure environment and
            // drops with the closure value, never at the end of one
            // call of the body.
            if (!current->second.isClosureCapture &&
                (shouldScheduleDrop(current->second) ||
                 shouldScheduleConditionalDrop(current->second))) {
                drops.push_back(DropAction{
                    it->name, current->second.type, current->second.backendBindingKey,
                    shouldScheduleConditionalDrop(current->second)});
            }
            releaseLexicalBorrow(current->second);
            // Every other token this carrier acquired (closure
            // captures adopted by a container binding, the
            // multi-root tokens of a closure-call result) ends
            // with the carrier's scope too; an escaped clone
            // adopted by an outer binding carries that
            // binding's key and stays guarded.
            if (current->second.bindingIdentity == it->bindingIdentity) {
                releaseClosureCaptureTokens(
                    current->second.backendBindingKey);
            }
        }

        if (it->previousState.has_value()) {
            varStates[it->name] = *it->previousState;
        } else {
            varStates.erase(it->name);
        }
    }

    if (frame.block && !drops.empty()) {
        ownershipResult.dropsAtBlockEnd[frame.block] = std::move(drops);
    }
}

void OwnershipChecker::defineTrackedVar(const std::string& name, const TrackedVar& state) {
    TrackedVar storedState = state;
    storedState.definedLoopDepth = loopDepth;
    if (storedState.bindingIdentity.empty()) {
        storedState.bindingIdentity = "ownership-binding-" + std::to_string(nextBindingIdentity++);
    }
    if (!scopeStack.empty()) {
        ScopeBinding binding;
        binding.name = name;
        binding.bindingIdentity = storedState.bindingIdentity;
        const auto existing = varStates.find(name);
        if (existing != varStates.end()) {
            binding.previousState = existing->second;
        }
        scopeStack.back().bindings.push_back(std::move(binding));
    }
    varStates[name] = std::move(storedState);
}

std::optional<std::pair<size_t, size_t>> OwnershipChecker::findBindingPosition(std::string_view identity) const {
    if (identity.empty()) {
        return std::nullopt;
    }
    for (size_t depth = scopeStack.size(); depth > 0; --depth) {
        const auto& bindings = scopeStack[depth - 1].bindings;
        for (size_t index = bindings.size(); index > 0; --index) {
            if (bindings[index - 1].bindingIdentity == identity) {
                return std::pair<size_t, size_t>{depth - 1, index - 1};
            }
        }
    }
    return std::nullopt;
}

bool OwnershipChecker::borrowFitsBindingScope(
    const BorrowToken& token,
    const std::pair<size_t, size_t>& target) const {
    // A static Pool root lives for the whole program, so a
    // `take()` handle fits any local binding scope; the
    // exclusivity conflict between two live handles is the
    // borrow-token check, not a scope escape.
    if (token.rootBindingIdentity.rfind("static:", 0) == 0) {
        return true;
    }
    const auto owner = findBindingPosition(token.rootBindingIdentity);
    if (!owner.has_value()) {
        return false;
    }
    return owner->first < target.first ||
        (owner->first == target.first && owner->second < target.second);
}

void OwnershipChecker::recordDropBeforeStmt(
    const Stmt* stmt,
    const std::string& name,
    const ResolvedType& type,
    const std::string& bindingKey,
    bool conditional) {
    if (!stmt) {
        return;
    }
    ownershipResult.dropsBeforeStmt[stmt].push_back(
        DropAction{name, type, bindingKey, conditional});
}

void OwnershipChecker::recordDropFlagClear(
    const Expr* expr, const std::string& name, const TrackedVar& state) {
    if (!expr || inSyntheticCaptureCheck || state.isClosureCapture ||
        !isTrackedOwned(state.type)) {
        return;
    }
    auto& clears = ownershipResult.dropFlagClears[expr];
    const DropFlagClear clear{name, state.backendBindingKey};
    if (std::find_if(clears.begin(), clears.end(), [&](const DropFlagClear& existing) {
            return existing.name == clear.name &&
                existing.bindingKey == clear.bindingKey;
        }) == clears.end()) {
        clears.push_back(clear);
    }
}

std::vector<DropAction> OwnershipChecker::collectUnwindDrops(std::optional<ScopeKind> stopAfterKind) const {
    std::vector<DropAction> drops;
    auto stateMap = varStates;

    for (auto frameIt = scopeStack.rbegin(); frameIt != scopeStack.rend(); ++frameIt) {
        for (auto bindingIt = frameIt->bindings.rbegin(); bindingIt != frameIt->bindings.rend(); ++bindingIt) {
            auto current = stateMap.find(bindingIt->name);
            if (current != stateMap.end()) {
                // Captures drop with the closure value, not on a
                // return/try unwind out of one call (see exitScope).
                if (!current->second.isClosureCapture &&
                    (shouldScheduleDrop(current->second) ||
                     shouldScheduleConditionalDrop(current->second))) {
                    drops.push_back(DropAction{
                        bindingIt->name, current->second.type,
                        current->second.backendBindingKey,
                        shouldScheduleConditionalDrop(current->second)});
                }
                if (current->second.lexicalBorrow.has_value()) {
                    releaseBorrowTokenInStateMap(stateMap, *current->second.lexicalBorrow);
                }
            }

            if (bindingIt->previousState.has_value()) {
                stateMap[bindingIt->name] = *bindingIt->previousState;
            } else {
                stateMap.erase(bindingIt->name);
            }
        }

        // A return/try unwind never crosses a function boundary:
        // inside a closure body it drops the body's locals and
        // parameters, never the enclosing function's bindings.
        if (frameIt->kind == ScopeKind::FunctionBoundary ||
            (stopAfterKind.has_value() && frameIt->kind == *stopAfterKind)) {
            break;
        }
    }

    return drops;
}

} // namespace claw::frontend
