# `@derive(Show)` construction-form native (23 Dec 2026)

PRD section 22 point 3, format decided by ratified design decision on
2026-12-23: a derived `Show` prints exactly its construction
form. No format is invented beyond that decision, and the
forms outside the slice stay rejected by name.

- **Decision.** `@derive(Show)` renders a shape as
  `Point { x: 1, y: 2 }` and a choice as `ok(1)` / `none`
  (the variant name as declared), recursing through each
  field/payload's own `Show` with no extra quoting, so a
  `String`/`Char` field appears as itself. `@derive(Default)`
  on a choice stays rejected by name with a tutor to write
  the implementation by hand; the compiler does not choose
  the first variant. Both decisions are recorded in PRD
  section 22 point 3 (and point 11 for f-strings) and SPEC.
- **What lowers.** On the default backend, `Show.show` and
  f-string interpolation render builtin scalar/text/`Unit`
  plus `@derive(Show)` shapes and choices in construction
  form into an owned `String`: nested derived types, generic
  types at their concrete type arguments (`Box[Point]`,
  `Wrapped[Point]`), tuples `(7, true)`, and the builtin
  `Maybe`/`Result` choices (`Some(11)`, `Fail(bad)`) recurse
  the same way, including a `share` derived type rendered in
  the importing module. One predicate
  (`direct_show_supported` / `direct_show_blocker`,
  `admission_show.cpp`) is shared by admission and builder;
  rendering is outlined one `buffer(ptr)` function per type
  (the drop-glue pattern), each nested result a temporary
  freed exactly once after the assembly copies it, and the
  receiver is borrowed, never dropped by the rendering. A
  bound generic call (`show_it[T](value: ref T) with T: Show`)
  monomorphizes to the same rendering at the concrete type.
- **Empty shape literal.** A zero-size object (the temporary
  of `Empty {}`) now starts Live in admission's
  ownership-state verification: it has no bytes and no field
  stores to initialize it, so `Empty {}.show()` renders
  `Empty { }` instead of rejecting as used before
  initialization. This also admits plain empty-shape
  construction, which was rejected the same way before.
- **What stays staged, by name.** Container `Show`
  (`Vec`/`Array`/`Span`/`Set`/`Map`/`Queue` — no decided
  text form), a derived field/payload whose `Show` is
  hand-written (dispatching to that method from the derived
  rendering is not built; calling it directly, or
  interpolating `value.show()`, still works), an
  uninstantiated generic parameter, and `ArenaError` Show.
  The admission diagnostic names the innermost unsupported
  type. A field with no `Show` at all is already a frontend
  error at the derive, with the implement/derive/manual
  tutor. Derived choice `Default` rejects by design, naming
  the manual `implements ... with Default` route.
- **Evidence.** Probe before: derived shape/choice `.show()`
  and f-string interpolation passed `check` and were
  rejected at admission ("derived, container, and generic
  Show lowering is staged"); derived choice `Default` was
  rejected as staged with no decided variant. Fixture
  `revise_derive_show_native.cat` (plain, nested, generic,
  empty, `Unit`-field, tuple/Maybe/Result, temporary,
  bound-generic, and repeated build/drop rendering) is exact
  in the direct suite debug+release, the S22 default-matrix
  row, and the target sanitizer subset;
  `revise_derive_show_workspace/` is exact cross-module;
  frontend fixture `derive_show_format.cat` tracks the
  derive. Pinned rejections with intact sentinels:
  `revise_fstring_derived_rejected.cat` (container field),
  `admission_derive_show.cat` (hand-written-Show field),
  `revise_fstring_rejected.cat` (hand-written Show
  interpolation), `revise_builtin_show_default_rejected.cat`
  (derived choice Default, by design). New G2 row
  `G2-DERIVE-SHOW-NATIVE` `[diterima compiler]` (504 ID, 89
  accepted); syntax appendix 184 entries (107 N / 8 C / 67 R
  / 2 ?). No other label rises.

Gate numbers are recorded in the merge report for this slice.
