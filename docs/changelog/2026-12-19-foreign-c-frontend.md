# `foreign c` frontend tracking + legacy TOML signature deprecation (2026-12-19)

PRD section 22 item 6 (the final ratified design decision): foreign signatures live
only in code, in `foreign c { ... }` blocks; `claw.toml` keeps linking
options only beside the project configuration; foreign calls stay
legal only inside `raw { }`, behind a safe wrapper. This slice is
frontend-first, per the ratified design direction of 2026-12-19: syntax, sema, and
IR tracking land now; native lowering does not.

## What landed

- Parser: `foreign c { fn name(...) -> Type }` at top level. Named
  rejections for a language other than `c`, a body on a foreign
  signature, a `self` receiver, `share` on the block or a signature,
  annotations on the block or a signature, and an empty block.
  `raw CStr` parses as the only raw-prefixed type spelling.
- Sema: each foreign signature registers in the same external-contract
  structure the legacy `claw.toml` dependency contracts use
  (`ExternalCallableInfo`, `rawOnly`, `abi = "c"`, linkage name = the
  declared name, new `fromForeignBlock` origin flag). Calls are typed
  (arity and argument types checked) and confined to `raw { }` with a
  tutor diagnostic naming the safe-wrapper pattern. Signature types
  are limited to the boundary already proven at admission
  (Int32/Int64/UInt32/UInt64/USize/Float32/Float64) plus `raw CStr`
  and Unit returns; anything else (String, Bool, Char, small
  integers, aggregates, views) is rejected by name instead of
  inventing an unproven C ABI. `raw CStr` outside a foreign signature
  is rejected by name. `main` cannot be foreign. A foreign name
  colliding with a Cat declaration or an imported contract name is
  the ordinary duplicate-declaration error.
- HIR marks `hir.foreign c fn`; MIR does not emit a body for a foreign
  signature (no invented definition for the C symbol) and MIR/LIR
  carry `fromForeignBlock` on the call.
- Admission (direct) and the text/legacy emitter reject a `foreign c`
  call by name: frontend tracking only, lowering and linking not
  implemented. No link line, library key, or ABI beyond the decided
  contract is invented.
- Legacy `claw.toml` dependency function signatures are deprecated
  with `warning[CAT0303]` (once per dependency, printed, never
  fatal, mirroring CAT0302) and keep working, so the proven
  safe-contract executable boundary does not regress before foreign
  lowering exists. Full removal of the legacy entries waits for that
  lowering slice.

## Evidence

- Frontend fixtures `compiler/claw_tests/semantic/fixtures/foreign_c/` (2 positive,
  11 negative) plus a CAT0303 warning case on the legacy
  safe-contract fixture, wired into `run_frontend_tests.sh`.
- Native pin `foreign-c-call` in `run_llvm_direct_tests.py` replaces
  the old parse-rejection pin: the fixture now parses and checks, and
  the build is rejected by name at admission.
- Gates (2026-12-19, unoptimized product/no-LLVM builds under heavy
  parallel load, both 0 warnings): frontend 616 counted cases pass;
  product ctest 9/11 with `native-direct-integration` passing when
  its runner is run directly (240 s ctest timeout under load) and
  `composition-default` failing only on the missing clang-18 ASan
  runtime in this VM; no-LLVM ctest 3/3; FEATURE-STATUS validator
  PASS. A Release rebuild remains for CI.

## Honest gaps

- No native lowering or library linking for `foreign c`; the
  `claw.toml` linking keys are not pinned yet.
- No way to produce a `raw CStr` value yet (`as_c_str` does not
  exist), so `strlen`-shaped signatures track but cannot be called
  with a real argument.
- No variadic signatures, no callback/`Fn` parameters, no aggregate
  or small-integer/Bool/Char ABI; each needs its own proven slice.
- Legacy TOML signatures are deprecated, not removed.
