# Claw command-line reference

Claw exposes a small command interface. The commands below reflect the [current driver](../../compiler/claw_driver/main.cpp), not the complete tooling planned in the roadmap. Use the compiler path produced by [Building Claw](BUILDING.md), or add its directory to `PATH` before using `claw` as shown here.

## Invocation

```text
claw <command> <file.cat|workspace-directory|claw.toml> [output]
claw build [--release] [--native-backend=<backend>] <input> [output]
claw doc <source.cat>
```

Use the optional output argument only with `build`. `doc` explicitly rejects an extra argument. Known wart, not a feature: for the other non-`build` commands a second positional argument is currently accepted and silently ignored (`claw check a.cat b.cat` checks only `a.cat`); do not rely on it — rejecting extra arguments there is pending driver work. Redirect stdout when saving an IR or Markdown listing.

`claw --help` prints usage to stdout and exits 0; `-h` and `help` are aliases. `claw --version` prints the compiler version and exits 0; `-V` and `version` are aliases. Both must be the only argument. The version number has one source of truth — `project(claw VERSION ...)` in the root `CMakeLists.txt` — and the output names the build variant, for example:

```text
claw (C@ compiler) 0.3.0 (development build; language surface v0.1-v0.3; LLVM backend)
```

A no-LLVM build prints the frontend-only variant instead of `LLVM backend`; it supports `check`/`fmt`/`doc`/`mir-check` and IR inspection, and rejects native `build`/`run` honestly (rebuild with the exact LLVM SDK 23.1.3). The number is a development version matching the documented v0.1–v0.3 language surface, not a tagged or stable release claim; see [implementation status](../compiler/STATUS.md). There is no implemented `test` or package-install command in this CLI. Mandatory commands: `build`, `build --release` (optimized; warnings are errors), `check`, `run`, `clean`, `fmt`, `doc`. Calling Claw without sufficient arguments, or with an unknown command, prints usage to stderr and exits 1.

## Commands and stages

| Command | Work performed | Output |
| --- | --- | --- |
| `check` | Load input/import graph; parse; analyze types and entry rules; check ownership and borrows | Success summary on stdout; diagnostics on stderr |
| `validate` | The same checks, requiring a valid entry point | Workspace graph summary on stdout |
| `hir` | Load and semantically analyze input, then render the entry module's analyzed representation | HIR text on stdout; **returns before ownership checking** |
| `mir` | Run ownership checks and lower to MIR | Ownership-aware IR on stdout |
| `lir` | Lower through MIR into backend-facing LIR | LIR on stdout |
| `llvm` | Lower through LIR and emit LLVM IR | LLVM IR on stdout; does not link an executable |
| `build` | Validate entry, check ownership, lower through LIR, and build natively with the default `llvm-direct-lld` backend (direct LLVM module construction, IR runtime, in-process LLD; no external `clang`) | Native executable, sibling `.ll` and `.cat.o` artifacts, progress and success path on stderr; stdout empty |
| `run` | Build and run: folder with `claw.toml` runs the project entry; a single `.cat` file (or folder with exactly one) builds and runs directly; multiple files without `claw.toml` are rejected with a `claw init` hint. After the `Completed` summary it prints a green `Running <binary path>` line on stderr, then the program's own output |
| `init` | Create minimal `claw.toml` (name, version, edition, license, entry) + `main.cat` in a folder |
| `clean` | Remove build artifacts under `target/` (`claw clean [--cache \| --all] [path]`): default removes `target/debug/`, `target/release/`, and legacy `build/`; `--cache` removes only `target/build/cache/`; `--all` removes all of `target/` plus legacy `build/` |
| `fmt` | Idempotent brace-indent formatter for `.cat` files/folders (`--check` reports only) |
| `doc` | Parse one regular `.cat` file only; render documented shared top-level declarations | Deterministic UTF-8 Markdown on stdout |

Aliases are `emit-hir`, `emit-mir`, `emit-lir`, and `build-native`. They select the corresponding command above. The former `emit-llvm` alias was retired in Fase 4 (2026-12-20) and is rejected by name with a hint to `claw llvm`.

`check` does not require a `main` in an ordinary standalone library source. A structured workspace's root entry is validated even by `check`; `validate` and `build` always require an entry point. `main` must take no parameters and return `Unit` or `Int32`.

For structured packages rooted at `main.cat`, MIR/LIR/LLVM output includes the loaded program graph; ordinary standalone entry rendering has a narrower module context. These are internal inspection formats, not stable interchange APIs.

## Typical use

```bash
claw check ./hello.cat
claw validate ./my-app
claw build ./my-app ./out/my-app.exe
claw build --release ./my-app ./out/my-app-release.exe
claw hir ./hello.cat > ./hello.hir
claw mir ./hello.cat > ./hello.mir
claw lir ./hello.cat > ./hello.lir
claw llvm ./hello.cat > ./hello.ll
claw doc ./library.cat > ./library-api.md
```

