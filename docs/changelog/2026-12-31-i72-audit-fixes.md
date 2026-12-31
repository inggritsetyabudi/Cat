# 2026-12-31 — i72 audit fixes: diamond version assertion, `claw doc` re-export gate and manifest entry

Three defects from the i71 audit (119 probes) fixed on the i72
union (stdlib `std.path`/`std.fs`/`std.process` + Paw
foundation), plus the ledger synchronization the union needed.

## Fixes

- **False accept: path-dependency version assertion depended
  on load order.** In a diamond graph (app → left/right →
  leaf), a wrong `version = "9.9.9"` assertion on `leaf` was
  accepted when leaf had already been registered through
  another importer: `ensurePathDependency` returned the
  registered package by name before checking
  `spec.version`. The assertion is now validated on every
  call against the registered package's manifest version, so
  the same English tutor ("declares version … but the package
  … is version …; update the version assertion in claw.toml")
  fires regardless of which importer loaded the package
  first, including a wrong assertion in a transitive
  importer.
- **`claw doc` on a re-export-only library gate rendered
  nothing.** A `lib.cat` whose whole API is
  `share import src.api.{ Point, make }` produced empty
  stdout and "0 share item(s)", and a `///` above the
  `share import` warned CAT0007 as an orphan. Origin `///`
  documentation now travels on the imported binding across
  module/package boundaries, and `claw doc` renders
  re-exported items with the documentation written where
  they are defined, in source order interleaved with the
  gate's own share declarations. A `///` above a
  `share import` attaches to the re-export and renders as
  its introduction; a whole-module re-export
  (`share import src.api as api`) renders that module's
  documented share items in name order. A `///` above a
  plain `import` warns CAT0007 by name and no longer jumps
  over the import onto the next declaration. The
  never-silent empty-result counts cover own and
  re-exported share items alike.
- **`claw doc <folder>` ignored the manifest entry.** With
  `entry = "lib.cat"` and a stray `main.cat` beside it, doc
  rendered `main.cat` (and the reverse for an application).
  `claw doc` now loads the project through the same loader
  as every other verb: the documented file is the manifest
  entry, imports resolve (an unresolvable re-export is a
  named error, not an empty page), and body semantics stay
  unchecked (`claw check` remains the validator).

## Ledger synchronization

- Two union fixtures still declared opaque version-only
  dependencies. The build-UX genuine build-info case now
  declares a real path dependency (dependency-info
  `foo path:../foo-lib`), and the
  `revise_foreign_raw_rejected` native fixture declared
  its opaque call through a version-only dependency, which
  the Paw lane made real (never opaque): the paw.lock tutor
  preempted the pinned backend admission rejection in three
  ctest suites. The fixture now uses the one remaining
  opaque staged root, `sys`, keeping the exact pinned
  diagnostic (`main:9:9` raw-only/opaque external call).
- `G2-PAW-LOCK` (added to the ledger by the Paw lane) is now
  present in `feature-status-atoms.json` and
  `feature-status-source-index.json` with package-test
  assertions; a leftover union conflict marker in
  `FEATURE-STATUS.md` is removed; the `G2-STDLIB-PATH-FS`
  exit assertion is paired with its fixture for the
  validator. Ledger stays 516 IDs, 108 accepted.

## Tests

- `run_package_tests.py`: diamond wrong assertion rejected
  in both import orders and from a transitive importer,
  matching assertions run exact (84); re-export-only gate
  doc exact output (introduction + origin docs) with
  `entry = "lib.cat"` winning over `main.cat`, and
  `entry = "main.cat"` winning over `lib.cat`.
- `run_doc_command_tests.py`: `///` above a plain import
  warns CAT0007 naming the import and does not attach to
  the next declaration.
- Syntax appendix: basis extended, no new entry/status
  (202 entries, 132N/6C/62R/2?).
- Gate (SDK clang++ 23.1.3; system clang-18 absent by drift):
  frontend 2197 counted cases, `run_all_tests.sh` 26 suites
  passed, ctest 22/22, package tests passed, feature-status
  validator PASS (516 IDs, 108 accepted), syntax-appendix
  checker ok.

## Staged / not yet

- Unused declared path dependencies are still validated
  only when imported (unchanged i71 boundary; version
  dependencies already validate unimported).
- `claw doc` renders no fields/members or signatures, and
  warnings from origin modules of re-exported items surface
  through `claw check` of that package, not through doc.
