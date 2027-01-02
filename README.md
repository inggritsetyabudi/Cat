<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/cat-logo-dark.png">
    <img src="docs/assets/cat-logo.png" alt="C@ logo — Severed Loop" width="200">
  </picture>
</p>

<h1 align="center">C@ — Cat</h1>

<p align="center"><strong>Fast, Safe, Simple.</strong></p>

<p align="center">
  <a href="https://github.com/inggritsetyabudi/Cat/actions/workflows/ci.yml"><img src="https://github.com/inggritsetyabudi/Cat/actions/workflows/ci.yml/badge.svg" alt="Build and test"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache--2.0-blue.svg" alt="License: Apache-2.0"></a>
  <img src="https://img.shields.io/badge/compiler-C%2B%2B20-00599C.svg" alt="Compiler: C++20">
  <img src="https://img.shields.io/badge/platform-Linux--first-informational.svg" alt="Platform: Linux-first">
  <img src="https://img.shields.io/badge/status-in%20development-orange.svg" alt="Status: in development">
</p>

C@ (Cat) is an in-development systems programming language with explicit ownership, borrowing, and native code generation. **Claw** is its compiler, implemented in C++20. Source files use the `.cat` extension.

- **Fast** — native machine code with explicit costs and no hidden garbage collector; compile time, binary size, and runtime are measured goals — see [Fast compile, safe without lifetimes, measured speed](#fast-compile-safe-without-lifetimes-measured-speed).
- **Safe** — memory safety through ownership in the safe language; the compiler handles what other languages make you annotate, and diagnostics teach the correct way instead of discussing lifetimes. The proven scope and its boundaries are stated in [Project status](#project-status) below — `raw` and `foreign c` sit outside the safe-language guarantee.
- **Simple** — exactly one best-practice way to do each thing; a feature that adds a second way is merged or rejected.

Cat is **not a completed v1.0 language and not a production-readiness claim**. The current focus is frontend completeness first: every syntax form tracked and validated through sema, HIR, MIR, and LIR before production lowering is declared ready. The compiler already checks real programs and produces native executables for a tested subset of the language.

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/claw-logo-dark.png">
    <img src="docs/assets/claw-logo.png" alt="Claw logo" width="96">
  </picture>
  <br>
  <em>Claw, the Cat compiler.</em>
</p>

## A first program

Save this as `hello.cat` outside the compiler repository, or in a separate example directory:

```cat
fn add(left: Int32, right: Int32) -> Int32 {
    left + right
}

fn main() -> Int32 {
    val answer = add(20, 22)
    println("Hello, Cat!")
    println(answer)
    return 0
}
```

`val` creates an immutable binding; `var` creates a mutable binding. Functions use positional arguments and may return their final expression. `main` takes no parameters and returns `Unit` or `Int32`.

## Fast compile, safe without lifetimes, measured speed

Cat was born from two frustrations: C is fast but uncomfortable to write, and Rust is comfortable until lifetime annotations take over the surface. Cat keeps the speed of both and removes the annotations: **there is no lifetime syntax to write**. You say who owns a value and who borrows it; the compiler proves the borrow never outlives its owner.

```cat
shape Db {
    port: Int32
}

fn inc(value: ref mut Int32) {
    value += 1
}

fn main() -> Int32 {
    var db = Db { port: 41 }
    inc(ref mut db.port)   // borrow one field, mutably
    println(db.port)       // 42 — the owner is usable again

    val owner = "owned text".to_string()
    val moved = owner      // ownership moves; `owner` is gone
    println(moved.as_str())
    return 0
}
```

How the compiler handles it, so you do not have to:

- **One owner, explicit borrows.** `String` is owned, `Str` is a borrowed view, `ref T` lends for reading and `ref mut T` lends for writing. Passing an owned value moves it; `clone()` is the explicit copy. The surface shows the effect: `as_str()` borrows without allocating, `to_string()` copies and allocates.
- **Provenance is inferred, not annotated.** The compiler tracks where every borrow came from — through calls, containers, closures, and returns — using dataflow analysis over its MIR, and rejects a borrow that could outlive or alias its owner. When it rejects, the diagnostic points at the problem and tutors the correct form; it never discusses lifetimes, because there is nothing for you to annotate.
- **Deterministic cleanup, no garbage collector.** Values drop exactly once, in a defined order, when their owner goes away — including user `Drop` implementations and close-on-drop files. Overflow panics in every mode; bounds are checked. `raw` and `foreign c` are the explicit, auditable boundary outside the safe-language guarantee.
- **The guarantee is stated, not implied.** The invariants and the exact scope of the memory-safety argument (safe programs without `raw`/`foreign c`, checked and built on the proven target) are written down in the [memory-safety invariants](docs/design/memory-safety-invariants.md). It is a written argument backed by adversarial testing, not yet a mechanically checked proof — stated plainly so you can judge it.

Fast is three measured legs, none traded away for another: runtime
that stands next to (and aims past) Rust/C/C++, compile time that
stays fast without sacrificing safety or diagnostics, and small
efficient release binaries. Fast compile is pursued the same way —
measured, never asserted:

- **One process, no external tools.** `claw build` lowers through the LLVM Module API and links with LLD in-process: no external `clang`, no shelling out, no silent fallback.
- **Rebuilds that do no work.** A content fingerprint of the whole program is recorded under `target/`; an unchanged rebuild is a cache hit that skips codegen and link entirely, a link-only change reuses the proven object, and reverting to an earlier source version reuses its object from a bounded index. Only directories a build actually fills are created.
- **Small, stripped release binaries.** Release builds are optimized, section-garbage-collected, whole-program merged, and stripped, with full RELRO; debug builds stay unstripped.

### Measured against C, C++, and Rust

Same single-file programs, same machine, release builds
(`claw build --release`, `gcc/g++ -O2 -s`, `rustc -O -C strip=symbols`),
stdout verified byte-identical across languages, CPU time (user+sys)
so a shared machine cannot inflate one language over another. Basis:
claw 0.3.0 development build at main `d2bed254` (static overflow
analysis merged), measured 2027-01-02 on a GNU/Linux x86_64 VM
(load average ~3.5 at start),
gcc/g++ 13.3.0, rustc 1.100.1, no `-march=native` for anyone; compile
is a clean build in a fresh directory, median of 5, runtime is
interleaved round-robin, median of 11. Full method, sources, raw
numbers, and the places Cat loses:
[docs/bench/vs/RESULTS-vs.md](docs/bench/vs/RESULTS-vs.md) (harness:
`docs/bench/vs/bench.py`). The older tables in
[docs/bench/RESULTS.md](docs/bench/RESULTS.md) are an i44/i45-perf
lane baseline from 2026-12-28 — history, not current-basis numbers;
some of those rows were not reproduced by a later independent audit,
so they are no longer quoted here.

The Vec workload, as written in Cat:

```cat
fn main() -> Int32 {
    var v: Vec[Int32] = vec[]
    scan i over 0..10000000 { v.push(i) }
    var total: Int64 = 0
    scan x over v { total = total + (x as Int64) }
    println(total)
    return 0
}
```

| Workload | Cat | C | C++ | Rust |
| --- | ---: | ---: | ---: | ---: |
| Compile hello (clean, CPU) | **0.032 s** | 0.052 s | 0.351 s | 0.094 s |
| Compile Vec program (clean, CPU) | **0.042 s** | 0.066 s | 0.406 s | 0.125 s |
| Compile Map program (clean, CPU) | **0.073 s** | — (no std hash map) | 0.487 s | 0.249 s |
| Run hello (startup+print) | 0.91 ms | 0.89 ms | 1.78 ms | 1.17 ms |
| Run loop/closure 100M | 459 ms | 424 ms | 424 ms | 456 ms |
| Run Vec push+sum 10M | 40 ms | 36 ms | 96 ms | 40 ms |
| Run Map insert+get 100k | 8.4 ms | — (no std hash map) | 11.2 ms | 7.2 ms |
| Run string format 1M | **39 ms** | 44 ms | 61 ms | 47 ms |
| Run fib(35) recursion | 49 ms | 20 ms | 22 ms | 33 ms |
| Hello binary, stripped | 6,104 B | 14,472 B | 14,472 B | 337,216 B |
| Map binary, stripped | 8,440 B | — | 14,568 B | 350,896 B |

Honest reading: on these single-file workloads Cat compiles fastest
on every program including hello, its runtime stands next to
Rust/C/C++ — equal to Rust on the closure loop and on Vec (the
static overflow analysis removed the proven-safe accumulation
guard), fastest on string format, ahead of C++ on Vec/Map/string,
behind Rust on Map —
and its stripped binaries are the smallest (C/C++/Cat link libc
dynamically; Rust links its std statically by default, which is the
normal Rust artifact and is stated rather than hidden). Cat also
carries checks the others do not in these modes: integer overflow
panics in release too, and its Map preserves insertion order. And
naive recursion is a real debt: fib(35) loses at 2.4× C and 1.5×
Rust, printed above rather than hidden, because a benchmark you only
win is marketing. This does not prove large-program compile scaling,
incremental rebuilds, or quiet-machine absolutes — re-run the
harness on your machine before quoting the numbers. Speed work only
lands when the measurement proves it and safety is not loosened to
get it.

## Build and run

The product build (CMake default, GNU/Linux x86_64) links the exact LLVM 23.1.3 SDK, and `claw build` defaults to `llvm-direct-lld`: LIR goes directly through the LLVM Module API and LLD links in-process, with **no external `clang`** and no silent fallback. `llvm-direct-lld` is the only backend. `-DCLAW_WITHOUT_LLVM=ON` is the explicit frontend-only variant (check/fmt/doc/mir-check and IR inspection work; native build/run are rejected honestly — rebuild with the exact LLVM SDK 23.1.3 for native builds). See [Building Claw](docs/getting_started/BUILDING.md) for dependencies and troubleshooting.

Build the compiler from the repository root:

```bash
cmake -S . -B build-product -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_LLVM_CONFIG=/absolute/path/to/llvm-23.1.3/bin/llvm-config
cmake --build build-product --target claw --parallel 4

export CLAW_EXE="$PWD/build-product/claw"
```

Then, from the directory containing `hello.cat` (outside the compiler repository, as above):

```bash
"$CLAW_EXE" check hello.cat
"$CLAW_EXE" build hello.cat
./build/hello
```

Expected program output:

```text
Hello, Cat!
42
```

Without an output argument, a standalone file writes `build/<name>` beside the file (a `claw.toml` project writes `target/debug/<name>` under the project root), with the target OS executable suffix: `.exe` on Windows, no extension on Linux/macOS. An explicit output path is used exactly as given, with no suffix appended, and may replace the regular file it names (a symlink there is followed to its target, link preserved) but never a source/input file; implicit artifact paths replace only a proven prior Claw artifact. Symlink output handling is proven on POSIX (GNU/Linux); Windows symlink behavior is not live-proven yet and no Windows claim is made for it. A successful `check` is a frontend result, not a guarantee that every accepted construct has native lowering.

## Language at a glance

Read this table as a map of the current surface, not as a proof level for every row: some forms are accepted and validated by the frontend, some lower natively and are proven by execution, some are rejected by name, and some are recorded gaps. The per-form evidence lives in the [frontend syntax inventory](docs/compiler/frontend-syntax-inventory.md) and [implementation status](docs/compiler/STATUS.md).

| Area | Current surface |
| --- | --- |
| Bindings and functions | `val`, `var`, `fn`, explicit `return`, block-tail returns |
| Borrowing | `ref T`, `ref mut T`, move checks, path-based overlap checks |
| Control flow | `if` / `else`, `loop`, `scan`, `stop`, `skip`, exhaustive `pick` in supported patterns |
| Data | Nominal `shape`, tagged `choice` (positional payloads), generic types with `[]`, tested tuple and fixed-array subsets |
| Errors and optional values | Must-use `Result[T, E]` and `Maybe[T]`; `try` as a `val` initializer |
| Modules | One file per module, path-based imports, `share` visibility, root `main.cat` for workspaces |
| Text | UTF-8 string literals, Unicode scalar `Char`, validated escapes |
| Collections | `Vec[T]` with `push`/`try_push`/`pop`, `Span[T]` views, `Arena[T]`/`Id[T]` |
| Documentation | Top-level `///` comments and single-file Markdown output with `claw doc` |

The [language reference](spec/SPEC.md) explains syntax, restrictions, and implementation evidence. The [frontend syntax inventory](docs/compiler/frontend-syntax-inventory.md) tracks every syntax form and its honest status: accepted and validated, honestly rejected, or a recorded gap.

## Workspaces

A standalone `.cat` file is enough to start. For multiple modules, use a separate workspace:

```text
my-app/
  claw.toml
  main.cat
  src/
    math.cat
    util.cat
```

Each file is one module; directories form namespaces. `share` makes declarations importable. Imports are explicit, for example `import src.math as math_ops`. A workspace must have exactly one `fn main` in root `main.cat`. That file is entry-only: it cannot be imported, and `main` cannot be called like an ordinary function. Without `claw.toml` only a single `.cat` file loads — a folder without `claw.toml` (including a project subfolder) is rejected by every project command with an init/single-file/project-root tutor, and a standalone file's local imports are rejected the same way. A module file inside a project can be checked in project context, but `build`/`run`/`validate` take the project root. See the [input forms](docs/getting_started/CLI.md#input-forms) table.

See [workspace and module rules](spec/SPEC.md#modules-and-workspaces) and the [CLI reference](docs/getting_started/CLI.md).

## Compiler tools

| Command | Purpose |
| --- | --- |
| `claw build [--release] [input] [output]` | Lower and link a native executable (plus its `.cat.o`; no sibling `.ll`, no backend flag; no input: current folder must be a project root) |
| `claw --help` / `claw help [command]` | Colored help on a color TTY, exact plain text through a pipe, `NO_COLOR`, or `TERM` unset/empty/`dumb`; Windows always plain |
| `claw check [input]` | Check parsing, types, ownership, and borrows |
| `claw validate [input]` | The same checks, requiring a valid entry point; prints the workspace graph summary |
| `claw llvm [--release] [input]` | Print LLVM IR on stdout (`--release`: exact whole-program release module); writes nothing, does not link |
| `claw init` | Create a minimal `claw.toml` + root `main.cat` in a folder |
| `claw run [--release] [input] [output]` | Build, then run the produced binary (no input: current folder must be a project root, the default every project command shares; `claw doc <source.cat>` alone keeps its file required) |
| `claw clean [--cache \| --all] [path]` | Remove build artifacts: by default `target/debug/`, `target/release/`, and legacy `build/`; `--cache` only the build cache under `target/build/` (`objects/`, `fingerprints/`, legacy `cache/`), keeping executables; `--all` all of `target/` plus legacy `build/`; the path must be a project folder containing `claw.toml` (a file, the filesystem root, the home folder, or a folder without `claw.toml` is refused with nothing removed) |
| `claw fmt [path] [--check]` | Format `.cat` source (a `.cat` file, or a folder traversed recursively) |
| `claw doc <source.cat>` | Emit Markdown for documented shared declarations |
| `claw ast [--json] [input] [output]` | Inspect the parsed AST (colored on a color terminal, plain through a pipe/`NO_COLOR`; `--json` and an `[output]` file are always plain) |
| `claw hir [input]` / `claw mir [input]` / `claw lir [input]` | Inspect HIR, ownership-aware MIR, backend-facing LIR |
| `claw mir-check [input]` | Validate MIR invariants |

Workspace output lives under `target/` in the project root: `target/debug/` and `target/release/` for executables (with `build-info/` beside each), `target/build/fingerprints/<package>-<profile>.json` for the content fingerprint record, and `target/build/objects/<object-fingerprint>.cat.o` for the whole-program object cache. Only directories a build actually fills are created. When the fingerprint and the recorded executable/object hashes still match, a rebuild is a cache hit: backend and link are skipped, the binary is not rewritten, and the same `Completed` summary prints. When only link inputs or the output name changed, the proven cached object is reused and only the link runs; reverting to an earlier source version also reuses its object from the bounded 16-version index at `target/build/objects/index.json` (oldest versions and unreferenced entries are evicted, record-referenced entries survive), while a source version with no proven cached object redoes codegen in full (whole-program reuse, not per-module incremental), and a corrupt or tampered cache entry or index is repaired or bypassed, never trusted. A standalone file built without an output argument instead defaults to `build/<name>` beside the file (`.exe` suffix on Windows only); an explicit output path is used exactly as given. Native builds default to debug/unoptimized; `--release` is optimized and stricter. See the [CLI reference](docs/getting_started/CLI.md) for the full surface.

## Project status

Development is **Linux-first**: CI runs the Linux product LLVM backend and the explicit no-LLVM frontend-only variant; Windows jobs are currently disabled by decision, not by accident, and Windows has no native backend until a product Windows backend exists. Only GNU/Linux x86_64 is proven today.

Implemented and merged slices include the only, zero-clang `llvm-direct-lld` backend path (no backend-selection flag), workspace checks, typed errors, tested ownership paths, `Vec` growth, the final `Arena[T]`/`Id[T]` design (heap arena, `alloc` returning `Id[T]`, `try_get`/`try_get_mut` returning `Result` with `ArenaError`, payloads dropped exactly once in reverse order), dead-code diagnostics (`CAT0301`: a warning in every profile, release included; LLVM DCE removes dead code from the release binary), and the frontend syntax inventory. `Pool[T, N]` is the inline, no-heap parallel of `Arena[T]` with the identical API, lowered natively inside the owner value (pool-full as OOM); `static` Pool with a no-drop payload is admitted at a fixed address through `take()`, the one exclusive-access claim (a second `take()` panics); a drop payload such as `Pool[String, N]` stays rejected by name.

Still incomplete, stated plainly: native lowering beyond the proven slices for generic functions with `with` constraints (scalar, owned/aggregate, generic-method, and closure-mentioning-a-type-parameter instantiations execute, including a `ref T` carrier capture and an owned closure signature at an owned type argument since integration batch 29; unresolvable Float128/view/raw type arguments stay staged by name), generic `implements`, and derived `Show`; `foreign c` scalar signatures (Int32/Int64/UInt32/UInt64/USize/Float32/Float64, Unit return) declared in code and called inside `raw { }` lower natively and link against the default libc (`claw.toml` holds configuration and `[link] libraries` only — never signatures), a borrowed `raw CStr` parameter from `as_c_str()` -> `Result[raw CStr, CStrError]` (must-use; interior NUL / unterminated view as named failures, no allocation or copy, payload confined to the foreign argument in `raw { }`) and `[link] libraries = [...]` non-libc linking including libm are native since the ratified design decision of 2026-12-26, while a `raw CStr` return, callback, variadic, and library search paths stay rejected by name; bounded `span(a, b)`/`try_span(a, b)` and owned `Vec`/`Span` elements lower natively on the only backend, plus general dataflow borrow checking and broad aggregate lowering. None of these is claimed as done. The [implementation status](docs/compiler/STATUS.md) and the [frontend syntax inventory](docs/compiler/frontend-syntax-inventory.md) record the boundaries and point to evidence. **The frontend is not yet declared ready for perfect production lowering.**

## Repository layout

```text
compiler/    Claw compiler (C++20), one claw_* folder per area:
             claw_frontend, claw_semantic, claw_ownership, claw_ir,
             claw_backend, claw_driver, claw_native, claw_runtime,
             claw_tests, claw_tools, claw_scripts, claw_cmake, claw_bootstrap
stdlib/      Standard library (core, alloc, std, prelude)
src/         Example Cat programs (src/examples/)
docs/        Guides, CLI reference, compiler status, architecture,
             design decisions (docs/design/), changelog (docs/changelog/)
spec/        Language specification (spec/SPEC.md) and spec details
```

Future folders are staged honestly; the standard library will be written in Cat itself as the 0.4 prerequisite for self-hosting, which starts at 0.5 (lexer/parser in Cat, then sema/ownership/backend) and is fully self-hosted toward 1.0 (ratified design decision, 2026-12-23; [PRD decision](docs/design/prd/PRD.md#self-hosting-decision-23-dec-2026-starting-at-05-fully-toward-10)). LLVM/LLD remain foreign libraries, and the C++ Claw stays the bootstrap until stage2 is proven.

## Documentation

| Document | Start here when you want to… |
| --- | --- |
| [Documentation index](docs/README.md) | Find the right guide and understand source authority |
| [Language reference](spec/SPEC.md) | Understand the current supported surface and its limits |
| [Frontend syntax inventory](docs/compiler/frontend-syntax-inventory.md) | See every syntax form and its tracked status |
| [Architecture](docs/ARCHITECTURE.md) | Follow the compiler pipeline, runtime, and ABI boundaries |
| [Building](docs/getting_started/BUILDING.md) | Configure a local toolchain and compile Claw |
| [CLI reference](docs/getting_started/CLI.md) | Use commands and inspect compiler output |
| [Testing](docs/compiler/TESTING.md) | Run suites, reproduce failures, and inspect artifacts |
| [Implementation status](docs/compiler/STATUS.md) | Separate available features from remaining work |
| [Approved design](docs/design/README.md) | Read the PRD and staged acceptance criteria |
| [Contributing](CONTRIBUTING.md) | Propose and validate a focused change |
| [Code of Conduct](CODE_OF_CONDUCT.md) | How people are expected to treat each other here |
| [Security Policy](SECURITY.md) | Report a vulnerability privately |
| [LLM Usage Policy](LLM_USAGE_POLICY.md) | AI assistance: disclosure, ownership, cross-checking |
| [Changelog](docs/changelog/README.md) | Trace individual implementation and documentation changes |

## Development

```bash
# From the repository root, after the build above.
export CLAW_EXE="$PWD/build-product/claw"
bash compiler/claw_tests/run_all_tests.sh
```

Contributions should follow the approved design, add positive and negative evidence for their supported slice, and include a separate Markdown file in `docs/changelog/` for every individual repository change. Start with [CONTRIBUTING.md](CONTRIBUTING.md).

## Authorship

C@ is designed and led by its author, **Inggrit Setya Budi**, who owns
the language design, ratified decisions, supervision, and final
review. Implementation and audit work is AI-assisted under that
supervision, and every claim in this README is bounded by the recorded
test, fuzz, adversarial-audit, and CI evidence linked above — not by
who or what produced the code. See
[CONTRIBUTING.md](CONTRIBUTING.md#authorship-and-ai-assisted-development)
for the contribution and evidence rules.

## Design authority and license

[PRD.md](docs/design/prd/PRD.md) and the design documents define approved direction and staging; recorded decisions by the project author refine them. Approval is not proof that a feature is implemented — implementation status comes from code, tests, and the inventory above.

Cat is licensed under the **Apache License 2.0**. See [LICENSE](LICENSE).
