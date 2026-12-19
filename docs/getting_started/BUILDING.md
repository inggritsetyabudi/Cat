# Building Claw

Claw is the C++20 compiler for C@. Build the compiler first, then use it to check or compile `.cat` programs. These are separate steps: CMake's build configuration controls Claw itself; it does not select a language-level build profile for Cat programs.

## Toolchain requirements

| Tool | Purpose |
| --- | --- |
| C++20-capable compiler | Build Claw; the current CI uses `clang++` |
| CMake 3.20+ | Configure the compiler build |
| Ninja | Build generator used by CI and these instructions |
| LLVM SDK exactly 23.1.3 (static components + headers) | Product build: linked into Claw for the default `llvm-direct-lld` backend |
| `clang` on `PATH` | Only the explicit deprecated legacy backend (`--native-backend=clang`, see below) and test relinks |
| Bash, Python 3, `diff`, standard shell utilities | Run the repository's regression suites |

The **product build is the CMake default**: LLVM is linked into Claw and `claw build` defaults to `llvm-direct-lld` with no external `clang`. It currently requires native GNU/Linux x86_64 and an explicit exact LLVM 23.1.3 SDK (`-DCLAW_LLVM_CONFIG=/absolute/path/to/llvm-23.1.3/bin/llvm-config`); configuring without that path fails with a message naming the alternative. The **explicit no-LLVM variant** (`-DCLAW_WITHOUT_LLVM=ON`) is a legacy-only build: frontend plus the explicit `--native-backend=clang` path; the product default and `llvm-*` backends are rejected there with a diagnostic, never a silent fallback. The legacy alias `CLAW_ENABLE_LLVM_OBJECT=ON` is still honored when given explicitly; `=OFF` no longer selects the no-LLVM variant silently and fails configure with a pointer to `-DCLAW_WITHOUT_LLVM=ON`.

**The legacy backend is deprecated.** `--native-backend=clang` (textual LLVM IR plus the bundled C runtime, compiled and linked by external `clang`) still builds and runs exactly as before, but selecting it now prints a `warning[CAT0302]` deprecation diagnostic naming the default `llvm-direct-lld` backend as its replacement; the legacy backend will be removed in a future release. Its parity is frozen: new language features are not required to be implemented in the C runtime, while security bugfixes to it still are. Completeness work is frontend-first (semantic analysis, HIR, MIR, LIR) plus the default backend; retiring the C runtime and removing the legacy backend outright remain required future work after the remaining divergences are closed or decided and this deprecation has stood for a full milestone — deprecation is the notice, not the removal. The default build prints no such warning. On the no-LLVM variant the legacy backend is the only native backend that build includes, so its warning says so instead of telling you to drop the flag there; the replacement is the product compiler's default backend. See [CLI](CLI.md#build-output-and-runtime).

