# Building Claw

Claw is the C++20 compiler for C@. Build the compiler first, then use it to check or compile `.cat` programs. These are separate steps: CMake's build configuration controls Claw itself; it does not select a language-level build profile for Cat programs.

## Toolchain requirements

| Tool | Purpose |
| --- | --- |
| C++20-capable compiler | Build Claw; the current CI uses `clang++` |
| CMake 3.20+ | Configure the compiler build |
| Ninja | Build generator used by CI and these instructions |
| LLVM SDK exactly 23.1.3 (static components + headers) | Product build: linked into Claw for the only backend, `llvm-direct-lld` |
| `clang` on `PATH` | Building Claw itself and test relinks; the only backend needs no external `clang` |
| Bash, Python 3, `diff`, standard shell utilities | Run the repository's regression suites |

The **product build is the CMake default**: LLVM is linked into Claw and `claw build` defaults to `llvm-direct-lld` with no external `clang`. It currently requires native GNU/Linux x86_64 (the only proven target) and an explicit exact LLVM 23.1.3 SDK (`-DCLAW_LLVM_CONFIG=/absolute/path/to/llvm-23.1.3/bin/llvm-config`); configuring without that path fails with a message naming the alternative. The **explicit no-LLVM variant** (`-DCLAW_WITHOUT_LLVM=ON`) is frontend-only: `check`, `fmt`, `doc`, `mir-check`, and IR inspection work, while native `build`/`run` and every `llvm-*` backend are rejected honestly with a diagnostic naming the rebuild with the exact LLVM SDK 23.1.3 — never a silent fallback.

The only backend is `llvm-direct-lld` (no external `clang`); `claw llvm` prints the direct builder's verified IR (`--release` prints the exact whole-program module a release build links, under release-build admission); there is no backend-selection flag, and the frontend-only variant rejects `claw llvm` honestly. Windows CI stays parked disabled; the Windows product backend is laptop-proven (see below), not CI-proven. See [CLI](CLI.md#build-output-and-runtime).

