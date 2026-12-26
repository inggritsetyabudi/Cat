# Container, hand-written, and ArenaError `Show` native (23 Dec 2026)

PRD section 22 point 3, construction form decided by ratified design decision on
2026-12-23. No format is invented beyond that decision: a
collection prints as its literal, a hand-written `Show`
dispatches to its method, and `ArenaError` prints its variant
name. The forms outside the slice stay rejected by name.

- **What lowers.** On the default backend, `Show.show` and
  f-string interpolation render the same owned `String` for:
  `Vec`/`Array`/`Span` as `[element, ...]` (empty `[]`),
  elements recursing through their own `Show` with no extra
  quoting; `Range` as it is constructed, `1..3` / `1..=3`
  (`a..=c` for `Char`); a hand-written
  `implements ... with Show` type by dispatching to its `show`
  method from a derived field/payload, a container element, an
  f-string, and a `T: Show` bound instantiation, generic
  impls at concrete arguments included
  (`implements Wrap[T] with Show with T: Show` reached only
  through a derived field is instantiated by the
  monomorphizer's Show scan, deduplicated with any direct
  call); and `ArenaError` as `StaleId` / `ForeignId` /
  `OutOfBounds`. Nested, recursive (`Node { kids: Vec[Node] }`,
  `branch(Vec[Tree])`), generic-concrete, tuple, and
  `Maybe`/`Result` forms recurse the same way, including a
  `share` derived type over a `Vec` of a hand-written Show
  type rendered in the importing module. One predicate
  (`direct_show_supported` / `direct_show_blocker` /
  `direct_handwritten_show`, `admission_show.cpp`) is shared
  by admission and builder; rendering is outlined one
  `buffer(ptr)` function per type, a container renders its
  borrowed elements left to right exactly once into a
  growable buffer (a hand-written element's side effects run
  exactly once per element, growth never re-renders), and the
  receiver and elements are borrowed, never dropped by the
  rendering.
- **What stays staged, by name.** `Set`/`Map`/`Queue` Show
  (their storage lowering is staged; admission names the
  blocking type or field), view-shape, `Id`/`Arena`/`Pool`/
  `Anchor`/closure Show (no canonical text form; a wrapper
  shape is the way), an uninstantiated generic parameter, and
  hand-written-field `Default` dispatch. A field with no
  `Show` at all is already a frontend error at the derive.
  Derived choice `Default` still rejects by design.
- **Evidence.** Probe before: container, hand-written-field,
  generic hand-written, recursive-`Vec`-field, and
  `ArenaError` `.show()`/f-string forms passed `check` and
  were rejected at admission naming the innermost type
  (`Vec[Int32]`, `Secret`, `Wrap[Int32]`, `ArenaError`).
  Fixture `revise_container_show_native.cat` (empty/nested/
  owned/`Unit` containers, `Array`/`Span`/`Range`, derived
  container and hand-written fields, generic hand-written
  dispatch, recursive shape/choice, bound-generic `.show()`
  and f-string, `ArenaError` stale/foreign, a 100-element
  rendering that forces buffer growth, and repeated
  build/drop with exactly one dispatch per rendering) is
  exact in the direct suite debug+release, the S22
  default-matrix row, and the target sanitizer subset;
  `revise_derive_show_workspace/` is exact cross-module with
  a container field and hand-written dispatch; frontend
  fixture `derive_show_format.cat` tracks the forms. Pinned
  rejections with intact sentinels:
  `revise_fstring_rejected.cat` (Set interpolation),
  `revise_fstring_derived_rejected.cat` (derived Set field),
  `admission_derive_show.cat` (derived Map field),
  `revise_builtin_show_default_rejected.cat` (derived choice
  Default, by design). New G2 row `G2-CONTAINER-SHOW-NATIVE`
  `[diterima compiler]` (505 ID, 90 accepted); syntax
  appendix 187 entries (111 N / 8 C / 66 R / 2 ?). No other
  label rises.

Gate numbers are recorded in the merge report for this slice.
