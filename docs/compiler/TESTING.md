# Testing C@

This guide documents the test workflow for the Claw compiler. The authoritative CI workflow is [`.github/workflows/ci.yml`](../../.github/workflows/ci.yml); this page makes the same build, environment, suite order, and artifact behavior usable locally.

See the [build guide](../getting_started/BUILDING.md) for broader build notes, the [CLI reference](../getting_started/CLI.md) for compiler commands, and [implementation status](./STATUS.md) for the supported subset. The complete runner is [`compiler/claw_tests/run_all_tests.sh`](../../compiler/claw_tests/run_all_tests.sh).

## Test prerequisites

- Linux: Clang, CMake, Ninja, Bash, Python 3.
- Windows: MSYS2 UCRT64 for the frontend-only variant only — Windows has no native backend until a product Windows backend exists and Windows CI is parked disabled; only GNU/Linux x86_64 is proven.
- A built `claw` executable.
- A working tree whose fixture files have not been rewritten with incompatible line endings.

CMake requires version 3.20 or newer. CI builds the **explicit no-LLVM frontend-only variant** (`-DCLAW_WITHOUT_LLVM=ON`, Release and sanitizers; check/fmt/doc/mir-check and IR inspection work, native build/run are rejected honestly), the product LLVM backend with the exact 23.1.3 SDK (official release tarball, pinned SHA-256) running the full product ctest, and the product backend under ASan/UBSan/LSan. The product build is the CMake default and additionally needs `-DCLAW_LLVM_CONFIG=/absolute/path/to/llvm-23.1.3/bin/llvm-config` on GNU/Linux x86_64; its backend evidence is the ctest suite:

```bash
cmake -S . -B build-product -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_LLVM_CONFIG=/absolute/path/to/llvm-23.1.3/bin/llvm-config
cmake --build build-product --parallel 4
ctest --test-dir build-product --output-on-failure
```

The product ctest suites include `public-examples-default`, which compile-and-run tests the five public examples in README/SPEC/BUILDING plus every `src/examples/*/main.cat` (hello_world, ownership, borrowing, collections, generics) with exact pinned stdout on the product default, and cover the product default (`claw build` with no flag = `llvm-direct-lld`, spy-empty PATH including the Arena heap fixtures, and the retired `--native-backend=clang` flag rejected with `error[CAT0302]`), the retired `--native-backend=llvm-object`/`=llvm-direct` tokens rejected with `error[CAT0302]`, the retired `emit-llvm` alias rejected by name, `claw llvm` printing direct-builder IR, and the direct sweep (`run_direct_sweep.py`: every top-level native fixture on the no-flag product default, pinned build-fail set, timeout must stay 0). Fase 4 slices 2-4 completed 2026-12-20: `llvm-direct`/`llvm-object` tokens retired with `error[CAT0302]` (no deprecation pause), external-`clang` link tail and text emitter removed, `claw llvm` prints the direct builder's verified IR (same admission as build), `emit-llvm` alias retired by name, frontend-only variant rejects `claw llvm` honestly. The only backend is `llvm-direct-lld` (no external `clang`). The Fase 0 divergence-probe record stays historical in `docs/compiler/STATUS.md`; its probe suite was removed with the text oracle in Fase 4. `native-default-matrix` maps every v0.1–v0.3 acceptance-matrix row to a category (executed/rejected on the default, frontend-only, or staged) in the matrix document and executes 29 rows as 112 no-flag exact runs built with no backend flag under a spy PATH and exact stdout (expectations imported from the direct suite, not re-pinned), plus all 18 bounds-defect traps, 38 pinned staged/boundary rejections with sentinel artifacts, and a target-sanitizer subset: the default program IR and the IR runtime text emitted by the native-object API test are relinked with clang ASan/UBSan/LSan so program and runtime code are both instrumented (the LLD link step and prebuilt LLVM archives are not). Matrix rows without a default executable case stay documented gaps in that table, not silent passes. On the product compiler the composition gate also rebuilds its 10 fixtures on the no-flag default, the pattern oracle's native builds use the default, and the negative composition matrix adds a `build-default` mode; on the no-LLVM frontend-only variant those native builds are rejected honestly rather than rerouted. The no-LLVM build registers its own ctest executing the default/retired-token/`claw llvm` rejection with sentinels, so it is never silently skipped. The product build registers `native-alloc-fault` on Linux: generated Vec/Arena programs run under a test-only LD_PRELOAD allocator interposer that fails one exact growth allocation, executing `try_push`/`try_alloc` OOM returns (including owned-payload drop counted exactly once) and the infallible `push`/`alloc` aborts on the product default; `compiler/claw_tests/run_all_tests.sh` runs the same suite on the product compiler. The frontend runner prints its counted case total. Suites in `run_all_tests.sh` that build arbitrary fixtures (including Arena) use the no-flag default backend on the product compiler; there is no `--native-backend=clang` rerun (retired 2026-12-20, `error[CAT0302]`), and on the no-LLVM frontend-only variant native suites are rejected/skipped honestly, never silently passed. Tests are shell-driven and should be invoked from the repository root.

