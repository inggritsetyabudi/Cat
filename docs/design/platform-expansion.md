# Platform expansion readiness (toward 0.4)

Status as of 2026-12-30, audited on `a7882804` and re-measured in
i68 on `895cd6c8` from a GNU/Linux x86_64 host. **Only GNU/Linux
x86_64 is proven.** Nothing below
claims support for Windows, macOS, or Linux AArch64; each platform
is claimed only after build + run + CI on a real runner of that OS,
with the Linux gate unchanged.

## What already exists in code

- Target triple selection is host-driven, not hard-coded Linux:
  `nativeTargetTriple()` (`compiler/claw_backend/codegen/llvm.cpp`)
  returns `aarch64/x86_64-apple-darwin`, `x86_64-w64-windows-gnu`,
  or `aarch64/x86_64-unknown-linux-gnu` by host macros.
- The default executable suffix is target-OS driven:
  `nativeExecutableSuffix()` returns `.exe` only on Windows;
  explicit output paths are used exactly as given.
- Terminal detection has a Windows form (`_isatty`); Windows output
  is always plain (no color claimed). `claw run` has a Windows form
  (`CreateProcessW`, quoted command line, no shell). MSYS path
  conversion (`/c/...` to `C:/...`) exists in the driver.
- Non-POSIX filesystem fallbacks exist (path-based staging,
  `MoveFileExW` publish) and are explicitly marked not live-proven.
  The project build lock is POSIX `flock` on the package root;
  on Windows it is a named mutex derived from the canonical
  package-root path (`project_lock_name.h`, naming unit-tested
  on Linux), but the `CreateMutexW` call site is not
  live-proven, so concurrent-build exclusion is not yet a
  Windows guarantee.
- CI already contains parked Windows jobs, all `if: false`:
  `windows-ucrt64` in `ci.yml` (MSYS2 UCRT64, frontend-only
  `CLAW_WITHOUT_LLVM=ON`; its test step still names
  `run_all_tests.sh`, which is wrong for that variant — see the
  i68 findings below), `windows-pty-exact-head`, and
  `backend-stack-diagnostic`.
  Re-enabling any of them is a per-stage decision, never a side
  effect of another change.

## Hard gates that block a native backend off Linux x86_64

1. `compiler/claw_backend/codegen/native_object.cpp` refuses to
   compile unless `__linux__ && __x86_64__` (and LLVM is exactly
   23.1.3). This is the first gate any new platform must lift,
   with its object-emission tests re-proven per target.
2. The runtime IR manifest is pinned to
   `x86_64-unknown-linux-gnu` / ABI `gnu`
   (`compiler/claw_native/src/runtime_object.cpp`);
   `validateRuntimeTarget` rejects every other triple. A new
   platform needs its own runtime manifest entry, not a loosened
   check.
3. Linking is ELF-only: `elf_linker.cpp` registers only the LLD
   `elf` driver, and `crt_discovery.cpp` searches only glibc/GCC
   x86_64 locations (`Scrt1.o`, `crti.o`, `crtn.o`, `crtbeginS.o`,
   `crtendS.o`, `ld-linux-x86-64.so.2`). COFF (Windows) needs the
   LLD `coff`/`mingw` driver plus UCRT/MSVC CRT discovery; Mach-O
   needs the LLD `macho` driver, SDK sysroot, libSystem, and
   ad-hoc codesigning. Release strip rewrites ELF `.comment` via
   the ObjCopy ELF API and has no COFF/Mach-O counterpart yet.
4. The stack guard (`runtime_stack_guard.cpp`) encodes glibc
   x86_64 struct layouts (`siginfo_t`, `ucontext_t` REG_RSP
   offset, `sigaction`, `stack_t`, `rlimit`, `__libc_stack_end`,
   SIGSEGV=11). Darwin needs its own layouts and signal numbers;
   Windows needs a vectored-exception/`__try` design instead of
   signals. The runtime's libc surface is small (malloc/free/
   realloc, fwrite/fputs/fputc/fprintf/fflush/snprintf, memcmp/
   memcpy, write, _exit, abort, raise) plus the guard's
   sigaction/sigaltstack/getrlimit, which bounds the port.
5. The POSIX fd-hardened filesystem layer (`driver_fs.h`,
   `CLAW_DRIVER_FS_POSIX`) covers Linux and macOS hosts; Windows
   uses the weaker path-based forms. Fingerprint/object-cache
   semantics therefore need a Windows-specific proof pass
   (locking, rename-over-open-file, case-insensitive paths).
   The named-mutex project lock (above) is the first piece of
   that pass; it still needs a real Windows runner to prove
   exclusion, abandoned-mutex takeover, and wait reporting.

## Cross-probe measured from Linux (2026-12-30)

With the bundled LLVM 23.1.3 SDK on this Linux host, freestanding
object emission and bare LLD linking succeed for every target;
what is missing everywhere is the target CRT/sysroot, not the
code generator or linker drivers:

| Target | Object | Bare link | Full link blocker |
| --- | --- | --- | --- |
| `aarch64-unknown-linux-gnu` | ELF64 AArch64 | `ld.lld -m aarch64linux` OK | no aarch64 glibc CRT (`crt1.o`) on host, no qemu |
| `x86_64-w64-windows-gnu` | COFF x86-64 | `lld-link` OK (PE) | no mingw/UCRT CRT (`crt2.o`, `-lmingw32`) on host |
| `x86_64-pc-windows-msvc` | COFF x86-64 | not probed | no MSVC/UCRT import libs on host |
| `aarch64-apple-darwin` | Mach-O arm64 | `ld64.lld` OK | no macOS SDK/libSystem, no codesign on host |

