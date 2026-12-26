# Anchor `Show` native; Id/Arena/Pool Show stays rejected by name (23 Dec 2026)

PRD section 22 point 3, construction form decided by ratified design decision on
2026-12-23. Of the four builtin types whose `Show` was still
rejected (`Id`/`Arena`/`Pool`/`Anchor`), exactly one has a
construction expression that already names its whole contents:
`Anchor.new(payload)`. That one lowers natively now; the other
three keep rejecting by name, with an honest tutor, because
their text form is a semantic decision, not a pattern extension:

- `Id[T]` is opaque with **no printing** (PRD section 21 point
  2: no literal, constructor, field, arithmetic, ordering, or
  printing). Printing `Id { index: .., generation: .. }` would
  expose the representation the opacity rule hides (and either
  leak the process-unique arena tag or print two foreign ids
  identically).
- `Arena[T]`/`Pool[T, N]` are constructed empty
  (`Arena[T].new()` / `Pool[T, N].new()`) and filled by
  `alloc`; no construction expression names their elements, and
  the API is exactly the seven methods with no scan/iteration
  (PRD section 21 point 3). Printing `[element, ...]` would
  invent a literal form that does not exist and make an Arena
  indistinguishable from a `Vec` and from a Pool; any prefix
  (`Arena { [..] }`, `Arena[..]`) and any inclusion of
  len/generation/capacity is an invented format.

Decision (ratified design decision, 2026-12-23, final -- not a residual awaiting
a decision): `Id`, `Arena`, and `Pool` cannot be shown at
all. They are rejected by name in every `Show` position
(`.show()`, f-string interpolation, `@derive(Show)` field,
`T: Show` bound) with a tutor to take the element through
`get(id)` (or `try_get(id)`) and show that element, never
the handle or the container itself. `Anchor` keeps `Show`
in construction form. Recorded in PRD section 22 point 3,
SPEC, and the syntax appendix.

- **What lowers.** On the default backend, `Show.show` and
  f-string interpolation render the same owned `String` for
  `Anchor[T]` as `Anchor.new(payload)` exactly when `T: Show`,
  the payload recursing through its own Show with no extra
  quoting: derived fields, container elements, `Maybe`
  payloads, hand-written and generic hand-written payloads
  (instantiated by the monomorphizer Show scan, which now
  recurses through `Anchor`), a `T: Show` bound, a `ref`
  receiver. A payload containing another Anchor stays
  rejected by design, so there is no recursion through
  Anchor. The payload is
  borrowed by the rendering and dropped exactly once with its
  Anchor, never by the Show text. `Anchor` has no `Default`:
  no payload is chosen for the programmer.
- **Tutor fix.** `.show()`, f-string, derive-field, and bound
  diagnostics for `Id`/`Arena`/`Pool` no longer suggest
  `@derive`/`implements` blocks the orphan rule rejects (type
  and contract are both builtin; probed: `implements Id[Int32]
  with Show` is itself an orphan error). Per the ratified design decision
  above they tutor taking the element through `get(id)` (or
  `try_get(id)`) and showing that element, not the handle or
  container itself; pinned by `bad_id_arena_pool_show.cat`
  (`.show()`), `bad_arena_show_fstring.cat` (f-string),
  `bad_pool_show_derive_field.cat` (derive field), and
  `bad_id_show_bound.cat` (generic bound).
- **Evidence.** Probe before (basis `b222095` binary):
  `Id[Int32]`, `Arena[Int32]`, `Pool[Int32, 4]`, and
  `Anchor[Int32]` `.show()`/f-string all rejected in sema
  `error[CAT0006]` with the impossible implements hint.
  Fixture `revise_anchor_show_native.cat` (scalar/text/
  container/derived/hand-written/generic-hand-written payloads,
  derived holder with `Vec[Anchor[Int32]]`, `Maybe[Anchor]`,
  bound and `ref` receivers, repeated
  build/drop) is exact in the direct suite debug+release, the
  S22 default-matrix row, and the target sanitizer subset;
  frontend `anchor_show.cat` check-pass and the four
  `bad_*_show*.cat` check-fail fixtures pin the surface and
  the tutor; all twelve Id/Arena/Pool x
  (.show()/f-string/derive-field/bound) probes reject
  `error[CAT0006]` with the `get(id)` element tutor, and
  `Anchor.new(42).show()` / f-string run exact as
  `Anchor.new(42)`. New G2 row `G2-ANCHOR-SHOW-NATIVE`
  `[diterima compiler]`; integrated on the integration batch 12 main
  (PR #95, on the builtin-case PR #94) the ledger is 510 ID,
  97 accepted / 289 decided / 124 proposed, and the syntax
  appendix totals 194 entries (117 N / 8 C / 67 R / 2 ?),
  this slice adding no entry.
  Gate (local, SDK clang++ 23.1.3; CI runner is the clean
  clang 18 evidence): product build 0 warnings, no-LLVM
  build 0 warnings, frontend 1010 counted cases, ctest
  product 12/12 and no-LLVM 4/4 (direct integration, default
  matrix with the sanitizer subset, direct sweep, alloc-fault,
  overflow), syntax appendix and FEATURE-STATUS validators
  pass.
