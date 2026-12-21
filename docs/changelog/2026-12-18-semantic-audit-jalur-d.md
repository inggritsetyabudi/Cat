# 2026-12-18 semantic audit (jalur D)

Probed ownership/borrow/move/drop, numeric/cast/Char/Unit,
generics/contracts, modules/share/import, Result/Maybe/pick, and
ref/view/Span/Array/String with `check` + the default native backend
(about 170 targeted programs). No new syntax; Arena and f-strings
untouched. Fixed, each with a regression fixture:

- **Double free: `pick`/`try` of an owned payload out of a borrowed
  value.** `pick borrowed` where `borrowed: ref Result[String, Int32]`
  (also `ref mut`, `Maybe`, user choices, pick-as-value, and
  `val text = try borrowed`) moved the payload into the branch binding
  while the owner still held it; both were destroyed
  (`free(): double free detected`, garbage reads through a `ref`
  parameter). Ownership now rejects picking/trying an owned payload
  out of a borrowed scrutinee/operand with a tutor hint; plain
  payloads through a borrow still work.
- **Stored `Unit` through a tuple literal.** `(announce(), 2)` was
  accepted and ran, bypassing the stored-Unit rule that already
  covered the annotated tuple type. Tuple literal elements of type
  `Unit` are now rejected in sema.
- **Nested field assignment silently lost the write.**
  `outer.inner.x = 99` was rejected for a local `var` with a wrong
  hint, accepted through a `ref mut` parameter, rejected by default
  admission, and on the legacy path stored into a loaded copy
  (printed the old value). It is now one honest sema rejection naming
  the supported workaround (`val inner = ref mut outer.inner`).
- **Field and method with the same name failed only in the backend.**
  Plain member access preferred the method signature, typing `point.x`
  as an unknown placeholder that admission then rejected. Plain
  access now reads the field; `point.x()` still calls the method
  (native fixture, default backend, output `1`/`99`).
- **Rebinding a `ref mut` view stored through the old borrow.**
  `view = ref mut y` reported a type mismatch between identical types;
  allowing it would have written through the previous owner (MIR
  contract: a `ref mut` binding is never retargeted). It is now
  rejected by name with a tutor hint. Read-only `ref` rebinding and
  write-through (`view = 42`) are unchanged.

SPEC also corrected: custom `compare` returns `Int32` (sign decides
ordering), matching the operator semantics already in the compiler;
the text previously said `Bool`.

Evidence: semantic fixtures
`revise_bad_pick_borrowed_owned_payload`,
`revise_bad_pick_expr_borrowed_owned_payload`,
`revise_bad_try_borrowed_owned_payload`,
`revise_bad_tuple_unit_element`,
`revise_bad_nested_field_assignment`, `revise_bad_ref_mut_rebind`
(frontend runner), and native fixture
`revise_method_field_same_name` (frontend check pass + native runner,
default backend).

Escalated, not changed: cross-module shape literals and private-field
access are accepted although SPEC restricts literals to the defining
module and `share` fields exist; imported shape methods
(`Point.new` from another module) and `share contract` imports do not
resolve; extra methods inside `implements ... with Contract` are
accepted; generic functions (`fn id[T](...)`, PRD section 13) are not
parsed yet; array/Span range slicing (PRD section 14) is rejected as
an index-type error.
