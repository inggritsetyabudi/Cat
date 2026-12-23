# Closure borrow captures of owned values native (23 Dec 2026)

PRD section 22 point 10, widening the closure slice
(`G2-CLOSURE-NATIVE`, same label; no ledger count changes).
No syntax change and no new design decision: `|...| ...`
already captures by borrow and `move |...| ...` already takes
ownership. What was missing was a proof that a borrow closure
cannot escape its owner, because the `fn(A) -> R` type does
not distinguish borrow from move captures.

## Probe before the slice

- Reading a `String`, an owned shape field, and a `Vec` of
  owned values through a borrow closure passed `check` and
  was rejected by name at admission ("a borrow capture of an
  owned value is staged").
- Mutating or moving the owner after creating the closure,
  and mutating the capture inside the body (assignment, field,
  `ref mut self` method, `ref mut` lend), were already
  frontend errors with tutor diagnostics.
- Two escape routes passed `check` and native build, for
  scalar borrow captures too: passing the closure to a
  parameter that stores it in a field and returns it (the
  stored closure then called through a dangling stack
  environment: garbage result and a segfault on drop), and
  assigning it to a variable declared outside the owner's
  scope and calling it after the owner drops. Returning or
  storing a borrow closure literal/binding was already a
  frontend error; the parameter and outer-assignment routes
  were not tracked anywhere.

## What executes now

- Borrow captures of owned and aggregate values on the
  default backend: `String`, shapes with owned fields,
  `Array`/`Vec` of owned elements, `Anchor`/`Arena`/`Pool`, plain
  aggregates, and other closure values. The stack environment
  copies the owner's bits read-only and carries a null drop
  header, so dropping the closure drops nothing and the owner
  stays usable and drops exactly once at its own scope end.
- Admission proves non-escape before lowering any
  borrow-capture closure (scalar captures included, closing
  the probed holes): identities derived from the creation
  (result temp, local slots, phi results) may only be called
  directly, dropped/discarded, stored into a local slot, or
  passed to a parameter proven non-escaping by the same
  tracking over the whole program (fixpoint, so forwarding
  and recursion are admitted). Return, field/index/payload
  store, capture by another closure, and builtin/foreign
  passes are escapes. A call or forwarding pass reachable
  from an owner's drop without passing the creation again
  (loop re-creation refreshes the environment) is also an
  escape. Every escape rejects by name with the `move`
  spelling as the hint; no lifetime wording.
- Fixture `revise_closure_borrow_owned_native.cat` runs exact
  debug+release in the direct suite and the default matrix,
  including its sanitizer subset: owner still usable after
  calls, non-escaping and forwarding parameters, nested
  borrow of an owned outer capture, branch-local and
  loop-local creation. Escape fixtures
  `revise_closure_borrow_escape_rejected.cat` (stored through
  a parameter) and
  `revise_closure_borrow_outer_assign_rejected.cat` (called
  after the owner drops) pin the rejection in the direct
  suite, the sweep, and the matrix.

## Still rejected by name

- A borrow-capture closure that escapes its owner (above);
  `move` is the spelling for a closure that may be stored,
  returned, or called after the captured block ends.
- Borrow captures of borrowed storage (`Str`, `Span`, a
  `ref`/`ref mut` carrier, a view field) and zero-size
  captures, now named as such instead of the old blanket
  owned-capture staging.
- A borrow closure returning `Str` from an owned capture:
  the returned view would point into the owner, which the
  caller could keep after the owner drops. Returning owned
  text is a staged signature.
- Owned/aggregate/borrowed/nested-fn signatures, closure
  payload/collection storage, returning a closure binding or
  parameter, nested mutated captures. Picking a captured
  choice apart inside the body also stays rejected by the
  capture-use backstop.

Gate numbers are recorded in the merge report for this change.
