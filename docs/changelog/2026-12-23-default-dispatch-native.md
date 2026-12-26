# Hand-written `Default` dispatch native (23 Dec 2026)

PRD section 22 point 3. The residual named by the container
Show slice — hand-written-field `Default` dispatch staged by
name — is closed the same way hand-written `Show` dispatch
was: the method the programmer wrote is the type's `Default`,
reached from every construction context, not only a direct
call. No value is invented and no decision changes: derived
choice `Default` still rejects by design (ratified design decision, 2026-12-23:
no variant is chosen for the programmer).

- **What lowers.** On the default backend, a hand-written
  `implements ... with Default` type (shape or choice) is
  constructed by dispatching to its `default()` method
  exactly once per value, from an `@derive(Default)` field,
  an `Array` element (elementwise, left to right), a generic
  impl at concrete arguments (`implements Wrap[T] with
  Default with T: Default` reached only through a derived
  field is instantiated by the monomorphizer's Default scan,
  deduplicated with any direct call; the pattern is the
  method's return type, since `default()` has no receiver),
  a `T: Default` bound instantiation at a hand-written,
  generic-impl, or container-of-hand-written concrete type,
  and a `share` type across a module boundary (shared
  derived shape, local derived shape over the imported type,
  and bound instantiation). `Vec`/`Maybe` of a hand-written
  element stay the empty/`None` value and dispatch nothing.
  One predicate (`direct_default_supported` /
  `direct_handwritten_default`, `admission_builtin.cpp`) is
  shared by admission and builder; construction writes into
  the caller's slot (an indirect return constructs in place,
  a direct return is stored once), owned fields are built
  exactly once and dropped exactly once by the caller, and
  an unbound result still constructs exactly once so the
  method's side effects run, mirroring an unbound direct
  call. A direct `Type.default()` call is unchanged: it
  already lowered as an ordinary method call.
- **What stays staged, by name.** Derived choice `Default`
  (rejected by design, tutor manual implementation),
  `Set`/`Map`/`Queue`, view, `Id`/`Arena`/`Pool`/`Anchor`/
  closure, and uninstantiated generic-parameter `Default`;
  the admission diagnostic names the admitted surface
  including hand-written dispatch and the staged remainder.
  A generic `implements Wrap[T] with Default` whose body
  builds a generic shape literal stays a frontend rejection
  (`CAT0006`, generic shape literal in an `implements`
  block), as before; choice-shaped generic impls dispatch.
- **Evidence.** Probe before (basis binary): derived shape
  over a hand-written field, `Array`/`Vec`/`Maybe` elements,
  a hand-written choice field, and `make[Secret]()` through
  a `T: Default` bound all passed `check` and were rejected
  at admission ("generic-parameter and hand-written-field
  Default lowering is staged"), while a direct
  `Secret.default()` already ran. Fixture
  `revise_default_dispatch_native.cat` (derived field,
  elementwise `Array`, empty `Vec`/`None` `Maybe` dispatching
  nothing, generic-impl field, hand-written choice and empty
  shape, bound instantiations, owned `String` field,
  repeated construct/drop with exactly four Secret
  dispatches per `Holder`) is exact in the direct suite
  debug+release, the S22 default-matrix row, and the target
  sanitizer subset; `revise_default_dispatch_workspace/` is
  exact cross-module. Pinned rejection with intact sentinel:
  `revise_builtin_show_default_rejected.cat` (derived choice
  `Default`, by design). New G2 row
  `G2-DEFAULT-DISPATCH-NATIVE` `[diterima compiler]`
  (507 ID, 92 accepted); syntax appendix entry
  derive-shape-over-hand-written-`Default` R→N
  (113 N / 8 C / 65 R / 2 ? of 188 for this slice alone;
  combined integration batch 10 + MIR provenance tree: 114 N / 8 C /
  64 R / 2 ? of 188, ledger 507 ID = 92 / 291 / 124). No other
  label rises.

Gate numbers are recorded in the merge report for this slice.
