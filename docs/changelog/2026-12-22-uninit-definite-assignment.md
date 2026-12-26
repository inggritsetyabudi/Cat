# Uninitialized `var`/`val` definite assignment (2026-12-22)

the ratified design decision: an uninitialized `var` or `val` is legal,
must be assigned before any use, warns when never assigned,
and definite-assignment dataflow proves it on every path —
`if true { x = 1 }` followed by a read is valid. A deferred
`val` is assigned exactly once on every path and is immutable
afterwards.

## Probe before

The surface mostly existed: `var x: Int32` parsed, a direct
read was `error[CAT0200]`, both-branches assignment, exhaustive
`pick`, and early-`return` shapes already checked. The holes
were the dataflow edges and the diagnostics:

- `if true { x = 1 } println(x)` was rejected
  `error[CAT0201]: Use of possibly moved value` — the dead
  else edge flowed into the merge, and maybe-uninitialized
  shared one state (and one message) with maybe-moved. Nested
  `if true`, `if false { } else { x = 1 }`, `loop { x = 1;
  stop }`, and scan-over-Array initialization were rejected
  the same way.
- A never-assigned declaration only earned the generic
  unused-variable warning.
- `val` without an initializer was rejected outright, and an
  owned value assigned on some paths only was never dropped
  (a silent leak: the drop was scheduled only for definitely
  initialized bindings).

## Change

- Storage states split into `MaybeUninitialized`,
  `MaybeMoved`, and `MaybeUnavailable` with a real join
  lattice; possibly-uninitialized reads are `CAT0200` with a
  tutor hint naming the missing path, maybe-moved stays
  `CAT0201`.
- Literal conditions (`true`/`false`/`not` of one, the same
  boundary as the unreachable-branch warning) prune the dead
  branch from the state merge in both `if` statements and
  `if` expressions; both branches are still checked, so
  errors inside a dead branch are not hidden.
- Loop exit states follow the real edges: unconditional
  `loop`/`loop true` exit only through `stop` (no `stop`
  means what follows is unreachable), `loop false` never
  enters, conditional loops and maybe-empty scans keep the
  zero-iteration edge, and `scan` over an `Array` (always at
  least one element) exits through its body edges.
- Dead-code pass: a binding declared without an initializer
  and never assigned earns `warning[CAT0301]` naming that,
  in place of the generic unused warning; `--release`
  promotes it to an error like other dead code.
- Deferred `val`: sema opens the declaration (type inferred
  from the first assignment when unannotated, as for `var`)
  and the plain `=` assignment; ownership enforces exactly
  once — assignment is legal only from the uninitialized
  state, already-initialized/moved and may-already-be-
  initialized are distinct tutor errors, so `if`/`else`,
  exhaustive `pick`, `loop { x = 1; stop }`, and early
  `return`/`stop`/`try` paths compose from the same state
  machine, while a conditional loop or maybe-empty scan
  assignment is rejected on the back edge. Compound
  assignment to a deferred `val` stays an error. A deferred
  view (`val r: ref T; r = ref x`, `ref mut` likewise)
  acquires its borrow on the one assignment; writing through
  it afterwards is the usual owner write, and writing through
  before acquiring it is an uninitialized read.
- Partial owned drop: a binding that holds a value on some
  paths only (assigned in one branch, or moved in one branch)
  gets a hidden drop flag — set on store, cleared at the exact
  move-out expression ownership records, initialized false at
  declaration and true for parameters/payload bindings. Drop
  points in a maybe state (scope end, return/try/stop/skip
  unwind, before reassignment, loop back edge) emit a
  conditional drop (`drop?` in MIR/LIR) guarded by the flag;
  backend admission accepts it in any ownership state and the
  builder branches on the flag. Flag stores for bindings that
  never reach a conditional drop are removed in the MIR
  emitter, so definite code pays nothing and reads carry no
  runtime check.

Compound assignment and borrowing still read the value, so
they require assignment first; filling through a `ref mut`
parameter does not initialize the caller's variable.

## Evidence

Fixtures `revise_uninit_definite_assignment.cat` (literal
branches, nested, if-expression, loop, scan, pick, early
return, owned `String`), `revise_bad_uninit_use.cat`,
`revise_bad_uninit_maybe_branch.cat`,
`revise_bad_uninit_loop_use.cat`,
`revise_uninit_never_assigned.cat` (warning),
`revise_uninit_val_definite.cat` (straight, inferred,
if/else, pick, loop-stop, owned, shadow, deferred
`ref`/`ref mut` views), the `revise_bad_uninit_val_*.cat`
rejections (twice, maybe-assign, conditional loop, scan,
after move, use before assignment, compound),
`revise_uninit_val_never_assigned.cat` (warning), and native
`revise_uninit_native.cat` on the default backend (deferred
`val`, partial owned assign/reassign/loop/conditional-move
with exact stdout). Gate
numbers are recorded in the slice report; the ledger label
is unchanged (no new G2 atom — this completes the existing
initialization contract rather than adding a feature).
