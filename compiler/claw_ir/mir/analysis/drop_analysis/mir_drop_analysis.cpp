#include "claw_ir/mir/analysis/drop_analysis/mir_drop_analysis.h"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

namespace claw::frontend::mir_analysis {

namespace {

// May-state bitmask for one binding.
enum StateBits : uint8_t {
    kUninitialized = 1 << 0,
    kLive = 1 << 1,
    kDropped = 1 << 2,
};

// Dense state, like the move analysis: binding keys are
// interned to ids once and a state is one byte per key, so
// copying/joining a state per block per fixpoint pass is
// linear with a tiny constant instead of quadratic in
// string-keyed map copies (sequential picks).
using StateMap = std::vector<uint8_t>;
using KeyIndex = std::unordered_map<std::string, size_t>;

size_t keyId(const KeyIndex& keyIndex, const std::string& key) {
    const auto found = keyIndex.find(key);
    return found == keyIndex.end() ? SIZE_MAX : found->second;
}

struct BindingInfo {
    std::string displayName;
    bool definedInFunction = false;
};

struct EventSink {
    // When false, transfer runs silently (fixpoint iteration);
    // findings are only recorded on the final pass over converged
    // entry states, so each defect is reported exactly once.
    bool record = false;
    std::vector<MirFinding>* findings = nullptr;
    const std::string* moduleName = nullptr;
    const MirFunction* fn = nullptr;
    const MirBlock* block = nullptr;
    const std::unordered_map<std::string, BindingInfo>* bindings = nullptr;

    void report(
        MirFindingSeverity severity,
        const std::string& code,
        IrSpan span,
        const std::string& bindingKey,
        const std::string& message) const {
        if (!record) {
            return;
        }
        MirFinding finding;
        finding.severity = severity;
        finding.code = code;
        finding.moduleName = *moduleName;
        finding.functionName = fn->name;
        finding.blockLabel = block->label;
        finding.span = span;
        finding.bindingKey = bindingKey;
        finding.message = message;
        findings->push_back(std::move(finding));
    }

