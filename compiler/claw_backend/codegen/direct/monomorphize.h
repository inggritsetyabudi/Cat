#pragma once

#include "claw_ir/lir/lir.h"

namespace claw::codegen::direct {

// Monomorphization slice 1 (PRD section 22 point 1, Setya's
// decision: checked at the definition, one copy per concrete
// type, no dynamic dispatch, no specialization). Runs on LIR
// before admission, so the instantiated body goes through the
// exact admission/builder path a hand-written concrete function
// takes; nothing here bypasses a native check.
//
// Admitted in this slice: a generic free function instantiated
// at concrete scalar type arguments (integer widths, USize,
// Bool, Char, Float32/Float64, Unit) whose bounds are only the
// builtin Show/Default/Send/Sync contracts, with parameters and
// return either concrete or exactly `T` / `ref T` / `ref mut T`.
// `value.show()` and `T.default()` inside the body become the
// builtin scalar Show/Default calls admission already lowers.
// Nested generic calls instantiate recursively (deduplicated by
// template symbol + type arguments, so plain recursion reuses
// its own instantiation); polymorphic recursion is capped and
// rejected by name instead of expanding forever.
//
// Staged, rejected by name with the reason and the way that
// works today: owned/aggregate/text type arguments, user
// contract bounds, nested generic types in the signature
// (`Vec[T]` parameter, `Maybe[T]` return, ...), generic
// methods (`implements Box[T]` called on a concrete receiver),
// and closures that mention a type parameter. A generic
// template that nothing calls (function or generic-impl
// method, plus closure bodies outlined only from it) is
// dropped, so it cannot poison a native build of a program
// that never uses it; dead-code reporting stays the frontend's
// job (warning in debug, error in release).
//
// Throws std::runtime_error with an admission diagnostic for an
// instantiation outside the slice.
frontend::LirProgram monomorphize_direct_program(
    const frontend::LirProgram& program);

} // namespace claw::codegen::direct
