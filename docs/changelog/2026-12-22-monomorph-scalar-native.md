# Monomorphization slice 1: scalar generic functions native (22 Dec 2026)

Slice 4 on PRD section 22 point 1 (the ratified design decision:
`fn f[T]` with `with T: Contract`, checked at the definition,
monomorphized, no specialization). Fast/Safe/Simple: one copy
per concrete instantiation, no dynamic dispatch, and the
instantiated body goes through the exact admission/builder
path a hand-written concrete function takes.

- **What lowers.** On the default backend, a generic free
  function that is actually called at concrete scalar type
  arguments (integer widths, `USize`, `Bool`, `Char`,
  `Float32`/`Float64`, `Unit`) whose bounds are only the
  builtin `Show`/`Default`/`Send`/`Sync` contracts and whose
  signature is concrete or exactly `T` / `ref T` / `ref mut T`
  is monomorphized on LIR before admission
  (`monomorphize_direct_program`): type-parameter tokens are
  substituted in every type spelling, `value.show()` and
  `T.default()` become the builtin scalar calls, ABI pass
  kinds are recomputed for the substituted scalar/borrow/Unit
  types, and the call is rewritten to a direct call to the
  copy (`name$mono$Int32`). Instantiations deduplicate by
  template symbol + type arguments, nested generic calls
  instantiate recursively against the substituted arguments,
  and plain recursion reuses its own copy. Overflow checks,
  drop instructions, and ownership facts in the body carry
  over unchanged and are revalidated by admission on the
  concrete copy.
- **Unused templates no longer poison builds.** A generic
  function or generic-impl method that nothing calls (plus
  closure bodies outlined only from it) is dropped before
  admission, so a program that only reads `box.value` builds
  even beside an unused `implements Box[T]` method. Dead-code
  reporting stays the frontend's job (warning in debug, error
  in release); `share` templates stay silent and simply do
  not emit.
- **What stays staged, by name.** Generic methods (a method
  of a generic `implements` block called on a concrete
  receiver), owned/aggregate/text type arguments, user
  contract bounds, nested generic signature types
  (`Span[T]` parameter, `Maybe[T]` return), closures that
  mention a type parameter, and polymorphic recursion past
  the instantiation cap. Each rejection names the reason and
  the way that works today; nothing is silently shared,
  dispatched, or miscompiled. Constructing `Box[T]` with an
  expected type (`val box: Box[Int32] = Box { value: 7 }`)
  already worked frontend+native and is exercised by the
  fixture; the no-expected-type and spelled-literal forms
  keep their tutor diagnostics from the earlier slice.
- **Evidence.** Probe before: `claw check` passed scalar,
  Show/Default-bound, and unused-method programs while native
  admission rejected every generic template by name
  (`admission_generic_call.cat` was the pinned default-matrix
  rejection). Fixture `revise_monomorph_scalar.cat` (several
  instantiations of one template, deduplicated repeats,
  explicit type arguments, two type parameters, nested calls,
  plain recursion, `Show`/`Default` bounds, `ref mut`
  parameter, unused generic function + generic-impl method
  beside a field read) is exact in the direct suite
  debug+release, the S22 default-matrix row, and the target
  sanitizer subset. `revise_monomorph_staged.cat` (owned
  `String` type argument) and
  `generic_contracts/admission_generic_method.cat` are the
  pinned rejections with intact sentinels. New G2 row
  `G2-MONOMORPH-SCALAR-NATIVE` `[diterima compiler]`
  (ledger 86/501 → 87/502); no other label rises.

Gate numbers are recorded in the slice report for this slice.
