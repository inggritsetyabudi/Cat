# 2026-12-31 — i72: Paw foundation (paw.lock, cache, .claw stdlib layout)

Author-ratified 2026-12-31 (i71): Paw is the separate package
manager; one manifest (`claw.toml`, no `paw.toml`); lockfile
`paw.lock`; stdlib is part of the compiler inside the
versioned toolchain under `~/.claw/`; Paw owns `~/.paw/`;
`claw build` is offline. This slice implements claw's
read-only side of that contract. No registry, no network, no
Paw binary yet.

## Implemented

- **Stdlib resolution** (`workspace_module.cpp`), documented
  order: `CLAW_STDLIB_DIR` (exclusive override; a wrong value
  fails naming the searched root) > beside the executable
  (`stdlib/` next to `claw` or one level above — portable
  tarball, dev build, and the installed
  `toolchains/<version>-<triple>/bin/claw` → `../stdlib` form)
  > the selected toolchain under `CLAW_HOME` (default
  `~/.claw`): `CLAW_TOOLCHAIN`, else `default-toolchain` in
  `$CLAW_HOME/config.toml`, else the only installed toolchain
  shipping a stdlib. Several toolchains with no selection
  resolve to none rather than guessing a version. The project
  tree is never searched.
- **`paw.lock` format version 1** parser/validator
  (`paw_lock.cpp`): sorted `[[package]]` entries with name,
  exact `MAJOR.MINOR.PATCH` version, source (`registry` or
  `git+<url>#<40-hex revision>`), SHA-256 (64 lowercase hex),
  and sorted locked dependencies; duplicate/unknown/missing
  keys, unsorted entries, a newer format version, and an open
  graph (locked dependency not locked at that version) are
  each rejected by name with the `paw fetch` regeneration
  tutor.
- **Version dependencies resolve offline**: through
  `paw.lock` to the immutable cache folder
  `$PAW_HOME/cache/packages/<name>-<version>-<sha256>/`
  (default `~/.paw`), loaded through its `lib.cat` gate
  exactly like a path dependency, transitive locked graph
  included. A version-only dependency is never an opaque
  binding anymore (only the `sys` root stays opaque staged).
  Missing lockfile, lock entry, or cache package, and a stale
  lock (manifest version moved) are named diagnostics tutoring
  `paw fetch` and stating that claw build is offline.
  Declared version dependencies are validated before source
  loads even when unimported; the whole locked graph must be
  present in the cache; a cached manifest must match the lock
  (name, version, `entry = "lib.cat"`, root `lib.cat`, and its
  declared version dependencies exactly the locked edges).
  An unused declared dependency pulls in no sources or
  `[link]` libraries. `paw.lock` enters the build fingerprint.
- **Lazy folders**: claw creates nothing under `~/.claw` or
  `~/.paw` — no placeholder homes, caches, or logs at build
  time (tested by tree snapshot).
- **Docs**: `docs/getting_started/PACKAGES.md` (layout,
  resolution order, lock format, staged boundary), PRD §17,
  FEATURE-STATUS `G2-PAW-LOCK`, `stdlib/README.md`.

## Staged / not yet

- Paw itself: `paw fetch`/`add`/`update`, registry and git
  fetching, audit, credentials. Until it ships, a version
  dependency resolves only when a valid `paw.lock` and its
  cache packages already exist; the error says so honestly.
- Content-checksum verification of cached bytes is Paw's
  fetch-time job (canonical tree hash defined with Paw's
  extraction rules); claw verifies identity (lock ↔ manifest
  ↔ cache folder ↔ cached manifest), not byte contents.
- The `~/.claw` installer and multi-toolchain shim, version
  ranges (Paw resolves them into the pinned exact version),
  rename/alias dependencies, multi-version graphs.

## Tests

- ctest `package-path-dependency` extended
  (`run_package_tests.py`): version dependency exact native
  run (42) through a transitive locked graph in a temp
  `PAW_HOME`; no-lock, missing-cache, and stale-lock `paw
  fetch` tutors; six invalid-lock rejections (bad SHA-256,
  unsorted, unknown key, future format, open graph, duplicate
  key); declared-but-unused validation both ways; stdlib via
  a temp `CLAW_STDLIB_DIR` copy and a wrong override failing
  by name; isolated binary (no stdlib beside it) resolving
  through a temp `CLAW_HOME` toolchain, two-toolchain
  no-guess rejection, `CLAW_TOOLCHAIN` and
  `default-toolchain` selection; no folders created under
  either home.
- Gate (this slice, GNU/Linux x86_64): product build with
  the LLVM 23.1.3 SDK clang++ (system clang-18 was absent on
  the build VM; `libzstd.a`/`libxml2.so` restored from the
  local dev extracts), frontend counted suite 2196 cases
  passed, ctest `package-path-dependency` and
  `fingerprint-cache` passed, syntax-inventory and
  frontend-inventory guards passed.
