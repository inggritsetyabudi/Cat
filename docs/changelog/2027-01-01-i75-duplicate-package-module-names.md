# i75 duplicate package and module names: identity is `project.name` (2027-01-01)

Ratified by the author on 2027-01-01: a package's identity is
its `project.name` in `claw.toml`, not its folder name. Two
folders with the same basename at different paths are two
packages exactly when their `project.name` values differ.
Two packages with the same `project.name` in one graph are a
tutored error naming both paths. Two files or folders
producing the same module path in one package are likewise a
tutored error, never a silent overwrite.

## Probe (basis `9ba00dda`, compiler identical to `1828c33d`)

Already correct before this lane, verified by probe and now
pinned by tests:

- `x/lib` (`alpha`) + `y/lib` (`beta`) as path dependencies
  of one app: native run exact (42); two workspaces in
  same-named folders with different `project.name` build to
  `target/debug/<project.name>` independently.
- Diamond with the same `project.name` at two roots, both
  sides imported: rejected naming both paths. A dependency
  claiming the root project's name, imported: rejected
  naming both paths. A local module shadowing a dependency
  name on import: rejected. The same package reached by two
  relative spellings or through a symlinked root in a
  diamond: one package, exact run.

Proven gaps, fixed here:

- Declared but unimported: the same diamond with one side
  (or both) declared but never imported passed `claw check`
  and `paw fetch`; a root-name claim unimported passed both;
  a declared path cycle and a self-dependency passed both
  (Paw's visited set hid them); one root declared under two
  names passed `claw check` when only the correct name was
  imported; a transitive locked dependency colliding with a
  root path package passed when the locked side was never
  imported; a git dependency claiming the root project's
  name would have been fetched by Paw.
- Module paths: `math.cat` beside `math/sub.cat` loaded
  both forms (the group form `import math.{ sub }` then
  failed with a misleading missing-item error); a library
  gate `lib.cat` beside a same-named internal module
  (`foo` package, `foo.cat`) shared one module identity; a
  local `std/string.cat` loaded beside the bundled
  `std.string` under one identity; `a.b.cat` claimed module
  path `a.b` beside `a/b.cat`; one file reached under two
  module paths through a symlinked or hard-linked alias
  split its types into two identical-looking identities
  (`expected P (from src.math), got P (from other)`).

## Changes

- `claw` validates declared-graph identity before the entry
  unit loads: every package reachable through `claw.toml`
  declarations (path and locked forms, transitively,
  imported or not) is registered by `project.name` and
  canonical root. Duplicate `project.name` at two roots,
  one root under two names, a dependency cycle or
  self-dependency, a path dependency whose manifest name or
  asserted version disagrees, and a locked dependency
  colliding with a path package or the root are named
  diagnostics naming both paths, in deterministic
  (sorted-declaration) order. Only identity is eager: an
  unimported path dependency's entry form, `lib.cat` gate,
  `[link]` libraries and sources still validate and load
  only on import. This narrows the i71 boundary "unused
  declared path dependencies are not validated until
  imported" to those non-identity parts.
- `paw fetch` applies the same identity rules to the graph
  it walks, root package included, before any clone for a
  git dependency claiming a path or root name; a failed
  fetch writes no `paw.lock`. Version assertions on path
  dependencies are checked on every declaration, diamond
  included.
- Module identity in the loader: one module path means one
  file and one file loads under one module path, checked
  when a unit loads. The file/folder form (`math.cat`
  beside a `math/` folder holding module files; a folder of
  plain assets claims no module path), gate vs same-named
  internal module, local vs bundled `std` module, and
  linked aliases (symlink and hard link, by device/inode)
  are rejected naming both paths. Each module segment in a
  structured package must be a plain lowercase identifier,
  so `a.b.cat` tutors toward `a/b.cat`. The same file under
  the same module path reached by another spelling (a
  symlinked stdlib root) reuses the loaded unit instead of
  splitting it.
- Documentation: packages guide identity and module-path
  sections, PRD section 17, SPEC modules section, STATUS
  modules row, FEATURE-STATUS `G2-PACKAGE-PATH` /
  `G2-PAW-FETCH` evidence and residual (no new G2 label, no
  new syntax; appendix basis extended, still 202 entries
  132N/6C/62R/2? on this lane; the i75 union appendix is 203
  entries 132N/7C/62R/2? after the compatibility lane).

## Tests

- `run_package_tests.py`: same-basename distinct-name native
  run exact (42) and check; duplicate-name diamond rejected
  naming both paths with one side and with both sides
  unimported; root-name claim, one root under two names,
  self-dependency and declared cycle rejected;
  transitive locked dependency without a lock tutors
  `paw fetch`; module collisions (file/folder both load
  orders, asset-folder positive, dotted segment, gate vs
  same-named module, local vs bundled `std`, symlinked
  alias) rejected naming both paths.
- `run_paw_fetch_tests.py`: same-basename distinct-name
  fetch; duplicate-name diamond, root-name claim, one root
  under two names, self-dependency, path cycle and git
  dependency claiming the root name rejected naming both
  paths, no `paw.lock` written on failure.

## Gate

Product build with clang 18.1.3 + LLVM 23.1.3 SDK
(`claw` and `paw` targets, Release). Frontend suite:
2197 counted cases passed. Relevant ctest: 8/8 passed
(`syntax-form-inventory`, `frontend-inventory-audit`,
`diagnostic-quality`, `fingerprint-cache`,
`package-path-dependency`, `paw-fetch`, `claw-installer`,
`composition-default`). Package and Paw fetch suites also
run directly, both passed with the new sections above.
Syntax appendix checker ok (202 entries, 132N/6C/62R/2?,
basis `9ba00dda`); FEATURE-STATUS validator PASS. The full
ctest matrix and `run_all_tests.sh` were not run on this
lane; integration should run them.

## Residual

- Unloaded dead module files are not scanned: a module-path
  collision where neither side is ever loaded, like a dead
  file with broken syntax, surfaces when a side is first
  loaded. The declared package graph, by contrast, is
  validated whole because `claw.toml` declares it.
- An unimported path dependency's entry form, `lib.cat`
  gate, `[link]` libraries and sources still validate only
  on import (identity, manifest name and version assertion
  are eager since this lane).
- File identity by device/inode is the POSIX form; on
  non-POSIX hosts the canonical path is used, so a
  hard-linked alias there is not recognised as one file
  (GNU/Linux x86_64 remains the proven target).
- Rename/alias dependencies and multi-version graphs remain
  staged; `project.name` spelling itself is unchanged
  (a library name is pinned by the dependency name that
  must match it).
