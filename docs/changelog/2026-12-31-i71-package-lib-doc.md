# 2026-12-31 — i71: path dependencies, lib.cat gate, .claw/.paw design, claw doc fix

Author-ratified 2026-12-31: Paw is the separate package manager;
one manifest (`claw.toml`, no `paw.toml`); lockfile `paw.lock`;
stdlib is part of the compiler and installs inside the versioned
toolchain under `~/.claw/`; Paw owns `~/.paw/`; placeholder folders
are deleted, namespace folders are born with their first real file.

## Implemented

- **Placeholder stdlib folders deleted** (21 README-only folders:
  `alloc/*`, `core/*`, `prelude/`, `std/{fs,io,net,process,sync,
  thread,time}/`). `stdlib/` is now `README.md` (the one index,
  including the staged list) plus the four real modules directly
  in `std/`. The `core`/`sys` roots stay reserved in the compiler.
- **Library packages**: `entry = "lib.cat"` in `claw.toml`; root
  `lib.cat` is the public API gate. `claw check`/`doc`/inspection
  work on a library root; `build`/`run`/`validate`/`llvm --release`
  reject it by name tutoring the dependency form.
- **`share import` re-export**, legal only in a library root
  `lib.cat` (`share import src.api.{ Point, make }`,
  `share import src.api as api`); anywhere else it is rejected by
  name. Duplicate public names are an error. Re-exported bindings
  keep origin identity and transitive types.
- **Path dependencies**: `name = { path = "../name" }` (optional
  exact `version =` assertion) under `[dependencies]`. The target
  must be a library package whose `project.name` matches the
  dependency name. Consumers import `name.{ items }`, `name`,
  `name.mod` / `name.mod.{ items }` / `name.name` for gate-visible
  surface only; internal submodules are rejected naming the gate.
  Transitive path dependencies load in their own package context
  (own `work.`/bare/`super`/dependencies) and are not importable by
  the consumer unless declared there. One name = one root = one
  version per graph; diamond on the same root loads once. Local
  module/dependency name shadowing is rejected either way;
  `work.` never reaches a dependency. Version-only dependencies
  stay opaque staged bindings until Paw/registry exists.
- **Fingerprint/link**: dependency sources enter the build
  fingerprint under logical paths (`name/src/api.cat`, never an
  absolute checkout path), every loaded package's `claw.toml` is
  hashed, and `[link] libraries` aggregate over loaded packages
  (root first, dedup) for both the link line and the fingerprint.
- **`claw doc` never silent**: an empty result now explains itself
  on stderr (share-item counts, the `///` form that renders)
  instead of exit 0 with zero bytes everywhere — the reported
  "nothing happens" bug. Bare `claw doc` and `claw doc <project>`
  document the project entry (`lib.cat` for a library, else
  `main.cat`), like every other verb's workspace default.

## Staged / not yet

- Paw itself (fetch/add/update, `paw.lock` writing, git/registry
  sources, `~/.paw` cache, audit), the `~/.claw` installer/shim,
  rename/alias dependencies, multi-version graphs, qualified
  types. Design: PRD workspace section and `stdlib/README.md`.
- Unused declared path dependencies are not validated until
  imported. Dead code inside a dependency warns in the consumer
  (release: error), same rules as own code.

## Tests

- New ctest `package-path-dependency`
  (`compiler/claw_tests/cli/run_package_tests.py`): native exact
  run through root items + re-exported module, gate negatives,
  `share import` outside the gate, library check/build/doc,
  `claw doc` empty/bare.
- Doc/build-UX/CLI-status expectations updated to the new
  never-silent, workspace-default `claw doc`.
- Syntax appendix: 201 → 202 entries, 132N/6C/62R/2?.
