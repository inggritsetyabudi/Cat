# Claw command-line reference

Claw exposes a small command interface. The commands below reflect the [current driver](../../compiler/claw_driver/main.cpp), not the complete tooling planned in the roadmap. Use the compiler path produced by [Building Claw](BUILDING.md), or add its directory to `PATH` before using `claw` as shown here.

## Invocation

```text
claw <command> [arguments]
claw build [--release] <input> [output]
claw run [--release] [input] [output]
claw llvm [--release] <input>
claw doc <source.cat>
claw help [command]
```

The optional output argument belongs to `build`/`run` only. Every command rejects unknown options and extra positional arguments with a named error plus its usage form on stderr, exit 1; an unknown command also gets a did-you-mean suggestion when a command name is close (`claw chek` suggests `claw check`). Redirect stdout when saving an IR or Markdown listing.

Help is one surface with three spellings, all printing the same text to stdout with exit 0: `claw --help` (`-h`, `help`) for global help, and `claw <command> --help` (`-h`) or `claw help <command>` for one command. On a color terminal the help is colored in the Claw palette (cyan headings, green commands, yellow options, silver descriptions); through a pipe, with `NO_COLOR` set, or with `TERM` unset, empty, or `dumb` the exact same text prints with no escape bytes; Windows is always plain text (no Windows color is claimed, and Windows CLI behavior is not live-proven). Usage errors follow the same rule on stderr. `claw --version` prints the compiler version and exits 0; `-V` and `version` are aliases. `--help`/`--version` must be the only argument. The version number has one source of truth — `project(claw VERSION ...)` in the root `CMakeLists.txt` — and the output names the build variant, for example:

```text
claw (C@ compiler) 0.3.0 (development build; language surface v0.1-v0.3; LLVM backend)
```

A no-LLVM build prints the frontend-only variant instead of `LLVM backend`; it supports `check`/`fmt`/`doc`/`mir-check` and IR inspection, and rejects native `build`/`run` honestly (rebuild with the exact LLVM SDK 23.1.3). The number is a development version matching the documented v0.1–v0.3 language surface, not a tagged or stable release claim; see [implementation status](../compiler/STATUS.md). There is no implemented `test` or package-install command in this CLI. Mandatory commands: `build`, `build --release` (optimized; warnings are errors), `check`, `run`, `clean`, `fmt`, `doc`. Calling Claw without sufficient arguments, or with an unknown command, prints a named error plus usage to stderr and exits 1.

## Commands and stages

