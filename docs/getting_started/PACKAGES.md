# Packages, Paw, and the `.claw` / `.paw` layout

Ratified 2026-12-31. Paw is the separate package manager tool;
Claw is the compiler. One question decides where everything
lives: *who writes it?*

- Written by the **compiler** → `~/.claw/`. Claw never writes
  `~/.paw/`.
- Written by the **package manager** → `~/.paw/`. Paw never
  writes `~/.claw/`.
- Owned by the **project** → the project folder (`claw.toml`,
  `paw.lock`, `target/`), never either home.

There is one manifest, `claw.toml`; there is no `paw.toml`.
Paw edits `claw.toml` and writes `paw.lock`. **`claw build`
never touches the network**: it reads `paw.lock` and the Paw
package cache (read-only). A missing package is an error
tutoring `paw fetch`, never a silent download. Folders are
lazy: neither home is created by a build, and subfolders are
born with their first real file, never reserved as decoration.

One location rule on every OS (Linux/macOS `~/.claw` and
`~/.paw`; Windows `%USERPROFILE%\.claw` and
`%USERPROFILE%\.paw`), overridable with the `CLAW_HOME` and
`PAW_HOME` environment variables. Uninstall is deleting the
two folders plus their `PATH` entries.

## `~/.claw` — everything Claw

```text
~/.claw/
  bin/claw[.exe]            shim on PATH (installer)
  toolchains/
    <version>-<triple>/
      bin/claw[.exe]        the real compiler of that version
      stdlib/               the standard library, part of the
                            compiler, versioned with it
      lib/                  compiler companion artifacts
  config.toml               user config (default-toolchain, ...)
  cache/  logs/  tmp/       lazy, compiler-owned
```

The stdlib is part of the compiler: it lives inside its
toolchain folder, so compiler and stdlib versions never drift.
There is no shared `~/.claw/stdlib`.

The stdlib is also the first official package (ratified
2027-01-01), in the Rust sense: `stdlib/` is a library
package named `std` with its own `claw.toml`
(`entry = "lib.cat"`) and a root `lib.cat` gate that
re-exports the public modules (`std.string`, `std.fs`,
`std.process`, `std.io`, `std.path`). The compiler loads
it through exactly the package/`lib.cat`/`share import`
path an external library uses — there is no special
stdlib loader. A module file under `stdlib/std/` that
`lib.cat` does not re-export is internal to the package
and cannot be imported from outside, however its items
are `share`d for use inside the package; adding a public
stdlib module means adding the file plus one
`share import` line in `lib.cat`. Stdlib contributors
work under the same contract as any library author
(`claw check stdlib/`, `claw doc stdlib/`). The only
differences from an external package are location (the
toolchain folder above) and the reserved name: no
dependency may be named `std` (nor `core`/`sys`/`work`),
so nothing can shadow it, and a project folder named
`std/` does not either. `import std` alone binds the
gate, like `import mylib`. The `core` root stays
reserved with no shipped modules yet; external `core.*`
imports are rejected by name until that layer lands and
is re-exported through the same gate.

Stdlib resolution order, most specific first:

1. `CLAW_STDLIB_DIR` — explicit override (packaging, tests).
   When set it is the only root searched, so a wrong override
   fails by name instead of falling back silently.
2. Beside the executable — `stdlib/` next to `claw` or one
   level above it. This is the portable tarball form (extract
   anywhere, it just works), a dev build inside the repo, and
   the installed toolchain form (`toolchains/<v>/bin/claw`
   finds `toolchains/<v>/stdlib`).
3. The selected toolchain under `CLAW_HOME`:
   `toolchains/$CLAW_TOOLCHAIN/stdlib` when `CLAW_TOOLCHAIN`
   names one, else the `default-toolchain` key of
   `$CLAW_HOME/config.toml`, else the only installed toolchain
   that ships a stdlib. Several toolchains with no selection
   resolve to none — guessing a version would drift the
   stdlib from the compiler.

The project tree is never searched: a project folder named
`std/` does not shadow the bundled library. A missing stdlib
module is a diagnostic naming every searched root.

### Installing into `~/.claw`

`compiler/claw_scripts/packaging/install_claw.py` is the
first-stage installer (GNU/Linux x86_64 proven; the layout
rule is the same on every OS, and the Windows form --
`bin/claw.exe` in the toolchain, a `bin/claw.cmd` shim with
the same selection rule -- is laptop-proven, not CI).
It installs from a build, an extracted tarball folder, or
the tarball itself:

