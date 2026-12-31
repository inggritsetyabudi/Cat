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
  bin/claw[.exe]            shim on PATH (installer, staged)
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

## `~/.paw` — everything Paw

```text
~/.paw/
  bin/paw[.exe]             the package manager on PATH (staged)
  config.toml               registry/proxy preferences (Paw)
  cache/packages/
    <name>-<version>-<sha256>/
      claw.toml             immutable, checksum-named source
      lib.cat               package; read-only after fetch
      ...
  cache/index/  cache/git/  lazy, Paw-owned (staged)
  audit/  tmp/              lazy, Paw-owned (staged)
```

Cache packages are immutable and checksum-named: changed
contents mean a different checksum and a different folder,
never a silent mutation. Two projects share one cached copy.

## Dependencies in `claw.toml`

Exactly one source per dependency:

```toml
[dependencies]
mylib = { path = "../mylib" }   # local library package
other = "0.2.0"                 # version dependency (Paw)
```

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

A version dependency declares an exact `MAJOR.MINOR.PATCH`
version today; version ranges are resolved by Paw into the
exact version `paw.lock` pins, and Claw only reads the pinned
result. Every declared version dependency — imported or not —
is validated against `paw.lock` and the cache before source
loads, so it cannot silently drift.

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

Claw verifies identity offline: the lock entry matches the
manifest version, the cache folder name carries the locked
name/version/checksum, and the cached `claw.toml` agrees
(name, version, `entry = "lib.cat"`, root `lib.cat` present).
Verifying that cached contents hash to the locked SHA-256 is
Paw's fetch-time job, defined with Paw's extraction rules;
Claw does not pretend to re-verify bytes it has no canonical
tree hash for yet. `paw.lock` enters the build fingerprint,
so a lock change invalidates cached builds like a manifest
change.

## Staged, not yet implemented

Paw itself (`paw fetch`/`add`/`update`, registry, git
fetching, audit), the `~/.claw` installer and multi-toolchain
shim, rename/alias dependencies, and multi-version graphs.
Until Paw ships, a version dependency resolves only when a
valid `paw.lock` and its cache packages are already present;
otherwise the error says so and tutors `paw fetch` honestly
instead of binding an opaque placeholder.