| Command | Work performed | Output |
| --- | --- | --- |
| `check` | Load input/import graph; parse; analyze types and entry rules; check ownership and borrows; lower every unit to MIR and enforce the MIR gate (the same definite findings `build` rejects, e.g. a borrow of a temporary stored in a `Maybe`) | Success summary on stdout; diagnostics on stderr |
| `validate` | Exactly the `check` stages, MIR gate included, plus a required valid entry point | Workspace graph summary on stdout; diagnostics on stderr |
| `hir` | Load and semantically analyze input, then render the entry module's analyzed representation | HIR text on stdout; **returns before ownership checking** |
| `mir` | Run ownership checks and lower to MIR | Ownership-aware IR on stdout |
| `lir` | Lower through MIR into backend-facing LIR | LIR on stdout |
| `mir-check` | Validate MIR invariants | Success summary on stdout; diagnostics on stderr |
| `llvm` | Lower through LIR and print LLVM IR (`--release`: exact merged whole-program module a release build links) | LLVM IR on stdout; writes nothing, does not link an executable |
| `build` | Validate entry, check ownership, lower through LIR, and build natively with the only backend, `llvm-direct-lld` (direct LLVM module construction, IR runtime, in-process LLD; no external `clang`, no backend-selection flag) | Native executable and its implicit `.cat.o` object (no `.ll` file), progress and success path on stderr; stdout empty |
| `run` | Build and run, with the same input rule as `build` (see Input forms below): a project folder, its `claw.toml`, or its root `main.cat` runs the project entry; a standalone `.cat` file builds and runs directly; with no input the current folder must be a project root. A folder without `claw.toml` is rejected with an init/single-file tutor, never searched for a lone `.cat` file. After the `Completed` summary it prints a green `Running <binary path>` line on stderr, then the program's own output |
| `init` | Create minimal `claw.toml` (name, version, edition, `entry = "main.cat"`; no `license` field is written — choosing a project license stays with the user, while a user-written `license` key is still accepted) + root `main.cat` in a folder; the folder name becomes the project name, TOML-escaped exactly (quotes, backslashes, spaces, unicode round-trip; a non-UTF-8 name is refused before anything is created). An existing regular `main.cat` is kept; an existing `claw.toml`, or a `main.cat` that is a symlink/folder, refuses the init and changes nothing. An explicitly named symlink folder is followed: the project is created in its real target folder, named after the path given; a dangling symlink (or a symlink loop) is refused by name with nothing created. On POSIX the folder is pinned as a directory file descriptor and both files are created exclusively (`O_CREAT|O_EXCL|O_NOFOLLOW`) inside it, so a symlink swapped in after preflight is never written through (proven on GNU/Linux; the non-POSIX path-based form, Windows included, is not live-proven) |
| `clean` | Remove build artifacts of one project folder (`claw clean [--cache \| --all] [path]`): default removes `target/debug/`, `target/release/`, and legacy `build/`; `--cache` removes only `target/build/cache/`; `--all` removes all of `target/` plus legacy `build/`. The path must be a project folder containing `claw.toml` — a regular file is never promoted to its parent folder, a symlink root is resolved and judged by its real target, and the filesystem root, the home folder, a folder containing it, or a folder without `claw.toml` is refused with nothing removed. An artifact path that is a symlink loses only the link; a symlinked `target/` or `target/build/` intermediate, or a non-folder at an artifact path, refuses the whole clean before anything is removed. Each removed path is printed with its real entry count. The home-folder refusal reads `HOME`/`USERPROFILE` from the caller's own environment (a convenience guard, not a security boundary against the caller: a spoofed value can only make clean refuse more), unioned on POSIX with the passwd home for the real uid so a bogus or unset `HOME` cannot switch the guard off. On POSIX the root and intermediate folders are pinned as directory file descriptors and artifacts are removed fd-relative without following symlinks, so a symlink swapped in after preflight cannot redirect the deletion outside the project (proven on GNU/Linux; the non-POSIX path-based form, Windows included, is not live-proven) |
| `fmt` | Idempotent formatter for `.cat` files/folders (`--check` reports only): 4-space indent, token spacing in one fixed style, builtin type names in lowercase surface form; authored line breaks and string/comment/f-string contents are preserved. Every file is parse-validated before anything is written — invalid source is a coded error, exits nonzero, and leaves all files unchanged. Folder traversal skips `target/`, `build/`, hidden folders/files, and symlinks found inside the tree; an explicitly named symlink folder is followed to its real target, and a file named explicitly is formatted as given, whatever its extension (a symlink file is followed, its target formatted, the link preserved); symlink handling is proven on POSIX (GNU/Linux), Windows symlink behavior is not live-proven yet |
| `doc` | Parse one regular `.cat` file only (a folder is refused with a tutor; workspace-wide documentation is not generated yet); render documented shared top-level declarations | Deterministic UTF-8 Markdown on stdout |

## Input forms

One input rule covers every project command (`check`, `validate`, `build`, `run`, `llvm`, and the `hir`/`mir`/`lir`/`mir-check` inspection forms):

