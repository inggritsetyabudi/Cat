#pragma once

// Borrow-conflict check over the MIR CFG.
//
// A borrow binding (`val r = ref x`, `val m = ref mut x`, a reborrow
// of another borrow, a `ref mut` field/index projection, a carrier
// such as Span/Maybe[ref Str]/the Arena Result, a pick/try payload
// inheriting the scrutinee token, a borrow-capture closure) records
// its root owner set and its parent borrows when it is created from
// another borrow. Several roots are a may-set: a closure holds every
// capture, a branch-merged carrier may borrow either branch's owner. Backward may-liveness over the CFG decides where each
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
// Provenance is flow-sensitive per program point (forward
// may-dataflow over the CFG, union at joins, fixpoint over
// loops): a carrier rebound to a payload-less value
// (`c = None`, `r = Fail(...)`, `s = "static"`) on every path
// reaching an owner mutation holds no owner there, and a
// mutation inside the branch where the carrier is `None`
// does not conflict with the `Some(view)` assigned in the
// other branch. A join or loop back edge that may still hold
// `Some(view)` keeps the owner root, a copy snapshots the
// provenance at copy time, and an unknown rebind keeps the
// previous roots (unresolved) instead of clearing them. A
// rebind from a call with no body-proven single borrow source
// is not unknown: lowering stamps the candidate may-set (the
// borrow-typed inputs, mirroring the frontend multi-candidate
// guard), so the rebind holds exactly those candidate roots
// and releases every owner outside the set, while a candidate
// owner itself stays borrowed. Only a result with no such
// stamp (foreign/builtin, or no candidate input at all) stays
// unknown and conservative.
//
// Honest limits of this slice:
//   - The AST ownership pass releases lexical borrows at the
//     carrier's last use or same-context rebind and is otherwise
//     stricter (conditional rebinds, closure-mentioned carriers,
//     outer carriers in loops, and shared pick/try tokens never
//     release early there). This MIR check proves the
//     liveness-level property (no live borrow is invalidated) and
//     does not replace the AST rule or its tutor diagnostics.
//   - A borrow binding whose provenance cannot be followed (a
//     projection of an anonymous temporary) is counted as
//     untracked; roots that are known still conflict-check. A
//     closure call returning a borrow is tracked as the
//     may-set of its captures and borrow-typed arguments (the
//     fn type does not name the source, so a closure returning
//     static text is still conservative). Static text and
//     static fn/method returns borrow no owner.
//   - Storing a borrow of an anonymous temporary where it
//     outlives the creating statement is a definite
//     temporary-borrow-escape user error: a fresh binding or
//     rebind adopting it (`val part = make().view()`, branch
//     merges and carrier chains included), a store into an
//     aggregate declared earlier, assigning a scoped pick/try
//     payload over a temporary scrutinee to an outer binding,
//     or returning it (a closure literal returning
//     `make().view()`). Transient use inside the creating
//     statement, pick, or scan stays legal.
//   - Field-path precision is tracked (root + path, index as
//     wildcard): mutating a disjoint field while a borrow of
//     another field is live is legal and does not conflict.
//   - Transient borrows in builtin receiver / call argument
//     position follow the parameter kind lowering stamped, so a
//     stamped ref receiver or argument conflicts with a live
//     ref mut borrow like an explicit ref; an unstamped receiver
//     is a read and counted untracked in `claw mir-check`.
//   - A scan over a Vec/Array/Span/Set/Map/Queue/Str iterable
//     borrows the owner shared for the body with the item
//     binding as carrier,
//     including a parameter iterable: parameters carry no backend
//     binding key, so lowering stamps the scan root
//     "$place.<name>" and keyless parameter events map to the
//     same identity here. A scan over a literal/temporary
//     iterable with no named root stays untracked. A scan over
//     Array[T, N] with N > 0 must enter, so a carrier rebind in
//     its body kills the old borrow before the read after it.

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
