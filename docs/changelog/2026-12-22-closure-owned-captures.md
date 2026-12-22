# Closure owned/aggregate `move` captures native (22 Dec 2026)

PRD section 22 point 10, widening the scalar closure slice
(`G2-CLOSURE-NATIVE`, same label; no ledger count changes).
No syntax change and no new design decision: `move |...| ...`
already takes ownership of its captures, and borrow capture is
still the default.

## What executes now

- `move` captures of owned and aggregate values on the default
  backend: `String`, shapes with owned fields, `Array`/`Vec` of
  owned elements, `Anchor`/`Arena`/`Pool`, plain aggregates, and
  other closure values. The heap environment owns the captures;
  dropping the closure value drops them exactly once, in reverse
  capture order, then frees the environment. A closure capturing
  an owned value may be stored in a shape field, returned as a
  `move` literal, passed to a `fn(A) -> R` parameter, created in
  a loop, and replaced in a `var` (each old environment drops
  once).
- Mutated move captures persist across calls through the
  environment slot: whole-capture assignment (the old pointee
  drops, the new value stores through the slot), `ref mut self`
  builtin methods (`Vec.push`), user `ref mut self` methods,
  field assignment, and lending the capture out as `ref mut`.
- Borrow captures of plain aggregates (a shape/Array/tuple/choice
  of plain values) copy the value into the stack environment;
  the owner stays usable.
- Fixture `revise_closure_owned_native.cat` runs exact
  debug+release in the direct suite and the default matrix,
  including its sanitizer subset, so a leak or double drop of a
  capture fails the gate.

## Frontend hole closed on the way

Capture mutation was only detected for assignment to the capture
name itself. Mutating a borrow capture through a field
assignment (`counter.n = 99`), a `ref mut self` method
(`values.push(20)`), or a `ref mut` lend passed `check`; with a
per-call copy lowering that write would have been lost or would
have aliased the owner. All three are now capture mutations:
rejected for a borrow closure with a tutor diagnostic, and for
a `move` closure they spell the capture `ref mut T` in the
outlined body so the write lands in the environment slot.
Admission additionally scans the outlined body and rejects by
name any unmarked mutation or move-out of a by-value capture,
so a future frontend gap fails closed instead of lowering a
copy.

Two backend facts the slice needed: a `ref mut` parameter over
an owned value now carries the owner's address (like `ref mut
Vec`/shape already did), because assignment to a mutated
capture drops the old pointee and stores through the slot; and
MIR drop analysis treats a store-through as reinitializing the
pointee, so drop-then-store-through is not use-after-drop
(unit-tested in `mir_analysis_tests.cpp`).

## Still rejected by name

- Borrow capture of an owned value. The `fn(A) -> R` type does
  not distinguish borrow from move captures, and a borrow
  closure passed to a parameter can be stored into a field and
  returned, outliving its owner (probed). Until the type or the
  escape tracking distinguishes them, only plain-value borrow
  captures lower; the diagnostic names the `move` spelling.
  A nested closure borrowing an owned outer capture is the same
  rejection.
- Owned/aggregate/borrowed/nested-fn signatures, closure
  payload/collection storage, returning a closure binding or
  parameter, nested mutated captures, zero-size captures, and
  `move` captures of borrowed storage nested in an aggregate.

Gate numbers are recorded in the merge report for this change.
