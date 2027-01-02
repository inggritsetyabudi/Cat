# Cat vs C vs C++ vs Rust — measured 2027-01-02

The Fast goal (2027-01-01): **Fast** means runtime that stands next to or
past Rust/C/C++, compile time that stays fast without sacrificing what
matters, and small efficient binaries — shown with real examples and a
real benchmark, not asserted.

## Method

- Basis: claw 0.3.0 development build, main `d2bed254` (static
  overflow analysis merged, PR #193), GNU/Linux x86_64 VM (AMD EPYC
  9D64, loadavg ~3.5 at start, recorded in `results.json`). The
  previous basis was i73 `1828c33d` (2027-01-01, loadavg 7–19);
  absolutes moved with the quieter machine, ratios are the point.
- Compilers: gcc/g++ 13.3.0 `-O2 -s`, rustc 1.100.1 `-O -C strip=symbols`,
  `claw build --release`. No `-march=native` for anyone.
- Equivalent single-file programs in `src/`; stdout byte-identical across
  languages for every workload (the harness aborts otherwise).
- **CPU time (user+sys), not wall time**, for both compile and runtime:
  on this shared VM wall time measures the neighbours. Compile = clean
  build in a fresh directory every rep (Cat's fingerprint cache never
  hits), median of 5. Runtime = interleaved round-robin, median of 11
  (min in `results.json`).
- Binary = stripped release executable. C/C++/Cat link libc/libstdc++
  dynamically; Rust links std statically by default — that is the normal
  Rust artifact, stated rather than hidden.
- C has no standard hash map, so `map` has no C entry.
- Semantic differences kept visible: Cat checks integer overflow (panic)
  in release too and its Map preserves insertion order; Rust `-O` wraps
  on overflow and HashMap uses SipHash; C/C++ signed overflow is UB.
  Workloads avoid overflow, so results are identical.
- Reproduce from the repository root:
  `python3 docs/bench/vs/bench.py --claw /path/to/claw --compile-reps 5 --runtime-reps 11`
  (needs gcc, g++, rustc on PATH; sources in `docs/bench/vs/src/`, raw
  numbers in `docs/bench/vs/results.json`). The harness writes the kept
  executables under `docs/bench/vs/bin/` (gitignored). Re-measure on a
  quiet machine before quoting absolutes; ratios are the point.
- Basis labeling: this file is the current cross-language comparison
  (main `d2bed254`, 2027-01-02). The older tables in
  [`../RESULTS.md`](../RESULTS.md) are an i44/i45-perf lane baseline
  (2026-12-28) plus later per-slice sections; they are history, not
  current-basis numbers, and some rows (the repr200 compile row and
  the closure runtime row) were not reproduced by a later independent
  audit. Do not quote the older rows as today's performance.

## Compile time, clean build (CPU seconds, median of 5)

| program | Cat | C | C++ | Rust |
| --- | ---: | ---: | ---: | ---: |
| hello | **0.032** | 0.052 | 0.351 | 0.094 |
| loop/closure 100M | **0.036** | 0.054 | 0.352 | 0.105 |
| Vec 10M | **0.042** | 0.066 | 0.406 | 0.125 |
| Map 100k | **0.073** | — | 0.487 | 0.249 |
| string format 1M | **0.036** | 0.054 | 0.382 | 0.113 |
| fib(35) | **0.033** | 0.079 | 0.379 | 0.100 |

Cat compiles fastest on every program here including hello, roughly
1.5–2.4× faster than C, 2.9–3.4× faster than Rust, and ~10× faster
than C++ with iostream/containers included. This is single-file scale; large multi-module
programs are a different measurement (the depth/repr rows in
[`../RESULTS.md`](../RESULTS.md) are the older i44/i45-perf basis
named above, not a current-basis scaling claim).

## Runtime (CPU ms, median of 11)

| workload | Cat | C | C++ | Rust | verdict |
| --- | ---: | ---: | ---: | ---: | --- |
| hello (startup+print) | 0.91 | 0.89 | 1.78 | 1.17 | tie with C |
| loop/closure 100M | 459.0 | 424.2 | 424.4 | 456.3 | = Rust, +8% vs C |
| Vec push+sum 10M | 40.5 | 36.2 | 96.4 | 40.1 | = Rust, 2.4× faster than C++ |
| Map insert+get 100k | 8.4 | — | 11.2 | 7.2 | between C++ and Rust |
| string format 1M | **38.8** | 43.7 | 60.7 | 46.6 | Cat fastest |
| fib(35) recursion | 49.4 | 20.4 | 21.8 | 33.0 | **Cat loses: 2.4× C, 1.5× Rust** |

Honest reading: Cat runtime is in the same class as Rust/C/C++ on loop,
collections, and strings — equal to Rust on the closure loop and now
on Vec too (the static overflow analysis removed the proven-safe
accumulation guard; Vec was +25% vs Rust on the i73 basis), fastest
on string format, ahead of C++ on Vec/Map/string — but naive
recursion is a real debt (the recursive add cannot be proven safe
for unbounded n, so its overflow guard stays by design).
No row is hidden: a benchmark you only win is marketing. The claim
these numbers support is that Cat runtime **stands next to**
Rust/C/C++ on these workloads — not that it beats them in general.

## Binary size, stripped release (bytes)

| program | Cat | C | C++ | Rust |
| --- | ---: | ---: | ---: | ---: |
| hello | **6,104** | 14,472 | 14,472 | 337,216 |
| loop | **6,216** | 14,472 | 14,472 | 337,752 |
| Vec 10M | **7,048** | 14,472 | 14,568 | 338,568 |
| Map 100k | **8,440** | — | 14,568 | 350,896 |
| string 1M | **6,928** | 14,472 | 14,568 | 339,040 |
| fib | **6,576** | 14,472 | 14,472 | 337,736 |

Cat binaries are ~2.4× smaller than stripped C/C++ and ~55× smaller
than default Rust (static std). Caveat stated above: dynamic libc.

## What this does not prove

- Large-program compile scaling, incremental rebuilds (the no-op
  cache-hit figure quoted in older material comes from
  [`../RESULTS.md`](../RESULTS.md) and independent cache testing on
  older bases, not from this run), multi-module linking.
- Workloads Cat cannot express yet or that need stdlib surface still
  staged; threading; I/O-bound programs.
- Quiet-machine absolutes. Ratios on a contended VM with CPU time are
  sound; re-run `docs/bench/vs/bench.py` anywhere to check.
