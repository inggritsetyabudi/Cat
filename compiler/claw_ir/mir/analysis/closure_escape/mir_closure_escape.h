#pragma once

// Borrow-closure escape summary over the whole MIR program,
// sensitive to generic instantiation.
//
// The `fn(A) -> R` type does not distinguish borrow from move
// captures, so whether passing a borrow-capture closure to a
// parameter is an escape depends on what the callee does with
// that parameter: call it (or forward it to a parameter that
// only calls it) and the closure stays local; store, return,
// capture, or hand it to a parameter that does any of those and
// the closure outlives its captured owners. This analysis
// computes that summary per parameter *per instantiation* as a
// fixpoint over the reachable instantiations -- free functions,
// methods (the receiver is parameter 0), generic templates at
// the type arguments reachable call sites supply (a type
// parameter can be instantiated with a closure type, so every
// parameter is summarized, not only `fn`-typed ones),
// generic-impl methods at the substitution their receiver
// unifies, outlined closure bodies under their creator's
// substitution, and `share` functions in imported modules,
// resolved by the module-qualified callee symbol lowering
// stamps on the call. It then reports every borrow-capture
// creation (`Closure.create` with captures) whose derived
// value escapes in any instantiation of its creator, once per
// creation site.
//
// Instantiation sensitivity is what closes bound-contract
// dispatch: `run_bound[T](v: ref mut T, f) with T: Runner {
// return v.run(f) }` names no implementation in the template
// body, but the `run_bound[Stash]` instantiation selects the
// storing implementation where `run_bound[Caller]` only calls,
// in the same program. An unresolved bound dispatch (a
// Generic.method with no callee) is resolved per instantiation
// with monomorphization's own receiver resolution -- candidate
// methods by receiver base tail + member + contract + arity,
// the exact module-qualified symbol first, a unique candidate
// otherwise, the generic-impl substitution unified from the
// `self` pattern -- so the summary judges the implementation
// monomorphization would instantiate, across modules/`share`,
// nested generics, generic contracts, and creations inside the
// template alike.
//
// The classification mirrors the native admission escape proof
// (admission_closure.cpp) instruction for instruction, so a
// program admission accepts is not rejected here: a derived
// value may be called, dropped, discarded, stored into a local
// slot, or forwarded to a non-escaping parameter of the
// selected callee instantiation; every other use is an escape.
// Admission keeps its proof as the backstop (it also proves the
// closure is not called after a captured owner drops, a
// reachability property this summary does not restate); running
// the summary at the MIR gate moves the
// parameter/method/generic/share/bound-dispatch escape
// rejection from build admission to `claw check` with the same
// CAT0202 diagnostic.
//
// Honest limits:
//   - Instantiations are discovered from reachable code only:
//     ordinary functions are roots whether or not they are
//     called, like admission validating every admitted
//     function; a generic template, generic-impl method,
//     bound-contract implementation, or outlined closure body
//     is reachable only through a reachable call that
//     instantiates it, mirroring monomorphization dropping the
//     uninstantiated before admission. A storing implementation
//     no instantiation selects does not poison a call-only
//     instantiation, and an uninstantiated template's creation
//     is not reported.
//   - A bound dispatch whose receiver is still abstract (a
//     generic call site with no stamped type arguments, the
//     identity-substitution fallback), which resolves to no
//     candidate implementation, which is ambiguous across
//     modules, or whose receiver is not an instantiation of
//     the implementation's `self` pattern stays optimistic
//     here: monomorphization/admission rejects those shapes by
//     name at build, so the summary does not claim a CAT0202 it
//     cannot prove and does not false-reject a legal
//     instantiation. Generic-instance discovery is capped
//     (monomorphization caps instantiations lower and rejects
//     by name at build); forwarding past the cap is optimistic
//     for the same reason.
//   - A call whose callee does not resolve inside the program
//     (builtin, foreign, print) is an escape for a derived
//     argument, exactly as admission treats it.

#include "claw_ir/mir/analysis/mir_uses.h"
#include "claw_ir/mir/mir.h"
#include "claw_ir/mir/validation/mir_validation.h"

#include <vector>

namespace claw::frontend::mir_analysis {

// Definite findings (code "borrow-closure-escape") for every
// borrow-capture closure creation whose value escapes its
// creator, directly or through a parameter summary. Each
// finding carries the defining module's source path and the
// creation instruction's span.
std::vector<MirFinding> checkMirClosureEscapes(
    const MirProgram& program,
    const MirSignatures& signatures);

} // namespace claw::frontend::mir_analysis
