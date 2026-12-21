# Cross-module method export and shape-literal locality (21 Dec 2026)

Probe P9 from the frontend inventory: a shape literal in an
importing module passed check, violating PRD section 1, while the
legal path `Point.new(...)` from the importer was rejected. Both
halves are now closed together, export first, then the rejection.

- `share fn` inside an inherent `implements` block exports that
  one method with its shape. The block as a whole stays
  unshareable (`share implements` is still rejected by name), and
  non-shared methods stay module-local: calling one from another
  module is the ordinary unknown-method diagnostic.
- A shared shape also exports its generated `@constructor`
  `new(...)`, so `Size.new(...)` works from an importer without
  hand-written boilerplate. The generated literal still lives in
  the defining module.
- Exported methods register under the imported (possibly aliased)
  name, so `LeftPoint.new(...)` and `point.sum()` resolve like a
  local method, while the signature identity keeps the defining
  module for linkage. Same-named shapes in different modules keep
  separate method sets.
- A shape literal outside its defining module is now rejected in
  sema with a tutor hint pointing at `Type.new(...)` or a shared
  factory function. View shapes are exempt for now, not by
  design: whether they follow the same rule is still an open
  decision, their scoped fixtures construct them cross-module,
  and `@constructor` does not support view shapes yet.
- Contract implementations are not exported by this slice:
  cross-module contract export (`share contract`) remains an open
  decision and is still rejected by name, not half-supported.
  The same honesty applies to `share fn` itself: inside a
  contract implementation, or on a shape that is not a
  `share shape` of the defining module, it would silently export
  nothing, so sema rejects it by name with a tutor hint.

Fixtures: `revise_cross_module_methods` (frontend + native,
stdout `7`, `14`, `11`), `revise_bad_cross_module_shape_literal`,
`revise_bad_cross_module_private_method`,
`revise_bad_share_method_contract_impl`,
`revise_bad_share_method_unshared_shape`; the same-name fixture
now constructs through `LeftPoint.new(...)` /
`RightPoint.new(...)` with unchanged stdout.