| Input | Meaning |
| --- | --- |
| Project folder (contains `claw.toml`) | The project; entry is root `main.cat`; default output `target/debug/<name>` (`target/release/<name>` with `--release`) |
| The project's `claw.toml` file, or its root `main.cat` | The same project |
| A module `.cat` file inside a project (nearest `claw.toml` ancestor wins, so a nested project is its own root) | `check`, `llvm` without `--release`, and the inspection forms work on that module in project context; `build`, `run`, `validate`, and `llvm --release` reject it with a tutor to the project root, because `fn main` lives only in root `main.cat`. A `fn main` in such a module (including `src/main.cat`) is rejected by `check` too |
| A standalone source file (no `claw.toml` ancestor), `main.cat` included | A single-file program/library. Source files conventionally use `.cat`, but an explicitly named regular file is loaded as given whatever its extension (`claw build collide/foo.ll collide/foo` succeeds and leaves the source byte-identical, as ratified in integration batch 28); local imports are rejected with a `claw init` tutor (added module files need a project); default output `build/<stem>` beside the file. `check` does not require `fn main`; `validate`/`build`/`run` require it in that file |
| A folder without `claw.toml` — empty, holding one `.cat` file, holding `main.cat` plus modules, or a subfolder of a project | Rejected by every project command with a tutor naming the form that works (`claw init <folder>`, the single file itself, or the project root). It is never searched for an entry and never becomes its own package root, so output never lands in `src/target/` |
| A legacy manifest spelling (`claw.yaml`, `claw.yml`, `project.toml`, `project.yaml`, `project.yml`) | Rejected by name: the manifest is `claw.toml` only |

`fmt`, `doc`, `clean`, and `init` are file/project tools with their own forms: `fmt` formats an explicitly named file as given or traverses a folder recursively for `.cat` files; `doc` parses one `.cat` file (the one verb that stays `.cat`-only); `clean` accepts only the project root folder (a subfolder is refused with a tutor naming the root); `init` creates the project. `claw run` with no input means the current folder, which must be a project root; the other project commands require an explicit input.

A workspace's one `fn main` lives in root `main.cat`, declared as `entry = "main.cat"` in `claw.toml`; there is no `src/main.cat` entry layout. `claw.toml` values are single-line TOML strings (basic `"..."` with escapes, or literal `'...'`); invalid TOML — an unterminated or badly escaped string, text after the closing quote, a duplicate key, a non-UTF-8 file, or an `entry` other than `"main.cat"` — is rejected by `check`, `validate`, and `build` as `error[CAT0005]` with the reason and a tutor hint, and a workspace without root `main.cat` is `error[CAT0004]`.

Cat source is UTF-8 text, comments and strings included: an invalid UTF-8 byte anywhere in a `.cat` file (a comment included) is `error[CAT0002]` with a re-save-as-UTF-8 tutor, and `fmt` leaves such a file unchanged; a leading byte-order mark is rejected by name the same way.

Aliases are `emit-hir`, `emit-mir`, `emit-lir`, and `build-native`. They select the corresponding command above. `claw llvm` is the command that prints LLVM IR.

`check` does not require a `main` in a standalone library source or a module file inside a project. A project's root entry is validated even by `check` when the project itself is the input; `validate` and `build` always require an entry point. `main` must take no parameters and return `Unit` or `Int32`.

For a project entered through its root `main.cat`, MIR/LIR/LLVM output includes the loaded program graph; a module file inside a project and a standalone file render their narrower module context. These are internal inspection formats, not stable interchange APIs.

## Typical use

```bash
claw check ./hello.cat
claw validate ./my-app
claw build ./my-app ./out/my-app
claw build --release ./my-app ./out/my-app-release
claw hir ./hello.cat > ./hello.hir
claw mir ./hello.cat > ./hello.mir
claw lir ./hello.cat > ./hello.lir
claw llvm ./hello.cat > ./hello.ll
claw llvm --release ./hello.cat > ./hello-release.ll
claw doc ./library.cat > ./library-api.md
```

The examples assume you have created the referenced source files/workspace. Passing a workspace's `claw.toml` or its root `main.cat` loads the same project; a module file inside the workspace is checked in project context (see Input forms). Paths are resolved relative to the current working directory unless absolute; quote paths containing spaces. Windows also has an MSYS-style path fallback for drive paths.

## Build output and runtime

