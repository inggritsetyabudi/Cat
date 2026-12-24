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
- `closure-valid` (18) / `closure-reject` (20) /
  `closure-reject-build` (2): borrow/move captures, mutated move
  captures, returned/stored move closures, per-iteration owners;
  reject twins are borrow-capture escapes (returned, stored, pushed,
  assigned outside the owner's scope, captured by a returned move
  closure, passed through a generic identity or a shared storing
  function), owner reuse after `move`, and mutating a borrow
  capture. The `-reject-build` family (a borrow closure stored
  through a parameter) is only rejected at native admission, with
  the pinned coded CAT0202 diagnostic; same-scope Vec/Arena stores
  reject at `check` (CAT0114). The no-LLVM `--check-only` run
  asserts only the check property for the admission family.
- `mutate-structured` (48): seeded mutations of the
  module/arena-pool/closure valid sources (one `.cat` file of the
  workspace mutated), same check property as `mutate`, accepted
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
