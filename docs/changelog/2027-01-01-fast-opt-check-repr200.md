# Fast compile: helper-store proof walks skip callees that cannot prove

`claw check` on the repr200 workload (200 chained generic
functions and shapes) had regressed since integrasi64: the
helper-store proof ran both of its body walks (zero-scan and
conditional) for every owned-argument call, including callees
that can never prove a store. A proof requires a proven
target, the target is set only by `noteTarget`, and
`noteTarget` admits only a `ref mut` parameter (the receiver
included), read through the same signature parameter types
the walks use.

`proveHelperBody` now applies that exact pre-filter first: a
callee with no `ref mut` parameter or receiver returns the
same `nullopt` both walks would have derived, without
walking the body per call. Callees with a `ref mut` target
are walked exactly as before, so store/extraction proofs,
diagnostics, and rejection semantics do not change; the
filter is a necessary condition read from the same source
`noteTarget` reads, not a heuristic. An adversarial audit
checked the receiver-only method, `self: ref` plus `ref mut`
parameter offset, generic, imported, closure/fn-value, and
forwarding shapes: none can prove without a `ref mut`
parameter, and a 16-probe differential (legal store/method/
extraction/generic/forwarding forms and `CAT0202` pop,
discard, sink, closure, and imported forms) is byte-identical
in exit code and diagnostics before and after.

Measured on this basis (main `9b6253a8`, product Release,
clang 18.1.3 + LLVM 23.1.3, interleaved before/after,
CPU time `RUSAGE_CHILDREN`, median of 11, load average
about 2.8): `claw check docs/bench/workloads/repr200.cat`
median **0.519 s -> 0.056 s** (9.3x; wall 0.519 s ->
0.056 s; minima 0.493 s -> 0.053 s). The README benchmark
table is not changed by this slice: its numbers keep their
labeled i73 basis until a full median re-measure.

No syntax, surface, or ledger change.

Gate (product Release, clang 18.1.3 + LLVM 23.1.3): build
rc0, 0 warnings; frontend 2211 counted cases; ctest 25/25;
`run_all_tests.sh` rc0 (27 suites, doc tests 83 OK, syntax
appendix 203 entries 132N/7C/62R/2?, coverage-fuzz harness
skipped loudly as usual); frontend-only build rc0,
0 warnings, ctest 8/8; sanitizer build rc0, 0 warnings,
ctest 23/24 with the one failure a 600 s property timeout
in `native-direct-integration` on the shared CPU — the same
runner direct under ASan/UBSan/LSan passes rc0 in 622 s
with no sanitizer report, so the timeout is the local time
bound, not a semantic failure.
