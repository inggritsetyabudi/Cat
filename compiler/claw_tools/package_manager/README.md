# compiler/claw_tools/package_manager

Paw, the separate C@ package manager (ratified 2026-12-31):
its own `paw` binary beside `claw`, no LLVM and no frontend
link. Paw owns `~/.paw` (`PAW_HOME` overrides), writes
`paw.lock` beside the one manifest `claw.toml` (there is no
`paw.toml`), and fills the immutable package cache so
`claw build` stays offline. Claw's read-only side of the
contract lives in `compiler/claw_driver/workspace/paw_lock.cpp`.

Stage one (i73) implements `paw fetch [folder]` for git
dependencies pinned by tag or full revision, transitively,
walking path dependencies read-only so their git
dependencies lock too. Registry (version-only) dependencies,
`paw add`/`update`, audit, credentials and submodules are
staged and rejected by name.

- `paw_main.cpp` — CLI (`fetch`, `--version`, `--help`);
  the same TTY/NO_COLOR/TERM color rule as claw.
- `paw_fetch.cpp` — clone/checkout via the system git (argv
  only), library-package verification, extraction rules
  (no symlinks, prebuilt binaries or submodules; bounded
  size), canonical tree SHA-256, atomic read-only cache
  install, deterministic `paw.lock`.
- `paw_manifest.cpp` — Paw's `claw.toml` reader: project
  identity plus `[dependencies]`, with the same one-source,
  pinned-exactly rules claw enforces (a branch is rejected
  by name on both sides).
- `paw_sha256.cpp` — SHA-256 (FIPS 180-4), so the binary
  needs no crypto library.

User guide: `docs/getting_started/PACKAGES.md`. Tests:
ctest `paw-fetch`
(`compiler/claw_tests/cli/run_paw_fetch_tests.py`, local
`file://` git fixtures, no network).
