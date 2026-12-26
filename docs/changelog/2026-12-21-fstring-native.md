# F-string native lowering, builtin Show subset (2026-12-21)

PRD section 22 point 11 (the final ratified design decision): `f"titik = {pt}"`,
`{{`/`}}` literal braces, interpolated expressions must implement
`Show` checked at compile time, no format mini-language. The
frontend slice (mode-lexed nested f-strings, `Show` required,
`FString.format` through HIR/MIR/LIR) landed 2026-12-19 with native
lowering rejected by name. This slice lands the native expansion
for the builtin Show surface on the default `llvm-direct-lld`
backend; user/derived/container Show stays rejected by name.

## What landed

- Admission (`admission_builtin.cpp`) admits `FString.format` when
  every part is a literal `Str` segment or a builtin-Show value:
  every integer width (`Int8`..`Int128`, `UInt8`..`UInt128`,
  `USize`), `Bool`, `Char`, `Float32`/`Float64`, `Str`, `String`,
  unsuffixed integer/float literals (their `Int32`/`Float64`
  defaults), including through `ref`/`ref mut`. Anything else —
  a hand-written `implements ... with Show` type, an
  `@derive(Show)` type, a container of Show values, a generic
  parameter — is rejected by name at admission with the tutor hint
  to interpolate a builtin-Show field or call `show()` and
  interpolate the resulting `String` (which works today). No silent
  fallback; sentinel artifacts stay byte-identical.
- Builder (`builder_fstring.cpp`, new file): each part becomes a
  (pointer, length) byte range. `Str`/`String` parts point at their
  existing bytes — interpolation borrows, the owner is never dropped
  here and stays usable afterwards. Scalar parts render through new
  runtime helpers `claw.runtime.show.<kind>(value, buffer) -> length`
  (`runtime_print.cpp`) that share the exact print format table, so
  an interpolated value renders identically to `print`/`println`:
  decimal integers (128-bit included, MIN magnitude exact), `Bool`
  as `true`/`false`, `Float32` `%.9g`, `Float64` `%.17g`. One
  allocation sized to the exact total (one byte when empty, like
  `String.from`), one copy per part, result is an owned `String`
  the caller drops exactly once. No format parser runs at runtime.
- `Char` is the one print/Show divergence, recorded honestly:
  `print` renders a `Char` as its codepoint number (existing,
  pinned behavior), while Show renders the scalar itself, UTF-8
  encoded (`claw.runtime.show.char`). No new numeric format was
  invented; floats reuse the pinned print formats.
- MIR drops an owned temporary interpolated value (nested f-string,
  `String.from(...)`, a `show()` call) exactly once after the
  expansion, mirroring a borrowed call argument; a place keeps its
  owner. Previously no drop was emitted for such temporaries.
- Sema `typeHasShow` now uses the same contract satisfaction as
  `.show()` (hand-written and `@derive`d impls, containers of Show
  values, generic `Show` bounds) instead of only the manual-impl
  table, and unsuffixed literals count as Show. `Unit` stays
  non-Show for interpolation. This widens frontend acceptance to
  match `.show()`; the native boundary above still applies.

## Evidence

- Fixture `revise_fstring_native.cat`: every integer width at
  MIN/MAX, `Bool`, `Char` (1/2/4-byte UTF-8, literal and
  `Char.from` pick binding), `Float32`/`Float64` print-format
  pins, `Str`/`String` borrowed owners reused after interpolation,
  owned temporaries, nested f-string, hand-written `show()` result
  interpolated, `ref`/`ref mut` parameters, static `Str`, literal
  braces, empty and literal-only f-strings, 100-iteration
  build/drop loop with exact total length. Exact stdout pinned in
  `run_llvm_direct_tests.py` (debug and release), executed in the
  default-matrix S12 row and its ASan/UBSan/LSan target-sanitizer
  subset (result and temporary `String` drops leak-checked).
- Negative pins: `revise_fstring_rejected.cat` (hand-written Show)
  and `revise_fstring_derived_rejected.cat` (`@derive(Show)`)
  rejected by name at admission with sentinel artifacts
  byte-identical (direct suite REJECTED set, direct-sweep
  BUILD-FAIL set, default-matrix `fstring-interpolation`).
- Gates (2026-12-21, product Release build, LLVM SDK 23.1.3, SDK
  clang++, `CLAW_SANITIZER_CLANG` pinned to the SDK clang):
  frontend suite 787 counted cases pass; product ctest 12/12
  (direct suite debug+release, llvm-direct-lld 38 exact runs spy
  log empty, default matrix 26 rows / 96 no-flag exact runs / 17
  defect traps / 32 pinned rejections / 16 target-sanitizer runs,
  direct sweep PASS=145 BUILD-FAIL=16 TIMEOUT=0 total=161,
  composition, alloc-fault, overflow); doc tests pass.
- Ledger: new slice `G2-FSTRING-NATIVE` `[diterima compiler]`;
  parent atom `G2-PRD-22-FSTRING` stays `[diputuskan]` because
  user/derived Show interpolation is not lowered yet.

## Honest gaps

- Interpolating a user, `@derive`d, container, or generic Show
  value is staged by name: dispatching to `show()` from the
  expansion waits for the builtin/derived Show lowering slice
  (PRD section 22 point 3). Calling `show()` explicitly and
  interpolating the `String` is the working form today.
- The string builder remains outside this decision (PRD section
  12/22.11); repeated concatenation is still explicit.
- `print(Char)` rendering the codepoint while Show renders the
  character is a pre-existing divergence, now documented in code;
  aligning print with Show is a separate open design decision.
- Multiline strings remain unimplemented.
