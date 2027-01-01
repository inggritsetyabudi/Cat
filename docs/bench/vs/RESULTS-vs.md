# Cat vs C vs C++ vs Rust — measured 2027-01-01

The Fast goal (2027-01-01): **Fast** means runtime that stands next to or
past Rust/C/C++, compile time that stays fast without sacrificing what
matters, and small efficient binaries — shown with real examples and a
real benchmark, not asserted.

## Method

- Basis: claw 0.3.0 development build, i73 `1828c33d`, GNU/Linux x86_64
  VM (AMD EPYC 9D64, shared with parallel build lanes — loadavg 7–19
  during the run, recorded in `results.json`).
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
  (i73 `1828c33d`, 2027-01-01). The older tables in
  [`../RESULTS.md`](../RESULTS.md) are an i44/i45-perf lane baseline
  (2026-12-28) plus later per-slice sections; they are history, not
  current-basis numbers, and some rows (the repr200 compile row and
  the closure runtime row) were not reproduced by a later independent
  audit. Do not quote the older rows as today's performance.

## Compile time, clean build (CPU seconds, median of 5)

| program | Cat | C | C++ | Rust |
| --- | ---: | ---: | ---: | ---: |
| hello | 0.086 | 0.075 | 0.578 | 0.188 |
| loop/closure 100M | **0.051** | 0.081 | 0.572 | 0.149 |
| Vec 10M | **0.053** | 0.088 | 0.591 | 0.172 |
| Map 100k | **0.119** | — | 0.754 | 0.555 |
| string format 1M | **0.051** | 0.095 | 0.582 | 0.175 |
| fib(35) | **0.050** | 0.112 | 0.541 | 0.159 |

Cat compiles fastest on every non-trivial program here (hello is a tie
with C within noise, mins 0.041 vs 0.063), roughly 1.6–2.2× faster than
C, 2.9–3.4× faster than Rust, and ~11× faster than C++ with iostream/
containers included. This is single-file scale; large multi-module
programs are a different measurement (the depth/repr rows in
[`../RESULTS.md`](../RESULTS.md) are the older i44/i45-perf basis
named above, not a current-basis scaling claim).

## Runtime (CPU ms, median of 11)

| workload | Cat | C | C++ | Rust | verdict |
| --- | ---: | ---: | ---: | ---: | --- |
| hello (startup+print) | 1.45 | 1.45 | 2.88 | 2.15 | tie with C |
| loop/closure 100M | 472.6 | 434.6 | 438.8 | 471.9 | = Rust, +9% vs C |
| Vec push+sum 10M | 58.3 | 49.5 | 119.3 | 46.6 | +25% vs Rust, 2× faster than C++ |
| Map insert+get 100k | 10.4 | — | 12.4 | 8.7 | between C++ and Rust |
| string format 1M | 53.7 | 46.6 | 56.2 | 49.4 | same pack (min: Cat fastest, 38.8) |
| fib(35) recursion | 53.6 | 21.6 | 23.7 | 36.7 | **Cat loses: 2.5× C, 1.5× Rust** |

Honest reading: Cat runtime is in the same class as Rust/C/C++ on loop,
collections, and strings — equal to Rust on the closure loop, ahead of
C++ on Vec/Map/string — but naive recursion is a real debt (overflow
checks + call overhead are the suspects; not yet profiled to a fix).
No row is hidden: a benchmark you only win is marketing. The claim
these numbers support is that Cat runtime **stands next to**
Rust/C/C++ on these workloads — not that it beats them in general.

## Binary size, stripped release (bytes)

| program | Cat | C | C++ | Rust |
| --- | ---: | ---: | ---: | ---: |
| hello | **6,104** | 14,472 | 14,472 | 337,216 |
| loop | **6,216** | 14,472 | 14,472 | 337,752 |
| Vec 10M | **7,200** | 14,472 | 14,568 | 338,568 |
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