No artifact path may be one of the program's own files: the executable and its implicit `.cat.o` object are both refused, before anything is written, when they resolve to a loaded source module, the build input, or the project manifest (`claw build main.cat main.cat`, `./main.cat`, a symlinked directory, a symlink to a unit, or a hard link to a unit all count). An explicitly named output path is the user's instruction: it may replace the regular file it names whatever that file contains, and a symlink there is followed to its regular-file target, which is replaced with the link preserved (a dangling symlink creates its target, through a whole chain of symlinks to the final absent target, links preserved; a symlink loop or a chain ending at a non-regular file is refused whole; the `.cat.o` still lands beside the named output). Implicit destinations -- the `.cat.o` always, the executable when its path is the default, the default output's parent folders, and build-info/auxiliary paths -- are never followed through a symlink and replace only a proven prior Claw artifact: the `.claw.artifact` marker section every emitted object carries (kept in the linked executable), or, for pre-marker artifacts, a bounds-checked ELF with a genuine artifact's structure: in a `.symtab` section, a local FILE symbol named `claw`/`claw.runtime.ir` and a sized global FUNC `main` inside allocatable executable `.text` code, plus runtime evidence a foreign ELF does not carry by accident -- a `claw.runtime.*` symbol (the object always names the stack-guard install; a debug executable defines the runtime), or, for a release executable whose runtime internalized away, an LLD `.comment`, an entry point that is the defined `_start`, a PT_INTERP segment, and an executable PT_LOAD covering the entry. A forged ELF header alone is not proof: a user file starting with an ET_REL/ET_EXEC/ET_DYN header at an implicit path is refused with a tutor and left byte-identical -- move or remove that file, or choose a different output path. Build-info files (`build.json`, `compiler-version`, `dependency-info`) carry the same `claw-artifact-v1` marker in their exact emitted format, and only that marked format (or its exact pre-marker form as the complete trio a structured build writes together: `entry` always `"main.cat"`, one exact `x.y.z` version line, sorted dependency lines) counts as prior build-info -- a merely similar user file there is refused byte-identical. This guard is protection against accidental clobbering, not a signature: a file deliberately forged into the exact marked format, or a whole forged legacy build-info trio, is out of scope; a minimal forged legacy symtab, and a foreign ELF with its FILE symbol patched to `claw` but no runtime/LLD structure, are refused, as is one lone legacy-shaped build-info file without its exact-form siblings. The symlink behavior in this paragraph -- explicit output links followed to their target, dangling chains creating the final target, implicit paths never followed -- is proven on POSIX (GNU/Linux); Windows symlink output behavior is not live-proven yet and no Windows claim is made for it. A non-regular destination is refused in all cases. Without an output argument, a standalone file writes `build/<name>` beside the file, while a `claw.toml` project writes `target/debug/<name>` under the project root (`target/release/<name>` with `--release`), in both cases with the target OS executable suffix (`.exe` on Windows, no extension on Linux/macOS). For a project `<name>` is the manifest project name; for a standalone file it is the file stem; unsupported filename characters are sanitized. An explicit output path is used exactly as given, with no suffix appended.

A build writes the executable and its implicit `.cat.o` object only. No `.ll` file is written and no verified-IR text is materialized, on success or on link failure; a failed link leaves the prior executable byte-identical and tutors `claw llvm [--release] <input> > output.ll` for on-demand IR. A rejection for an unsupported program writes neither artifact and does not create the output directory. Output parent directories are created as needed once emission begins. Artifacts are published through unique staging files (created exclusively under random names inside the pinned output folder, so staging can never name a source or user file) and an atomic validate-and-exchange publish that re-judges the old destination at replacement time by identity as well as content: only the exact file judged at preflight may be replaced, so a symlink, a fake artifact, a different regular file swapped onto an explicit output, a marked copy swapped onto an implicit path, or a file planted where the destination was absent is refused with every file byte-identical and no half-written artifact; hardlinks are broken rather than mutated, and a prior executable's permission bits are preserved (owner-execute added if absent, never widened to group/other). Object and runtime emission write through the held staging descriptor, never by path; LLD, which publishes by renaming over its `-o` path, links into a private temporary directory and its bytes are copied descriptor-to-descriptor into staging, with link inputs read through held descriptors, so a staging or `.cat.o` name swapped mid-build cannot redirect a write or substitute the object being linked. The same identity rule covers `fmt` (the exact file that was read), build-info files, and `clean` (the exact entry judged in preflight). This is accidental-clobber and swap protection, not a signature: a process running as the same user can write those files directly, and the final identity check and unlink/rename are adjacent calls, not one atomic syscall. Giving `--release` more than once is an error, never silent last-wins.

