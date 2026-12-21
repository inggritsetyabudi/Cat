#pragma once

// Control-flow graph over one MirFunction.
//
// MIR blocks are label-addressed and control instructions are ordinary
// instructions in the block, so the CFG is derived, not stored:
//   - branch / goto / pick / scan / stop / skip / return terminate a
//     block (validation reports anything emitted after them);
//   - try is a mid-block split: the success path continues with the
//     next instruction in the same block, the failure path edges to
//     failLabel. Its edge therefore carries the instruction index so
//     dataflow can snapshot state at that point instead of block end;
//   - a block with no terminator falls through to the next block in
//     emission order (validation notes it; lowering relies on the
//     explicit goto the emitter appends, so this is a defect signal,
//     not a supported shape).
//
// This is the shared foundation for MIR validation and the ownership
// dataflow analyses (drop today; move/borrow when MIR carries the
// markers those need). Nothing here is user-facing: no lifetime
// vocabulary leaves this layer.

#include "claw_ir/mir/mir.h"

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace claw::frontend::mir_analysis {

enum class MirEdgeKind {
    Goto,
    BranchTrue,
    BranchFalse,
    PickCase,
    ScanBody,
    ScanExit,
    TryFail,
    Stop,
    Skip,
    Fallthrough,
};

struct MirEdge {
    size_t from = 0;
    // Index into MirFunction::blocks; nullopt when the target label
    // does not resolve (validation reports it, analyses skip it).
    std::optional<size_t> to;
    std::string targetLabel;
    MirEdgeKind kind = MirEdgeKind::Goto;
    // Instruction that produced the edge (try edges are mid-block).
    size_t instIndex = 0;
    // Pick case index for MirEdgeKind::PickCase, else 0.
    size_t caseIndex = 0;
};

struct MirCfg {
    std::unordered_map<std::string, size_t> blockIndexByLabel;
    std::vector<MirEdge> edges;
    std::vector<std::vector<size_t>> successors;   // edge indices per block
    std::vector<std::vector<size_t>> predecessors; // edge indices per block
    std::vector<bool> reachable;
    // Reachable blocks in reverse postorder (entry first); the
    // iteration order forward dataflow wants.
    std::vector<size_t> reversePostOrder;
    // Immediate dominator per block; entry dominates itself,
    // unreachable blocks keep nullopt.
    std::vector<std::optional<size_t>> immediateDominator;
};

// True for instructions after which no further instruction in the
// same block may execute. Try is deliberately not a terminator.
bool mirInstTerminatesBlock(const MirInst& inst);

MirCfg buildMirCfg(const MirFunction& fn);

} // namespace claw::frontend::mir_analysis
