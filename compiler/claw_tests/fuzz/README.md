# Property/fuzz gate

Deterministic property/fuzz gates for the compiler — evidence
class 6 in `docs/design/memory-safety-invariants.md`. Two halves:
the structured property gate (fixed seed, fixed case counts, exact
oracles) and a coverage-guided libFuzzer gate pinned to a fixed
seed and run count. Both are sized for CI and every failure is
reproducible: structured cases byte-for-byte from the seed,
coverage findings from the saved artifact run standalone.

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

A third 2026-12-25 lane appends 72 more cases from its own
seeded streams (922 total at scale 1; the first 850 stay
byte-identical), closing the choice/generic residual the
constant-hash lane recorded:

- `choice-hash-key-valid` (12) plus an exact-stdout `--release`
  twin of every case (12): Set/Map over choice keys
  (`alpha(Int32, Int32)` / `beta(Int32)` / `gamma`) whose
  hand-written `Hash` is constant and whose hand-written `Equal`
  discriminates variant, then id — the alpha tag code is outside
  `Equal`, so `alpha(k, tag)` and `beta(k)` coexist under total
  collision and a duplicate alpha proves the stored tag code is
  kept. Random insert/contains/remove/get sequences against a
  Python model, closing scan pins insertion order; growth churns
  24–36 alpha/beta id pairs plus the gamma singleton with mass
  alpha removal/reinsertion. The fourth subfamily is the
  owned-payload form `alpha(String)` / `beta(Int32)` / `gamma`:
  picking a choice through a `ref` is rejected `CAT0201` today
  even when only copy payloads are bound and the owned payload
  is wildcarded, so no `Equal` discriminating on the owned
  payload is writable; this subfamily uses the writable
  variant-only `Equal` (via `is`) and the derived `Show` scan
  pins which owned payload a duplicate insert kept/dropped.
  The `CAT0201` limitation is recorded with a repro in the lane
  changelog, not hidden by the generator.
- `generic-hash-key-valid` (12) plus `--release` twins (12):
  Set/Map over `Wrap[T]` keys whose generic `Hash`/`Equal` impls
  are unconditional over `T` (no `T: Hash` bound; only the id
  discriminates), across `Wrap[String]`, `Wrap[Int32]`, zero-size
  `Wrap[Empty]` (distinct ids coexist), nested owned
  `Wrap[Vec[String]]`, and `Wrap[Wrap[String]]`, with a generic
  `probe_contains[T]` helper dispatching through the same impls.
  Model-checked op-by-op like the shape keys.
- `trap-choice-generic-hash-key` (6) plus `--release` twins (6):
  a trapping hand-written `Hash`/`Equal` on a choice or generic
  key — overflow in the alpha `Hash` branch or the generic
  `Hash`, division by zero in an `Equal` only same-variant/
  same-id comparisons reach, on insert and on contains/get
  probes — must stop at its named `fatal:` trap in both modes.
- `mutate-choice-generic-hash-key` (12): seeded mutations of the
  choice/generic valid sources, same check property, accepted
  mutants built only, never executed.

Options: `--seed N` (default 20261223), `--scale N` to multiply
generated counts for a longer local campaign, `--check-only`,
`--jobs N`, `--artifacts DIR` for failing sources, `--time-budget`.

## Coverage-guided gate (libFuzzer)

`fuzz_check.cpp` is a libFuzzer harness over the frontend check
pipeline (lex → parse → sema → ownership → MIR build + MIR check
gate → LIR lowering) with ASan/UBSan no-recover and
SanitizerCoverage feedback. The only expected rejection is the
coded `DiagnosticError` path; a crash, sanitizer report, or hang
is a finding and libFuzzer saves the input as an artifact.
Native codegen is out of scope (LLVM/LLD process state); the
property gate's accepted-mutant builds and native suites cover
that side.

It builds only in a dedicated directory — enabling it instruments
`claw_frontend`, which the product and no-LLVM builds must never
carry. libFuzzer ships with Clang, so there is no dependency
beyond the toolchain the product build already requires:

```bash
cmake -S . -B build-fuzz -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=/path/to/llvm-23.1.3/bin/clang++ \
  -DCLAW_WITHOUT_LLVM=ON -DCLAW_BUILD_FUZZ_HARNESS=ON
cmake --build build-fuzz --target claw-fuzz-check --parallel 4
ctest --test-dir build-fuzz -R coverage-fuzz-gate --output-on-failure
# or directly:
python3 compiler/claw_tests/fuzz/run_coverage_fuzz_gate.py \
  --harness "$PWD/build-fuzz/claw-fuzz-check"
```

`run_coverage_fuzz_gate.py` pins the campaign so it can sit in a
gate: fixed campaign seed (default 20261225, recorded in the
summary), fixed run count (default 6000 inputs, ~11 s per 3000
inputs unloaded and inside the 300 s budget even under
parallel-lane load — raise `--runs` for a longer campaign),
per-input timeout and RSS cap, and a seed corpus generated
deterministically from the property gate's single-file valid
sources at its fixed seed (deduplicated, size-capped, passed as
an explicit ordered list; regenerated byte-identically, never
committed as loose files and never grown in the repo — the
corpus directory is temporary). Replay was measured, not
assumed: identical seed/runs on the same binary drifted in
cov/ft/corpus under ASLR (pointer-hash iteration order inside
the compiler changes coverage feedback; the harness build also
disables trace-cmp/indirect-calls so no pointer-derived
dictionary operands enter), and replayed exactly (same cov, ft,
and grown corpus) with ASLR disabled. The driver therefore
probes `setarch -R` and uses it when available, recording
`aslr=off/on` in the summary so the weaker guarantee is never
silent where personality is unavailable. The canonical
reproduction of a finding is the artifact standalone
(`claw-fuzz-check <artifact>`), independent of campaign replay.
A longer local campaign is `--runs N` / `--seed N`, or libFuzzer
directly with a persistent corpus directory; findings follow the
same rule as below (minimize into `corpus/`, fix the root cause).
The harness build is not part of the product/no-LLVM ctest (it
needs its own instrumented build); `run_all_tests.sh` runs this
gate when `CLAW_FUZZ_EXE` points at a built harness and prints a
loud skip otherwise. Adding a CI job for `build-fuzz` is the
remaining wiring, recorded in the lane changelog.

When a run (here or in an audit) finds a failing input: minimize it,
add it to `corpus/` with its expectation and origin in
`corpus/corpus.json`, and fix the root cause. Never delete a corpus
entry to make the gate green. Malformed-input extremes (multi-thousand
else-if chains, 100k-digit literals, diagnostic floods) belong to the
sibling robustness suite, not here; this gate keeps mutation sizes
moderate so it stays fast.
