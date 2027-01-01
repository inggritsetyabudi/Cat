# i75: the standard library is the first official package — 2027-01-01

Ratified by the author on 2027-01-01: the standard library
becomes the first official package, in the Rust sense.
`stdlib/` is now a library package named `std`:
`stdlib/claw.toml` declares `entry = "lib.cat"`, and the
root `stdlib/lib.cat` gate re-exports the public modules
(`std.string`, `std.fs`, `std.process`, `std.io`,
`std.path`) with `share import`, exactly like any library
package.

The loader uses one gate path for every library package:
external `std.*` imports resolve through the stdlib
`lib.cat` summary with the same resolver that serves path
and locked dependencies. There is no special stdlib file
loader left. Consequences, all deliberate:

- A module file under `stdlib/std/` that `lib.cat` does
  not re-export is internal to the package and cannot be
  imported from outside, however its items are `share`d
  for use inside the package. Adding a public stdlib
  module is the contributor contract of any library
  author: add the file, add one `share import` line.
- Inside the package, `std.*` is a package-relative
  internal module path, so the existing cross-module
  imports (`std.fs` importing `std.string`) are unchanged.
  `claw check stdlib/` and `claw doc stdlib/` work on the
  tree as the library package it is.
- `import std.fs.{ File }` and the other existing forms
  work exactly as before; `import std` alone now binds
  the gate, like `import mylib` (the old
  root-alone-is-a-namespace rejection is retired).
- The only differences from an external package are
  location — inside the toolchain folder under `~/.claw`,
  versioned with the compiler, resolution order unchanged
  (`CLAW_STDLIB_DIR` exclusive override, beside the
  executable, selected toolchain) — and the reserved
  name: no dependency may be named `std`, a project
  `std/` folder never shadows the package, and an
  application project named `std` that imports `std.*`
  is rejected by name. A stdlib tree without
  `claw.toml`/`lib.cat` is a broken package, diagnosed
  by name, never a silent fallback to another copy.
- `core` stays a reserved root with no shipped modules;
  external `core.*` imports are rejected by name until
  that layer lands and is re-exported through the same
  gate. `sys` stays the opaque staged root.
- Packaging: the installer and the tarball script require
  and ship `stdlib/claw.toml` + `stdlib/lib.cat`; the
  installer test's marker module now also re-exports
  through the gate, as a future stdlib version would.

Residuals, stated plainly: loading the gate loads every
re-exported module unit into the whole-program check,
like any library gate (dead-code/codegen reachability
decides what reaches the binary); the `core` layer and a
prelude do not exist yet; public stdlib names and the
manifest version (`0.4.0`) remain provisional pending
author ratification of the 0.4 surface.

Evidence: package tests extended (internal module hidden
until re-exported, then exact run; group/root import
forms; reserved-name, core, broken-gate diagnostics;
contributor check/doc), installer tests (gate files
installed, marker through the gate), frontend
package-gate fixture. Ledger: `G2-STDLIB-PACKAGE`
(518 ID, 110 accepted on this lane; the i75 union with
`G2-COMPAT-EDITION` is 519 ID, 111 accepted).
