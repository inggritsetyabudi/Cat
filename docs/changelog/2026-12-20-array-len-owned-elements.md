# Array.len/is_empty + owned Array element drop glue (20 Dec 2026)

PRD section 22 point 5, next lowering slice: `Array[T, N]` now
admits owned elements natively, and `Array.len()`/`is_empty()`
join the sized-method surface.

- `Array.len()` is the compile-time `N` and `is_empty()` is
  always false (`N >= 1`): sema registers both beside
  Str/String/Span/Vec, admission accepts the Array receiver,
  and the builder emits the constant without materializing the
  receiver or extracting a header field, so plain, owned,
  field, `ref`, parameter, temporary, and nested-scan-row
  receivers all take the same path. Arity errors keep the
  ordinary diagnostic (`Call to 'values.len' expects 0
  arguments, got 1`).
- `Array[T, N]` admits exactly when `T` resolves natively,
  including drop types (String, shape, choice/`Maybe`,
  `Anchor`, `Arena`, plain-element `Vec`, nested `Array`);
  `owned_drop` follows the element. Borrowed elements (`ref T`,
  `Str`, `Span`, view shapes, ref payloads) and `Unit` stay
  rejected, and `Vec`/`Span` keep the plain-scalar/`Id[T]`
  element boundary, so owned `Vec`/`Span` elements still reject
  by name at admission. `Array[Vec[String], 1]` now names the
  Array element boundary instead of only the nested Vec.
- Drop glue drops owned elements exactly once in reverse index
  order, recursing through nested arrays, shapes, choices,
  `Anchor`/`Arena` (including a recursive shape through
  `Array[Arena[Tree], 1]`), and plain-element Vecs. Indexed
  store bounds-checks first (out-of-range traps before any
  drop), materializes the new value, drops the old element,
  then stores. `replace(i, v)` over owned Array elements moves
  the old element out and the new value in, dropping neither.
- `scan` over owned elements binds `ref T` at the element
  address inside the owner, never a shallow copy; field reads
  through the borrow reach the element.
- Temporary-owner projections no longer double-drop: an owned
  field/index projection (`make()[0].clone()`,
  `anchor.get()[i].len()`, scan over a temporary holder's
  field) defers the temporary owner's drop to the projection's
  last use and is never dropped itself. This also fixes the
  pre-existing shape-field form (`make_holder().name.len()`).

Fixtures: `revise_array_len_is_empty`,
`revise_array_owned_elements` (store/replace kept and
discarded, nested, shape field reassigned, whole move with
early return, return by value, scan field reads, stop/skip,
Maybe/Vec/Anchor/Arena/choice elements, temporary
projections, recursive `Array[Arena[Tree], 1]`),
`revise_array_drop_element` and `revise_replace_owned` (the
former pinned rejections, now positive), owned replace/store
bounds-defect traps, and pinned rejections for owned
Vec/Span elements and `Array[Vec[String], 1]`. The owned
fixture joins the default-matrix target-sanitizer subset.

Gate (local, SDK clang++ 23.1.3): product build 0 warnings,
frontend 745 counted cases, ctest product 12/12, default
matrix 26 rows / 84 exact runs / 15 defect traps / 32 pinned
rejections / 10 target-sanitizer (ASan/UBSan/LSan) runs, direct
sweep PASS=128 BUILD-FAIL=15 TIMEOUT=0 total=143. Sanitizer
scope is the matrix subset relink (program IR + runtime IR);
the compiler's own ASan/UBSan build is the separate CI job.