```bash
python3 compiler/claw_scripts/packaging/install_claw.py \
    install --claw-binary build/claw
python3 compiler/claw_scripts/packaging/install_claw.py \
    install --tarball claw-v0.4.0-x86_64-unknown-linux-gnu.tar.gz
python3 compiler/claw_scripts/packaging/install_claw.py list
python3 compiler/claw_scripts/packaging/install_claw.py \
    set-default --toolchain 0.4.0-x86_64-unknown-linux-gnu
python3 compiler/claw_scripts/packaging/install_claw.py \
    uninstall --toolchain 0.4.0-x86_64-unknown-linux-gnu
```

The toolchain lands in `toolchains/<version>-<triple>/`
(`bin/claw`, `stdlib/`, and `lib/` only when the source
ships it), with an installer manifest recording every
file's SHA-256. Versions sit side by side without symlinks;
`bin/claw` is a small shim script that execs the selected
toolchain (`CLAW_TOOLCHAIN`, else `default-toolchain` in
`config.toml`, else the only installed toolchain — several
with no selection is an error, never a guess). On Windows
the shim is `bin/claw.cmd` and the toolchain binary is
`bin/claw.exe`; the selection rule is identical. Reinstalling
the same version with identical content is a no-op; the
same version with different content is refused by name.
No `cache/`, `logs/`, `tmp/` or empty `lib/` is created as
decoration. The installer never edits shell startup files:
it prints the one `PATH` line to add. Uninstall removes
only what the installer owns (the toolchain carrying its
manifest, its shim, its `default-toolchain` line, falling
back to a remaining toolchain) and leaves foreign files in
the home untouched. The portable tarball form stays valid
without installing.

## `~/.paw` — everything Paw

```text
~/.paw/
  bin/paw[.exe]             the package manager on PATH
                            (installer staged on every OS;
                            the paw binary itself is built
                            beside claw)
  config.toml               registry/proxy preferences (Paw)
  cache/packages/
    <name>-<version>-<sha256>/
      claw.toml             immutable, checksum-named source
      lib.cat               package; read-only after fetch
      ...
  tmp/                      fetch scratch, removed after use
  cache/index/  cache/git/  lazy, Paw-owned (staged)
  audit/                    lazy, Paw-owned (staged)
```

Cache packages are immutable and checksum-named: changed
contents mean a different checksum and a different folder,
never a silent mutation. Two projects share one cached copy.

## Dependencies in `claw.toml`

Exactly one source per dependency:

```toml
[dependencies]
mylib = { path = "../mylib" }   # local library package
other = "0.2.0"                 # registry version (staged)
third = { git = "https://example.invalid/third.git", tag = "v0.3.0" }
fourth = { git = "https://example.invalid/fourth.git", rev = "0123456789abcdef0123456789abcdef01234567" }
```

A manifest is portable text: the Windows spelling of a
path dependency (`path = "..\mylib"`) or of a local git
source (`git = "D:\repos\mylib"`) names the same folder
as the POSIX spelling, so both canonicalize to `/` when
the manifest is read — the form `paw.lock` records and
every OS resolves. A backslash is never a filename
character in a package path, so nothing else can be meant.
On Windows, `claw` and `paw` read their arguments and the
`CLAW_HOME`/`PAW_HOME`/`USERPROFILE` environment in wide
UTF-8 form, so a package, cache, or profile folder outside
the ANSI codepage is named exactly; `paw fetch` runs the
system `git.exe` found on `PATH` (argv only, never a shell,
credentials never prompted for).

A git dependency is pinned exactly: one of `tag` or a full
40-hex `rev`, never a `branch` (a branch moves; both Paw and
Claw reject it by name, tutoring the pinned forms) and never
combined with a second source. The version of a git pin is
whatever the pinned revision's `claw.toml` declares;
`paw.lock` records it. Git URLs use `https`, `http`, `git`,
`ssh` or `file` (plus scp-like `user@host:path` and plain
local paths); the `ext::` transport, which runs a command,
is never accepted.

A library package declares `entry = "lib.cat"`; its root
`lib.cat` is the public API gate (only `share` declarations
and `share import` re-exports are consumer-visible). One name
has one version in a graph. Packages have no build scripts
and no prebuilt binaries. A path dependency may assert the
expected version, `leaf = { path = "../leaf", version =
"0.1.0" }`; every importer's assertion is checked whenever
the package is reached, so a diamond graph cannot smuggle a
wrong assertion past whichever importer loaded it first.
`claw doc <library>` documents the gate, rendering
re-exported items with the `///` from their origin module.

