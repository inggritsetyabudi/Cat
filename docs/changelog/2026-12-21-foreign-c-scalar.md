# `foreign c` scalar native lowering (2026-12-21)

PRD section 22 item 6 (the final ratified design decision) plus the frontend slice
of 2026-12-19: foreign signatures live only in code, in
`foreign c { ... }` blocks, calls stay legal only inside `raw { }`
behind a safe wrapper, and `claw.toml` keeps linking options only.
This slice lands the native lowering for the scalar boundary that
admission already proved for the legacy safe contract.

## What landed

- Admission (`admission_foreign.cpp`) no longer rejects a
  `foreign c` call by origin. A foreign-block call must sit inside a
  raw region (sema already confines it there; admission re-checks),
  and then crosses exactly the same external-contract validation as
  the legacy `claw.toml` safe contract: `abi = "c"`, a plain C
  linkage name (no `main`/`claw`/`llvm` collision with Cat symbols),
  scalar parameters (Int32/Int64/UInt32/UInt64/USize/Float32/
  Float64), a scalar or Unit return, and one consistent signature
  per symbol. The builder path is the existing
  `build_external_call`: an LLVM declaration with no extension
  attributes, scalars by value, resolved by the in-process LLD link
  line against the default libc. No second logic path, no external
  `clang`.
- Raw regions (`admission_function.cpp`) are no longer rejected as a
  block. Every instruction inside still passes the ordinary
  admission validation, so a raw block admits only what the safe
  surface admits plus the foreign scalar call it exists to fence.
  A legacy raw-only `claw.toml` contract inside `raw { }` stays
  rejected by name, as before.
- `raw CStr` stays rejected by name at admission, now with a
  diagnostic that names the type and the scalar boundary instead of
  the generic staged message. Bool/Char/small-integer/aggregate
  signatures were already rejected by name in sema and stay so.
- The legacy `claw.toml` signature entries are untouched: still
  deprecated with `warning[CAT0303]`, still working, removal waits
  for its own slice. The `claw.toml` linking keys are not pinned in
  PRD section 15/17/22.6 (only the concept: library name, search
  path), so no linking syntax was invented; only the default libc
  resolves, exactly like the legacy safe contract.

## Evidence

- Fixture `revise_foreign_c_scalar.cat`: `abs`/`labs`/`isalpha`/
  `toupper` (Int32/Int64), `htonl` (UInt32), `getauxval` (USize in
  and out), `srand` (Unit return) + `rand`, through safe wrappers
  and direct `raw { }` calls; exact stdout pinned in
  `run_llvm_direct_tests.py` (debug and release) and
  `run_llvm_direct_lld_tests.py` (spy PATH, debug and release), and
  in the default-matrix S10 row.
- Fixture `revise_foreign_c_abs/` (renamed from
  `revise_foreign_syntax_rejected/`, whose program now builds):
  exact stdout in the direct suite.
- Negative pins: `revise_foreign_c_cstr_rejected.cat` rejected by
  name at admission with sentinel artifacts byte-identical (direct
  suite REJECTED set and the direct-sweep BUILD-FAIL set); the
  legacy raw-only contract fixture stays rejected by name with
  sentinels intact in both suites.
- Gates (2026-12-21, product Release build, LLVM SDK 23.1.3,
  SDK clang++, `CLAW_SANITIZER_CLANG` pinned to the SDK clang):
  build 0 warnings; frontend suite 785 counted cases pass; direct
  suite pass (debug and release); llvm-direct-lld suite 38 exact
  runs, spy log empty; direct sweep PASS=143 BUILD-FAIL=15
  TIMEOUT=0 total=158; default matrix 26 rows, 94 no-flag exact
  runs, 17 defect traps, 30 pinned rejections, 14 target-sanitizer
  runs, spy log empty; product ctest 12/12; doc tests 83 OK.

## Honest gaps

- No `claw.toml` linking keys are pinned yet, so only libc symbols
  resolve; a missing symbol fails at link time naming the symbol
  (the existing sentinel behavior), it is not an admission error.
- Float32/Float64 parameters and returns are admitted by the same
  scalar set, but no float fixture executes yet: the usual float
  symbols (`fabs` and friends) live in libm, which the default link
  line does not pull in, and adding libraries waits for the pinned
  linking keys.
- No way to produce a `raw CStr` value yet (`as_c_str` does not
  exist), and CStr lowering itself is rejected by name.
- No variadic signatures, no callback/`Fn` parameters, no aggregate
  or small-integer/Bool/Char ABI; each needs its own proven slice.
- Legacy TOML signatures are deprecated, not removed.