Native backend: there is exactly one, `llvm-direct-lld`, and no flag selects it -- a one-choice flag would be a second way to say the same thing, so any such option is a generic unknown-option error tutoring `claw build [--release] <input> [output]`. LIR is constructed directly into an LLVM module, the runtime is emitted by Claw itself as LLVM IR, and LLD links in-process. No external `clang` or linker is invoked. It supports a defined subset of the language today; a program outside that subset (for example an unsupported construct) is rejected before any artifact is overwritten, with a diagnostic naming what is unsupported. The final `Arena[T]`/`Pool[T, N]` surface (PRD sections 21-22) is part of that subset. There is no silent fallback. `claw llvm` prints the direct builder's verified program IR (a library module without `fn main` prints its admitted functions with no entry wrapper); `claw llvm --release` prints the exact merged whole-program module a release build links (runtime merged in, internalized outside the preserve list, globaldce + O2) under the same admission as `claw build --release`, so an entry point is required there. The frontend-only variant rejects `claw llvm` honestly.

Before generating code, the backend verifies declared shape/choice layouts against the natural layout, CFG initialization/ownership state (double drop, use-after-drop, uninitialized use), mutability/address rules for stores, and finite size/depth caps on types; malformed LIR is rejected with a named diagnostic instead of reaching code generation. The foreign boundary is a `foreign c` signature declared in code with Int32/Int64/UInt32/UInt64/USize/Float32/Float64 scalar parameters and a scalar or Unit return, called inside `raw { }` behind a safe wrapper; symbols resolve against the default libc plus any validated bare names in `[link] libraries = [...]` (libm included), a borrowed `raw CStr` parameter from `as_c_str()` -> `Result[raw CStr, CStrError]` is confined to the foreign argument in `raw { }` (interior NUL / unterminated view are named `Fail` values, no allocation or copy), a `raw CStr` return/callback/variadic is rejected by name `CAT0115`, and `claw.toml` holds configuration and link libraries only — never signatures. Span index/store/scan are supported, and `Array.span()` constructs a `Span[Int32]`/`Span[UInt8]` from a borrowed fixed array, executed through `main` on the only backend; returning a Span of a local array is rejected and there is no implicit Array-to-Span coercion.

A compiler built as the explicit no-LLVM variant (`-DCLAW_WITHOUT_LLVM=ON`, see [Building](BUILDING.md)) is frontend-only: `check`, `fmt`, `doc`, `mir-check`, and IR inspection work, while native `build`/`run` and `claw llvm` are rejected honestly with a diagnostic naming the rebuild with the exact LLVM SDK 23.1.3. It never falls back silently.

The only backend currently targets GNU/Linux x86_64 only, the only proven target. Windows has no native backend until a product Windows backend exists, and Windows CI stays parked disabled; no cross-compilation is exposed.

CMake's `Debug`/`Release` controls how Claw itself is built. Independently, plain `claw build` selects the native debug/unoptimized optimization profile and `claw build --release` selects optimized code. `--release` belongs to `build`, `run`, and `llvm`; it may appear before or after the input/output arguments. These are optimization profiles: PRD debug overflow checks, complete debug metadata, and other unaccepted language-level profile behavior are not implied. No general user-selectable linker flags are exposed.

## Compact build progress

`build` writes progress, warnings, errors, and its final summary to stderr; stdout remains empty. The six stages are Resolving (input/package/module loading), Checking (semantics/types and entry validation), Checking ownership (ownership/borrow checking), Preparing (MIR/LIR), Generating code (LLVM code generation), and Linking (in-process LLD).

```text
[///:::::::::::::::::] 1/6 Checking hello::main
```

