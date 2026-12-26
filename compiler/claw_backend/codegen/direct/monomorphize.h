#pragma once

#include "claw_ir/lir/lir.h"

namespace claw::codegen::direct {

// Monomorphization (PRD section 22 points 1-2, ratified design decisions
// decisions: checked at the definition, one copy per concrete
// type, no dynamic dispatch, no specialization, orphan rule).
// Runs on LIR before admission, so the instantiated body goes
// through the exact admission/builder path a hand-written
// concrete function takes; nothing here bypasses a native check.
//
// Slice 1 admitted a generic free function at concrete scalar
// type arguments with builtin bounds. Slice 2 admits the rest
// of the concrete surface: owned/aggregate/text type arguments,
// nested generic signature types (`Vec[T]` parameter,
// `Maybe[T]` return, `ref Box[T]`), user contract bounds whose
// method calls resolve, and generic methods (inherent and
// contract `implements` blocks, including a fixed impl argument
// such as `Pair[T, Int32]`) called on a concrete receiver.
// Type-parameter tokens are substituted in every type spelling,
// `value.show()` and `T.default()` become the builtin calls for
// the concrete type, ABI pass kinds are recomputed from
// admission's own type resolution so the copy's signature
// matches the hand-written concrete equivalent, and the call is
// rewritten to a direct call to the copy (`name$mono$Int32`).
// Instantiations deduplicate by template symbol + type
// arguments, nested generic calls and method calls instantiate
// recursively against the substituted arguments/receiver, and
// plain recursion reuses its own copy. Overflow checks, drop
// instructions, and ownership facts in the body carry over
// unchanged and are revalidated by admission on the concrete
// copy; the frontend already proved bound satisfaction at the
// call site and checked the body against the bounds.
//
// Slice 3 instantiates a closure created inside a generic
// template that mentions a type parameter -- in its captures,
// its signature, or only its body (`T.default()`) -- as its
// own outlined copy per instantiation set, keyed by only the
// parameters it mentions and deduplicated like a template
// copy. Nested closures instantiate recursively, generic and
// bound method calls inside the closure resolve against the
// substituted types, and a closure mentioning no parameter
// stays shared. The copy takes the exact admission/builder
// path a hand-written concrete closure takes, including its
// named rejections (a `ref T` carrier capture, an owned
// signature instantiated at an owned type argument).
//
// Staged, rejected by name with the reason and the way that
// works today: a type argument or substituted signature type
// admission cannot resolve natively (Float128, view, raw), a
// generic method whose implementation does not resolve or is
// ambiguous across modules, and polymorphic recursion past
// the instantiation cap. A generic template that nothing
// calls (function or generic-impl method, plus closure bodies
// outlined only from it) is dropped, so it cannot poison a
// native build of a program that never uses it; dead-code
// reporting stays the frontend's job (warning in debug, error
// in release).
//
// Throws std::runtime_error with an admission diagnostic for an
// instantiation outside the slice.
frontend::LirProgram monomorphize_direct_program(
    const frontend::LirProgram& program);

} // namespace claw::codegen::direct