    std::string display(const std::string& key) const {
        const auto found = bindings->find(key);
        if (found != bindings->end() && !found->second.displayName.empty()) {
            return "'" + found->second.displayName + "'";
        }
        return "a binding";
    }
};

uint8_t stateOf(const StateMap& state, size_t id) {
    return id == SIZE_MAX || id >= state.size() ? uint8_t{0}
                                                : state[id];
}

void checkUse(
    const EventSink& sink,
    const StateMap& state,
    const KeyIndex& keyIndex,
    const std::string& key,
    IrSpan span) {
    if (key.empty()) {
        return;
    }
    const uint8_t bits = stateOf(state, keyId(keyIndex, key));
    if (bits == kDropped) {
        sink.report(MirFindingSeverity::Definite, "use-after-drop", span, key,
                    sink.display(key) + " is used after its value was dropped");
    } else if (bits & kDropped) {
        sink.report(MirFindingSeverity::Note, "maybe-use-after-drop", span, key,
                    sink.display(key) +
                        " may be used after its value was dropped on some path");
    } else if (bits == kUninitialized) {
        sink.report(MirFindingSeverity::Definite, "use-of-uninitialized", span,
                    key,
                    sink.display(key) + " is used before it is initialized");
    } else if (bits & kUninitialized) {
        sink.report(MirFindingSeverity::Note, "maybe-use-of-uninitialized",
                    span, key,
                    sink.display(key) +
                        " may be used before it is initialized on some path");
    }
}

void applyDrop(
    const EventSink& sink,
    StateMap& state,
    const KeyIndex& keyIndex,
    const std::string& key,
    IrSpan span) {
    if (key.empty()) {
        return;
    }
    const size_t id = keyId(keyIndex, key);
    const uint8_t bits = stateOf(state, id);
    if (bits == kDropped) {
        sink.report(MirFindingSeverity::Definite, "double-drop", span, key,
                    sink.display(key) + " is dropped more than once");
    } else if (bits & kDropped) {
        sink.report(MirFindingSeverity::Note, "maybe-double-drop", span, key,
                    sink.display(key) +
                        " may be dropped more than once on some path");
    } else if (bits == kUninitialized) {
        sink.report(MirFindingSeverity::Definite, "drop-of-uninitialized",
                    span, key,
                    sink.display(key) + " is dropped before it is initialized");
    } else if (bits & kUninitialized) {
        sink.report(MirFindingSeverity::Note, "maybe-drop-of-uninitialized",
                    span, key,
                    sink.display(key) +
                        " may be dropped before it is initialized on some path");
    }
    if (id != SIZE_MAX) state[id] = kDropped;
}

void checkValueUse(
    const EventSink& sink,
    StateMap& state,
    const KeyIndex& keyIndex,
    const MirValue& value,
    IrSpan span) {
    checkUse(sink, state, keyIndex, value.bindingKey, span);
    // Borrowed temporary owners are dropped once this instruction
    // has consumed the borrow.
    for (const MirTemporaryDrop& owner : value.borrowedOwners) {
        applyDrop(sink, state, keyIndex, owner.bindingKey, span);
    }
}

void define(StateMap& state, const KeyIndex& keyIndex,
            const std::string& key, uint8_t bits) {
    if (const size_t id = keyId(keyIndex, key); id != SIZE_MAX) {
        state[id] = bits;
    }
}

// Transfers one block. Returns the block-end state; try failure
// snapshots (state at the try, with the fail binding live) are
// written into trySnapshots keyed by instruction index.
StateMap transferBlock(
    const EventSink& sink,
    const MirBlock& block,
    StateMap state,
    const KeyIndex& keyIndex,
    std::unordered_map<size_t, StateMap>& trySnapshots) {
    for (size_t i = 0; i < block.insts.size(); ++i) {
        const MirInst& inst = block.insts[i];
        const IrSpan span = std::visit(
            [](const auto& value) { return value.span; }, inst);
        if (const auto* bind = std::get_if<MirBindingInst>(&inst)) {
            if (bind->init.has_value()) {
                checkValueUse(sink, state, keyIndex, *bind->init, span);
            }
            define(state, keyIndex, bind->bindingKey,
                   bind->init.has_value() ? kLive : kUninitialized);
        } else if (const auto* store = std::get_if<MirStoreInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, store->value, span);
            // A store through a borrow reinitializes the pointee:
            // assignment to a mutated closure capture drops the
            // old captured value, then stores the new one through
            // the environment slot, and the capture is live again
            // for the next call. The carrier borrow's own validity
            // is the frontend borrow checker's fact, not a drop
            // state of the pointee.
            define(state, keyIndex, store->targetBindingKey, kLive);
        } else if (const auto* store = std::get_if<MirStoreFieldInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, store->object, span);
            checkValueUse(sink, state, keyIndex, store->value, span);
        } else if (const auto* store = std::get_if<MirStoreIndexInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, store->object, span);
            checkValueUse(sink, state, keyIndex, store->index, span);
            checkValueUse(sink, state, keyIndex, store->value, span);
        } else if (const auto* ret = std::get_if<MirReturnInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, ret->value, span);
        } else if (const auto* discard = std::get_if<MirDiscardInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, discard->value, span);
        } else if (const auto* drop = std::get_if<MirDropInst>(&inst)) {
            if (drop->conditional) {
                // The hidden drop flag decides: present values
                // drop, absent ones do not. Afterwards the
                // binding is absent on every path.
                if (const size_t id =
                        keyId(keyIndex, drop->bindingKey);
                    id != SIZE_MAX) {
                    state[id] = kDropped;
                }
            } else {
                applyDrop(sink, state, keyIndex, drop->bindingKey, span);
            }
        } else if (std::get_if<MirDropFlagInst>(&inst)) {
            // Flag store only; the binding state itself is
            // tracked by the binding/store/drop events.
        } else if (const auto* branch = std::get_if<MirBranchInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, branch->condition, span);
        } else if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, scan->iterable, span);
            // Item/index are defined on the body edge (see edgeState).
        } else if (const auto* scan = std::get_if<MirScanInitInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, scan->iterable, span);
        } else if (const auto* pick = std::get_if<MirPickInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, pick->value, span);
            // Case bindings are defined on their case edge.
        } else if (const auto* tryInst = std::get_if<MirTryInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, tryInst->value, span);
            if (!tryInst->failLabel.empty()) {
                StateMap failState = state;
                define(failState, keyIndex, tryInst->failBindingKey, kLive);
                trySnapshots[i] = std::move(failState);
            }
            define(state, keyIndex, tryInst->okBindingKey, kLive);
        } else if (const auto* choice = std::get_if<MirChoiceMakeInst>(&inst)) {
            for (const MirValue& payload : choice->payloads) {
                checkValueUse(sink, state, keyIndex, payload, span);
            }
        } else if (const auto* call = std::get_if<MirCallInst>(&inst)) {
            if (call->builtinReceiver.has_value()) {
                checkValueUse(sink, state, keyIndex, *call->builtinReceiver, span);
            }
            for (const MirValue& arg : call->args) {
                checkValueUse(sink, state, keyIndex, arg, span);
            }
        } else if (const auto* field = std::get_if<MirFieldInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, field->object, span);
        } else if (const auto* index = std::get_if<MirIndexInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, index->object, span);
            checkValueUse(sink, state, keyIndex, index->index, span);
        } else if (const auto* unary = std::get_if<MirUnaryInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, unary->operand, span);
        } else if (const auto* binary = std::get_if<MirBinaryInst>(&inst)) {
            checkValueUse(sink, state, keyIndex, binary->left, span);
            checkValueUse(sink, state, keyIndex, binary->right, span);
        }
        // Goto/stop/skip carry no operands.
    }
    return state;
}

