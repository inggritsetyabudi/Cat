# Property/fuzz gate

Deterministic property/fuzz gate for the compiler — evidence class 6
in `docs/design/memory-safety-invariants.md`. Not a coverage-guided
fuzzing campaign: fixed seed, fixed case counts, sized for CI, every
failure reproducible byte-for-byte.

Run it (one command, from the repo root, product build present):

```bash
CLAW_EXE="$PWD/build-product/claw" \
  python3 compiler/claw_tests/fuzz/run_property_fuzz_gate.py
```

Or through ctest (registered in both build variants; the no-LLVM
frontend-only build runs `--check-only`):

```bash
ctest --test-dir build-product -R property-fuzz-gate --output-on-failure
```

It is also part of `compiler/claw_tests/run_all_tests.sh`.

Families: structured `valid` programs with exact expected stdout,
structured `reject` programs that must fail `claw check` with a coded
CAT diagnostic, `trap` programs (overflow / out-of-bounds / division
by zero) that must stop at a named `fatal:`/`panic:` trap, seeded
`mutate` inputs (truncation, byte flips, nesting, giant literals,
invalid UTF-8) and `garbage` inputs that must terminate quickly with
bounded output and no compiler crash, plus the fixed regression
`corpus/`. The original 427 cases keep their exact stream for a given
seed; the 2026-12-24 extension appends 201 cases from its own seeded
streams (628 total at scale 1):

- `valid-release` (16) and `trap-release` (22): the valid/trap
  properties under `claw build --release`, including stack-guard,
  pool-full, second-`take()`, and stale/OOB-id traps pinned by name.
  A sampled slice of the families below also builds `--release`
  (kind suffix `-release`).
- `module-valid` (18) / `module-reject` (24): multi-module
  workspaces (`main.cat` + `src/lib.cat`, sometimes a third module
  and `claw.toml`) over `share`/`import`, cross-module `Span`/`ref`
  borrow results used safely, and the dangerous twins (borrow live
  across owner mutation/move, use after move into a shared function,
  private name/field, borrow closure escaping through a shared
  storing function).
- `arena-pool-valid` (18) / `arena-pool-reject` (15):
  `Arena[T]`/`Pool[T, N]` alloc/get/get_mut/try_*/reset, `Id[T]`
  self-reference, stale/foreign ids via `ArenaError`, pool-full
  `try_alloc`, owned-payload reset, static `Pool` `take()`; reject
  twins keep a `get` borrow live across reset/alloc or return a
  borrow out of its arena.
- `closure-valid` (18) / `closure-reject` (22): borrow/move
  captures, mutated move captures, returned/stored move closures,
  per-iteration owners; reject twins are borrow-capture escapes
  (returned, stored, pushed, assigned outside the owner's scope,
  captured by a returned move closure, passed through a generic
  identity, a storing parameter, or a shared storing function),
  owner reuse after `move`, and mutating a borrow capture. Every
  family rejects at `check` with a coded CAT diagnostic:
  same-scope Vec/Arena stores CAT0114, the parameter store
  CAT0202 from the frontend param-escape summary.
- `mutate-structured` (48): seeded mutations of the
  module/arena-pool/closure valid sources (one `.cat` file of the
  workspace mutated), same check property as `mutate`, accepted
  mutants built only, never executed.

The 2026-12-25 extension appends 150 more cases from its own
seeded streams (778 total at scale 1; the first 628 stay
byte-identical), covering the families that landed after the
previous extension and had no generator coverage:

- `coll-model-valid` (24): Set/Map/Queue random operation
  sequences over small key domains (Int32 and owned String
  elements) checked op-by-op against a Python model; the final
  scan pins insertion order (Set/Map) or FIFO order (Queue).
  A sampled slice (8, rotating families) builds `--release`.
- `zero-size-valid` (12) / `zero-size-reject` (6): zero-size
  elements (`Empty`, `OnlyUnit`, nested, generic `Wrap[Empty]`)
  across Vec/Array/Span/Set/Map (key and value)/Queue/Arena/
  Pool with modelled counts; reject twins mutate the owner
  under a live scan/span/get borrow.
- `bare-case-valid` (12) / `bare-case-reject` (12): bare case
  elements of vec/array/set literals and map key/value pools
  resolved from a determining sibling in either order (payload
  case, ambiguous name, shadowed variable); reject twins are
  all-bare literals, a sibling determining another choice, map
  pools cross-determining, a single bare element, and a numeric
  sibling.
- `carrier-merge-valid` (12) / `carrier-merge-reject` (12): a
  carrier result from a call whose provenance is the candidate
  may-set (contract method through a generic bound, both borrow
  inputs naming one owner) merged with a payload-less branch
  (`None`, `Fail(...)`, static `Str`), mutating a non-candidate
  owner while live; reject twins mutate the sole candidate,
  mutate one of two distinct may-set candidates (including
  nested), or name a branch-local candidate.
- `closure-bound-valid` (12) / `closure-bound-reject` (12):
  borrow-capture closure through bound dispatch beyond the
  single forwarding shape (two forwarding hops, generic-impl
  `Wrap[T]` forwarding nested, owned String capture, bound
  method with an extra argument, two bounds in one generic
  function), always with a storing implementation in the
  program receiving a `move` closure; the storing
  instantiation of each shape is the reject twin.
- `mutate-extended` (36): seeded mutations of the valid
  sources above, same check property, accepted mutants built
  only, never executed.

A second 2026-12-25 lane appends 72 more cases from its own
seeded streams (850 total at scale 1; the first 778 stay
byte-identical), closing the residual the extension above
recorded — Set/Map shape keys with a constant hash had only
fixture coverage, no model generator:

- `const-hash-key-valid` (24) plus an exact-stdout `--release`
  twin of every case (24): Set/Map over shape keys whose
  hand-written `Hash` returns a constant (total collision, so
  only the hand-written `Equal` discriminates — on a subset of
  the fields, meaning a duplicate insert carries a different
  owned payload than the stored key and the closing scan proves
  the first key/payload is kept and the duplicate dropped).
  Random insert/contains/remove/get sequences over small id
  domains checked op-by-op against a Python model; subfamilies
  cover two-field `Equal` with zero-size/`Unit` fields, a
  zero-size `OnlyUnit` key with manual impls, a nested owned
  `Vec[String]` payload inside the key (drop on duplicate,
  remove, and replace), and growth to 36–60 colliding keys with
  mass removal/reinsertion (shuffled Set, loop-grown Map).
- `trap-const-hash-key` (6) plus `--release` twins (6): a
  trapping hand-written `Hash` (UInt64 overflow on insert or on
  a contains/remove/get probe) or `Equal` (division by zero
  when a duplicate insert compares equal ids) must stop at its
  named `fatal:` trap in both modes.
- `mutate-const-hash-key` (12): seeded mutations of the
  constant-hash valid sources, same check property, accepted
  mutants built only, never executed.

Options: `--seed N` (default 20261223), `--scale N` to multiply
generated counts for a longer local campaign, `--check-only`,
`--jobs N`, `--artifacts DIR` for failing sources, `--time-budget`.

When a run (here or in an audit) finds a failing input: minimize it,
add it to `corpus/` with its expectation and origin in
`corpus/corpus.json`, and fix the root cause. Never delete a corpus
entry to make the gate green. Malformed-input extremes (multi-thousand
else-if chains, 100k-digit literals, diagnostic floods) belong to the
sibling robustness suite, not here; this gate keeps mutation sizes
moderate so it stays fast.
