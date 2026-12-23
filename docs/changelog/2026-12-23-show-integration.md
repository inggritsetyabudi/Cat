# Show integration: container + hand-written dispatch + ArenaError (23 Dec 2026)

Merging the three Show slices built on the same basis
(`9279554`, derived Show native): container construction-form
Show (`dae09be`), hand-written Show dispatch (`6367bee`), and
ArenaError Show + `@test` signature validation + generic-`of`
tutor (`abf2398`). The lane changelogs record each slice's
branch state; where they name a residual the other lane
closed, this entry supersedes it.

- **Composition is native, not staged.** A container element
  or derived field whose `Show` is hand-written dispatches to
  its method: `Vec[Secret]` renders `vec[secret(cat:7)]`,
  never the shape's construction form. Two integration fixes
  make the lanes compose: the builder's owned-element
  rendering (`emit_show_owned`) routes a hand-written type
  through method dispatch instead of the outlined
  construction-form glue, and the monomorphizer's
  manual-Show walk recurses through container elements
  (`Vec`/`Array`/`Span`/`Range`), so a generic hand-written
  implementation (`implements Wrap[T] with Show`) instantiates
  at the element type even when nothing calls it directly.
  `ArenaError` recurses inside `Vec` and as a derived
  field/payload the same way. Fixture
  `revise_show_composition_native.cat` pins all of it exact
  (direct suite debug+release, S22 default-matrix row,
  sanitizer subset): `Vec[Secret]` `.show()` and f-string,
  derived `Vec[manual]`/`Vec[Wrap[Int32]]`/`Vec[ArenaError]`
  fields, Array/Span manual elements, `Maybe`/`Result`,
  bound-generic `Vec[Secret]`, receiver survival, and
  repeated build/drop.
- **ArenaError pinning.** Admission keeps the ArenaError
  lane's exact pin (unqualified name plus the three
  payload-less cases) over the container lane's base-name
  check. A same-named user choice cannot shadow it anyway:
  the frontend rejects `ArenaError` as a built-in type name
  that cannot be redeclared. `ArenaError.default()` stays
  staged by name (no variant chosen for the programmer).
- **What stays staged, by name.** `Set`/`Map`/`Queue` Show
  (storage staged; the two f-string rejection fixtures are
  repurposed to this remaining case, sentinel intact), view
  shapes, closure elements (frontend `Show`-contract error),
  and an uninstantiated generic parameter.
  `Arena`/`Pool`/`Id`/`Anchor` have no `Show` in the frontend
  (opaque handles). Hand-written `Default` dispatch from a
  derived shape stays its own named residual. The `@test`
  runner contract (`claw test`, Bool vs Unit vs Result) and
  the final generic-`of` surface form stay Setya's decisions;
  `@test` signatures are validated (no parameters or type
  parameters, `Bool`/`Unit` return) and `Vec of Int32`
  tutors `Vec[Int32]` without accepting the spelling.
- **Counts, recounted from the merged tree.** Ledger 507 ID:
  92 `[diterima compiler]` / 291 `[diputuskan]` / 124
  `[diusulkan]` (basis 504/89 + three new accepted rows
  `G2-SHOW-CONTAINER-NATIVE`,
  `G2-SHOW-MANUAL-DISPATCH-NATIVE`,
  `G2-ARENA-ERROR-SHOW-NATIVE`); atoms and source index 507
  each, validator PASS. Syntax appendix 190 entries:
  113 N / 8 C / 67 R / 2 ? (group 7 Koleksi 13/1/8/0 of 22,
  group 8 Closure/f-string 10/0/5/0 of 15, group 10
  Anotasi/derive 7/2/4/0 of 13), appendix guard PASS.
  Frontend 956 counted cases; default matrix 29 rows, 115
  no-flag exact runs, 18 defect traps, 36 pinned rejections,
  31 target-sanitizer runs; direct sweep PASS=168
  BUILD-FAIL=24 TIMEOUT=0 of 192.
