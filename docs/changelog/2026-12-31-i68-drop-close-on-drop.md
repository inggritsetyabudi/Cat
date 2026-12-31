# i68 builtin `Drop` contract and `std.fs` close-on-drop (2026-12-31)

Lane on basis `895cd6c8` (main `9243ab66` + i67). The i67
lane pinned close-on-drop as the remaining file-I/O blocker:
no builtin `Drop` contract existed, `implements ProbeFile
with Drop` was `CAT0109` unknown contract, and opening a
`File` without closing succeeded 4093 times under
`ulimit -n 4096` before every open failed. This slice
implements the contract the task ratified for the lane and
closes the leak.

## The contract

- `Drop` is a builtin contract (case-insensitive like the
  other builtin contracts; `claw fmt` writes `drop`). A
  normal shape implements it in its defining module:
  `implements Guard with Drop { fn drop(self: ref mut) {
  ... } }`. The signature is exact — `ref mut` receiver, no
  further parameters, `Unit` return — checked by the ordinary
  contract validation (`CAT0109`).
- The compiler calls `drop` exactly once per owned value:
  scope exit (reverse declaration order), the receiver of a
  move, assign-over (old value, after the right-hand side),
  field/index stores, early return, `try` propagation, loop
  iteration/`skip`/`stop`, maybe-moved and deferred
  bindings, and through every container (Vec/Array/Set/Map/
  Queue/Arena/Pool/Anchor, nested, choice/Maybe/Result/
  tuple payloads, move-captured closure environments). The
  user drop runs before the fields drop, in field
  declaration order. This reuses the existing ownership drop
  schedule and the recursive drop glue; the only new backend
  step is the call at the head of a shape's glue, and
  `owned_drop` now follows the contract as well as the
  fields, so a plain-field or zero-size guard drops too.
- Only a normal shape may implement `Drop`, in its defining
  module. A choice, a view shape, a builtin type, or an
  imported type is rejected by name (`CAT0109`) with a
  wrap-in-a-shape tutor; a `Drop` payload/field inside a
  choice or holder still drops through the aggregate glue.
  `@derive(Drop)` is rejected like every non-derivable
  contract; `contract Drop` redeclaration, a duplicate impl
  (overlap), and an inherent `fn drop` beside the contract
  impl are the ordinary duplicate errors.
- `drop` is never called explicitly: `guard.drop()` —
  including through a `T: Drop` bound — is `CAT0109` with a
  tutor (end the scope, assign over, move into a consuming
  function, or `File.close()`). An inherent `fn drop` on a
  shape without the contract stays an ordinary method.
- A `Drop` shape is never plain-copy, however plain its
  fields, so copying one out of a borrow cannot create a
  second owner; aggregates containing one follow. It also
  needs drop for the static rule: `static Guard`, a static
  holder, and `static Pool[Guard, N]` are rejected by name.
- Replacing the whole value inside its own drop
  (`self = Guard { ... }`) is rejected (`CAT0109`): the
  replacement's user drop would never run. Mutating fields
  to a sentinel is the form, as `std.fs` does. Moving a
  field out of `ref mut self` stays rejected by the borrow
  rules.
- A defect inside the user drop (overflow, bounds, stale
  id) aborts with its named fatal message, in debug and
  release. There is no unwinding past it: fields after the
  user drop and bindings not yet dropped do not drop.
  Pinned exact by the `drop-panic`/`drop-panic-release`
  panic cases.
- Generic shapes implement `Drop` at every concrete
  instantiation: the monomorphizer seeds the concrete copy
  from every scheduled drop/discard/closure capture that can
  reach the type (nested instantiations included), the same
  mechanism as hand-written generic `Show`. A `T: Drop`
  bound admits exactly the shapes that implement it.
  Cross-module, a `share shape` Drop impl exports as
  `builtin::Drop` and drops in the importer; a private shape
  returned by a share factory drops through the
  whole-program glue.

## `std.fs` close-on-drop

- `File` implements `Drop`: dropping a handle closes the
  descriptor exactly once. A drop-close failure has nowhere
  to be reported and is ignored; the consuming explicit
  `close()` stays the reporting path, marks the handle
  closed (`fd = -1`) on both success and failure, and its
  parameter drop is then a no-op — double-close stays
  unspellable (use-after-move).
- Leak proof: 5000 open/drop iterations without an explicit
  close under `ulimit -n 64`, exact in debug and release
  (`native-drop-ulimit`, also in `run_all_tests.sh`). Before
  this slice the same shape of loop failed every open past
  the descriptor limit.

## Evidence

- Host compiler built with system clang 18.1.3 against the
  LLVM 23.1.3 SDK, Release profile.
- Drop fixtures (core, container, generic, workspace,
  `std.fs` close-on-drop, i65 contract fixture) exact stdout
  in debug and release through the native direct runner;
  panic-in-drop exact stdout prefix plus the named fatal
  message and abort in debug and release.
- Whole-program sanitizer gate (release profile, ASan/UBSan/
  LSan, leak detection on): 9 exact cases including the five
  Drop fixtures, no leak.
- `native-drop-ulimit`: 2 exact executions (debug+release),
  5000 open/drop iterations without explicit close under
  `ulimit -n 64`, no descriptor leak.
- Frontend runner: 2156 counted cases.
- ctest: 21/21; `run_all_tests.sh`: all suites passed.
- Syntax appendix: 201 entries (131N/6C/62R/2?); G2 ledger
  512 IDs, 104 `[diterima compiler]`.

## Residuals

- Replacing the whole value indirectly during drop, through
  a helper that takes `ref mut self` and assigns the whole
  pointee, is not rejected; only the direct `self = ...`
  form is. The replacement's fields would drop, its user
  drop would not run. Recorded, not hidden.
- An extra method inside a `Drop` impl block follows the
  ordinary contract rule (callable like any method); no
  Drop-specific restriction was invented.
- Public stdlib names remain provisional pending author
  ratification of the 0.4 surface; the `Drop` contract
  itself is the lane's ratified decision, recorded here and
  in the appendix/SPEC, not retro-written into the PRD.
