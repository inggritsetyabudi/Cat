#pragma once

// Borrow-conflict check over the MIR CFG.
//
// A borrow binding (`val r = ref x`, `val m = ref mut x`, a reborrow
// of another borrow, a `ref mut` field/index projection) records its
// root owner and its parent borrow when it is created from another
// borrow. Backward may-liveness over the CFG decides where each
// borrow binding is still going to be used; an instruction conflicts
// when, while a borrow is live after it, the instruction:
//   - mutates, moves, drops, or redefines the borrowed owner
//     (mutation through the borrow itself, or through a reborrow
//     nested under it, is the borrow working as intended);
//   - creates another `ref mut` borrow of the same owner, or a
//     shared borrow while a `ref mut` borrow is live (creating a
//     reborrow nested under the live borrow is exempt);
//   - does two of those to the same owner inside one call.
//
// Plain reads of the owner while a borrow is live are not conflicts:
// the language allows them (the AST pass allows them too), so this
// check does not invent a stricter rule. A plain store rebinding a
// carrier (`r = ref x`) kills the old borrow's liveness, so uses
// after it read the new borrow; writing through a borrow is a
// mutation event and keeps the carrier live.
//
// Honest limits of this slice:
//   - The AST ownership pass releases lexical borrows at the
//     carrier's last use or same-context rebind and is otherwise
//     stricter (conditional rebinds, closure-mentioned carriers,
//     outer carriers in loops, and shared pick/try tokens never
//     release early there). This MIR check proves the
//     liveness-level property (no live borrow is invalidated) and
//     does not replace the AST rule or its tutor diagnostics.
//   - A borrow binding whose provenance cannot be followed (a call
//     returning a borrow, branches merging different owners) is
//     counted as untracked and not conflict-checked.
//   - Field-path precision is not tracked: borrows of different
//     fields of one owner share the owner's root here, while the
//     AST pass tracks access paths. A definite finding therefore
//     means the root owner is involved; disjoint-field shapes that
//     the AST pass accepts would surface in the corpus sweep and
//     must be reported, not silently weakened.
//   - Transient borrows in builtin receiver / call argument
//     position follow the parameter kind lowering stamped, so a
//     stamped ref receiver or argument conflicts with a live
//     ref mut borrow like an explicit ref; an unstamped receiver
//     is a read and counted untracked in `claw mir-check`.
//   - A scan over a Vec/Array/Span/Str iterable borrows the owner
//     shared for the body with the item binding as carrier.

#include "claw_ir/mir/analysis/mir_cfg.h"
#include "claw_ir/mir/analysis/mir_uses.h"
#include "claw_ir/mir/mir.h"
#include "claw_ir/mir/validation/mir_validation.h"

#include <cstddef>
#include <string>
#include <vector>

namespace claw::frontend::mir_analysis {

struct MirBorrowCheckResult {
    std::vector<MirFinding> findings;
    size_t trackedBorrows = 0;
    size_t untrackedBorrowBindings = 0;
};

MirBorrowCheckResult checkMirBorrows(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg,
    const MirSignatures& signatures);

} // namespace claw::frontend::mir_analysis
