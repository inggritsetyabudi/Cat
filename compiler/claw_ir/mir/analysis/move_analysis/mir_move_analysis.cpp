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

using StateMap = std::unordered_map<std::string, uint8_t>;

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

uint8_t stateOf(const StateMap& state, const std::string& key) {
    const auto found = state.find(key);
    return found == state.end() ? uint8_t{0} : found->second;
}

std::string display(const MirOperandEvent& event) {
    return event.name.empty() ? std::string("a binding")
                              : "'" + event.name + "'";
}

void checkUse(Sink& sink, const StateMap& state, const MirOperandEvent& event) {
    if (event.provenanceOnly || event.key.empty()) {
        return;
    }
    const uint8_t bits = stateOf(state, event.key);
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
            switch (event.kind) {
                case MirEventKind::Read:
                case MirEventKind::Borrow:
                case MirEventKind::BorrowMut:
                case MirEventKind::Mutate:
                    checkUse(sink, state, event);
                    break;
                case MirEventKind::Move:
                    checkUse(sink, state, event);
                    if (movesInferred) {
                        ++*movesInferred;
                    }
                    state[event.key] = kMoved;
                    break;
                case MirEventKind::Drop: {
                    const uint8_t bits = stateOf(state, event.key);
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
                    state[event.key] = kDropped;
                    break;
                }
                case MirEventKind::Define:
                    state[event.key] =
                        event.initialized ? kLive : kUninitialized;
                    break;
            }
        }
        if (const auto* tryInst = std::get_if<MirTryInst>(&inst);
            tryInst && !tryInst->failLabel.empty()) {
            StateMap failState = state;
            if (!tryInst->failBindingKey.empty()) {
                failState[tryInst->failBindingKey] = kLive;
            }
            trySnapshots[i] = std::move(failState);
            if (!tryInst->okBindingKey.empty()) {
                state[tryInst->okBindingKey] = kLive;
            }
        }
    }
    return state;
}

StateMap edgeState(
    const MirFunction& fn,
    const MirEdge& edge,
    const StateMap& blockEnd,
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
                    const uint8_t bits = stateOf(
                        snapshot->second, pick->value.bindingKey);
                    if (bits == 0) {
                        state.erase(pick->value.bindingKey);
                    } else {
                        state[pick->value.bindingKey] = bits;
                    }
                }
            }
            for (const std::string& key :
                 pick->cases[edge.caseIndex].bindingKeys) {
                if (!key.empty()) {
                    state[key] = kLive;
                }
            }
        }
    } else if (edge.kind == MirEdgeKind::ScanBody) {
        if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
            if (!scan->itemBindingKey.empty()) {
                state[scan->itemBindingKey] = kLive;
            }
            if (!scan->indexBindingKey.empty()) {
                state[scan->indexBindingKey] = kLive;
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

    StateMap entryState;
    for (const std::string& key : allKeys) {
        entryState[key] = definedInFunction.count(key) ? kUninitialized : kLive;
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
                sink, fn.blocks[blockIndex], inState[blockIndex], signatures,
                trySnapshots, nullptr, nullptr);
            for (const size_t edgeIndex : cfg.successors[blockIndex]) {
                const MirEdge& edge = cfg.edges[edgeIndex];
                if (!edge.to.has_value() || !cfg.reachable[*edge.to]) {
                    continue;
                }
                const StateMap flowing =
                    edgeState(fn, edge, endState, trySnapshots);
                StateMap& target = inState[*edge.to];
                if (!hasInState[*edge.to]) {
                    target = flowing;
                    hasInState[*edge.to] = true;
                    changed = true;
                    continue;
                }
                for (const auto& [key, bits] : flowing) {
                    const uint8_t joined = stateOf(target, key) | bits;
                    if (joined != stateOf(target, key)) {
                        target[key] = joined;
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
            sink, fn.blocks[blockIndex], inState[blockIndex], signatures,
            trySnapshots, &result.movesInferred, &useStats);
        result.untrackedCallArgs += useStats.untrackedCallArgs;
        result.untrackedReceivers += useStats.untrackedReceivers;
        result.scrutineeConsumes += useStats.scrutineeConsumes;
        result.scanBorrows += useStats.scanBorrows;
    }
    return result;
}

} // namespace claw::frontend::mir_analysis