## CI-equivalent builds

### Linux (Ubuntu 24.04)

```bash
sudo apt-get update
sudo apt-get install --yes --no-install-recommends clang cmake ninja-build python3 diffutils libc6-dev libzstd-dev
rm -rf build-ci
cmake -S . -B build-ci -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_WITHOUT_LLVM=ON
cmake --build build-ci --target claw --parallel 4
export CLAW_EXE="$PWD/build-ci/claw"
```

Verify the tools when diagnosing a CI-only issue:

```bash
clang++ --version
cmake --version
ninja --version
```

### Windows (MSYS2 UCRT64, frontend-only)

Windows has no native backend until a product Windows backend exists and Windows CI is parked disabled; this builds only the frontend-only no-LLVM variant (check/fmt/doc/mir-check and IR inspection; native build/run rejected honestly). Open an MSYS2 UCRT64 shell. The package installation is:

```bash
pacman -Syu
pacman -S --needed \
  mingw-w64-ucrt-x86_64-clang \
  mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja \
  diffutils \
  python
```

Configure and build from the repository root:

```bash
git config --local core.autocrlf input
rm -rf build-ci
cmake -S . -B build-ci -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_WITHOUT_LLVM=ON
cmake --build build-ci --target claw --parallel 4
export CLAW_EXE="$(cygpath -u "$PWD")/build-ci/claw.exe"
printf 'Using compiler: %s\n' "$CLAW_EXE"
```

When Windows CI was active it configured checkout in PowerShell and ran subsequent commands with the MSYS2 shell; those jobs are now parked disabled. The local Git setting above avoids a global change; it does not rewrite an existing checkout's line endings. If PowerShell is the starting point, open UCRT64 explicitly rather than relying on a generic `bash.exe`, then run the shell commands above:

```powershell
C:\msys64\msys2_shell.cmd -defterm -here -no-start -ucrt64
```

Useful version output is:

```bash
clang++ --version
cmake --version
ninja --version
diff --version
python3 --version
```

## Complete suite

Run all suites in CI order:

```bash
bash compiler/claw_tests/run_all_tests.sh
```

The runner executes 19 suites, in this order (the script itself is
the source of truth; this list mirrors it):

1. Syntax inventory guard: `python3 compiler/claw_tests/semantic/run_syntax_inventory_guard.py` and `python3 compiler/claw_tests/semantic/audit_frontend_inventory.py --quiet`
2. PRD documentation tests: `bash compiler/claw_tests/docs/run_doc_tests.sh`
3. Documentation command tests: `python3 compiler/claw_tests/docs/run_doc_command_tests.py`
4. Native path regression: `python3 compiler/claw_tests/codegen/native/run_native_path_tests.py`
5. Windows CRT argv regression: `python3 compiler/claw_tests/codegen/native/run_windows_argv_tests.py`
6. Frontend tests: `bash compiler/claw_tests/semantic/run_frontend_tests.sh`
7. Terminal transport contract: `python3 compiler/claw_tests/cli/run_terminal_contract_tests.py`
8. Lexer comment regression: `bash compiler/claw_tests/semantic/run_lexer_comment_tests.sh`
9. MIR formatter golden tests: `bash compiler/claw_tests/ir/run_mir_tests.sh`
10. MIR check (CFG + drop/move/borrow dataflow): `bash compiler/claw_tests/ir/run_mir_check_tests.sh`
11. Backend LLVM tests: `bash compiler/claw_tests/codegen/backend/run_backend_tests.sh`
12. Native executable tests: `bash compiler/claw_tests/codegen/native/run_native_tests.sh`
13. Allocation fault injection: `python3 compiler/claw_tests/codegen/native/run_alloc_fault_tests.py`
14. Fixed-alloca native regression: `python3 compiler/claw_tests/codegen/native/run_fixed_alloca_regression.py`
15. Composition integration: `python3 compiler/claw_tests/integration/run_composition_tests.py`
16. Target-directed float literal regression: `python3 compiler/claw_tests/codegen/native/run_float_target_direct_tests.py`
17. CLI build-status tests: `bash compiler/claw_tests/cli/run_cli_status_tests.sh`
18. CLI diagnostic format: `bash compiler/claw_tests/cli/run_diagnostic_format_tests.sh`
19. CLI build UX contract: `python3 compiler/claw_tests/cli/run_build_ux_tests.py`

