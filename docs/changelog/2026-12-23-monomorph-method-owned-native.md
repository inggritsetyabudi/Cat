# Monomorphization slice 2: generic methods and owned type arguments native (23 Dec 2026)

Slice A on PRD section 22 points 1-2 (the ratified design decisions:
`fn f[T]` with `with T: Contract` checked at the definition,
monomorphized, generic `implements` with the orphan rule, no
specialization). Fast/Safe/Simple: one copy per concrete
instantiation, no dynamic dispatch, and the instantiated body
goes through the exact admission/builder path a hand-written
concrete function or method takes.

- **What lowers.** On the default backend, slice 1's LIR
  monomorphization (`monomorphize_direct_program`) now admits
  the rest of the concrete surface. A generic method — inherent
  or contract `implements` block, including a fixed impl
  argument (`implements Pair[T, Int32]`) — called on a concrete
  receiver is resolved by receiver type + member + contract +
  arity (exact symbol first when the receiver type is
  module-qualified; a unique program-wide implementation covers
  the orphan case), its substitution is unified from the `self`
  pattern so fixed arguments bind only their parameters, and
  the call becomes the direct call a hand-written concrete
  method call already is, receiver as first argument. Generic
  free functions and methods instantiate at owned, aggregate,
  and text type arguments (`String`, a user shape,
  `Box[String]`, `Vec[Int32]`, `Maybe[String]`, tuples, spans),
  with nested generic signature types (`ref Vec[T]` parameter,
  `Maybe[T]` return, `ref Box[T]`) admitted when the
  substituted type resolves natively. ABI pass kinds are
  recomputed from admission's own type resolution (scalar /
  borrow / direct up to two pointer slots / indirect beyond),
  so the copy's signature matches the hand-written concrete
  equivalent exactly; drop instructions and ownership facts in
  the body carry over and are revalidated by admission on the
  copy. User contract bounds lower when their method calls
  resolve — to a concrete implementation (`hello[T: Greeter]`
  at `Cat`, `use_double[T: Double]` at `Int32`) or to a
  generic-impl method (`describe_it[T: Describe]` at
  `Box[Int32]`) — because the frontend already proved bound
  satisfaction at the call site and checked the body against
  the bounds at the definition. Method calling method, plain
  method recursion, `ref`/`ref mut`/owned `self`, deduplication
  per instantiation, nested generic calls from generic methods
  and vice versa, and cross-module `share` generic methods all
  execute. Mangled suffixes escape underscores and punctuation
  so distinct type arguments never share a symbol; scalar
  spellings keep their slice-1 form.
- **What stays staged, by name.** A type argument or
  substituted signature type admission cannot resolve natively
  (Float128, view, raw), a generic method whose implementation
  does not resolve or is ambiguous across modules, closures
  that mention a type parameter, and polymorphic recursion
  past the 128-instantiation cap (now rejected by the cap
  itself, not by a deeply nested type failing to resolve).
  Derived/container `Show` keeps its own named admission
  rejection, including through a `Show` bound at a derived
  type. Nothing is silently shared, dispatched, or
  miscompiled; unused generic templates still drop so they
  cannot poison a build.
- **Evidence.** Probe before (slice-1 binary): `claw check`
  passed generic-method, owned-`String`, owned-shape, and
  user-bound programs while native admission rejected each by
  name (generic methods staged; owned type argument staged;
  user contract bound staged). After: all execute exact.
  Fixture `revise_monomorph_method_owned.cat` (inherent and
  contract generic methods, fixed impl argument, method
  calling method, method recursion, `ref`/`ref mut`/owned
  `self`, owned/aggregate/text type arguments, nested generic
  signatures, user bounds to concrete and generic-impl
  methods) is exact in the direct suite debug+release, the S22
  default-matrix row, and the target sanitizer subset;
  `admission_generic_method.cat` and `generic_implements.cat`
  now execute exact in the direct suite instead of pinning a
  rejection, and the cross-module workspace fixture covers a
  `share` generic method at an owned type argument.
  `revise_monomorph_staged.cat` now pins the closure boundary
  with an intact sentinel. The generics example runs the
  method + owned forms. New G2 row
  `G2-MONOMORPH-METHOD-OWNED-NATIVE` `[diterima compiler]`
  (ledger 87/502 → 88/503); no other label rises. Syntax
  appendix group 3: the generic-`implements` entry moves
  C → N (181 entries, N102/C9/R68/?2 → N103/C8/R68/?2).

Gate numbers are recorded in the slice report for this slice.