A package's identity is its `project.name`, never its folder
name (ratified 2027-01-01). Two folders with the same
basename at different paths -- `x/lib` declaring
`name = "alpha"` and `y/lib` declaring `name = "beta"` --
are two packages and may both be dependencies of one graph.
The converse is an error: two packages with the same
`project.name` at different roots in one declared graph --
transitively, and whether or not any source imports them
yet -- are rejected naming both paths, in `claw` and in
`paw fetch` alike. The same rule covers a dependency
claiming the root project's name, one folder declared under
two names, a package depending on itself, and a dependency
cycle; each diagnostic names the folders involved and tutors
renaming one package (its `project.name` and every
declaration of it) or aligning the declarations to one
package. Identity is checked over the declared graph before
source loads; an unimported path dependency's entry form,
`lib.cat` gate, `[link]` libraries and sources are still
validated and loaded only when an import reaches it.

Module paths inside one package are unique the same way.
One module path means one file: `math.cat` and a `math/`
folder holding module files both claim module path `math`
and are rejected naming both paths (a folder of plain
assets claims no module path), a library package's
`lib.cat` gate already is the module named by
`project.name` so a same-named internal module collides
with it, and a project `std/string.cat` loaded beside the
bundled `std.string` collides with the bundled module.
Each module path segment is a plain lowercase identifier
naming one file or folder, so `a.b.cat` is rejected tutoring
`a/b.cat` for module `a.b`. One file also loads under one
module path only: reaching the same file through a
symlinked or hard-linked alias under a second module path
is rejected naming both paths, instead of splitting its
types into two identical-looking identities.

A version dependency declares an exact `MAJOR.MINOR.PATCH`
version today; version ranges are resolved by Paw into the
exact version `paw.lock` pins, and Claw only reads the pinned
result. Every declared locked dependency (registry or git
form) — imported or not — is validated against `paw.lock`
and the cache before source loads, so it cannot silently
drift: a registry declaration must match the locked version
and a `registry` lock source (never a git pin that happens
to carry the same version -- the declaration and the lock
must name the same source), a git declaration must match
the locked source URL (and the
pinned revision, when `rev`-pinned; a tag declaration accepts
the revision Paw resolved at fetch time, and a moved tag is
only visible to the next `paw fetch`).

## `paw fetch`

`paw fetch [folder]` (default: the current folder) is Paw's
first implemented command. It reads the project's
`claw.toml`, fetches every git dependency — transitively,
including git dependencies declared by fetched packages and
by local path dependencies (walked read-only, so their git
dependencies are locked too; path packages themselves are
never copied or locked) — installs each package into the
cache, and writes a deterministic `paw.lock`. A registry
(version-only) dependency is rejected by name: the registry
does not exist yet, and Paw never pretends otherwise. On any
failure `paw.lock` is left untouched.

Fetching one package, in order:

1. Clone with the system `git` (argv only, never a shell;
   credentials are never prompted for) and check out the
   pinned tag's commit or the pinned revision as exact
   committed blobs: `.gitattributes` transforms (ident,
   text/eol, filter) and user git config (`core.autocrlf`)
   never rewrite source between repository and cache, so
   one pin checksums identically on every machine.
2. Verify it is the library package it claims to be:
   `claw.toml` present, `project.name` matching the
   dependency name, `entry = "lib.cat"` with a root
   `lib.cat`, and an exact `MAJOR.MINOR.PATCH` version.
3. Enforce the extraction rules: plain source files only —
   symlinks, non-regular files, prebuilt binaries
   (`.o`/`.obj`/`.so`/`.a`/`.lib`/`.dll`/`.dylib`/`.exe`),
   and `.gitmodules` (submodules are staged) are rejected by
   name; at most 10000 files, 64 MiB per file, 256 MiB total.
4. Compute the canonical tree checksum: SHA-256 over every
   regular file except the top-level `.git`, in byte-sorted
   relative-path order (POSIX `/` separators), each file
   framed as `path NUL decimal-size NUL contents NUL`. The
   framing makes path/content boundaries unambiguous. File
   modes are not part of the checksum.
5. Install atomically (staged copy verified against the
   checksum, made read-only, renamed) into
   `cache/packages/<name>-<version>-<sha256>/`. Re-fetching
   is idempotent: an existing cache folder must still hash
   to the checksum its name pins, or the fetch fails naming
   the tampered cache (a planted `.git`, an empty folder, a
   symlinked cache root, and a stray file on the cache name
   are all named tampering). A name+version already locked
   with a different checksum — a tag moved under a published
   version — is likewise a named conflict, never a silent
   rewrite; bump the package version, or delete `paw.lock`
   and fetch again to re-pin explicitly. An existing
   `paw.lock` is parsed with the same strict format rules
   Claw enforces before anything is fetched: a malformed
   lock (a deleted `sha256` line, a duplicate entry) is a
   named error, never half-read, because its checksums are
   what make the moved-tag conflict visible. The staged
   lock file is created exclusively beside `paw.lock`, so a
   pre-planted `paw.lock.tmp` symlink in a cloned project
   is never written through.