The automated matrix in [ci.yml](../../.github/workflows/ci.yml) uses Ubuntu 24.04. Linux jobs build the explicit no-LLVM frontend-only variant (Release and sanitizers, plus its rejection ctest), the product LLVM backend (exact 23.1.3 SDK downloaded from the official LLVM release with a pinned SHA-256, full product ctest including the direct sweep), and the product backend under ASan/UBSan/LSan (Cat's own code instrumented; the prebuilt LLVM/LLD archives are not). Windows jobs are parked disabled; the Windows product backend is proven on a laptop, not by this matrix. Other hosts and compilers are not established by that matrix.

All commands below run from the repository root (the directory containing the top-level `CMakeLists.txt`).

## Linux

On Debian/Ubuntu, install the tools used by the workflow plus the test utilities:

```bash
sudo apt-get update
sudo apt-get install --yes clang cmake ninja-build python3 diffutils libc6-dev libzstd-dev
```

Obtain the exact LLVM 23.1.3 SDK the same way CI does — the official
release tarball, verified against its pinned SHA-256:

```bash
curl --fail --location --output /tmp/LLVM-23.1.3-Linux-X64.tar.xz \
  https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.3/LLVM-23.1.3-Linux-X64.tar.xz
echo "ca9fe385a5d9e2d88132dc0e23a00e9f87f38fa75f67207b5e457d208e71d013  /tmp/LLVM-23.1.3-Linux-X64.tar.xz" | sha256sum --check -
mkdir -p /tmp/llvm-23.1.3
tar -xJf /tmp/LLVM-23.1.3-Linux-X64.tar.xz -C /tmp/llvm-23.1.3 --strip-components=1
/tmp/llvm-23.1.3/bin/llvm-config --version   # must print 23.1.3
```

Then configure a new product Release build directory and compile (Linux x86_64), pointing `CLAW_LLVM_CONFIG` at that SDK:

```bash
cmake -S . -B build-product -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_LLVM_CONFIG=/tmp/llvm-23.1.3/bin/llvm-config
cmake --build build-product --target claw --parallel 4
export CLAW_EXE="$PWD/build-product/claw"
ctest --test-dir build-product --output-on-failure
```

For the explicit no-LLVM frontend-only variant instead (also built by CI; native build/run are rejected there):

```bash
cmake -S . -B build-ci -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_WITHOUT_LLVM=ON
cmake --build build-ci --target claw --parallel 4
export CLAW_EXE="$PWD/build-ci/claw"
```

`CLAW_EXE` is a test-runner setting, not a compiler configuration flag. Setting it explicitly prevents a runner from picking an older binary in another build directory.

```bash
bash compiler/claw_tests/run_all_tests.sh
```

For a compiler development build, use a separate directory such as `build-dev` with `-DCMAKE_BUILD_TYPE=Debug`. Do not reuse a CMake cache after changing toolchains. Native Cat builds independently default to the unoptimized profile on the only backend, `llvm-direct-lld`; use `claw build --release` for the optimized profile. This optimization selection does not complete PRD debug/release language semantics.

## Windows: product backend (MSVC/UCRT) and MSYS2 frontend-only

Windows x86_64 has a product backend (COFF, `lld::coff::link`
in-process) proven on a real laptop; Windows CI stays parked
disabled, so this is laptop evidence, not a CI claim, and
GNU/Linux x86_64 remains the fully proven target. Build it
from a vcvars x64 environment with Visual Studio 2022 (MSVC
STL), the Windows SDK, and the official LLVM 23.1.3
`x86_64-pc-windows-msvc` package:

```bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build-windows-product -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_CXX_COMPILER=<llvm>\bin\clang-cl.exe ^
  -DCLAW_LLVM_CONFIG=<llvm>\bin\llvm-config.exe
cmake --build build-windows-product --target claw paw --parallel 4
```

The LLVM package names zlib/zstd archives it does not ship;
CMake locates COFF `libz.a`/`libzstd.a`/`libgcc.a` from
MSYS2 UCRT64 or explicit `CLAW_WINDOWS_ZLIB_LIB` /
`CLAW_WINDOWS_ZSTD_LIB` / `CLAW_WINDOWS_GCC_LIB` paths and
fails by name when they are absent. `claw build` then links
PE executables against the static MSVC/UCRT CRT (plus
`shell32.lib` for the wide argv capture). The core
language and the whole bundled stdlib (`std.string`,
`std.path`, `std.fs`, `std.io`, `std.process`) build and
run: file and stream I/O are binary-exact, path and
argument text is UTF-8 (wide Win32/UCRT calls underneath),
and `IoError` codes carry the Linux errno numbering on
both targets. A user `foreign c` declaration links the
same way: scalar libc signatures resolve against the
static UCRT, `as_c_str()` borrows cross as the C string
pointer, `errno()` reads the UCRT errno, and a `[link]
libraries` bare name resolves to `<name>.lib` in the
MSVC/SDK directories (`ws2_32`, `winmm`, `kernel32` become
DLL imports) -- except `"m"`, which maps onto the
already-linked UCRT because Windows has no `m.lib`, so one
`claw.toml` builds on both targets. Foreign names still
follow Cat naming: a PascalCase Win32 name (`GetTickCount`)
or an underscore UCRT name (`_close`) cannot be spelled
yet, and MSVC inline-only `fabsf` has no symbol to link.
Windows CI stays parked disabled; the
evidence is a real Windows laptop, and GNU/Linux x86_64
remains the fully proven target.

Package/Paw works in this form: `paw.exe fetch` runs the
system `git.exe` from `PATH` for git dependencies pinned by
tag or rev, path dependencies accept `/` or `\` spellings
in `claw.toml` (canonicalized to `/`, the form `paw.lock`
records), `CLAW_HOME`/`PAW_HOME` default under
`%USERPROFILE%` and are read as exact UTF-8, the cache
re-hash rejects a tampered cache by name, and `claw build`
stays offline. The `.claw` installer writes the Windows
form (`bin/claw.exe` plus a `bin/claw.cmd` shim) for a
windows triple. Both tools carry a UTF-8 active-code-page
manifest, so non-ASCII package/cache/profile folders are
named exactly.

The MSYS2 UCRT64 build below produces the frontend-only
no-LLVM variant: `check`/`fmt`/`doc`/`mir-check` and IR
inspection work; native `build`/`run` are rejected honestly
in that variant. Use the **MSYS2 UCRT64 shell**, not a plain PowerShell or a different MSYS2 environment, for the commands in this section. The CI installs the following packages:

```bash
pacman -S --needed \
  mingw-w64-ucrt-x86_64-clang \
  mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja \
  diffutils python
```

Then, from the repository root in that shell:

```bash
cmake -S . -B build-ci -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_WITHOUT_LLVM=ON
cmake --build build-ci --target claw --parallel 4
export CLAW_EXE="$PWD/build-ci/claw.exe"
bash compiler/claw_tests/run_all_tests.sh
```

Check `which clang clang++ cmake ninja` if paths resolve outside `/ucrt64/bin`. Avoid mixing UCRT64 tools with a different MinGW runtime. Do not read a successful frontend build here as Windows native support: only GNU/Linux x86_64 is proven.

## Compile a Cat program

Create a separate working directory and save this as `hello.cat`:

```cat
fn main() -> Int32 {
    println("Hello, Cat!")
    return 0
}
```

With `CLAW_EXE` still set to the absolute compiler path:

```bash
"$CLAW_EXE" check /path/to/hello.cat
"$CLAW_EXE" build /path/to/hello.cat /path/to/hello
/path/to/hello
```

Replace the illustrative paths with your actual paths; quote any path containing spaces. An explicit output path is used exactly as given and may replace the regular file it names (a symlink there is followed to its target, link preserved), but never a source/input file; implicit artifact paths (the `.cat.o`, a default output, build-info) replace only a proven prior Claw artifact -- a forged ELF header, a minimal forged legacy symtab, or a foreign ELF with its FILE symbol patched to `claw` but no `claw.runtime.*`/LLD structure is not proof, and one lone legacy-shaped build-info file without its exact-form siblings is refused. Symlink output handling is proven on POSIX (GNU/Linux); Windows symlink behavior is not live-proven yet. See the [CLI reference](CLI.md#build-output-and-runtime). Without one, a standalone file creates `build/<name>` beside the file (the file stem), while a `claw.toml` project writes `target/debug/<name>` under the project root (the manifest project name; `target/release/<name>` with `--release`), in both cases with the target OS executable suffix: `.exe` on Windows, no extension on Linux/macOS. The implicit `.cat.o` object is retained beside the executable. A structured build also records a content fingerprint at `target/build/fingerprints/<package>-<profile>.json` and caches the whole-program object at `target/build/objects/<object-fingerprint>.cat.o`; an unchanged rebuild whose artifacts still match the recorded hashes skips backend and link without rewriting the binary, a rebuild that only changed link inputs or the output name, or reverted to a source version still proven by the bounded 16-version object index (`target/build/objects/index.json`, oldest/unreferenced entries evicted), reuses the proven cached object and runs only the link, and any other source change or tampered artifact redoes codegen in full (see the [CLI reference](CLI.md#build-output-and-runtime)). No `.ll` file is written -- print IR on demand with `claw llvm [--release] [input] > output.ll`. Native builds require the product compiler; the no-LLVM frontend-only variant rejects `build`/`run` honestly.

For a workspace, put `claw.toml` and `main.cat` at its root and run `check`, `validate`, or `build` on the directory, its `claw.toml`, or its root `main.cat`. A folder without `claw.toml` is not a project — without one, only a single `.cat` file loads — and a project subfolder is rejected with a tutor to the root. A minimal manifest is:

```toml
[project]
name = "hello"
version = "0.1.0"
edition = "0.4"

[dependencies]
```

The manifest's project version is the package's own Semantic Version, not the compiler's release version and not the language target: `edition` selects the language version (`"0.4"` is current, `"0.3"` targets 0.3.x; while Cat is 0.x editions are named by language version and annual names start at 1.0; an absent edition defaults to the current edition). See [compatibility](../language/compatibility.md). See the [language reference](../../spec/SPEC.md#modules-and-workspaces) and [CLI reference](CLI.md) for entry rules and input behavior.

## Runtime

There is no runtime bundle to package: the default backend emits its runtime as LLVM IR inside the program module. Nothing needs to sit beside the compiler executable for native builds. This is a source-build workflow, not an installer or a claim of a supported release distribution.

## Common failures

| Symptom | Check |
| --- | --- |
| CMake cannot find a C++ compiler | Install the toolchain, inspect `PATH`, and configure a fresh build directory. |
| A test uses the wrong binary | Export an absolute `CLAW_EXE` pointing to this build, including `.exe` on Windows. |
| Native build cannot launch `clang` | No backend needs it: the only backend is `llvm-direct-lld` (no external `clang`). Test relinks may still use a clang from the LLVM SDK. |
| Configure fails asking for `CLAW_LLVM_CONFIG` | The product default needs the exact LLVM 23.1.3 SDK path, or configure the explicit no-LLVM variant with `-DCLAW_WITHOUT_LLVM=ON`. |
| `claw build` rejects the default backend | That binary is the no-LLVM frontend-only variant; rebuild the product compiler with the exact LLVM SDK 23.1.3. |
| `check` succeeds but `llvm` or `build` fails | Frontend acceptance is broader than the tested native subset; inspect [status](../compiler/STATUS.md) and the generated diagnostics/IR. |
| Workspace has an entry error | Ensure root `main.cat` contains exactly one parameterless `main` returning `Unit` or `Int32`. |
| Tests fail only on Windows output bytes | Preserve the existing platform-aware assertions; UCRT text stdout can expand LF to CRLF. Do not globally weaken byte checks. |

Report the exact command, tool versions, compiler revision, diagnostic, and smallest reproducer. [Testing](../compiler/TESTING.md) explains suite-specific artifacts; [Contributing](../../CONTRIBUTING.md) explains change requirements.