The examples assume you have created the referenced source files/workspace. Passing a workspace's `claw.toml` is another way to load it. Paths are resolved relative to the current working directory unless absolute; quote paths containing spaces. Windows also has an MSYS-style path fallback for drive paths.

## Build output and runtime

The output path must not be one of the program's own source files: `claw build main.cat main.cat` (including `./main.cat`, a symlink, or a hard link to a loaded unit) is refused before anything is written, instead of replacing the source with the executable. Without an output argument, Claw writes `build/<name>.exe` under the package root. `<name>` comes from the manifest project name when available, otherwise the entry file stem; unsupported filename characters are sanitized. An explicit output without an extension receives `.exe`. The extension is a naming convention, not cross-compilation: Linux builds remain Linux binaries.

On the single `llvm-direct-lld` backend a sibling `.ll` file (verified IR) and `.cat.o` object are retained after success or link failure. A rejection for an unsupported program writes neither and does not create the output directory. Output parent directories are created as needed once emission begins. Artifacts are published through unique staging files renamed over the destination: a symlinked destination is replaced rather than written through, hardlinks are broken rather than mutated, a prior executable's permission bits are preserved (owner-execute added if absent, never widened to group/other), and a failed link leaves the prior executable byte-identical. Giving `--native-backend=` (or `--release`) more than once is an error, never silent last-wins.

Native backend (`--native-backend=`): there is exactly one product backend; the other accepted tokens exist only to be rejected by name.

- `llvm-direct-lld` — **the product default** when no flag is given. LIR is constructed directly into an LLVM module, the runtime is emitted by Claw itself as LLVM IR, and LLD links in-process. No external `clang` or linker is invoked. It supports a defined subset of the language today; a program outside that subset (for example an unsupported construct) is rejected before any artifact is overwritten, with a diagnostic naming what is unsupported. The final `Arena[T]`/`Pool[T, N]` surface (PRD sections 21-22) is part of that subset. There is no silent fallback.
- `clang` — **retired 2026-12-20 (Fase 3)** together with the C runtime. Selecting `--native-backend=clang` builds nothing and is rejected with a coded tutor diagnostic naming the default backend:

  ```text
  error[CAT0302]: the legacy '--native-backend=clang' backend has been retired
   = help: remove '--native-backend=clang' to use the default 'llvm-direct-lld' backend (no external clang)
  ```
- `--native-backend=llvm-object` and `--native-backend=llvm-direct` — retired in Fase 4 (2026-12-20), rejected with `error[CAT0302]` naming the default; no deprecation pause. `claw llvm` prints the direct builder's verified IR (same admission as `build`; a library module without `fn main` prints its admitted functions with no entry wrapper); the frontend-only variant rejects `claw llvm` honestly.

Before generating code, the default backend verifies declared shape/choice layouts against the natural layout, CFG initialization/ownership state (double drop, use-after-drop, uninitialized use), mutability/address rules for stores, and finite size/depth caps on types; malformed LIR is rejected with a named diagnostic instead of reaching code generation. The foreign contract boundary is `abi = "c"` with Int32/Int64/UInt32/UInt64/USize/Float32/Float64 scalar parameters and a scalar or Unit return: the legacy safe `claw.toml` contract and `foreign c` signatures called inside `raw { }` share it, symbols resolve against the default libc, and `raw CStr` is rejected by name at admission. Span index/store/scan are supported, and `Array.span()` constructs a `Span[Int32]`/`Span[UInt8]` from a borrowed fixed array, executed through `main` on the default backend; returning a Span of a local array is rejected and there is no implicit Array-to-Span coercion.

A compiler built as the explicit no-LLVM variant (`-DCLAW_WITHOUT_LLVM=ON`, see [Building](BUILDING.md)) is frontend-only: `check`, `fmt`, `doc`, `mir-check`, and IR inspection work, while the default and every `llvm-*` backend — and native `build`/`run` generally — are rejected honestly with a diagnostic naming the rebuild with the exact LLVM SDK 23.1.3. It never falls back silently, and there is no legacy rerun: `--native-backend=clang` is rejected with `error[CAT0302]` on every variant; on this frontend-only build its help line names the product default `llvm-direct-lld` backend as the replacement this build does not include and tells you to rebuild Claw with LLVM SDK 23.1.3, instead of telling you to simply drop the flag.

The product default backend currently targets GNU/Linux x86_64 only, the only proven target. Windows has no native backend until a product Windows backend exists, and Windows CI stays parked disabled; no cross-compilation is exposed.

CMake's `Debug`/`Release` controls how Claw itself is built. Independently, plain `claw build` selects the native debug/unoptimized optimization profile and `claw build --release` selects optimized code. `--release` is a build-only flag; it may appear before or after input/output arguments. These are optimization profiles: PRD debug overflow checks, complete debug metadata, and other unaccepted language-level profile behavior are not implied. No general user-selectable linker flags are exposed.