These probes prove toolchain reach only. They are not support.
The probe is reproducible as a manual script (not a ctest gate;
its full-link step is expected to fail without a target sysroot):

```bash
python3 compiler/claw_tests/codegen/native/probe_cross_platform.py \
  --llvm-bin /path/to/llvm-23.1.3/bin
```

Re-measured in i68 on `895cd6c8` with the bundled LLVM 23.1.3 SDK:
object emission and bare linking still succeed for all three
targets (AArch64 ELF64, 1,224 B bare executable; Windows COFF
x86-64, 1,024 B PE; Darwin Mach-O arm64, 16,880 B), and the first
full-link blocker per target is exactly the missing CRT/sysroot:
`cannot open Scrt1.o` (AArch64 Linux), `unable to find library
-lmingw32` (Windows GNU), `library not found for -lSystem`
(Darwin). No AArch64 sysroot, cross GCC, qemu, mingw, or macOS SDK
exists on this host, so no cross-built program was run.

## i68 stage-readiness findings (measured, not support)

- **Windows stage (a) is not ready as patched.** The prepared
  stage-(a) patch applies cleanly on `895cd6c8` and its only
  effect is removing `if: false` from `windows-ucrt64`, but the
  job's test step runs `run_all_tests.sh` against the
  frontend-only (`CLAW_WITHOUT_LLVM=ON`) binary. That suite
  exercises the product backend (backend/native/fault-injection
  suites call `claw build`/`run`), which the frontend-only
  variant rejects by design; `run_all_tests.sh` itself states it
  cannot run there. The correct stage-(a) gate is the same one
  the Linux job uses for this variant: `ctest --test-dir
  build-ci --output-on-failure` (7 tests on this head, including
  `native-no-llvm-rejection` and `driver-fs`; the `claw` target
  already depends on the test executables). That corrected gate
  was simulated locally on this head (Linux host, same
  `CLAW_WITHOUT_LLVM=ON` Release configure and `--target claw`
  build the job uses): ctest 7/7 passed, `claw check` on a hello
  program passed, and `claw build` was rejected with the honest
  frontend-only error — exactly the behavior stage (a) would
  prove on Windows, and exactly why `run_all_tests.sh` cannot be
  its gate. Enabling the job is a workflow change and stays a
  maintainer decision delivered by bundle; it was not applied
  in i68.
- **The macOS probe is stale and would fail as written.** The
  prepared probe branch (`c5e613a4`, workflow file only, bundle
  verified intact) is 38 commits behind `895cd6c8`; its workflow
  merges cleanly onto this head, but it installs Homebrew
  `llvm@21` and configures the product build, which requires
  exactly LLVM 23.1.3 (`NativeObject.cmake` fatal-errors on any
  other version; reproduced locally with LLVM 18.1.3). It also
  targets `macos-14` rather than a deliberately named current
  runner, and is a product-build probe, not the frontend-only
  stage-1 probe this document staged. Before any push it needs:
  rebase onto current
  main, an exact LLVM 23.1.3 macOS SDK provision (or an explicit
  frontend-only configure), and the runner named deliberately.
  Its hello smoke path (`build/hello` beside the standalone
  file) still matches the driver's default output. No macOS
  runner has run it; macOS remains unproven.
- **Linux AArch64 blockers, in code order:** gate 1
  (`__linux__ && __x86_64__` in `native_object.cpp`), the runtime
  manifest pin, ELF linking with `-m elf_x86_64` and x86_64-only
  CRT/interpreter discovery paths, and x86_64 stack-guard
  layouts. Object emission and bare linking already reach
  AArch64 (above); everything after object emission is missing,
  and there is no AArch64 host or qemu here to run anything.

## Staged order

1. **macOS (Apple Silicon first).** Stage-1 probe on a real
   macOS runner (`workflow_dispatch`) after the fixes above;
   awaits maintainer push + manual run. After it: lift gate 1
   for Darwin, Mach-O link + SDK sysroot + libSystem, Darwin
   stack guard, ad-hoc codesign, tarball packaging, CI job.
2. **Windows.** (a) frontend-only CI (`windows-ucrt64`, with the
   corrected ctest gate above; re-enable only on explicit
   decision, delivered by bundle), (b) COFF object emission,
   (c) LLD link + UCRT CRT discovery, (d) full suite incl. PTY
   job, (e) `.zip` packaging. Each stage green before the next;
   the parked stack-diagnostic job informs (c)/(d).
3. **Linux AArch64.** Triple already selected on an AArch64 host;
   needs aarch64 glibc CRT discovery paths, runtime manifest
   entry, AArch64 stack-guard layouts, and native-runner CI
   (qemu is smoke only, never the proof).

## Per-platform claim checklist

Target triple in code; CRT/startup + linker proven; stack guard
per OS; path/locking/fingerprint semantics per OS; CI on a real
runner with Linux 4/4 unchanged; packaging with checksum and
clean-extract smoke; supported-platform docs updated honestly.
Benchmarks (runtime, compile time, binary size) are reported per
OS against the Linux baseline with the machine named; no
cross-OS claim without same-workload numbers.
