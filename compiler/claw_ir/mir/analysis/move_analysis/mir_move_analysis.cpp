#include "claw_ir/mir/analysis/move_analysis/mir_move_analysis.h"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace claw::frontend::mir_analysis {

namespace {

enum StateBits : uint8_t {
    kUninitialized = 1 << 0,
    kLive = 1 << 1,
    kMoved = 1 << 2,
    kDropped = 1 << 3,
};

// Dense state: binding keys are interned to ids once, and a
// state is one byte per key. The previous
// unordered_map<string, uint8_t> copied per block per
// fixpoint pass made sequential picks quadratic (400 picks
// ~0.7 s in this analysis alone); a byte-vector copy and
// join are linear in the key count with a tiny constant.
using StateMap = std::vector<uint8_t>;
using KeyIndex = std::unordered_map<std::string, size_t>;

size_t keyId(const KeyIndex& keyIndex, const std::string& key) {
    const auto found = keyIndex.find(key);
    return found == keyIndex.end() ? SIZE_MAX : found->second;
}

struct Sink {
    bool record = false;
    std::vector<MirFinding>* findings = nullptr;
    const std::string* moduleName = nullptr;
    const MirFunction* fn = nullptr;
    const MirBlock* block = nullptr;
    std::unordered_set<std::string> reported;

    void report(
        MirFindingSeverity severity,
        const std::string& code,
        const MirOperandEvent& event,
        const std::string& message) {
        if (!record) {
            return;
        }
        const std::string dedup = code + "|" + event.key + "|" +
            std::to_string(event.span.line) + ":" +
            std::to_string(event.span.column);
        if (!reported.insert(dedup).second) {
            return;
        }
        MirFinding finding;
        finding.severity = severity;
        finding.code = code;
        finding.moduleName = *moduleName;
        finding.functionName = fn->name;
        finding.blockLabel = block->label;
        finding.span = event.span;
        finding.bindingKey = event.key;
        finding.message = message;
        findings->push_back(std::move(finding));
    }
};

uint8_t stateOf(const StateMap& state, size_t id) {
    return id == SIZE_MAX || id >= state.size() ? uint8_t{0}
                                                : state[id];
}

std::string display(const MirOperandEvent& event) {
    return event.name.empty() ? std::string("a binding")
                              : "'" + event.name + "'";
}

void checkUse(Sink& sink, const StateMap& state, size_t id,
              const MirOperandEvent& event) {
    if (event.provenanceOnly || event.key.empty()) {
        return;
    }
    const uint8_t bits = stateOf(state, id);
    if (bits == kMoved) {
        sink.report(MirFindingSeverity::Definite, "use-after-move", event,
                    display(event) +
                        " is used after its value was moved out; use it "
                        "before the move, or borrow it with `ref` where "
                        "the other side only needs to read");
    } else if (bits & kMoved) {
        sink.report(MirFindingSeverity::Note, "maybe-use-after-move", event,
                    display(event) +
                        " may be used after its value was moved out on "
                        "some path");
    }
}

StateMap transferBlock(
    Sink& sink,
    const MirBlock& block,
    StateMap state,
    const KeyIndex& keyIndex,
    const MirSignatures& signatures,
    std::unordered_map<size_t, StateMap>& trySnapshots,
    size_t* movesInferred,
    MirUseStats* useStats) {
    for (size_t i = 0; i < block.insts.size(); ++i) {
        const MirInst& inst = block.insts[i];
        if (const auto* pick = std::get_if<MirPickInst>(&inst);
            pick && pick->consumesScrutinee &&
            !pick->value.bindingKey.empty()) {
            // Pre-pick scrutinee state, restored on a
            // non-consuming case edge (`None`): that branch
            // never moved the scrutinee, so the join with a
            // write-back consuming case is initialized, not
            // moved. Keyed like the try snapshots; a pick
            // edge never reads a try snapshot.
            trySnapshots[i] = state;
        }
        for (const MirOperandEvent& event :
             mirInstEvents(inst, signatures, useStats)) {
            if (event.provenanceOnly || event.key.empty()) {
                continue;
            }
            const size_t id = keyId(keyIndex, event.key);
            switch (event.kind) {
                case MirEventKind::Read:
                case MirEventKind::Borrow:
                case MirEventKind::BorrowMut:
                case MirEventKind::Mutate:
                    checkUse(sink, state, id, event);
                    break;
                case MirEventKind::Move:
                    checkUse(sink, state, id, event);
                    if (movesInferred) {
                        ++*movesInferred;
                    }
                    if (id != SIZE_MAX) state[id] = kMoved;
                    break;
                case MirEventKind::Drop: {
                    const uint8_t bits = stateOf(state, id);
                    if (event.consumedDrop && (bits & kMoved)) {
                        // Disposal drop of a scrutinee a consuming
                        // pick took ownership of: the exactly-once
                        // drop on the path that extracted no
                        // payload, not a double destroy.
                    } else if (bits == kMoved) {
                        sink.report(
                            MirFindingSeverity::Definite, "drop-after-move",
                            event,
                            display(event) +
                                " is dropped after its value was moved "
                                "out, which would destroy the value twice");
                    } else if (bits & kMoved) {
                        sink.report(
                            MirFindingSeverity::Note, "maybe-drop-after-move",
                            event,
                            display(event) +
                                " may be dropped after its value was "
                                "moved out on some path");
                    }
                    if (id != SIZE_MAX) state[id] = kDropped;
                    break;
                }
                case MirEventKind::Define:
                    if (id != SIZE_MAX) {
                        state[id] =
                            event.initialized ? kLive : kUninitialized;
                    }
                    break;
            }
        }
        if (const auto* tryInst = std::get_if<MirTryInst>(&inst);
            tryInst && !tryInst->failLabel.empty()) {
            StateMap failState = state;
            if (const size_t id = keyId(keyIndex, tryInst->failBindingKey);
                id != SIZE_MAX) {
                failState[id] = kLive;
            }
            trySnapshots[i] = std::move(failState);
            if (const size_t id = keyId(keyIndex, tryInst->okBindingKey);
                id != SIZE_MAX) {
                state[id] = kLive;
            }
        }
    }
    return state;
}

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
        return state;
    }
    const MirInst& inst = fn.blocks[edge.from].insts[edge.instIndex];
    if (edge.kind == MirEdgeKind::PickCase) {
        if (const auto* pick = std::get_if<MirPickInst>(&inst);
            pick && edge.caseIndex < pick->cases.size()) {
            if (!pick->cases[edge.caseIndex].consumesScrutinee &&
                !pick->value.bindingKey.empty()) {
                const auto snapshot =
                    trySnapshots.find(edge.instIndex);
                if (snapshot != trySnapshots.end()) {
                    const size_t id =
                        keyId(keyIndex, pick->value.bindingKey);
                    if (id != SIZE_MAX) {
                        state[id] = stateOf(snapshot->second, id);
                    }
                }
            }
            for (const std::string& key :
                 pick->cases[edge.caseIndex].bindingKeys) {
                if (const size_t id = keyId(keyIndex, key);
                    id != SIZE_MAX) {
                    state[id] = kLive;
                }
            }
        }
    } else if (edge.kind == MirEdgeKind::ScanBody) {
        if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
            if (const size_t id = keyId(keyIndex, scan->itemBindingKey);
                id != SIZE_MAX) {
                state[id] = kLive;
            }
            if (const size_t id = keyId(keyIndex, scan->indexBindingKey);
                id != SIZE_MAX) {
                state[id] = kLive;
            }
        }
    }
    return state;
}

} // namespace

