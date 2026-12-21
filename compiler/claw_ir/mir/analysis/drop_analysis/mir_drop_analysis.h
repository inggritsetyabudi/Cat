#pragma once

// Drop-state dataflow over the MIR CFG: the first ownership check
// that runs on MIR instead of the AST.
//
// For every tracked binding (non-empty bindingKey) the analysis
// computes, at each instruction, the set of states the binding may
// be in on some path from entry: Uninitialized, Live, Dropped.
// Joins union the sets, so a singleton set is a definite fact and
// anything wider is only a possible defect (a note, never enforced).
//
// Findings:
//   - double-drop: a drop executes while the binding is already
//     dropped (definite) or may already be dropped (note);
//   - use-after-drop: an operand reads a binding that is dropped
//     (definite) or may be dropped (note);
//   - drop-of-uninitialized / use-of-uninitialized: same shape for
//     bindings defined inside the function but not yet stored to.
//
// Honest limits of this slice:
//   - Moves are not inferred. MIR operands carry no pass-kind/move
//     marker, so a consuming use cannot be told apart from a borrow
//     here; move/borrow checking stays with the AST ownership pass
//     until MIR records that. A value moved out and then dropped
//     again is therefore only caught when the second drop is a real
//     drop instruction, which is exactly the double-free shape.
//   - Temporaries without a binding identity are untracked and
//     counted in the stats, never silently claimed as checked.
//   - Bindings never defined inside the function (parameters,
//     statics) start Live at entry; bindings defined inside start
//     Uninitialized. Edge definitions (pick/scan/try bindings) are
//     applied on their CFG edge, try's failure edge snapshots state
//     at the try instruction, not at block end.
//   - Conditional drop expansion (choice payload dropped only on
//     the matching pick path, then the owner dropped at the join)
//     produces maybe-* notes by construction; that is the expected
//     note background, not a defect signal. Only definite findings
//     gate the pipeline.

#include "claw_ir/mir/analysis/mir_cfg.h"
#include "claw_ir/mir/mir.h"
#include "claw_ir/mir/validation/mir_validation.h"

#include <string>
#include <vector>

namespace claw::frontend::mir_analysis {

struct MirDropAnalysisResult {
    std::vector<MirFinding> findings;
    size_t trackedBindings = 0;
    size_t trackedDrops = 0;
    size_t untrackedDrops = 0;
};

MirDropAnalysisResult analyzeMirDrops(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg);

} // namespace claw::frontend::mir_analysis
