# Claw compile + runtime benchmark — i44/i45-perf basis

> **Basis label (2027-01-01):** the tables below are an i44/i45-perf
> lane baseline (2026-12-28) plus later per-slice sections, kept as
> history. They are not current-basis numbers, and some rows (the
> repr200 compile row, the closure runtime row) were not reproduced
> by a later independent audit. The current cross-language
> comparison (Cat vs C/C++/Rust, i73 `1828c33d`, 2027-01-01) is
> [`vs/RESULTS-vs.md`](vs/RESULTS-vs.md), with its harness, sources,
> and raw numbers under `vs/`.

Efficiency goal (2026-12-28): compile time + runtime speed are tested hard once the language is ready, including independent testing. This is the first measured baseline; no safety/semantics were sacrificed for the numbers.

- Measurement basis: `2a5bc9af` (the i45-perf lane on top of integrasi44 `23892fa9`), binary `cat-i45-perf-wt/build-i45/claw`. The integrasi45 union was built on top of `49beb57e` (tree `3be9b4fa`, identical to official main after PR #150); the numbers below have not been re-measured on the union binary, so this is a lane baseline, not a union gate.
- Machine: 4-CPU VM, 8 GB RAM, other lanes running in parallel (contention exists; the depth200 `llvm` figure once exceeded 180 s under heavy contention vs 41 s normally).
- Method: `CLAW=<claw> python3 docs/bench/bench.py --reps 5`. Cold = first run, warm = median of 5 (depth: 1 warm because it is expensive). Cold here is not page-cache cold (no drop_caches). Phases are approximated by subcommand differences: `check` ≈ parse+sema+ownership, `llvm−mir` ≈ LIR+LLVM IR, `build−llvm` ≈ opt+object+LLD.
- C++ baseline: `g++ -O2` on equivalent programs (vector/unordered_map/lambda/abs), one run, same machine.

## Compile (seconds, warm median; cold in parentheses)

| workload | check | hir | mir | llvm | build | build --release |
|---|---|---|---|---|---|---|
| hello | 0.007 (0.008) | 0.007 | 0.007 | 0.008 | 0.031 | 0.031 (0.030) |
| repr200 (200 chained generic fns+shapes) | 0.048 (0.051) | 0.025 | 0.046 | 0.091 | 0.142 | 0.139 (0.155) |
| depth50 (nested scan+span) | 0.031 | 0.012 | 0.025 | 0.633 | 1.208 | 1.298 |
| depth100 | 0.070 | 0.019 | 0.051 | 5.069 | 9.781 | 10.087 |
| depth200 | 0.190 | 0.034 | 0.140 | 41.108 | 82.873 | 83.470 |

Compile findings:
1. The frontend is healthy and near-linear: depth200 `check` 0.19 s, repr200 0.05 s. The i43–i45 perf work is proven here.
2. The explosion is in the LLVM/backend phase, super-quadratic in nesting depth: depth 50→100→200, `llvm` 0.63→5.07→41.1 s (≈8× per doubling, ~cubic), `build` ≈2× `llvm` (opt+object+LLD explode too, not only IR emission). This is the number-one compile-time regression target.
3. Small representative programs are very fast: repr200 release build 0.14 s, hello 0.03 s. In-process LLD linking is not a bottleneck at this scale (hello `build−llvm` ≈0.023 s).
4. Cold≈warm (difference <10%): there is no meaningful cross-run cache; incremental compilation does not exist / is not felt yet — record it as future room, not a regression.

## Runtime (release, median; stdout verified)

| workload | C@ | equivalent C++ -O2 | note |
|---|---|---|---|
| startup hello | 0.0013 s, exe 7,904 B | — | C++ baseline exe 18,184 B |
| Vec push+sum 10M | 0.058 | 0.177 (wall, high sys) | C@ competitive |
| Map insert+get 10k | 0.039 | — | |
| Map insert+get 30k | 0.333 | — | 8.5× for 3× the data |
| Map insert+get 100k | 3.860 | 0.013 (unordered_map) | ~290× slower, quadratic |
| closure 100M (anti-closed-form recurrence) | 0.457 | 0.579 | C@ faster |
| generic `ident[T]` 100M | 0.468 | — | on par with closure |
| foreign `abs` via raw wrapper 100M | 0.486 | 0.551 | FFI overhead not felt |
| f-string 1M | 0.039 | — | |

Runtime findings:
1. The Map/Set hash-filtered linear search (the PRD itself noted "not yet benchmarked") is now measured quadratic: 10k→30k→100k = 0.039→0.333→3.86 s. This is the largest runtime debt; the already-recorded open hybrid hash table is its repair path, without changing insertion-order iteration semantics.
2. Outside Map, runtime is healthy: Vec/closure/generic/foreign/string are all on par with or faster than C++ -O2 on these workloads; startup 1.3 ms; exe 7.9–9.6 KB.
3. Overflow panic & ownership show no measurable cost on these scalar workloads (closure/generic/foreign within ±5% of each other).

## Measured regression targets (proposed gate, not a decision)

- `check` repr200 ≤0.10 s, depth200 ≤0.40 s (2× baseline).
- `build --release` repr200 ≤0.30 s; depth100 ≤20 s until the backend is fixed, then lower the target following the fix (depth200 build ≤10 s as the backend-fix target, from 83 s).
- Runtime Map 100k insert+get ≤0.10 s after the hash table (from 3.86); before that, forbid >10% regression per scale.
- Startup ≤5 ms, hello exe ≤16 KB.

## Further independent testing (after the basis is ready, public material only)

Next independent testing: (1) reproduce this harness on a clean machine and report deviations; (2) adversarial compile workloads of your own (depth, generic width, contract chains) hunting other superlinear forms in the backend; (3) 1M-scale collection runtime (Map/Set/Queue/Arena/Pool) + mixed string/closure; (4) compare equivalent Rust/C++ with the same methodology. Every external claim is independently validated before use.

## i46: hybrid Map/Set hash index (2026-12-28)

Linear search was replaced with an open-addressing index behind the dense insertion-order buffer (same allocation, the `{ptr,len,cap}` header unchanged; 2*cap hash-tagged entries, load factor ≤1/2, remove rebuilds without tombstones). Semantics unchanged: insertion-order scan, duplicate key+first position, Equal decides collisions.

Exact method: before binary = release build `714d8888`, after binary = the i46 lane on top of it, workloads `rt_map{10000,30000,100000}` `build --release`, 5 runs per scale interleaved before/after on the same machine, median, stdout verified (`n*(n-1)`). The machine was under parallel-lane contention: the before figure at 100k (15.80 s) is far above the i45 baseline (3.86 s) and the after runs are bimodal (min 0.010 s), so the interleaved ratio is what should be read, not the absolute figures.

| workload | before (median) | after (median) | ratio |
|---|---|---|---|
| Map insert+get 10k | 0.2016 s | 0.0074 s | 27× |
| Map insert+get 30k | 1.8666 s | 0.0090 s | 207× |
| Map insert+get 100k | 15.7990 s | 0.0702 s | 225× |

Honest cost: Set/Map allocation becomes `cap*(stride+16)` bytes (a 16-byte index per unit of cap; Map[Int32,Int32] stride 16 → 32 bytes per cap entry, 2× before) and the rt_map exe goes 7,568 → 8,088 bytes. The "Map 100k ≤0.10 s after the hash table" target is met on this contended median (0.070 s) and far below it on an uncontended run (min 0.010 s); re-measure on a clean machine before making it a hard gate.

## i47: incremental Set/Map remove (2026-12-28)

The old remove shifted dense slots one by one and then rebuilt the whole hash index (`reindex` O(cap + len)) on every remove — even removing the last slot was O(n). i47 replaced it with `smq.remove_at`: the index entry is deleted in place with backward-shift (no tombstones, cluster order and same-hash candidate probe order = insertion order preserved), dense slots are shifted with one `memmove`, then the index entries of shifted slots are decremented by one — a per-slot probe when few shifted (`shifted * 16 <= cap`), one branchless vectorized scan over 2*cap entries when many did. Queue `pop` also memmoves. Semantics unchanged: insertion-order scan, remove preserves the order of the rest, reinsert appends at the end, drop exactly once. Exact debug+release fixture `revise_smq_remove_native.cat` (last-slot/front/near-end/strided/constant-hash cluster/String Set/Queue, order checksum + get sweep each phase).

Exact method: before binary = release build `765f5bcf` (integrasi46), after = the i47 lane on top of it, new `rt_map_rm_*` workloads in `bench.py`, `build --release`, 5 runs interleaved before/after, median, identical stdout verified. The machine was under heavy contention (load ±5, parallel lanes): absolute figures inflated ±2–3× over quieter i47 runs (front 0.94 s, even min 4.97 s), so the interleaved ratio is what should be read.

| workload | before (median) | after (median) | ratio |
|---|---|---|---|
| Map insert+get 100k | 0.0084 s | 0.0084 s | 1.0× (no regression) |
| Map remove from back 100k (always the last slot) | 40.01 s | 0.0175 s | ±2,300× |
| Map remove from front 30k (always the first slot) | 3.01 s | 2.39 s | 1.3× |
| Map remove even 50k of 100k + scan the rest | 45.04 s | 14.11 s | 3.2× |

Honest remainder: front/middle remove remains quadratic in total. The dense insertion-order buffer forces an O(n) memmove per remove and an O(n) index-entry decrement per remove (a 2*cap scan or a per-shifted-slot probe); what disappeared is the full index rebuild and the per-slot shift loop, not the asymptotic order. Removing it needs a holed dense representation + compaction (like Python's dict; even Rust indexmap's `shift_remove` is O(n)) — a material representation change that has not been decided, not something done silently in this perf lane.

Binary cost: the remove-workload exe goes 8,600 → 9,232 bytes (+632, `remove_at` retained); `rt_map100000` stays 8,088 bytes and hello stays 6,104 bytes (remove unused, DCE'd). Depth200 compile on the i47 binary (wall, same contention): `check` 0.20–0.25 s, `llvm` 0.55–0.65 s, `build` 0.87–0.94 s, `build --release` 2.3–3.3 s — no regression from i46 (±0.79 s build on a quieter machine); the release remainder is the LLVM opt pipeline.

## i48: holed dense Set/Map + threshold compaction (2026-12-28)

Setya's representation decision of 2026-12-28 closes i47's quadratic
remainder: dense insertion-order slots are now holed. The hashed header is
`{ptr, live, cap, used, first_live}` (40 bytes, frontend + admission layout
the same; Vec/Queue/String stay 24 bytes), a live slot's stored hash is
forced to have its sign bit as the live marker and a hole stores 0 (no extra
marker byte, the zero-size dummy slot is not used). `remove` deletes the
index entry by backward-shift (no index tombstones), drops the key/value
directly exactly once, leaves a hole, and advances `first_live` past the
hole prefix (each slot is passed once between compactions, so repeated
take-first is not quadratic). Compaction happens only when holes > live,
checked at `remove` and when an append finds `used == cap`: live slots move
down in insertion order bitwise with no clone/drop, `used = live`,
`first_live = 0`, capacity `cap > 4*live` shrinks to the smallest power of
two `>= max(4, 2*live)` (a failed shrink keeps the old allocation, still
correct), and the index is rebuilt from the stored hashes. The
operation-boundary invariant is holes <= live, so scan/drop walk at most
±2×live slots and skip holes (drop in reverse live order). Insert always
appends at `used` (holes are not reused), so a reinsert always lands at the
end. Mutation during iteration stays forbidden by the borrow checker, so
compaction is unobservable to a live scan/get/get_mut borrow and no `ref`
lives across a compaction.

Honest claim: `remove` is amortized O(1) for a healthy hash; a
compaction-triggering `remove` is O(n); a hand-written constant hash stays
correct through `Equal` but probes can be O(n) per operation. Between
compactions holes must accumulate past live, and growth happens only at
`used == cap` with holes <= live (live >= cap/2), so compaction, rebuild,
shrink, and growth are all amortized O(1) per insert/remove and `cap` stays
O(live).

Exact method: before binary = release build of basis `1b03283e` (early
integrasi48), after = the i48 lane on top of it; `rt_map_rm_*` workloads in
`bench.py` (new: front/mid/first/mixed 100k; old back/even 100k and front
30k retained), `build --release`, before/after stdout verified identical for
every pattern/scale. The machine was under parallel-lane contention (load
±3–9): after figures are the median/min of 15 interleaved runs in a quieter
window (load ±2.8), before quadratic figures are one run per pattern/scale
under heavier contention (a 15-run median makes no sense for tens-of-seconds
runs), so ratios are orders of magnitude, not precision; the after scaling
is what should be read for linearity.

| workload 100k | before (1 run) | after (median/min of 15) | ratio order |
|---|---:|---:|---:|
| Map insert+get (control) | 0.0100 s median | 0.0096/0.0083 s | 1.0× (no regression) |
| remove from front (always the first slot) | 61.53 s | 0.0140/0.0117 s | ±4,400× |
| remove from middle (median out) | 51.88 s | 0.0160/0.0119 s | ±3,200× |
| remove even 50k + scan the rest | 14.96 s | 0.0116/0.0103 s | ±1,300× |
| remove from back (always the last slot) | 0.0120 s median | 0.0141/0.0114 s | ±1.0× (already linear in i47) |
| take-first (scan+stop, remove) | 48.30 s | 0.0164/0.0138 s | ±2,900× |
| mixed (4 rounds of churn+scan) | 154.93 s | 0.0784/0.0450 s | ±2,000× |

After scaling (min of 15 runs, ms; ratio per doubling approaching 2× =
linear), before in parentheses (seconds, 1 contended run, ratio far above
2× = quadratic):

| pattern | 25k | 50k | 100k | after min ratio |
|---|---:|---:|---:|---|
| front | 3.5 (2.39) | 5.8 (7.48) | 11.7 (61.53) | 1.7× / 2.0× |
| middle | 3.2 (1.50) | 5.9 (5.19) | 10.7 (51.88) | 1.8× / 1.8× |
| back | 3.3 | 5.2 | 10.9 | 1.6× / 2.1× |
| mixed | 9.0 (8.90) | 18.9 (53.42) | 40.6 (154.93) | 2.1× / 2.1× |
| even | 3.4 (0.70) | 5.6 (4.12) | 9.9 (14.96) | 1.6× / 1.8× |
| take-first | 4.2 (2.52) | 6.8 (10.47) | 15.1 (48.30) | 1.6× / 2.2× |

Binary/memory cost: the release remove-workload exe shrinks (front/middle
9,216 → 9,016/9,048 bytes, even 9,232 → 9,128, back 9,232 → 9,032,
take-first 9,168 → 9,128, mixed 10,896 → 10,088; the removed i47
memmove/entry-decrement code is larger than the compaction that came in);
`rt_map100000` (insert+get only) goes 8,088 → 8,440 bytes (+352, the append
path retains the new reserve/compaction/commit), hello stays 6,104 bytes.
Peak RSS of the 100k workloads is the same at page granularity (7,480 KB
front/even/insert+get before and after; mixed after 9,516 KB); the container
header is +16 bytes on stack/in a field, the dense+index allocation stays
one `cap*(stride+16)` allocation with `cap` O(live) and holes <= live at
operation boundaries.

Exactness: fixture `revise_smq_dense_holes_native.cat` (front 9k/12k,
take-first 1k, even up to holes == live then past the threshold, generic
get_mut after compaction, duplicate after compaction, owned constant-hash
cluster, `Map[String, Vec[String]]`, closure value, `Set[String]` churn
after peak/shrink, zero-size key/value/element, empty churn, `Array[Map]`
and the recursive shape `Array[Map[Int32, Graph], 1]`) and the workspace
(shared manual Hash/Equal, front drain 3k/4k) exact in debug+release; the
naive-model fuzz `run_smq_dense_fuzz_tests.py`, 3 seeds × 20k mixed Map+Set
operations, exact in debug+release against Python's `OrderedDict`; the
fixture is in the default-matrix sanitizer subset (ASan/UBSan/LSan exact,
empty stderr).

## i50: Queue head offset + threshold compaction (2026-12-28)

Measured first on the i49 basis (`2935c68e`): compile depth, Map/Set
insert+get+remove, Queue drain/churn, and hello/collections binary size.
Map/Set were already linear (insert+get+remove min 3.1/5.2/9.4/18.4 ms
Set and 3.1/5.4/9.6/18.4 ms Map at 25k/50k/100k/200k, interleaved
before/after), depth compile matched the i47 figures (depth200 check
0.195 s, build 0.72 s, build --release 2.16 s, min of 5 interleaved),
and hello/collections stayed 6,104/9,016 bytes. The largest measured
debt was Queue: `pop` memmoved every remaining slot down, so draining
or churning a queue was quadratic — the same shape i48 removed from
Map/Set remove, left in the one container whose defining operation is
front removal.

Queue now carries a head-offset header `{ptr, len, cap, head}` (32
bytes, frontend layout and admission the same; Vec/String stay 24,
Set/Map stay 40). Live elements are `[head, head + len)`; `pop`
advances head and moves no slot on the common path. Compaction moves
the live range to the front bitwise (no clone/drop) only when
`head > len` and `head >= 64` on pop, or when a push finds the tail
full with `head >= len` (no allocation there, so `try_push` cannot
fail on that path; a small head grows geometrically instead of
memmoving `len` elements for one slot). An emptied queue resets head
to 0; capacity is retained like Vec pop (no shrink), so `cap` stays
O(peak len) and head stays O(len) between compactions. Every
compaction moves at most as many elements as pops since the last
compaction/growth, so push and pop are both amortized O(1); a
compaction-triggering operation is O(n). Scan walks `[head, head +
len)` front to back and drop walks it in reverse, exactly once;
mutation during iteration stays forbidden by the borrow checker, so
compaction is unobservable to a live scan borrow. Semantics unchanged:
FIFO order, `push` OOM abort, `try_push` returns the element only on
a real allocation failure, duplicate/order/drop rules untouched.

Exact method: before binary = release build of basis `2935c68e`, after
= the i50 lane on top of it; new `rt_queue_drain*`/`rt_queue_churn*`/
`rt_set*` workloads in `bench.py` (drain = push n then pop n, churn =
pop/push at fixed length n plus a final scan), `build --release`, 15
runs per scale interleaved before/after on the same machine, median
(min in the scaling table), identical stdout verified at every scale.
Load was moderate (about 2); the interleaved ratio is what should be
read.

| workload | before (median) | after (median) | ratio |
|---|---:|---:|---:|
| Queue drain 25k | 0.0228 s | 0.0014 s | 16x |
| Queue drain 50k | 0.1167 s | 0.0018 s | 66x |
| Queue drain 100k | 0.4917 s | 0.0019 s | 262x |
| Queue drain 200k | 1.6142 s | 0.0024 s | 677x |
| Queue churn 25k | 0.0696 s | 0.0014 s | 48x |
| Queue churn 50k | 0.2304 s | 0.0019 s | 119x |
| Queue churn 100k | 0.8499 s | 0.0024 s | 354x |
| Queue churn 200k | 3.6909 s | 0.0031 s | 1,188x |
| Set insert+contains+remove 100k (control) | 0.0099 s | 0.0096 s | 1.0x |
| Map insert+get+remove 100k (control) | 0.0105 s | 0.0106 s | 1.0x |
| Map insert+get 100k (control) | 0.0069 s | 0.0069 s | 1.0x |
| Map remove front 100k (control) | 0.0090 s | 0.0094 s | 1.0x |

After scaling (min of 15 runs, ms; ratio per doubling approaching 2x
at the larger scales = linear, the small scales are startup-bound),
before in parentheses (median seconds, ratio far above 2x =
quadratic):

| pattern | 25k | 50k | 100k | 200k | after min ratio |
|---|---:|---:|---:|---:|---|
| drain | 1.2 (0.0228) | 1.3 (0.1167) | 1.5 (0.4917) | 1.9 (1.6142) | 1.1x / 1.2x / 1.3x |
| churn | 1.4 (0.0696) | 1.5 (0.2304) | 1.9 (0.8499) | 2.6 (3.6909) | 1.1x / 1.3x / 1.4x |

Compile/binary controls (5 interleaved runs, median/min): depth50
check 0.032/0.031 -> 0.057/0.032 s, build 0.116/0.108 -> 0.111/0.109,
release 0.308/0.283 -> 0.275/0.245; depth100 check 0.106/0.098 ->
0.101/0.099, build 0.281/0.217 -> 0.287/0.251, release 0.902/0.657 ->
0.708/0.616; depth200 check 0.197/0.195 -> 0.199/0.192, build
0.762/0.723 -> 0.850/0.830, release 2.172/2.162 -> 2.274/2.195 — no
regression beyond run-to-run contention (the depth workloads use no
Queue; the release remainder is still the LLVM opt pipeline). Hello
exe stays 6,104 bytes and collections 9,016 bytes (Queue push only,
pop/compact DCE'd); the drain exe goes 7,368 -> 7,416 bytes (+48) and
churn 7,480 -> 7,784 (+304, reserve/compact retained). The header is
+8 bytes on stack/in a field; the allocation stays one geometric
buffer with no index.

Exactness: fixture `revise_queue_head_native.cat` (12k drain past
several pop compactions, scan with a nonzero head, refill, steady
5k churn x20k, small-queue growth under the compaction floor,
try_push after pops, owned String/Vec elements, shape field, Array
of queues, returned queue, Unit/zero-size elements, generic rotate
over plain and owned queues; expected output verified against a
Python deque model and identical on the before binary) exact in
debug+release and in the default-matrix sanitizer subset; the
existing Queue OOM fault-injection fixtures pass unchanged (the
growth allocation shape is the same). Gate: frontend 1824 counted
cases, ctest 18/18 (native-direct-integration, default-matrix,
direct-sweep, alloc-fault, property-fuzz, sanitizer, smq-dense-fuzz,
inventories).

## fast-opt: helper-store proof pre-filter (2027-01-01)

`claw check` repr200 had regressed since integrasi64 (the
unconditional side scans): `proveHelperBody` ran both proof
walks for every owned-argument call, including callees with
no `ref mut` parameter that can never prove a store target.
The exact pre-filter (same signature types `noteTarget`
reads, receiver included) returns the walks' `nullopt`
without walking those bodies; callees with a `ref mut`
target are walked unchanged, and a 16-probe differential is
byte-identical before/after.

Exact method: before binary = product Release build of main
`9b6253a8`, after = the same tree plus the pre-filter,
`claw check docs/bench/workloads/repr200.cat`, 11 interleaved
runs per binary, CPU time (`RUSAGE_CHILDREN`) and wall,
median, stdout/stderr verified identical, load average about
2.8 (contended VM; read the interleaved ratio).

| workload | before (median CPU) | after (median CPU) | ratio |
|---|---:|---:|---:|
| check repr200 | 0.519 s | 0.056 s | 9.3x |

Wall medians agree (0.519 s -> 0.056 s); minima 0.493 s ->
0.053 s CPU. This is a check-time fix only: no runtime,
binary-size, or README-table claim changes with it, and the
cross-language table keeps its labeled i73 basis until a
full median re-measure.
