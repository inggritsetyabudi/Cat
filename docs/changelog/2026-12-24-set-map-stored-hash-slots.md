# 2026-12-24 — Set/Map stored-hash slots

Set/Map slots now store the key's `UInt64` hash beside the
element/pair. The hash is computed once, from the incoming key
at insertion (literal element, `insert`), and written into the
slot's trailing eight bytes before the append commits; search
(`contains`/`get`/`remove`, and the duplicate check inside
`insert`/literals) filters candidates by comparing the stored
hash and runs equality only on a hash match. A stored key's
hash is never recomputed, so a hand-written `Hash` runs exactly
once per operation — on the probe/incoming key — instead of
once per stored candidate. No surface, order, or semantic
change: insertion order, first-occurrence duplicates, Map
replace-in-place (stored key, position, and hash untouched;
old value returned, incoming key dropped once), removal
shifting later slots down with their hashes, reinsertion
appending at the end, drop order/count, and the OOM abort on
insert growth are all unchanged. Queue slots are unchanged
(no key, no hash). This is not a hash table — search is still
a linear scan over insertion order, and no hybrid/table
design is decided here.

Layout: element/pair at slot offset 0 as before, hash at the
element size rounded up to eight, stride rounded up to the
slot alignment (at least eight) — `direct_hash_slot_*` in
`admission.h`, shared by the builder, scan iteration, and the
outlined drop glue (a separate `claw.drop.hashed.*` glue walks
the wider stride; Vec/Queue keep `claw.drop.vec.*`). Buffer
growth already moves slots bitwise through `realloc`, so the
stored hash travels with its slot across reallocation; the
reserve alignment argument is now at least eight. Memory cost
is eight bytes per slot plus alignment padding (a
`Set[Int64]` slot grows 8 -> 16 bytes, `Set[String]` 24 -> 32,
a `Map[Int64, Int64]` pair 16 -> 24, `Set[Int32]` and
`Map[Int32, Int32]` slots 4/8 -> 16, which moves the
alloc-fault growth realloc for both to 128 bytes).

Invariant, stated plainly: the stored hash is the insertion
hash. The Hash contract already requires equal keys to hash
equal; now a stored key's hash/equality must also not change
while it is stored. There is no `ref mut` to a stored key
(scan binds `ref`, `Map.get` returns `Maybe[ref V]`), so the
only way to break it is interior mutation through a key field
(for example an `Anchor` the hand-written `Hash` reads) — the
same break a hash table would suffer, documented rather than
checked. A hand-written `Hash` with side effects now
observably runs once per operation instead of once per
candidate; that call-count reduction is the point of the
change and is pinned by fixture.

## Search-loop pipelining

The old loop recomputed every candidate's hash, and LLVM's O2
pipeline (release builds) if-converted the Bool-result Set
search into a data-dependent index increment
(`addq %r8, %rsi` where `%r8` is the `setne` of the hash
compare): the next candidate's address waited on the full
splitmix64 latency chain (two dependent `imulq`) of the
current one, so iterations could not pipeline. The
index-result Map search kept the branchy pointer-bump form
and ran roughly an order of magnitude faster per candidate
on the same workload shape. With the stored hash the
per-candidate path is one load, one compare, one
well-predicted branch, and the emitted loop is the branchy
pointer-bump form for Set too (`cmpq %r14, (%rcx); jne next;
addq $0x10, %rcx` for `Set[Int64]`); the only `imulq` left
is the probe hash, once per operation. The IR loop also no
longer carries a found flag through the condition: the first
hash match that equality confirms exits straight to done, so
the loop carries only the index. No manual unrolling,
prefetch, or hash-table probing was added. `perf` is not
available on this VM, so the evidence is the disassembly
shape plus the timings below, not hardware counters.

## Benchmark

Method: four generated Cat programs per size N in
{100, 1000, 4000}, built `--release` with the baseline claw
(main `6faad5f`) and with this change, run interleaved
(base/new alternating order) nine rounds each on the shared
VM (other slices building; occasional ~30 ms spikes hit both
binaries, so the minimum is the robust figure and the median
is reported beside it). Each program inserts N distinct keys
(each insert searches the current set/map), then runs N
miss lookups and N hit-last lookups (`set_shape` runs miss
lookups only, plus a final scan), and prints a checksum;
outputs matched between base and new in every workload.
Workloads: `set_int` = `Set[Int64]`, `set_string` =
`Set[String]` (`key-<i>-abcdefghij`), `set_shape` =
`Set[Key]` with `@derive(Hash, Equal)` over
`{a: Int64, b: Int64, c: String}`, `map_int` =
`Map[Int64, Int64]` insert + `get`. Times are whole-process
wall milliseconds.

