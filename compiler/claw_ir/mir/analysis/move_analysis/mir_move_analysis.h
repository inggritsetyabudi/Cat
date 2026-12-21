#pragma once

// Move-state dataflow over the MIR CFG.
//
// For every tracked binding the analysis computes, at each
// instruction, the set of states it may be in on some path from
// entry: Uninitialized, Live, Moved, Dropped. Joins union the sets,
// so a singleton set is a definite fact and anything wider is only
// a possible defect (a note, never enforced). Operand classification
// (which uses move, which borrow, which read) lives in mir_uses.h
// and mirrors the AST ownership pass.
//
// Findings:
//   - use-after-move: any use (read, borrow, mutate, move) of a
//     binding whose value was already moved out;
//   - drop-after-move: a drop executes for a binding whose value
//     was moved out, the double-free shape the drop analysis alone
//     cannot see because the moved-from slot still looks live.
//
// Uninitialized/dropped misuse stays with the drop analysis so each
// defect is reported once; this analysis still tracks those states
// because a store re-initializes a moved or dropped place.
//
// Honest limits of this slice:
//   - Call arguments to builtin/foreign/unresolved callees are
//     reads here and counted as untracked: a move into such a call
//     is not inferred.
//   - Pick/try/scan scrutinee consumption is not inferred (the AST
//     pass consumes a pick scrutinee only for owned payloads), and
//     partial (field) moves do not exist at MIR level; whole-binding
//     moves only.
//   - Short-circuit conditional moves (`true or consume(x)`) leave
//     the join maybe-moved by construction and produce maybe-*
//     notes; that is expected background, not a defect signal.
//   - Temporaries without a binding identity are untracked.
//   - The main move checking with tutor diagnostics stays in
//     compiler/claw_ownership; definite findings here are compiler bugs
//     (lowering produced a use the AST pass should have rejected).

#include "claw_ir/mir/analysis/mir_cfg.h"
#include "claw_ir/mir/analysis/mir_uses.h"
#include "claw_ir/mir/mir.h"
#include "claw_ir/mir/validation/mir_validation.h"

#include <cstddef>
#include <string>
#include <vector>

namespace claw::frontend::mir_analysis {

struct MirMoveAnalysisResult {
    std::vector<MirFinding> findings;
    size_t movesInferred = 0;
    size_t untrackedCallArgs = 0;
};

MirMoveAnalysisResult analyzeMirMoves(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg,
    const MirSignatures& signatures);

} // namespace claw::frontend::mir_analysis
