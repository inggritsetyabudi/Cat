# Dead-code unused imports (22 Dec 2026)

Frontend-first slice closing the unused-import gap recorded in
the syntax inventory:

- **CAT0301 unused imports.** An import whose local name is
  never used in its module is now reported like the other
  dead-code forms: amber warning in check/debug, error in
  `--release`. Group items (`import a.b.{ X, y }`) are reported
  per name, as are aliases, module imports, direct item imports
  (`import work.module.name`, `import work.module.Shape`), and
  `super` items: `unused import '<name>': it is never used in
  this module`, with a remove-the-import tutor hint. There is no
  re-export form (`share import` does not exist), so no import
  is exempt as a re-export. Implementation:
  `compiler/claw_driver/driver_dead_code_imports.cpp`, beside
  the existing dead-code analysis.
- **False-positive guards.** A name written anywhere in the
  module counts as used — as a type (parameter, field, return,
  generic argument, `with` bound, cast target, `static`), as a
  value or function, as a shape/choice literal name, as a
  static-method receiver (`Point.new(...)`), or as the contract
  of a bound or `implements` block — including in dead
  branches, unreachable tails, `raw` blocks, and unreachable
  private functions. Probing before the slice also proved an
  import can be load-bearing without its name being written:
  importing a shape/choice/contract registers its exported
  methods, fields, variants, and contract implementations, so
  receiver/field/contract methods, pick/`is` variants, derived
  `show()`/`default()`, generic-bound satisfaction, and
  f-string `Show` can all depend on an unnamed import. Those
  cases are guarded against the resolved imported bindings and
  treated as used; the guard can only miss a report, never
  invent one. An import with no resolved binding is likewise
  not reported.
- **Evidence.** Probe before: a workspace importing an unused
  group item and an unused module alias passed `claw check`
  with no diagnostic; after, both are `warning[CAT0301]`.
  Fixtures `revise_dead_code_unused_import/` (unused group
  item, module alias, and `super` item reported; used imports
  in the same files not reported) and
  `revise_dead_code_unused_import_clean/` (named and implicit
  uses, zero CAT0301) are registered in the frontend suite. A
  corpus sweep over every workspace fixture and importing
  single file found no other unused import outside negative
  fixtures that already fail for their own reason, so no
  existing fixture needed cleanup. No G2 label is promoted by
  this slice; unused shapes/choices/statics/methods remain
  unreported gaps.

Gate numbers are recorded in the merge report for this slice.