| workload | N | base min | base med | new min | new med | speedup (min) |
|---|---:|---:|---:|---:|---:|---:|
| set_int | 100 | 1.39 | 1.55 | 1.16 | 1.33 | 1.20x |
| set_int | 1000 | 20.29 | 20.97 | 2.33 | 2.58 | 8.73x |
| set_int | 4000 | 412.62 | 435.00 | 20.89 | 23.01 | 19.75x |
| set_string | 100 | 1.50 | 1.57 | 1.13 | 1.35 | 1.32x |
| set_string | 1000 | 37.37 | 63.77 | 2.50 | 2.68 | 14.93x |
| set_string | 4000 | 623.89 | 846.03 | 21.01 | 22.48 | 29.70x |
| set_shape | 100 | 1.24 | 1.33 | 1.11 | 1.17 | 1.11x |
| set_shape | 1000 | 16.30 | 20.41 | 2.28 | 2.72 | 7.15x |
| set_shape | 4000 | 341.12 | 370.37 | 14.77 | 16.02 | 23.09x |
| map_int | 100 | 1.02 | 1.07 | 1.02 | 1.04 | 1.00x |
| map_int | 1000 | 2.86 | 2.94 | 2.46 | 2.51 | 1.16x |
| map_int | 4000 | 30.34 | 54.77 | 23.99 | 24.73 | 1.26x |

Raw runs (ms, nine interleaved rounds each) for the N=4000
rows; smaller sizes are process-startup dominated:

- set_int base `[435.0, 412.6, 469.5, 457.9, 414.5, 436.1,
  428.8, 421.8, 463.3]`, new `[50.8, 21.9, 21.7, 20.9, 25.2,
  50.4, 52.9, 23.0, 21.1]`
- set_string base `[872.9, 846.0, 874.3, 835.2, 864.5, 948.6,
  698.8, 623.9, 682.4]`, new `[21.5, 50.3, 22.5, 50.9, 23.9,
  27.9, 21.7, 21.0, 21.8]`
- set_shape base `[400.1, 409.0, 388.1, 370.4, 343.7, 380.5,
  341.1, 348.7, 366.6]`, new `[44.2, 15.1, 14.9, 15.5, 49.3,
  18.0, 14.8, 41.5, 16.0]`
- map_int base `[59.7, 54.8, 30.5, 30.6, 60.1, 59.9, 31.5,
  30.3, 61.7]`, new `[24.0, 24.4, 50.8, 24.7, 24.4, 25.8,
  53.0, 24.0, 24.9]`

Reading: the Set gains are mostly the removed per-candidate
hash recomputation (splitmix64 for scalars, FNV-1a over the
bytes for `String`, fieldwise combine for the derived shape)
plus the un-pipelined if-converted loop it fed. Map gains
less because its loop already pipelined; what remains is the
removed mix64 against a wider stride (16 -> 24 bytes), so
fewer stored hashes share a cache line. At N=100 everything
is startup noise. Search is still O(n) per lookup and O(n^2)
to build by inserts; at N=4000 the new `set_int` total
(~21 ms for ~40M candidate visits) is the linear scan itself,
which only a table design (undecided) would change.

## Evidence

- Fixture `revise_smq_hash_slot_native.cat` exact in debug
  and release (`smq-hash-slot-native` in
  `run_llvm_direct_tests.py`, 82 lines): the Noisy
  hand-written Hash prints exactly once per operation (the
  baseline prints it once per stored candidate — verified
  before the change), constant-hash collisions separated by
  Equal, shift-remove with hash travel, duplicate-first,
  Map replace/get/remove/reinsert order, derived/String/
  Int128/Bool/Char keys, nested owned Set/Map drop through
  the hashed stride, growth to 200 with half removed.
- `native-direct-integration` ctest passed (all admitted
  fixtures debug+release, including the existing
  `set-map-queue-native` and `smq-audit-native`).
- `native-alloc-fault` ctest passed with the growth realloc
  size updated to 128 bytes for set-insert and map-insert
  (hashed 16-byte slots); the abort message and contract are
  unchanged.
- Product build 0 warnings (LLVM SDK 23.1.3 clang).

Residual: linear scan remains O(n) per lookup; a
hash-table/hybrid design is undecided and not built here.
`Show`/`get_mut`/index/`in`/capacity surface unchanged
(rejected by name). Queue `pop` still shifts O(n). The
stored-hash invariant under interior mutation of a key field
is documented, not checked.
