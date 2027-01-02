# `claw doc` renders share methods — 2027-01-02

The 33 inherent `share fn` methods of the ratified stdlib
surface (`File.*`, `BufferedReader`/`BufferedWriter.*`,
`StringBuilder.*`, `Metadata.*`, `IoError.*`, `DirEntry.*`)
were invisible to `claw doc`: their `///` comments sat inside
`implements` blocks, where the lexer treated them as ordinary
comments, and the renderer only knew top-level share items.
A dated method gated at call sites but had no doc block (the
`G2-COMPAT-EDITION` residual).

Now:

- A `///` directly above a method inside an `implements`
  block attaches to that method. The lexer produces the doc
  token only where it can attach — top level and directly
  inside `implements` — so a `///` in a method body, a shape
  body, or a contract body stays an ordinary comment, exactly
  as before. Annotations may sit between the comment and the
  method, as at top level.
- `claw doc` renders every inherent share method of a share
  shape/choice under its owner's heading, in declaration
  order: `## Owner.method`, the full signature (receiver
  `self`/`self: ref`/`self: ref mut`, parameter names and
  types, return type) in a `cat` fence, the method's `///`,
  and its `@since`/`@deprecated` dating line. This is the
  generic user surface, not a stdlib special case: any share
  shape/choice renders the same way, including a generated
  `@constructor` `new`.
- Anti-silent: every share method renders at least its
  signature, documented or not, and the owner block renders
  when it has share methods even if the owner itself has no
  `///`. An undocumented callable part of the public surface
  is never silently hidden. A `///` above a non-share method
  (contract implementations included — they export as a unit
  with shape and contract) or with no following method warns
  `CAT0007`, mirroring the top-level non-share/orphan rules.
  Undocumented top-level share items keep the existing
  omission rule; only methods changed.
- The method documentation travels on the exported binding
  in declaration order, so a library gate (`share import`
  item or whole module) renders re-exported methods with the
  identical signature line, `///`, and dating written at the
  origin.

Measured on the stdlib (basis `4ae61239`): before, the gate
and every module rendered 0 methods; after, the gate renders
all 33 (`StringBuilder` 10, `File` 9, `Metadata` 5,
`BufferedWriter` 3, `BufferedReader`/`DirEntry`/`IoError` 2
each) under its 42 items, and the module files render
`std.fs` 18 methods / 15 items, `std.io` 5/11,
`std.string` 10/4, `std.process` 0/7, `std.path` 0/5, with
no doc warnings.

Gate: product build (LLVM 23.1.3, `-j2`); frontend counted
2212 cases; ctest `compat-edition`; doc guards (appendix
203 entries 132N/7C/62R/2?, abstraction surface, diagnostic
codes, PRD doc-test); doc-command golden incl. the stdlib
33-method counts; lexer-comment gate; package tests.

Residual: contract methods and contract-implementation
methods do not render (not share items; the contract's own
documentation is the surface); a generic `implements` block's
bounds are not spelled in the method signature; shape fields
and choice variants still do not render.

Ledger: `G2-COMPAT-EDITION` residual updated (dated methods
now have a doc block); syntax appendix doc-comment entry
widened, entries unchanged at 203 (132N/7C/62R/2?).
