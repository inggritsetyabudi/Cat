# 2026-12-18 default-backend matrix evidence + collections/pattern audit

Bounded scope: evidence mapping and check-pass/backend-fail closure for the
existing v0.1–v0.3 surface. No new syntax, no collection implementation, and
no milestone or bug-free claim.

## Default-backend matrix (jalur C)

- New product ctest `native-default-matrix`
  (`compiler/claw_tests/codegen/native/run_default_matrix_tests.py`) maps the frozen
  acceptance-matrix rows G5/G6 and PRD-CHANGES sections 4–8, 11, 15,
  25–28, 31, 33, 34, and 36 (identifier/field compound only) to
  representative fixtures built with `claw build` and **no backend flag**
  under a spy PATH: 16 rows, 31 exact-stdout runs, 2 bounds-defect traps.
  Expected stdout is imported from the direct suite's pinned expectations,
  not re-pinned.
- Target sanitizer subset: 5 ownership-heavy cases are relinked from the
  default program IR together with the IR runtime text emitted by the
  native-object API test (`emitRuntimeIrText`, verified before printing),
  under clang ASan/UBSan/LSan with leak detection. Program and runtime
  code are both instrumented; the LLD link step and the prebuilt LLVM
  archives are not. The relink clang is probed (SDK clang first via
  `--sanitizer-clang` from `llvm-config --bindir`, then PATH candidates)
  with a current-dialect IR probe, because an older clang cannot parse
  LLVM 23 IR and a compiler-only clang may lack compiler-rt.
- Honest gaps stay gaps: index compound-assignment eval-once has no
  main-executable fixture, negative matrix rows are frontend evidence,
  the pattern oracle and negative composition still build through the
  legacy path, and staged rows beyond v0.3 gain no default evidence.

## Collections / pattern audit (jalur D + integration)

Probed `check` against both backends; every form now either lowers,
is rejected in `check` by name, or is rejected by the direct admission
by name:

- Collection literals `vec[...]` / `set(...)` / `map{...}` and
  `Vec`/`Set`/`Map`/`Queue` `.new()` / `.from()` are rejected in
  `check` as staged. Registered-but-unlowered methods (`Vec.clear`,
  `reserve`, `shrink_to_fit`, `has_capacity`; `Map`/`Set`/`Queue`
  `len`, `is_empty`, `capacity`, and the same edit methods) are
  rejected in sema instead of passing `check` and failing in a backend.
- `Vec.span()` passed `check` and failed in the legacy backend; it now
  lowers there (buffer pointer + length as a slice, like
  `String.as_str`). The direct admission still rejects the `Vec` type
  by name, and no `Vec` value is constructible while literals are
  staged. The mutate-while-span borrow fixture now mutates through
  `ref mut` instead of the staged `Vec.clear()`, preserving the exact
  borrow diagnostic.
- `vec` / `set` / `map` are reserved literal words (PRD section 2):
  using one as a variable, parameter, or function name is rejected in
  `check` at the declaration instead of misdiagnosing the use site.
  Field names (`owner.map`) stay allowed.
- Nested choice patterns, nested tuple patterns in a `pick` payload,
  literal `pick` patterns, and empty `pick` are rejected by name.
  Empty block headers parse correctly: `pick value {}` is an empty
  pick, not a pick of the empty shape literal `value {}` (same for
  `if` / `loop` / `scan` headers; shape literals in nested positions
  such as call arguments still parse).
- Sanitizer runners probe clang candidates instead of assuming the
  first `clang` on PATH has a working compiler-rt; previously several
  suites failed or silently skipped sanitizer coverage on such hosts.