// State flowing along one edge: block-end state, except try-fail
// edges snapshot at the try; pick/scan edges define their bindings.
StateMap edgeState(
    const MirFunction& fn,
    const MirEdge& edge,
    const StateMap& blockEnd,
    const KeyIndex& keyIndex,
    const std::unordered_map<size_t, StateMap>& trySnapshots) {
    if (edge.kind == MirEdgeKind::TryFail) {
        const auto found = trySnapshots.find(edge.instIndex);
        return found == trySnapshots.end() ? blockEnd : found->second;
    }
    StateMap state = blockEnd;
    if (edge.instIndex >= fn.blocks[edge.from].insts.size()) {
        return state; // fallthrough edge: no defining instruction
    }
    const MirInst& inst = fn.blocks[edge.from].insts[edge.instIndex];
    if (edge.kind == MirEdgeKind::PickCase) {
        if (const auto* pick = std::get_if<MirPickInst>(&inst);
            pick && edge.caseIndex < pick->cases.size()) {
            for (const std::string& key : pick->cases[edge.caseIndex].bindingKeys) {
                define(state, keyIndex, key, kLive);
            }
        }
    } else if (edge.kind == MirEdgeKind::ScanBody) {
        if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
            define(state, keyIndex, scan->itemBindingKey, kLive);
            define(state, keyIndex, scan->indexBindingKey, kLive);
        }
    }
    return state;
}

void noteBinding(
    std::unordered_map<std::string, BindingInfo>& bindings,
    const std::string& key,
    const std::string& displayName,
    bool definedInFunction) {
    if (key.empty()) {
        return;
    }
    BindingInfo& info = bindings[key];
    if (info.displayName.empty()) {
        info.displayName = displayName;
    }
    info.definedInFunction = info.definedInFunction || definedInFunction;
}

void noteValueBindings(
    std::unordered_map<std::string, BindingInfo>& bindings,
    const MirValue& value) {
    noteBinding(bindings, value.bindingKey, value.text, false);
    for (const MirTemporaryDrop& owner : value.borrowedOwners) {
        noteBinding(bindings, owner.bindingKey, owner.name, false);
    }
}

} // namespace

