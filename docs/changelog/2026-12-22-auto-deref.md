# Auto-deref, no `*` operator (22 Dec 2026)

Decision slice. the recommendation was approved in the design decision on 22 Dec 2026:
Cat has no deref operator; `ref`/`ref mut` dereference
automatically, one way only (Simple). Recorded in PRD
("Keputusan deref 22 Des 2026") and `spec/SPEC.md`.

Probing the baseline proved the surface was inconsistent: field
access, method calls, indexing, comparison, `not`, cast, and
assign-through already read through a borrow, but plain-scalar
value position did not — `value + 1`, `value & 3`, `-value`,
`~value`, `val y: Int32 = value`, `return value`, and passing a
`ref Int32` where `Int32` is expected were all rejected as type
mismatches, leaving no spelling at all for reading a scalar
through a borrow (`*value` was a bare parse error).

- **Auto-deref plain scalars.** `autoDerefScalarType`
  (`types_core.cpp`) peels `ref`/`ref mut` from a plain scalar
  (Bool, Char, integer/float widths, USize, Unit). It is applied
  in `canAssignType` (initializer, assignment, return, call
  argument copy the scalar out) and to unary/binary operator
  operands in `sema_expressions.cpp`, so arithmetic, bitwise,
  modulo, and unary results are the plain type. The borrow itself
  is never stored into a plain slot.
- **Owned aggregates never copy out.** `return h.name` through a
  `ref Holder` stays rejected: copying would move out of borrowed
  storage. Plain shape/Array copy-out through a borrow also stays
  rejected for now; field/method access through the borrow is the
  one way.
- **`*` tutor.** `*value` now fails with "Cat has no `*` deref
  operator" plus the auto-deref spelling, instead of a bare
  "Expected expression."
- Evidence: `revise_auto_deref.cat`,
  `revise_bad_star_deref.cat`,
  `revise_bad_owned_copy_through_ref.cat` (frontend), and
  `revise_auto_deref_native.cat` (exact stdout on the default
  backend).
