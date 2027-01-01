# Benchmark basis labeled; cross-language results in tree — 2027-01-01

The README's measured-numbers table quoted the i44/i45-perf lane
baseline from `docs/bench/RESULTS.md` (2026-12-28) as if it were
current, and some of those rows (the repr200 compile row, the
closure runtime row) were not reproduced by a later independent
audit. That table is gone from the README. In its place:

- The README now states Fast as three measured legs — runtime that
  stands next to (and aims past) Rust/C/C++, compile time that stays
  fast without sacrificing safety or diagnostics, and small
  efficient release binaries — and prints the cross-language table
  measured 2027-01-01 on claw 0.3.0 at i73 `1828c33d` against
  gcc/g++ 13.3.0 and rustc 1.100.1: clean-build compile CPU time
  (median of 5), interleaved runtime CPU time (median of 11),
  stdout byte-identical, stripped binary sizes. The losing
  fib(35) row (Cat 54 ms vs C 22 ms, Rust 37 ms) is printed, not
  hidden; the supported claim is that Cat runtime stands next to
  Rust/C/C++ on these single-file workloads, not that it beats
  them in general. Caveats stay attached: contended VM (load
  average 7–19), CPU time rather than wall time, Rust linking std
  statically while C/C++/Cat link libc dynamically, Cat's release
  overflow checks and insertion-ordered Map, and no claim about
  large-program compile scaling from single-file rows.
- The benchmark itself now lives in the tree under
  `docs/bench/vs/`: `RESULTS-vs.md` (method, full tables, honest
  reading), `bench.py` (the cross-language harness; defaults now
  match the recorded 5 compile / 11 runtime reps), `results.json`
  (raw numbers, versions, load averages), and `src/` (the
  equivalent single-file programs). Kept executables land in
  `docs/bench/vs/bin/`, now gitignored. This sits beside, and does
  not replace, the older Cat-only phase/runtime harness
  `docs/bench/bench.py`.
- `docs/bench/RESULTS.md` carries a basis label at the top: its
  tables are the i44/i45-perf baseline plus later per-slice
  sections, kept as history, with a pointer to the current
  comparison. The README's Vec example is the benchmark's own
  `vec.cat` workload.

No language, syntax, or ledger change: this is measurement
labeling and documentation only.

Verified on a product build of this tree (clang 18, LLVM 23.1.3):
all three README Cat fences run in release (borrow example prints
`42` / `owned text`; the Vec workload prints `49999995000000`,
matching `results.json`), the example suite passes 12/12, and the
in-tree harness smoke run (1 compile / 1 runtime rep, output to a
scratch file) reproduces the recorded binary sizes exactly with
stdout identical across languages. The doc-test script stops at
the syntax-appendix ancestor check, which already fails on the
basis commit (appendix header basis `2b6f4cc9` is not an ancestor
of the squashed main); the 83 feature-status unit tests before it
pass, and the abstraction-surface, diagnostic-code, and PRD
doc-test checks after it pass when run individually.
