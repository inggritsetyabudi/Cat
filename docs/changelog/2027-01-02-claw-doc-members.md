# `claw doc` renders contract, field, and variant members — 2027-01-02

The claw-doc method lane left three public surfaces invisible:
contract methods, contract-implementation methods (including
the stdlib `Drop` implementations), `share` shape fields, and
choice variants (the whole `IoError`/`ProcessError` failure
surface). A generic `implements` block's bound clause was not
spelled either, so a rendered method could name a type
parameter nothing explained.

Now:

- A `///` directly above a member inside a declaration body
  attaches to that member: a method in `implements` or
  `contract`, a field in `shape`, a variant in `choice`. The
  lexer produces the doc token only where it can attach — top
  level and directly inside such a body — so a `///` in a
  method body or a nested block stays an ordinary comment.
  Annotations may sit between the comment and a contract
  method, as at top level.
- `claw doc` renders every public member of a share
  shape/choice/contract under its owner's heading, in
  declaration order: inherent `share fn` methods, contract
  methods, contract-implementation methods as
  `## Owner.method (Contract)` (never readable as an inherent
  callable), `share` fields, and choice variants. Each member
  renders its full signature in a `cat` fence, its `///`, and
  its `@since`/`@deprecated` dating line, documented or not.
- Signatures spell their context: a generic or contract block
  writes its `implements` header above the method line
  (`implements Box[T] with Greeter with T: Greeter`,
  `implements Box[T] with T: Greeter`), a field, variant, or
  contract method writes its owner header
  (`share shape Box[T]`, `share choice Mode`,
  `share contract Greeter`), and a generic function's bound
  clause is spelled after its return type.
- Anti-silent, both ways: a private field and an
  implementation of a private contract never render (neither
  is nameable by a reader), and a `///` on a private field, a
  member of a non-share choice/contract, or with no following
  member warns `CAT0007` instead of vanishing. A contract
  implementation attaches to its share type, or to its share
  contract when the type is not a shared item — the same
  primary owner in the defining module and through a library
  gate, so a gate re-exporting both shows it once,
  identically.
- Member documentation travels on the exported binding in
  declaration order, so a library gate (`share import` item or
  whole module) renders re-exported contract methods, fields,
  variants, and implementations with the identical signature,
  `///`, and dating written at the origin.

Measured on the stdlib (basis `2b81b550`, tree of main
`7d051f12`): the gate renders 63 members — the 33 inherent
methods, 28 choice variants (`IoError` 13, `IoErrorKind` 6,
`DirEntryKind` 5, `ProcessError` 4), and the two `Drop`
implementations (`File.drop (Drop)`,
`BufferedWriter.drop (Drop)`) — and the module files render
`std.fs` 43, `std.io` 6, `std.string` 10, `std.process` 4,
`std.path` 0, with no doc warnings. No stdlib shape has a
`share` field.

Gate: product build 222/222 (LLVM 23.1.3, portable clang
18.1.3/ninja after VM drift); frontend 2217 counted cases;
doc-command golden incl. contract/field/variant/generic-bound
members, private/orphan `CAT0007`, gate re-export, and the
stdlib 63-member counts; ctest `syntax-form-inventory`,
`frontend-inventory-audit`, `diagnostic-quality`,
`compat-edition` 4/4; package tests; appendix checker (203
entries 133N/7C/61R/2?), abstraction surface (75 items),
diagnostic codes.

Residual: a contract implementation whose type is shared but
whose gate re-exports only the contract does not render under
the contract (the type is its primary owner); derived
contract implementations (`@derive`) do not render; a
`///` on a contract implementation of a private contract, or
on an implementation whose type and contract are both
unshared, does not warn (the parser cannot know the surface
yet) and simply does not render.

Ledger: `G2-COMPAT-EDITION` residual updated; syntax appendix
doc-comment entry widened, entries unchanged at 203
(133N/7C/61R/2?).
