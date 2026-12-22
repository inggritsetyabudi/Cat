# Uninitialized `var` definite assignment (2026-12-22)

Setya's decision: an uninitialized `var` is legal, must be
assigned before any use, warns when never assigned, and
definite-assignment dataflow proves it on every path —
`if true { x = 1 }` followed by a read is valid.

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
- Dead-code pass: a `var` declared without an initializer
  and never assigned earns `warning[CAT0301]` naming that,
  in place of the generic unused warning; `--release`
  promotes it to an error like other dead code.

Compound assignment and borrowing still read the value, so
they require assignment first; filling through a `ref mut`
parameter does not initialize the caller's variable. `val`
still requires an initializer.

## Evidence

Fixtures `revise_uninit_definite_assignment.cat` (literal
branches, nested, if-expression, loop, scan, pick, early
return, owned `String`), `revise_bad_uninit_use.cat`,
`revise_bad_uninit_maybe_branch.cat`,
`revise_bad_uninit_loop_use.cat`,
`revise_uninit_never_assigned.cat` (warning), and native
`revise_uninit_native.cat` on the default backend. Gate
numbers are recorded in the slice report; the ledger label
is unchanged (no new G2 atom — this completes the existing
initialization contract rather than adding a feature).
