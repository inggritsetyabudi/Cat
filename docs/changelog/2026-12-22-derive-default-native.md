# `@derive(Default)` shape and container Default native (22 Dec 2026)

Lane B slice on PRD section 22 points 1-3 (generic/derive
native), frontend-first and Simple: the one `Type.default()`
way now executes for every type whose default value the
frontend contract facts already pin, and nothing whose value
would have to be invented.

- **What lowers.** On the default backend, `Default.default`
  now constructs, field-by-field, an `@derive(Default)` shape
  — including a generic shape at its concrete type arguments
  (`Box[String].default()`, the monomorphized field types the
  LIR already carries) — plus containers: empty `Vec` (the
  empty-literal header, so `push` growth and drop see the
  proven shape), elementwise `Array`, and `None` `Maybe`
  (the frontend fact: `Maybe[T].default()` is `None` for
  every `T`). This sits on the existing builtin scalar/text/
  `Unit` zero value. Owned fields (`String`, `Vec`, nested
  derived shapes) are constructed exactly once into a stack
  slot and dropped exactly once by the caller, the same
  result-identity pattern as choice construction.
- **One definition.** Admission and builder share
  `direct_default_supported` (`admission.h`), so the admitted
  surface cannot diverge from the constructed surface. The
  predicate mirrors the frontend contract facts: a `Vec`/
  `Array` element must itself be Default-supported, a shape
  must carry `@derive(Default)` and every field must be
  supported, with a cycle guard for malformed LIR.
- **What stays staged, by name.** Derived `Show` (its text
  format is not decided — no format is invented here),
  derived `choice` `Default` (which variant is the default
  is not decided), `T.default()` on a generic parameter
  (generic-function monomorphization is its own slice), and
  a derived shape whose field's `Default` is hand-written
  (dispatching to that method from the derived construction
  is not built; calling it directly still lowers as an
  ordinary method). The admission diagnostic names the
  admitted surface and the staged remainder.
- **Evidence.** Probe before: `Point.default()` on an
  `@derive(Default)` shape and `Vec[Int32].default()` were
  rejected at admission ("derived, container, and generic
  Default lowering is staged") while `claw check` passed.
  Fixture `revise_derive_default_native.cat` (plain, nested,
  and generic derived shapes; owned `String`/`Vec`/`Array`/
  `Maybe` fields; push after default; direct container
  Default; return-by-value; repeated construct/drop; a
  recursive `Tree { kids: Vec[Tree] }` whose empty Vec is the
  base case; empty and `Unit`-field shapes) is
  exact in the direct suite debug+release, the S22
  default-matrix row, and the target sanitizer subset.
  `revise_builtin_show_default_rejected.cat` is now the
  derived-choice rejection and `admission_derive_show.cat`
  the derived-Show rejection, both pinned with intact
  sentinels. A cross-module `share shape` with
  `@derive(Default)` also constructs in the importing module
  (probed in a workspace), and a derived shape over a
  hand-written-`Default` field is rejected by name while the
  direct hand-written call still lowers. New G2 row
  `G2-DERIVE-DEFAULT-NATIVE`
  `[diterima compiler]`; no other label rises.

Gate numbers are recorded in the merge report for this slice.
