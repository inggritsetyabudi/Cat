# Generic shape literal in a generic context native (23 Dec 2026)

PRD section 22 points 1-3. The residual that limited manual
generic `Default`/`Show` shape impls — a generic shape
literal inside a generic `fn`/`implements` block rejected
`CAT0006` — is closed at the semantic layer: the expected
type already names the type arguments, so the literal is
checked against the bounds at the definition and
monomorphized per concrete instantiation, exactly like the
hand-written concrete literal. No syntax changes and no
decision changes: a literal with no expected type, type
arguments spelled on the literal, and naming `Box[T]` in a
local annotation stay rejected by name with their tutors.

- **What lowers.** A generic shape literal whose expected
  type names the type arguments — the `Box[T]` return type
  of a generic function, generic constructor, or generic
  `implements` method (manual `Default` returning
  `Box { value: T.default() }`, `Self` included), a nested
  field type (`Outer[T] { inner: Box { ... }, items:
  [Box { ... }, ...], maybe: Some(...) }`), collection
  fields of `T` (`Vec[T]`/`Array[T, 2]` built inside the
  literal), an assignment target, an `if` branch, and an
  explicit generic call argument (`take[T](Box { ... })`) —
  executes exact on the default backend at scalar, owned
  (`String` moved in, dropped once), nested, and two-
  parameter (`Pair[T, U]`, including `swap` to `Pair[U, T]`)
  instantiations, from a derived holder dispatching into
  the manual generic `Default` impls, and across a module
  boundary where the literal is built in the defining
  module inside a `share` generic function and the manual
  generic `Default` impls. Field types are substituted with
  the type parameters themselves in sema; the existing
  monomorphizer rewrites the object/store-field/drop type
  spellings per instantiation, so admission and the builder
  see the concrete literal a programmer would have written.
  A field type mismatch is still an error at the definition
  (`expected T, got String`), a double move of an owned `T`
  field value is still `CAT0201`, and an unused generic
  template still does not poison a release build.
- **What stays staged, by name.** A literal with no expected
  type (`val boxed = Box { value: value }`, including an
  implicitly inferred generic call argument
  `take(Box { ... })`) rejects with a tutor naming the
  annotated concrete binding and the expected-type contexts
  that work; type arguments on the literal
  (`Box[Int32] { ... }`) and a local `Box[T]` annotation
  keep their named rejections; `@constructor` on a generic
  impl keeps its concrete-constructor tutor. A literal
  inside a closure checks from the `fn() -> Box[T]` expected
  type, but native lowering of an owned/aggregate closure
  signature stays staged by name at admission (the
  monomorph closure slice boundary).
- **Evidence.** Probe before on the base binary: manual
  generic `Default`, generic `fn`, generic constructor,
  nested, and `Pair[T, U]` literals all `error[CAT0006]`
  "cannot be built inside a generic function or
  `implements` block yet". After: the same probes check and
  execute exact debug+release;
  `revise_generic_shape_literal_native` and
  `revise_generic_shape_literal_workspace` exact
  debug+release in the direct suite,
  `revise_generic_constructor_literal` and
  `revise_generic_literal_closure` check-pass and
  `revise_bad_generic_literal_field_mismatch` check-fail in
  the frontend suite. Ledger +1 row
  `G2-GENERIC-SHAPE-LITERAL-NATIVE`; syntax appendix group 3
  gains one N entry (the `@constructor` generic entry stays
  R), total 115/8/64/2 of 189.
