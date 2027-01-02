# Windows package/Paw: path+git dependencies, homes, installer

2 Jan 2027. The Windows product backend and stdlib slices
gain the package surface: path and pinned git dependencies,
`paw.lock` plus the immutable cache, the `.claw` installer
form, and exact UTF-8 naming for package, cache, and profile
folders. Windows CI stays parked disabled; this is
real-laptop evidence (VS 2022 Community, MSVC 14.44, Windows
SDK 10.0.26100, LLVM 23.1.3 `x86_64-pc-windows-msvc`, system
git 2.55.0.windows.5), not a CI claim, and GNU/Linux x86_64
remains the fully proven target. The registry and
`paw add`/`update`/`publish` do not exist and stay rejected
by name; Paw was not expanded.

## One manifest, both separator spellings

A manifest is portable text: `path = "..\\mylib"` and a
local git source spelled `git = "D:\\repos\\mylib"` name the
same folders as the POSIX spellings, so claw's config reader
and Paw's manifest reader both canonicalize `\` to `/` when
the manifest is read — the form `paw.lock` records and every
OS resolves. A backslash is never a filename character in a
package path (Paw's extraction rule), so nothing else can be
meant. The paw-fetch suite pins both spellings on Linux too:
the lock records the canonical POSIX source and the consumer
runs exact offline.

## Exact UTF-8 names on Windows

The narrow CRT surface decodes through the ANSI codepage, so
a package, cache, or profile folder outside that codepage
arrived mangled. Three layers now name it exactly:

- `claw.exe` and `paw.exe` read their arguments from the
  wide command line, converted strictly to UTF-8 (an
  unpaired surrogate is a named error, never a lossy name),
  and standard streams are binary so printed paths are exact
  bytes.
- `CLAW_HOME`, `PAW_HOME`, `USERPROFILE`, `HOME`, and
  `CLAW_STDLIB_DIR` are read from the wide environment in
  both tools, so claw and Paw name one home; the defaults
  are `%USERPROFILE%\.claw` and `%USERPROFILE%\.paw`.
  Package identity keys, cache paths, and the canonical
  checksum spelling are UTF-8 text (`u8string`/
  `generic_u8string`), never the ANSI form, so two roots
  differing only outside the codepage cannot share one key
  and one package cannot hash two ways.
- Both tools embed a process manifest with the UTF-8 active
  code page and `longPathAware`, so the remaining narrow
  surface decodes UTF-8 and a deep cache path is not cut at
  `MAX_PATH` (Windows 10 1903+; older Windows keeps the ANSI
  behavior there, while the wide entry points stay exact).

`claw clean`'s protected-home guard reads the same wide
environment, so a non-ASCII profile stays protected instead
of silently switching the guard off.

## `paw fetch` runs the system git on Windows

Git fetching was a named staged error on Windows; it now
runs the system `git.exe` found on `PATH` — absolute `PATH`
entries only, never the current folder, where a cloned
project could plant a `git.exe` Paw would run. The child is
argv-only, never a shell: arguments are quoted by the
`CommandLineToArgvW` rule, stdout/stderr are captured
through pipes drained concurrently, stdin is `NUL`, and
`GIT_TERMINAL_PROMPT=0` is forced in a sorted wide
environment block (`CREATE_UNICODE_ENVIRONMENT`), so
credentials are never prompted for. A missing git is the
same named error as on Linux, and `paw.lock` is left
untouched. The staged `paw.lock` write uses `CREATE_NEW`,
the `O_EXCL` form, so a pre-planted staged name fails the
create instead of being truncated through. Everything above
the runner — pin rules, extraction bounds, canonical
checksum, atomic read-only cache install, deterministic
lock — is the one shared implementation.

## The `.claw` installer writes the Windows form

For a windows triple the installer lays down
`toolchains/<version>-<triple>/bin/claw.exe` and a
`bin/claw.cmd` shim (CRLF) with the same selection rule as
the POSIX shim: `CLAW_TOOLCHAIN`, else `default-toolchain`
in `config.toml`, else the only installed toolchain; several
with no selection is an error, never a guess, and an invalid
toolchain name is refused. A source folder may spell the
binary `claw`, `claw.exe`, `bin/claw`, or `bin/claw.exe`.
Uninstall removes whichever shim form is present, and the
default home is `%USERPROFILE%\.claw`. The `bin/paw`
installer form stays staged on every OS; the paw binary
itself builds beside claw.

## Evidence

One fixture on the laptop: an application depending on a
path library spelled with backslashes and a git library
(local repository, backslash source spelling, tag `v0.1.0`,
a non-ASCII file inside the package), with `PAW_HOME` under
a non-ASCII folder containing a space. `paw fetch` caches
the git package and writes `paw.lock` recording the
canonical `git+D:/...#<revision>` source; a second fetch is
idempotent (lock renamed over the existing lock). The built
program's stdout is byte-identical to the Linux form
(SHA-256 `f544b8a2...`, `42` plus a non-ASCII line). The
second build is offline in fact, not just in name: the git
repository is renamed away and git is removed from `PATH`,
and the build still succeeds from lock+cache with identical
output; `paw fetch` without git then fails by name with
`paw.lock` byte-unchanged. Editing one byte of the cached
library (42 would print 99) is rejected by name — cached
contents hash, locked hash, and the `paw fetch` remedy —
and deleting the cache folder plus `paw fetch` restores it
exact. The same application under a non-ASCII project folder
fetches, builds, and runs exact. With `PAW_HOME`/`CLAW_HOME`/
`HOME` unset and `USERPROFILE` pointed inside the fixture,
fetch fills `profile\.paw\cache\packages` and the build
resolves from it. The installer installs the windows form,
the `claw.cmd` shim builds with `CLAW_HOME` set and with the
home derived from the shim's own path, the default-home form
installs under `%USERPROFILE%\.claw` and its shim answers
`--version`, and uninstall removes toolchain and shim,
leaving no home behind. `paw add`/`update`/`publish` are
unknown commands rejected by name.

Linux gate: the product build (clang 18.1.3, LLVM SDK
23.1.3) plus the package suites — `paw-fetch`,
`claw-installer`, and `package-path-dependency` — including
the new backslash-spelling and windows-form-layout cases.

## Honest limits

- Windows CI is not enabled by this slice. The package test
  runners still assume Linux in places (POSIX fixture
  spellings, symlink cases); enabling CI is a
  runner-portability slice of its own, after this laptop
  evidence. The windows-form installer layout is pinned on
  Linux, but executing `claw.cmd` is laptop evidence only.
- The UTF-8 active code page needs Windows 10 1903+; on
  older Windows the wide argv/environment/git paths stay
  exact, but narrow-surface diagnostics may still decode
  through the ANSI codepage.
- Cache files are installed read-only where the OS form
  allows; the tamper boundary is the re-hash, not the
  permission bit, on both targets.
- Private-repository credentials beyond the system git
  configuration, submodules, the registry, and
  `paw add`/`update`/audit remain staged, as on Linux.
