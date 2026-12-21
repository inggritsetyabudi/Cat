# 2026-12-18 Same-name shape/choice/static identity across modules

Bounded scope: nominal identity for shapes, choices, and statics that
share a spelling across modules, plus the semantic holes that identity
exposed. No new syntax, no Arena/Char/Unit/collections/foreign
decision, and no milestone or bug-free claim.

## Problem

Functions already resolved by module-qualified symbol, but shapes,
choices, and statics did not. Two modules could each declare
`shape Point`, `choice Tag`, or `static limit`, pass `claw check`, and
then fail in both backends ("duplicate or ambiguous shape declaration
'Point'", "duplicate static name 'limit'"). Worse, semantic analysis
looked declarations up by bare name, so it silently used the wrong
module's declaration: field access could read a field that exists only
on the other module's `Point`, `pick` could accept the other module's
`Tag` variants, and a local method could be called on a same-spelled
shape from another module whose layout lacks the fields the method
reads. A module-private `static` was also reachable as `left.secret`
through a module alias and only failed later in the backend with a
confusing message. Constructing an imported shape through an import
alias (`LeftPoint { x: 5 }`) produced a value the checker then
rejected as the wrong type, and same-spelling mismatches reported the
useless "expected Point, got Point".

## Change

- Nominal identity is the module name everywhere
  (`src.left::Point`), matching linkage symbols. MIR type strings
  carry the qualified identity (`describeQualified()`); diagnostics
  name the origin module (`Point (from src.left)`) only where the
  spelling alone would mislead. The builtin `Result`/`Maybe` template
  stays one global type with no identity; a same-named choice with any
  other shape is a distinct nominal type.
- Semantic registries are keyed by identity
  (`shapesByIdentity`/`choicesByIdentity`). A type that carries an
  identity resolves only to that declaration — never to a same-named
  declaration from another module — so fields and variants stay
  private until the type itself is imported, and the diagnostic says
  to import it by name.
- Shape literals, `implements` receivers, method lookup, and operator
  methods all carry and check the receiver identity, so a method or
  operator never crosses to a same-spelled type from another module.
- Both backends (default `llvm-direct-lld` and legacy
  `--native-backend=clang`) register declarations by symbol; a bare
  name resolves only when it is unique, and an ambiguous bare name
  resolves to nothing rather than to an arbitrary module. Static
  references resolve in the referencing function's module. Duplicate
  symbols are still rejected.
- Reading a non-callable member through a module alias (`left.secret`,
  `left.Point`, `left.make_point` as a value) is rejected in semantic
  analysis with an English tutor diagnostic; statics stay
  module-private and the hint suggests a shared getter function.

## Evidence

- New fixture `compiler/claw_tests/semantic/fixtures/revise_same_name_cross_module`:
  two modules with same-named `Point` (different fields), `Tag`
  (different variants), generic `Box[T]` (different layout), and
  `static limit` (different values), plus alias construction and
  field access. Exact stdout `1/22/5/5/4/7/10/30/1/102/111/222` on
  the default backend and on `--native-backend=clang`; registered in
  the frontend, native, and direct-LLD suites.
- Negative fixtures pin the silent-wrong cases:
  `revise_bad_same_name_field_cross_module`,
  `revise_bad_same_name_pick_cross_module`,
  `revise_bad_same_name_assign_cross_module`,
  `revise_bad_same_name_method_cross_module`, and
  `revise_bad_module_static_access`.
- MIR goldens updated only where type spellings became qualified
  (every changed line carries the module identity; builtin
  `Result`/`Maybe` spellings are unchanged).
- Gate: frontend 513 counted cases, MIR goldens and MIR check,
  backend suite, native legacy suite, and product ctest 8/9 with the
  composition suite passing under `CLAW_SANITIZER_CLANG=clang-18`
  (the default `clang-23` on this machine lacks the ASan runtime, an
  environment gap, not a code failure).

## Honest boundaries

Methods and contracts are still not exported across modules: an
`implements` block is usable only in its own module, and this change
only stops a local method from silently applying to another module's
same-spelled type. There is no qualified type syntax
(`left.Point` as a type); import the type by name or alias. Fields
and variants of an imported type are visible only when the type
itself is imported. Verified on GNU/Linux x86_64 only.
