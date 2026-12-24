#pragma once

// Borrow-closure escape summary over the whole MIR program.
//
// The `fn(A) -> R` type does not distinguish borrow from move
// captures, so whether passing a borrow-capture closure to a
// parameter is an escape depends on what the callee does with
// that parameter: call it (or forward it to a parameter that
// only calls it) and the closure stays local; store, return,
// capture, or hand it to a parameter that does any of those and
// the closure outlives its captured owners. This analysis
// computes that per-parameter summary as a fixpoint over every
// function in the program -- free functions, methods (the
// receiver is parameter 0), generic templates (a type parameter
// can be instantiated with a closure type, so every parameter
// is summarized, not only `fn`-typed ones), and `share`
// functions in imported modules, resolved by the module-
// qualified callee symbol lowering stamps on the call. It then
// reports every borrow-capture creation (`Closure.create` with
// captures) whose derived value escapes inside its creator.
//
// The classification mirrors the native admission escape proof
// (admission_closure.cpp) instruction for instruction, so a
// program admission accepts is not rejected here: a derived
// value may be called, dropped, discarded, stored into a local
// slot, or forwarded to a non-escaping parameter; every other
// use is an escape. Admission keeps its proof as the backstop
// (it also proves the closure is not called after a captured
// owner drops, a reachability property this summary does not
// restate); running the summary at the MIR gate moves the
// parameter/method/generic/share escape rejection from build
// admission to `claw check` with the same CAT0202 diagnostic.
//
// Honest limits:
//   - A creation inside a generic template is reported only
//     when the template is instantiated from reachable code,
//     mirroring monomorphization dropping uninstantiated
//     templates before admission; an outlined closure body is
//     reachable only through its creator. Ordinary functions
//     are roots whether or not they are called, like admission
//     validating every admitted function.
//   - A call whose callee does not resolve inside the program
//     (builtin, foreign, print) is an escape for a derived
//     argument, exactly as admission treats it. The one
//     exception is bound-contract dispatch (an unresolved
//     Generic.method whose receiver type mentions an enclosing
//     type parameter): no implementation is named at the call
//     site, so it is optimistic here and admission decides
//     after monomorphization, rather than false-rejecting a
//     borrow closure whose instantiated implementation only
//     calls it. A storing implementation reached only through
//     such a bound therefore still rejects at build, not check.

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