The exact counter depends on loaded modules: one resolving task, one semantic task and one ownership task per loaded unit, then three native tasks. The initial `0/6` is the single-unit baseline; the total is updated after graph resolution. It counts completed compiler tasks, not estimated time. A TTY reuses one compact line and prints diagnostics on separate lines before continuing safe work. Redirected stderr has no animation, no carriage returns, and no ANSI. The bar is cyan, the counter/module dim, and stage names bold on supported POSIX terminals. `NO_COLOR` or `TERM` unset, empty, or `dumb` disables the animated line entirely (no escape bytes, including no clear-line sequence); the plain `Completed` summary still prints. Windows always uses plain text.

A successful debug build ends with:

```text
Completed `[debug + unoptimized]` build in 0.123s
     Output /absolute/path/to/build/hello
```

`--release` prints ``Completed `release` build in ...`` instead. Time is measured with a monotonic clock and the output path is the actual absolute artifact path.

`claw run` shows the same build progress and `Completed` summary, then a green `Running` line naming the target binary, then the program's own output below it:

```text
Completed `[debug + unoptimized]` build in 0.123s
     Running target/debug/my_project
Hello, Cat!
```

The `Running` path is relative to the working directory when the binary lives under it (a project run from its root shows `target/debug/<name>`, a single file shows `build/<name>`, plus `.exe` on Windows), and absolute otherwise. Status lines go to stderr and program output stays on stdout, so redirecting stdout captures only the program. Non-interactive stderr has no animation and no ANSI; on a color terminal the `Completed` summary and the `Running` label are green. `NO_COLOR` or `TERM` unset, empty, or `dumb` disables color and animation, as for build progress; Windows is always plain.

The built program is executed directly, never through a shell: the binary path is one literal path, so spaces, quotes, or shell metacharacters (`;`, `$(...)`, backticks) in a folder name run the program instead of being interpreted. `claw run` forwards the program's exit status exactly (a program returning 42 makes `claw run` exit 42); if the program is killed by a signal, `claw run` dies by the same signal. The program inherits claw's stdin, stdout, and stderr.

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

Compiler diagnostics carry a stage, source path/span, and message; warnings are non-fatal while iterating. Dead code is `warning[CAT0301]` in `check` and debug builds (amber on a color terminal): unreachable statements after `return`/`stop`/`skip` or after an `if`/`else`/`pick` whose every branch leaves the block, the dead branch of `if true`/`if false`, a `loop false` body, local `val`/`var` bindings that are never read, parameters (except the `self` receiver), closure parameters, and pattern/scan/try bindings that are never read, private functions unreachable from `main`, `share` functions, methods, or static initializers, unused imports and private declarations, and never-read fields and never-used variants of reachable private shapes/choices (constructing, `pick`-handling, and `is`-testing a variant are all uses). Writing through a `ref mut` carrier counts as using it, so a slot written through `get_mut`/`try_get_mut` is not unused. `share`, `main`, body-less foreign/contract declarations, and the `_` binding are exempt; an intentionally unused parameter or binding is renamed to exactly `_` (underscore-prefixed names such as `_other` are not legal Cat), and duplicate or covered `pick` branches remain semantic errors in every profile. In a `--release` build source warnings are errors: dead code prints as `error[CAT0301]` with an `error[CAT0008]` summary stating it must be fixed before release, and no executable is produced. The same promotion covers every other source warning — per-unit semantic warnings (`CAT0106` non-final expression value ignored, `CAT0118` deprecated call, including an imported `@deprecated` `share fn`), documentation warnings (`CAT0007`), and a `share` declaration in root `main.cat` that has no effect — each printed once, after any stage error, with the `CAT0008` summary last. Successful commands return `0`. Invalid usage, unresolved input, compilation rejection, and caught native-build failures return `1`. Admission and link failures are reported as Claw diagnostics with the same failure status.

A `doc` parse success or an `hir` result is not equivalent to `check` success. Likewise, `check` success is not native backend certification. To demonstrate end-to-end support, include LLVM/native tests and execution evidence as described in [Testing](../compiler/TESTING.md).
