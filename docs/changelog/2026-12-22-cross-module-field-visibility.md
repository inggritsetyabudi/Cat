# Cross-module field visibility and orphan inherent blocks (22 Dec 2026)

PRD section 17 makes `share` the only visibility rule: without
`share`, an item is visible only in its defining file. Methods and
shape literals already followed it (21 Dec 2026); fields did not.
Probe at `b8dde8a`: an importer could read and write a non-`share`
field of a `share shape` (`vault.secret`, `vault.secret = 7` both
passed `claw check`), and an inherent `implements Vault` block in
the importing module also passed, gaining `self` access to the
shape's private surface.

- `ShapeInfo` now carries the `share` field set, filled both for
  local declarations and for the export summary; the copy an
  importer registers is marked foreign. Member access on a foreign
  shape rejects a non-`share` field in sema (`error[CAT0006]`,
  tutor hint: use a `share fn` method, or declare the field
  `share` in its module). Reads, plain/compound writes, `ref` /
  `ref mut` field borrows, and aliased imports all pass through the
  same member-access check. The field type is still returned so one
  private access does not cascade.
- `share` fields read and write across modules exactly as before,
  and non-`share` fields stay fully usable inside the defining
  module (`reveal`/`rotate` in the fixture).
- View shapes stay exempt, matching the shape-literal rule: their
  cross-module surface is still an open design decision, untouched
  here. Cross-module contract export (`share contract`) likewise
  stays rejected by name.
- An inherent `implements` block for an imported shape (or choice)
  is now an orphan implementation, rejected by name with a tutor
  hint, the inherent counterpart of the contract orphan rule.
  Builtin targets keep their existing named rejection.
- The same-name fixture's `Point.x`/`Point.y` are now declared
  `share`, since `main.cat` reads them across modules; stdout is
  unchanged.

Fixtures: `revise_cross_module_fields` (frontend + native debug and
release, stdout `1`, `2`, `42`, `7`),
`revise_bad_cross_module_private_field_read`,
`revise_bad_cross_module_private_field_write`,
`revise_bad_cross_module_orphan_inherent`. Frontend counted cases
812 -> 816. No G2 label rises: this enforces the already-decided
PRD section 17 rule on one more surface.
