# Container `Show` construction-form native (23 Dec 2026)

PRD section 22 point 3, extending the construction-form
decision of 2026-12-23 (`@derive(Show)` prints exactly its
construction form) to containers. No syntax or format is
invented beyond each container's own construction literal,
and the forms outside the slice stay rejected by name.

- **Format.** `Vec[T]` renders its literal form `vec[1, 2]`
  (empty `vec[]`); `Array[T, N]` renders its literal form
  `[1, 2]`; `Span[T]` has no literal of its own, so it renders
  the elements it views in the same bracket element form
  `[1, 2]` (empty `[]`) -- owner and capacity are not part of
  the value, and inventing a `span[...]` pseudo-literal would
  add a second construction spelling (Simple). `Range[T]`
  renders its construction form `1..4` / `1..=4`, and the
  builtin payload-less `ArenaError` choice renders its variant
  name (`StaleId` / `ForeignId` / `OutOfBounds`), exactly like
  a derived choice. Elements/endpoints recurse through their
  own `Show` with no extra quoting, so a `String`/`Char`
  element appears as itself, consistent with the derived-field
  decision. Zero-length `Array` does not exist in the language
  (frontend rejects it by name), so there is no empty-Array
  form to decide.
- **What lowers.** On the default backend, `Show.show` and
  f-string interpolation render `Vec`/`Array`/`Span`/`Range`
  and `ArenaError` into an owned `String`, including as a
  `@derive(Show)` field/payload, nested containers
  (`Vec[Vec[T]]`, `Array[Vec[T], N]`), owned/`String`/derived
  elements, empty containers, `Maybe`/`Result`/tuple members,
  generic types at concrete arguments (`GenericBag[Int32]`
  with a `Vec[T]` field), bound-generic calls
  (`show_it[T](value: ref T) with T: Show`,
  `show_vec[T](value: ref Vec[T]) with T: Show`), recursive
  `Node { kids: Vec[Node] }`, and a `share` derived type with
  a container field rendered in the importing module. One
  predicate (`direct_show_supported` / `direct_show_blocker`,
  `admission_show.cpp`) is shared by admission and builder;
  rendering is outlined one `buffer(ptr)` function per type
  (the drop-glue pattern), container bodies append element
  temporaries into a growable text buffer (geometric growth
  through runtime alloc/copy/free), each element temporary is
  freed exactly once after its copy, and the receiver and its
  elements are borrowed, never dropped by the rendering.
- **What stays staged, by name.** `Set`/`Map`/`Queue` Show
  (their storage/literal surface is staged in the frontend
  with the `vec[...]` tutor), a hand-written-Show element or
  field (dispatching to that method from the container/derived
  rendering is not built; calling it directly, or
  interpolating `value.show()`, still works), closure elements
  (the frontend rejects `Vec[fn(A) -> R]` Show: a closure has
  no text form), and an uninstantiated generic parameter. The
  admission diagnostic names the innermost unsupported type.
  `Arena[T]`/`Pool[T, N]`/`Id[T]`/`Anchor[T]` have no `Show`
  at all in the frontend (opaque handles; a wrapper shape is
  the way), so `.show()` and f-string interpolation on them
  are frontend errors, unchanged. A tuple holding an owned
  `Vec` stays a frontend rejection (tuple fields are plain
  values); a tuple holding an `Array` renders.
- **Evidence.** Probe before: `Vec`/`Array`/`Span`/`Range`
  `.show()` and f-string interpolation, derive container
  fields, `Maybe[Vec[T]]`, tuple-of-Array, bound-generic
  container, and empty `Vec` passed `check` and were rejected
  at admission ("Show on 'Vec[Int32]' is staged"); `Arena`/
  `Pool`/`Id`/`Anchor` `.show()` and closure-element `Vec`
  were frontend `Show`-contract errors; `set(...)`/`map{...}`/
  `Queue` were frontend staged-literal/type errors. Fixture
  `revise_show_container_native.cat` (plain, empty, nested,
  owned/String/derived/tuple/Maybe elements, derive
  field/payload, generic, recursive, Range, ArenaError
  Ok/Foreign/Stale, long-Vec growth, repeated build/drop) is
  exact in the direct suite debug+release, the S22
  default-matrix row, and the target sanitizer subset;
  `revise_derive_show_workspace/` is exact cross-module with a
  container field; frontend fixture `derive_show_format.cat`
  tracks the forms. Pinned rejection with intact sentinel:
  `revise_fstring_derived_rejected.cat` (hand-written-Show
  element inside a derived container field, naming the
  element type). New G2 row `G2-SHOW-CONTAINER-NATIVE`
  `[diterima compiler]` (505 ID, 90 accepted); syntax appendix
  187 entries (110 N / 8 C / 67 R / 2 ?). No other label
  rises.

Gate numbers are recorded in the merge report for this slice.
