# Closure and f-string frontend tracking (PRD section 22, points 10-11)

the final ratified design decisions of 19 Dec 2026: closures `|x| x * 2` and
`|x, y| -> { ... }` capture by borrow by default, `move |x| ...`
takes ownership of captures, an escaping closure must be `move`,
`return` leaves the closure, and the function type for parameters
is `fn(Int32, Int32) -> Int32`. F-strings `f"...{expr}..."` use
`{{`/`}}` for literal braces, require the `Show` contract on every
interpolated expression (checked at compile time), and have no
format mini-language (`{x:spec}` is rejected by name).

This slice is frontend only, following the Pool[T, N] pattern:

- Lexer: mode-switching f-string segments (`FStringStart/Middle/End`)
  with interpolation brace-depth tracking, so nested f-strings and
  shape literals inside interpolations lex correctly; a lone `}`,
  an empty `{}`, and unterminated literals are named errors.
- Parser/AST: `ClosureExpr` (expression and block forms, `move`),
  `FStringExpr` (literal/interpolated parts), and the `fn(A) -> R`
  type form. `move` stays an ordinary identifier except before a
  closure parameter pattern.
- Sema: parameter types from annotation or the expected `fn` type
  (otherwise a tutor error), capture resolution, borrow-capture
  mutation rejection, `move` capture of a borrowed view rejected,
  borrow-capture closures rejected on return/store (escape requires
  `move`), calls through fn-typed bindings/parameters/fields checked
  for arity and argument types, and f-string `Show` checking
  (builtin scalar/text types, or a type with `implements T with
  Show`) with result type `String`.
- Ownership: a `move` capture consumes the owner at closure
  creation; a borrow capture holds a lexical borrow, so mutating or
  moving the owner afterwards is rejected; the closure body is
  checked in its own state snapshot. Interpolation borrows.
- HIR prints closures with captures and f-strings with typed
  interpolations. MIR/LIR carry `Closure.create` /
  `Closure.create_move` (captures as arguments) and
  `FString.format` (literal segments and values in source order)
  builtin tags.
- Native lowering is rejected by name at direct admission and on
  the legacy path (`closure lowering is staged` / `f-string
  lowering is staged`), pinned in the default-matrix gate.

Known gaps, stated plainly: no environment layout, indirect call,
capture drop glue, or separate MIR function for a closure body; the
`fn` type does not distinguish borrow from move captures, so a
borrow closure passed to an fn parameter is not tracked for escape
inside the callee; the lexical borrow checker keeps a borrow
capture alive for the rest of the scope; `Show` as a stdlib
contract with `@derive` (point 3) is not implemented, so user types
opt in with an explicit `contract Show` + `implements ... with
Show`; f-string expansion (Show conversion plus string addition,
including float/Bool/Char formatting) has no lowering yet.

Fixtures: `compiler/claw_tests/semantic/fixtures/closure_fstring/` (2 positive,
12 negative), wired into the frontend runner with HIR/LIR tracking
assertions. Gate numbers are recorded in the commit message.