MirDropAnalysisResult analyzeMirDrops(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg) {
    MirDropAnalysisResult result;
    if (fn.blocks.empty()) {
        return result;
    }

    std::unordered_map<std::string, BindingInfo> bindings;
    for (const MirBlock& block : fn.blocks) {
        for (const MirInst& inst : block.insts) {
            if (const auto* bind = std::get_if<MirBindingInst>(&inst)) {
                noteBinding(bindings, bind->bindingKey, bind->name, true);
                if (bind->init.has_value()) {
                    noteValueBindings(bindings, *bind->init);
                }
            } else if (const auto* store = std::get_if<MirStoreInst>(&inst)) {
                noteValueBindings(bindings, store->value);
                noteBinding(bindings, store->targetBindingKey, store->target,
                            !store->throughBorrow);
            } else if (const auto* drop = std::get_if<MirDropInst>(&inst)) {
                noteBinding(bindings, drop->bindingKey, drop->name, false);
                if (drop->bindingKey.empty()) {
                    ++result.untrackedDrops;
                } else {
                    ++result.trackedDrops;
                }
            } else if (const auto* pick = std::get_if<MirPickInst>(&inst)) {
                noteValueBindings(bindings, pick->value);
                for (const MirPickCase& pickCase : pick->cases) {
                    for (size_t i = 0; i < pickCase.bindingKeys.size(); ++i) {
                        noteBinding(
                            bindings, pickCase.bindingKeys[i],
                            i < pickCase.bindings.size() ? pickCase.bindings[i]
                                                         : std::string{},
                            true);
                    }
                }
            } else if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
                noteValueBindings(bindings, scan->iterable);
                noteBinding(bindings, scan->itemBindingKey, scan->itemName, true);
                noteBinding(bindings, scan->indexBindingKey, scan->indexName,
                            true);
            } else if (const auto* scan = std::get_if<MirScanInitInst>(&inst)) {
                noteValueBindings(bindings, scan->iterable);
            } else if (const auto* tryInst = std::get_if<MirTryInst>(&inst)) {
                noteValueBindings(bindings, tryInst->value);
                noteBinding(bindings, tryInst->okBindingKey, tryInst->okName,
                            true);
                noteBinding(bindings, tryInst->failBindingKey,
                            tryInst->failName, true);
            } else if (const auto* call = std::get_if<MirCallInst>(&inst)) {
                if (call->builtinReceiver.has_value()) {
                    noteValueBindings(bindings, *call->builtinReceiver);
                }
                for (const MirValue& arg : call->args) {
                    noteValueBindings(bindings, arg);
                }
            }
            // Remaining operand positions are collected generically
            // below through a second sweep of value-bearing insts.
        }
    }
    // Generic operand sweep so no use site is missed for the
    // defined-in-function classification.
    const auto sweepValue = [&](const MirValue& value) {
        noteValueBindings(bindings, value);
    };
    for (const MirBlock& block : fn.blocks) {
        for (const MirInst& inst : block.insts) {
            if (const auto* v = std::get_if<MirStoreFieldInst>(&inst)) {
                sweepValue(v->object);
                sweepValue(v->value);
            } else if (const auto* v = std::get_if<MirStoreIndexInst>(&inst)) {
                sweepValue(v->object);
                sweepValue(v->index);
                sweepValue(v->value);
            } else if (const auto* v = std::get_if<MirReturnInst>(&inst)) {
                sweepValue(v->value);
            } else if (const auto* v = std::get_if<MirDiscardInst>(&inst)) {
                sweepValue(v->value);
            } else if (const auto* v = std::get_if<MirBranchInst>(&inst)) {
                sweepValue(v->condition);
            } else if (const auto* v = std::get_if<MirChoiceMakeInst>(&inst)) {
                for (const MirValue& payload : v->payloads) {
                    sweepValue(payload);
                }
            } else if (const auto* v = std::get_if<MirFieldInst>(&inst)) {
                sweepValue(v->object);
            } else if (const auto* v = std::get_if<MirIndexInst>(&inst)) {
                sweepValue(v->object);
                sweepValue(v->index);
            } else if (const auto* v = std::get_if<MirUnaryInst>(&inst)) {
                sweepValue(v->operand);
            } else if (const auto* v = std::get_if<MirBinaryInst>(&inst)) {
                sweepValue(v->left);
                sweepValue(v->right);
            }
        }
    }
    result.trackedBindings = bindings.size();

    KeyIndex index;
    index.reserve(bindings.size() * 2);
    StateMap entryState;
    entryState.reserve(bindings.size());
    for (const auto& [key, info] : bindings) {
        index.emplace(key, entryState.size());
        entryState.push_back(info.definedInFunction
                                 ? kUninitialized
                                 : kLive);
    }

    const size_t count = fn.blocks.size();
    std::vector<StateMap> inState(count);
    std::vector<bool> hasInState(count, false);
    inState[0] = entryState;
    hasInState[0] = true;

    EventSink sink;
    sink.moduleName = &moduleName;
    sink.fn = &fn;
    sink.bindings = &bindings;
    sink.findings = &result.findings;

    // Forward fixpoint in reverse postorder; unreachable blocks are
    // skipped (validation already notes them) so dead code cannot
    // manufacture definite findings.
    bool changed = true;
    while (changed) {
        changed = false;
        for (const size_t blockIndex : cfg.reversePostOrder) {
            if (!hasInState[blockIndex]) {
                continue;
            }
            sink.block = &fn.blocks[blockIndex];
            std::unordered_map<size_t, StateMap> trySnapshots;
            const StateMap endState = transferBlock(
                sink, fn.blocks[blockIndex], inState[blockIndex], index, trySnapshots);
            for (const size_t edgeIndex : cfg.successors[blockIndex]) {
                const MirEdge& edge = cfg.edges[edgeIndex];
                if (!edge.to.has_value() || !cfg.reachable[*edge.to]) {
                    continue;
                }
                const StateMap flowing =
                    edgeState(fn, edge, endState, index, trySnapshots);
                StateMap& target = inState[*edge.to];
                if (!hasInState[*edge.to]) {
                    target = flowing;
                    hasInState[*edge.to] = true;
                    changed = true;
                    continue;
                }
                for (size_t id = 0; id < flowing.size(); ++id) {
                    const uint8_t joined = target[id] | flowing[id];
                    if (joined != target[id]) {
                        target[id] = joined;
                        changed = true;
                    }
                }
            }
        }
    }

    // Final recording pass over converged entry states.
    sink.record = true;
    for (const size_t blockIndex : cfg.reversePostOrder) {
        if (!hasInState[blockIndex]) {
            continue;
        }
        sink.block = &fn.blocks[blockIndex];
        std::unordered_map<size_t, StateMap> trySnapshots;
        (void)transferBlock(
            sink, fn.blocks[blockIndex], inState[blockIndex], index, trySnapshots);
    }
    return result;
}

} // namespace claw::frontend::mir_analysis
