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
by zero) that must stop at a named `fatal:` trap, seeded `mutate`
inputs (truncation, byte flips, nesting, giant literals, invalid
UTF-8) and `garbage` inputs that must terminate quickly with bounded
output and no compiler crash, plus the fixed regression `corpus/`.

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