One name has one version in a graph, in every source form
and walk order: the same dependency pinned two different
ways, declared both as path and git, resolved to two
different path packages, named as the root project, or in a
dependency cycle (git or path) is a named error. A path
dependency must be a library package and its version
assertion is checked on every declaration. A fetched
package may declare only git dependencies (a path dependency
cannot resolve inside the immutable cache; a registry
dependency waits for the registry) — both are rejected by
name with the chain that declared them. Manifest identity
Claw enforces at build time (edition, entry form, `[link]
libraries` bare names, UTF-8) is validated at fetch time, so
a package Claw would refuse is never cached or locked.

## `paw.lock` (format version 1)

Written by Paw, committed with the project, read-only for
Claw. Deterministic: entries sorted by name, each with the
exact version, source, SHA-256 checksum, and its locked
dependencies. Claw rejects an unsorted, incomplete, or
newer-format lockfile by name, tutoring `paw fetch` to
regenerate it.

```toml
# paw.lock -- generated by Paw; do not edit.
version = 1

[[package]]
name = "mylib"
version = "0.1.0"
source = "registry"
sha256 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
dependencies = ["other 0.2.0"]

[[package]]
name = "other"
version = "0.2.0"
source = "git+https://example.invalid/other.git#0123456789abcdef0123456789abcdef01234567"
sha256 = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"
dependencies = []
```

Sources are `registry` or `git+<url>#<40-hex revision>`. The
locked graph must be closed: every locked dependency names
another locked package at that exact version, and a cached
package's own declared version dependencies must match its
locked edges exactly.

Claw verifies identity and content offline for the whole
locked graph, imported or not: the lock entry matches the
manifest declaration in source and version (exact version
and a
`registry` source for the registry form -- a git pin with
the same version is a named source mismatch, at the root,
unused, or as a cached package's edge; git URL, and the
pinned revision when rev-pinned, for the git form -- a tag
declaration accepts the revision Paw resolved at fetch
time), the cache folder name carries the locked
name/version/checksum, and the cached `claw.toml` agrees
(name, version, `entry = "lib.cat"`, root `lib.cat` present,
declared dependencies exactly the locked edges, each edge's
locked source matching its declared form). A cache package
may not declare a path dependency or contain links, a
top-level `.git`, `.gitmodules`, or prebuilt binaries:
nothing inside the immutable, checksum-named folder may
reach outside it or ride along unhashed. A cyclic locked
graph is an invalid lockfile, and a `paw.lock` beside the
manifest is validated as a whole graph even when the root
declares no locked dependency itself -- a malformed or
half-cached lock is never silently ignored (`paw fetch`
rewrites it; an empty graph locks zero packages).
`PAW_HOME`/`CLAW_HOME` may be relative (resolved against
the working directory, and diagnostics name the absolute
path searched) or start with `~/`.
Content is verified too, not only identity: before any
cached source loads, Claw re-hashes every locked cache
package's whole tree under the canonical tree checksum
above and compares it with the SHA-256 `paw.lock` pins,
once per package per load. A checksum-named folder alone
does not prove its bytes still are that checksum -- a
same-size edit inside the cache would otherwise build and
run silently. An edited, added or deleted cache file, an
empty folder (which the file checksum cannot see), a file
over Paw's fetch bounds (10000 files, 64 MiB per file,
256 MiB total), or a lock checksum the contents do not
hash to is a named offline diagnostic tutoring `paw fetch`
(delete that cache folder and fetch again; a wrong lock is
restored from version control or re-pinned explicitly).
Claw never repairs the cache, downloads, or falls back to
the tampered bytes, and a local path dependency is never
re-hashed against `paw.lock`: editing one is your own
source changing, not cache tampering. The re-hash is
linear in locked cache bytes (measured on the proven
target: a 2-package graph is noise, 25 packages / 3.9 MiB
adds about 30 ms to `claw check`, 50 packages / 97.7 MiB
adds about 0.51 s, roughly 190 MiB/s for the shared scalar
SHA-256). There is deliberately no metadata verification
cache: skipping the hash on matching size/mtime would
re-open exactly the same-size edit this check exists to
catch, since both are restorable by whoever edited the
cache. `paw.lock` enters the build fingerprint, so a lock
change invalidates cached builds like a manifest change.

## Staged, not yet implemented

The registry (so a version-only dependency cannot be fetched
yet and is rejected by name), `paw add`/`update`/audit,
credentials for private repositories beyond the system git
configuration, submodules, the `bin/paw` installer form,
rename/alias dependencies, version ranges, and multi-version
graphs. Windows package/Paw behavior is laptop-proven, not
CI-proven (GNU/Linux x86_64 is the fully proven target).
A locked dependency whose `paw.lock` entry or cache package
is missing fails offline, tutoring `paw fetch` honestly
instead of binding an opaque placeholder.