## Compact build progress

`build` writes progress, warnings, errors, and its final summary to stderr; stdout remains empty. The six stages are Resolving (input/package/module loading), Checking (semantics/types and entry validation), Checking ownership (ownership/borrow checking), Preparing (MIR/LIR), Generating code (LLVM code generation), and Linking (in-process LLD).

```text
[///:::::::::::::::::] 1/6 Checking hello::main
```

The exact counter depends on loaded modules: one resolving task, one semantic task and one ownership task per loaded unit, then three native tasks. The initial `0/6` is the single-unit baseline; the total is updated after graph resolution. It counts completed compiler tasks, not estimated time. A TTY reuses one compact line and prints diagnostics on separate lines before continuing safe work. Redirected stderr has newline-separated events, no carriage returns, and no ANSI. The bar is cyan, the counter/module dim, and stage names bold on supported POSIX terminals. `NO_COLOR` or `TERM=dumb` disables ANSI; Windows always uses plain text.

A successful debug build ends with:

```text
Completed `[debug + unoptimized]` build in 0.123s
     Output /absolute/path/to/hello.exe
```

`--release` prints ``Completed `release` build in ...`` instead. Time is measured with a monotonic clock and the output path is the actual absolute artifact path.

`claw run` shows the same build progress and `Completed` summary, then a green `Running` line naming the target binary, then the program's own output below it:

```text
Completed `[debug + unoptimized]` build in 0.123s
     Running target/debug/my_project
Hello, Cat!
```

The `Running` path is relative to the working directory when the binary lives under it (a project run from its root shows `target/debug/<name>`, a single file shows `build/<name>.exe`), and absolute otherwise. Status lines go to stderr and program output stays on stdout, so redirecting stdout captures only the program. Non-interactive stderr has no animation and no ANSI; on a color terminal the `Completed` summary and the `Running` label are green. `NO_COLOR` or `TERM=dumb` disables color, as for build progress.

Build diagnostics use `warning[CATxxxx]:`/`error[CATxxxx]:` headers with stable codes, source locations/snippets, tutor `= help:` lines, and available ownership labels. Warning headers are amber (orange-yellow) and error headers red on a color terminal. Other commands retain their existing stage-qualified diagnostic headers. A failed build ends with `error: build failed for ` followed by the project/input name in backticks. Compilation stops when later stages would be invalid; warnings do not prevent continuing. Internal Cat diagnostics print when discovered. On the transitional paths, POSIX Clang stderr is still captured through the existing hardened descriptor and replayed after Clang exits; live streaming and restyling of external diagnostics are not implemented.

## Documentation comments

Use `///` immediately before a top-level declaration. For example, save the complete source below as `library.cat`:

```cat
/// Adds two signed 32-bit integers.
share fn add(left: Int32, right: Int32) -> Int32 {
    left + right
}
```

`claw doc library.cat` produces:

```text
# add

Adds two signed 32-bit integers.
```

The parser removes the `///` prefix and at most one following ASCII space, joins lines with LF, and attaches them to the next top-level declaration. Blank lines and ordinary comments do not break attachment. Documentation on a non-`share` declaration or orphan documentation at EOF produces a non-fatal warning.

Only documented shared functions, shapes, and choices are rendered, in source order. Undocumented items are omitted. Fields/members, import traversal, complete signatures, and workspace-wide API generation are not implemented. `doc` performs parsing, not semantic or ownership validation: run `check` separately. An empty Markdown result can be successful when no eligible documented declarations exist.

## Diagnostics and exit status

Compiler diagnostics carry a stage, source path/span, and message; warnings are non-fatal while iterating. Dead code is `warning[CAT0301]` in `check` and debug builds (amber on a color terminal): unreachable statements after `return`/`stop`/`skip` or after an `if`/`else`/`pick` whose every branch leaves the block, the dead branch of `if true`/`if false`, a `loop false` body, local `val`/`var` bindings that are never read, and private functions unreachable from `main`, `share` functions, methods, or static initializers. `share`, `main`, body-less foreign/contract declarations, and the `_` binding is exempt; unused parameters and pattern/scan/try bindings are not reported, and duplicate or covered `pick` branches remain semantic errors in every profile. In a `--release` build source warnings are errors: dead code prints as `error[CAT0301]` with an `error[CAT0008]` summary stating it must be fixed before release, and no executable is produced. Selecting a retired `--native-backend=clang`/`=llvm-object`/`=llvm-direct` is `error[CAT0302]` in every profile, including `--release`, and produces no executable. Successful commands return `0`. Invalid usage, unresolved input, compilation rejection, and caught native-build failures return `1`. Admission and link failures are reported as Claw diagnostics with the same failure status.

A `doc` parse success or an `hir` result is not equivalent to `check` success. Likewise, `check` success is not native-backend certification. To demonstrate end-to-end support, include LLVM/native tests and execution evidence as described in [Testing](../compiler/TESTING.md).
