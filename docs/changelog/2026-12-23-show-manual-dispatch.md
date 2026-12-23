# Hand-written `Show` dispatch native (23 Dec 2026)

PRD section 22 points 3 and 11, closing the residual the
derived-Show slice named: a field/payload whose `Show` is
hand-written, an f-string interpolation of a hand-written
type, and a bound generic instantiated at a hand-written
type all dispatch to the manual method, producing exactly
the text a direct `value.show()` call produces — never the
construction form.

- **What lowers.** On the default backend, the shared Show
  predicate (`direct_show_supported` / `direct_show_blocker`,
  `admission_show.cpp`) treats a hand-written implementation
  as a leaf: `direct_manual_show_function` resolves it by
  exact identity (contract provenance `Show`, one borrowed
  `self` of the type itself with its module-qualified
  spelling, `String` return), so an inherent `show` without
  the contract never dispatches and same-named types in
  different modules never cross. The builder calls the method
  on the borrowed receiver exactly as a direct call lowers
  (address `self` for aggregates, indirect `String` result
  through a slot); the nested result is a temporary freed
  exactly once after the assembly copies it, and the
  receiver's owned fields are never dropped by rendering.
  Derived shape/choice fields and payloads, `Maybe`/`Result`
  payloads, generic derived types at concrete arguments,
  f-string interpolation, and `show_it[T](value: ref T) with
  T: Show` (including f-string interpolation of the bound
  parameter) all dispatch the same way. A manual method may
  render a derived type and a derived type may dispatch back
  to a manual one; recursion goes through the outlined Show
  glue and the method call, never inline expansion.
- **Generic and cross-module implementations.** A generic
  hand-written implementation (`implements Wrap[T] with Show
  with T: Show`) is instantiated at the concrete type a
  derived field, payload, interpolation, or bound receiver
  names: the monomorphizer walks the rendering type the same
  way admission's predicate recurses and instantiates the
  implementation template instead of dropping it, so the
  dispatch resolves even when nothing calls the method
  directly. The implementation crosses modules with its
  `share shape`; a share derived shape over a manual field
  and a local derived shape over an imported manual field
  both dispatch across the module edge. Overlap and orphan
  stay frontend errors exactly as the existing contract
  rules state (derive-plus-manual, generic-plus-concrete,
  and foreign-type-plus-`Show` implementations are rejected
  at the definition).
- **What stays staged, by name.** Container `Show`
  (`Vec`/`Array`/`Span`/`Set`/`Map`/`Queue` — no decided
  text form, and a hand-written implementation for one is an
  orphan the frontend rejects, as it is for builtin scalar
  and text types), view shapes (a manual implementation for
  one is not expressible today), `ArenaError` Show, and an
  uninstantiated generic parameter. The admission diagnostic
  names the innermost unsupported type and tutors the manual
  implementation route. Hand-written `Default` dispatch from
  a derived shape stays its own named residual.
- **Evidence.** Probe before: derived shape over a manual
  field, f-string interpolation of a manual type, a bound
  generic at a manual type (both `value.show()` and
  `f"[{value}]"` in the body), and a generic manual
  implementation named by a derived field/interpolation all
  passed `check` and were rejected at admission ("Show on
  '...' is staged; ... hand-written ... Show lowering is
  staged"); a direct `value.show()` call and a manual method
  rendering a derived type already executed. Fixture
  `revise_show_manual_native.cat` (manual shape/choice,
  derived field/payload/`Maybe`/generic-box dispatch, manual
  rendering derived, generic manual over scalar/derived/
  manual elements, bound generics, temporary interpolation,
  repeated build/drop rendering, receiver fields surviving)
  is exact in the direct suite debug+release, the S22
  default-matrix row, and the target sanitizer subset;
  `revise_show_manual_workspace/` is exact cross-module;
  frontend fixture `admission_derive_show.cat` tracks the
  derive. Pinned rejections with intact sentinels:
  `revise_fstring_rejected.cat` (container interpolation,
  repurposed from the manual case that now executes) and
  `revise_fstring_derived_rejected.cat` (container field).
  New G2 row `G2-SHOW-MANUAL-DISPATCH-NATIVE`
  `[diterima compiler]` (505 ID, 90 accepted); syntax
  appendix 188 entries (111 N / 8 C / 67 R / 2 ?). No other
  label rises.

Gate numbers are recorded in the merge report for this slice.