The automated matrix in [ci.yml](../../.github/workflows/ci.yml) uses Ubuntu 24.04 and Windows with MSYS2 UCRT64. Linux jobs build the explicit no-LLVM variant (Release and sanitizers, plus its rejection ctest), the product LLVM backend (exact 23.1.3 SDK downloaded from the official LLVM release with a pinned SHA-256, full product ctest including the direct sweep), and the product backend under ASan/UBSan/LSan (Cat's own code instrumented; the prebuilt LLVM/LLD archives are not). Windows remains the no-LLVM variant. Other hosts and compilers are not established by that matrix.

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

For the explicit no-LLVM legacy-only variant instead (also built by CI, and the only variant on Windows):

```bash
cmake -S . -B build-ci -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_WITHOUT_LLVM=ON
cmake --build build-ci --target claw --parallel 4
export CLAW_EXE="$PWD/build-ci/claw"
```

`CLAW_EXE` is a test-runner setting, not a compiler configuration flag. Setting it explicitly prevents a runner from picking an older binary in another build directory.

```bash
bash tests/run_all_tests.sh
```

For a compiler development build, use a separate directory such as `build-dev` with `-DCMAKE_BUILD_TYPE=Debug`. Do not reuse a CMake cache after changing toolchains. Native Cat builds independently default to the unoptimized profile on the default `llvm-direct-lld` backend; use `claw build --release` for the optimized profile. This optimization selection does not complete PRD debug/release language semantics.

## Windows: MSYS2 UCRT64

Use the **MSYS2 UCRT64 shell**, not a plain PowerShell or a different MSYS2 environment, for the commands in this section. The CI installs the following packages:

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
bash tests/run_all_tests.sh
```

Check `which clang clang++ cmake ninja` if paths resolve outside `/ucrt64/bin`. Avoid mixing UCRT64 tools with a different MinGW runtime.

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
"$CLAW_EXE" build /path/to/hello.cat /path/to/hello.exe
/path/to/hello.exe
```

Replace the illustrative paths with your actual paths; quote any path containing spaces. Claw appends `.exe` when an explicit output has no extension. Without an explicit output, it creates `build/<name>.exe` under the loaded package root, using the manifest project name if present or the entry source stem otherwise. A sibling `.ll` file is retained for inspection. On Linux, the output is a Linux native binary despite the `.exe` name.

For a structured workspace, put `main.cat` at its root and run `check`, `validate`, or `build` on the directory or `claw.toml`. A minimal manifest is:

```toml
[project]
name = "hello"
version = "0.1.0"
edition = "2025"

[dependencies]
```

The manifest's project version is not the compiler's release version. See the [language reference](../../SPEC.md#modules-and-workspaces) and [CLI reference](CLI.md) for entry rules and input behavior.

## Runtime packaging

The CMake target copies [native_runtime.c](../../runtime/legacy/native_runtime.c) to `runtime/legacy/native_runtime.c` next to the built compiler. Only the explicit deprecated legacy `--native-backend=clang` path locates that source relative to the compiler and passes it to `clang` with the emitted LLVM IR; the default backend emits its runtime as IR and needs no bundle. Keep the executable and its adjacent `runtime/` directory together when moving a build that must serve the legacy path. This is a source-build workflow, not an installer or a claim of a supported release distribution.

## Common failures

| Symptom | Check |
| --- | --- |
| CMake cannot find a C++ compiler | Install the toolchain, inspect `PATH`, and configure a fresh build directory. |
| A test uses the wrong binary | Export an absolute `CLAW_EXE` pointing to this build, including `.exe` on Windows. |
| Native build cannot launch `clang` | Only the explicit deprecated legacy backend needs it: run `clang --version` in the same shell; Claw searches `PATH` on that path. The default backend needs no external `clang`. |
| Configure fails asking for `CLAW_LLVM_CONFIG` | The product default needs the exact LLVM 23.1.3 SDK path, or configure the explicit no-LLVM variant with `-DCLAW_WITHOUT_LLVM=ON`. |
| `claw build` rejects the default backend | That binary is the no-LLVM variant; rebuild the product compiler or rerun with `--native-backend=clang`. |
| Native runtime cannot be found | Restore the bundled `runtime/legacy/native_runtime.c` beside the compiler or rebuild the target. |
| `check` succeeds but `llvm` or `build` fails | Frontend acceptance is broader than the tested native subset; inspect [status](../compiler/STATUS.md) and the generated diagnostics/IR. |
| Workspace has an entry error | Ensure root `main.cat` contains exactly one parameterless `main` returning `Unit` or `Int32`. |
| Tests fail only on Windows output bytes | Preserve the existing platform-aware assertions; UCRT text stdout can expand LF to CRLF. Do not globally weaken byte checks. |

Report the exact command, tool versions, compiler revision, diagnostic, and smallest reproducer. [Testing](../compiler/TESTING.md) explains suite-specific artifacts; [Contributing](../../CONTRIBUTING.md) explains change requirements.