MirMoveAnalysisResult analyzeMirMoves(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg,
    const MirSignatures& signatures) {
    MirMoveAnalysisResult result;
    if (fn.blocks.empty()) {
        return result;
    }

    // Bindings defined inside the function start uninitialized;
    // parameters and statics start live (same contract as drops).
    std::unordered_set<std::string> definedInFunction;
    std::unordered_set<std::string> allKeys;
    for (const MirBlock& block : fn.blocks) {
        for (const MirInst& inst : block.insts) {
            for (const MirOperandEvent& event :
                 mirInstEvents(inst, signatures)) {
                if (event.provenanceOnly || event.key.empty()) {
                    continue;
                }
                allKeys.insert(event.key);
                if (event.kind == MirEventKind::Define && !event.redefine) {
                    definedInFunction.insert(event.key);
                }
            }
            if (const auto* pick = std::get_if<MirPickInst>(&inst)) {
                if (!pick->value.bindingKey.empty()) {
                    allKeys.insert(pick->value.bindingKey);
                }
                for (const MirPickCase& pickCase : pick->cases) {
                    for (const std::string& key : pickCase.bindingKeys) {
                        if (!key.empty()) {
                            allKeys.insert(key);
                            definedInFunction.insert(key);
                        }
                    }
                }
            } else if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
                for (const std::string& key :
                     {scan->itemBindingKey, scan->indexBindingKey}) {
                    if (!key.empty()) {
                        allKeys.insert(key);
                        definedInFunction.insert(key);
                    }
                }
            } else if (const auto* tryInst = std::get_if<MirTryInst>(&inst)) {
                for (const std::string& key :
                     {tryInst->okBindingKey, tryInst->failBindingKey}) {
                    if (!key.empty()) {
                        allKeys.insert(key);
                        definedInFunction.insert(key);
                    }
                }
            }
        }
    }

    KeyIndex index;
    index.reserve(allKeys.size() * 2);
    StateMap entryState;
    entryState.reserve(allKeys.size());
    for (const std::string& key : allKeys) {
        index.emplace(key, entryState.size());
        entryState.push_back(definedInFunction.count(key)
                                 ? kUninitialized
                                 : kLive);
    }

    const size_t count = fn.blocks.size();
    std::vector<StateMap> inState(count);
    std::vector<bool> hasInState(count, false);
    inState[0] = entryState;
    hasInState[0] = true;

    Sink sink;
    sink.moduleName = &moduleName;
    sink.fn = &fn;
    sink.findings = &result.findings;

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
                sink, fn.blocks[blockIndex], inState[blockIndex], index, signatures,
                trySnapshots, nullptr, nullptr);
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

    sink.record = true;
    for (const size_t blockIndex : cfg.reversePostOrder) {
        if (!hasInState[blockIndex]) {
            continue;
        }
        sink.block = &fn.blocks[blockIndex];
        std::unordered_map<size_t, StateMap> trySnapshots;
        MirUseStats useStats;
        (void)transferBlock(
            sink, fn.blocks[blockIndex], inState[blockIndex], index, signatures,
            trySnapshots, &result.movesInferred, &useStats);
        result.untrackedCallArgs += useStats.untrackedCallArgs;
        result.untrackedReceivers += useStats.untrackedReceivers;
        result.scrutineeConsumes += useStats.scrutineeConsumes;
        result.scanBorrows += useStats.scanBorrows;
    }
    return result;
}

} // namespace claw::frontend::mir_analysis
