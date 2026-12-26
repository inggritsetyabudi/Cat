# Monomorphization slice 3: closures mentioning a type parameter native (23 Dec 2026)

Slice A on PRD section 22 points 1-2 and 10 (ratified design decisions
decisions: `fn f[T]` with `with T: Contract` checked at the
definition, monomorphized, no specialization; closures borrow
by default, `move` takes ownership). Fast/Safe/Simple: one
outlined copy per concrete instantiation, no dynamic dispatch,
and the instantiated closure goes through the exact
admission/builder path a hand-written concrete closure takes.

- **What lowers.** On the default backend, slice 1-2's LIR
  monomorphization (`monomorphize_direct_program`) now also
  instantiates a closure created inside a generic free
  function or generic-impl method when it mentions a type
  parameter -- in its captures (borrow or `move` of a `T`
  value, `Vec[T]`/`Array[T, N]` included), in its signature
  (`fn(T) -> T` inferred from the return type, a captured
  `fn(T) -> T` parameter), or only in its body (`T.default()`
  with no captures, bound `Show`/`Default`/user-contract
  method calls, an f-string interpolation, a nested generic
  call). Mention detection is transitive through nested
  closures, the copy is keyed by only the parameters it
  mentions and deduplicated with the same mangled-suffix
  discipline as a template copy, nested closures instantiate
  recursively, and generic/bound calls inside the closure
  resolve against the substituted types (a user contract to a
  concrete implementation, a generic-impl contract method, a
  `ref mut self` bound method on a mutated `move` capture).
  Borrow captures stay local under the existing escape proof;
  `move` captures own their heap environment when the closure
  is returned, stored in a `Vec` or a shape field, or mutated
  through its environment slot (assignment to `T.default()`,
  a bound `bump()`), dropping exactly once. Cross-module
  `share` generic functions instantiate their closures in the
  defining module. A closure mentioning no parameter stays
  shared between instantiations, and an unused generic
  template's closures still drop with it. One concrete
  closure boundary moved with it: a `ref self` method call on
  an owned capture (`cat.describe()` inside a closure) is a
  read-only lend of the per-call copy, not a move out of the
  environment, so admission now admits it generic and
  concrete alike; `ref mut self` and owned `self` still
  reject by name.
- **What stays staged, by name.** Capturing a `ref T` (or
  `ref Box[T]`) carrier -- borrowed storage, exactly like a
  concrete `ref Int32` capture -- and an owned closure
  signature instantiated at an owned type argument
  (`fn(String) -> String`), exactly like the hand-written
  signature; the instantiated-signature rejection now names
  the closure-signature boundary and the scalar/Str way that
  works today. Local annotations naming a parameter
  (`|x: T|`, `val f: fn(T) -> T`) stay frontend rejections
  with the inference tutor. Polymorphic recursion past the
  128-instantiation cap (closure copies count toward it) and
  unresolvable Float128/view/raw type arguments keep their
  named rejections. Nothing is silently shared, dispatched,
  or miscompiled.
- **Evidence.** Probe before (basis binary): `claw check`
  passed borrow/move-capture, `fn(T) -> T` return,
  `T.default()`-only-body, nested, stored, mutated,
  user-bound, f-string, generic-call-inside, and
  generic-method closure programs while native admission
  rejected each by name as a staged closure mentioning a type
  parameter (the body-only form with a misleading
  generic-parameter `Default` reason inside the outlined
  body); a `fn(T) -> T` parameter with a concrete closure at
  the call site already executed. After: all execute exact.
  Fixture `revise_monomorph_closure.cat` is exact in the
  direct suite debug+release, the S22 default-matrix row, and
  the target sanitizer subset; the cross-module workspace
  fixture covers `share` closure instantiation;
  `closure_type_param.cat` pins the frontend form.
  `revise_monomorph_staged.cat` now pins the carrier-capture
  boundary and
  `revise_monomorph_closure_owned_signature_rejected.cat`
  the owned-signature boundary, sentinels intact. New G2 row
  `G2-MONOMORPH-CLOSURE-NATIVE` `[diterima compiler]` (ledger
  89/504 -> 90/505); no other label rises. Syntax appendix
  group 8 gains one N entry (186 entries, N109/C8/R67/?2 ->
  N110/C8/R67/?2 of 187).

Gate numbers are recorded in the slice report for this slice.