A successful run ends with `All C@ test suites passed successfully!`. The scripts use `set -euo pipefail` where applicable and return non-zero on missing compiler/claw_tools/compiler, unexpected diagnostics, golden-output differences, or failed runtime assertions.

The PRD documentation runner also validates the [G2 inventory](../design/FEATURE-STATUS.md) and runs its unit/end-to-end negative tests. These checks require one canonical label per row, unique stable IDs, classified source headings, well-formed fields, and bounded implementation/evidence metadata. They do not infer language semantics from prose or prove that a cited fixture is sufficient: independent review must still check the claim against the fixture and runner assertions. Skipped PRD fences remain explicitly untested compiler examples.

## Running one suite

All runners accept the same `CLAW_EXE` environment variable; the
full set of suite commands is the 19-item list above (mirroring
`compiler/claw_tests/run_all_tests.sh`). For example:

```bash
export CLAW_EXE="$PWD/build-ci/claw"
bash compiler/claw_tests/semantic/run_frontend_tests.sh
bash compiler/claw_tests/ir/run_mir_tests.sh
bash compiler/claw_tests/codegen/backend/run_backend_tests.sh
bash compiler/claw_tests/codegen/native/run_native_tests.sh
bash compiler/claw_tests/cli/run_cli_status_tests.sh
bash compiler/claw_tests/docs/run_doc_tests.sh
python3 compiler/claw_tests/docs/run_doc_command_tests.py
```

On UCRT64, use the `.exe` path instead:

```bash
export CLAW_EXE="$(cygpath -u "$PWD")/build-ci/claw.exe"
```

If `CLAW_EXE` is unset, runners look for the conventional `build/claw`, then `build-ucrt64-clang/claw.exe` (and the legacy `claw-codex.exe` fallback). Explicitly setting it is recommended for clean CI builds.

The old compatibility entry point remains available:

```bash
bash compiler/claw_tests/semantic/run_frontend_tests.sh
```

## Artifacts and debugging

Test artifacts are intentional evidence, not disposable build noise:

- Backend tests create and retain `.ll` files under `compiler/claw_tests/codegen/backend/artifacts/`. Compare these files when an LLVM assertion or golden expectation fails.
- Native tests create and retain `.ll` and `.exe` files under `compiler/claw_tests/codegen/native/artifacts/`. Use the executable and its captured output to distinguish code-generation failures from runtime failures.
- There is no bundled runtime copy: the C runtime was retired on 2026-12-20 (Fase 3) and the default backend emits its runtime as LLVM IR. A `compiler/claw_runtime/legacy/native_runtime.c` beside an old executable is a stale pre-retirement artifact.

Artifacts are workflow evidence on disk, not tracked files: the artifact directories are gitignored and suites rewrite them every run, so a suite run never dirties the tree. Do not delete artifacts as part of a normal test run or hide them in a documentation change. If a clean rerun is required, remove only the relevant artifact directory, rerun the test, and mention that cleanup in the report. Build directories such as `build-ci` are local/generated and should not be committed.

For a failing test, record:

1. platform and shell (`Linux` or `MSYS2 UCRT64`);
2. compiler, CMake, Ninja, Python, and `diff` versions as applicable;
3. the exact `CLAW_EXE` value (use a repository-relative description if the path is sensitive);
4. the exact suite command and exit status;
5. the first diagnostic mismatch or failing fixture;
6. relevant `.ll`/`.exe` artifacts and whether the failure reproduces after a clean build.

## Adding or changing tests

Place a regression at the narrowest matching layer and keep fixtures deterministic. Frontend tests should assert accepted/rejected source and diagnostic substrings. Backend tests should assert the relevant LLVM shape without over-constraining unrelated formatting. Native tests should assert observable behavior and stable output. Documentation and CLI tests should preserve their expected Markdown or status text exactly.

When behavior is intentionally partial, test the supported boundary and a representative rejection. Update the appropriate documentation and add a focused changelog entry. Do not use a test update to silently change PRD authority or mark an unimplemented feature complete.
