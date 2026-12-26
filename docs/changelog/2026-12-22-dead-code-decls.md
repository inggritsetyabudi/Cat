# Dead code CAT0301: unused private declarations — 22 December 2026 (local)

the ratified dead-code rule (19 Dec: amber `warning[CAT0301]` in
check/debug, `error[CAT0301]` in `--release`, rejected until
fixed) now covers declarations that were previously silent in
every profile, release included: a private `shape`, `choice`,
`contract`, or `static` with zero reachable references, a static
`Pool` never claimed with `take()`, a `@derive` shape nothing
references, a field of a reachable private shape that reachable
code never reads, and a variant of a reachable private choice
that reachable code never constructs. Because release promotes
the warning to an error, the analysis stays conservative toward
false negatives.

## Implementation

- New `compiler/claw_driver/driver_dead_code_decls.cpp`: one
  reachability graph holding callables and declarations
  together, so a declaration referenced only from dead code is
  itself dead (cascade), and a static initializer only keeps
  what it references alive when the static is reachable. The
  existing function/method graph treats a static the same way
  now instead of as an unconditional root.
- Roots: `main`, `share` declarations (a private type leaked
  through a `share` signature is referenced there), `@test` and
  body-less foreign functions, contract-implementation and
  `share` methods (dispatch through a bound, an operator, an
  f-string `Show`, or another module), and every `implements`
  block's target and contract. `@derive` is not a root for its
  own type; it marks the contracts it names.
- References are marked where they resolve, not by raw name
  counting: a type name in a type position (parameter, field,
  payload, return, generic argument, bound, cast target,
  `static`), a shape literal name, an `implements` target or
  contract, a `with` bound contract, a variant tag constructed,
  picked, or tested with `is` (the choice name may never be
  written at the use), and a value name that does not resolve
  to a local binding. A local binding or a type parameter
  shadowing a declaration's name is not a reference to it.
  Dead branches and unreachable tails are pruned with the same
  shared divergence helpers as the binding analysis
  (`driver_dead_code_diverge.cpp`, extracted from
  `driver_dead_code.cpp`); `raw` blocks count the references
  written in them. Member names (`.name`) and a variant tag
  shared by several choices still over-approximate use.
- Field guard, proven against semantic analysis: `share`
  fields are exempt (another module may read them through a
  leaked value; reading a private field cross-module is
  rejected), a shape with `@derive(Show)` is exempt (the
  derived `show` reads every field; an f-string or bound
  dispatch needs no written call), and view-shape fields are
  exempt for now. Aggregates have no comparison or printing
  without a written `equal`/`show` method — an inherent `show`
  does not satisfy an f-string — and those bodies are in the
  graph, so no implicit field read hides outside it. A plain
  `=` assignment to the field is a write, not a read; compound
  assignment and borrowing the field read it.
- Variant guard: handling a variant in `pick` or testing it
  with `is` is not construction; a choice with
  `@derive(Default)` is exempt (which variant a derived
  `default` builds is not decided yet), and variants of a
  `share` choice are exempt with the choice (another module
  that imports it constructs them by bare tag, verified
  cross-module). No `@allow` or `_name` escape was invented:
  removing the declaration, using it, or marking it `share`
  are the tutored fixes, and `_`-prefixed field/static/variant
  names are rejected by semantic analysis anyway.
- Diagnostics are English with a tutor `= help:` line and name
  no lifetime, e.g. `warning[CAT0301]: unused private shape
  'Point': it is never referenced from 'main', a 'share'
  declaration, or any other entry point in this module.` plus
  `= help: remove it, use it from reachable code, or mark it
  'share' if other modules should use it.`

## Fixtures and corpus sweep

- New `revise_dead_code_decls.cat` (every reported form,
  including the cascade through a dead function and shadowing
  that is not a reference) and `revise_dead_code_decls_clean.cat`
  (share-signature leak, `implements`/bound contract, variant
  tags, derived `Show` fields, `take()`, guard exemptions — no
  CAT0301), registered in the frontend suite. The older
  dead-code fixtures pin their new sub-declaration diagnostics
  (`right` in `revise_dead_code.cat`; `on`/`off` and
  `Box.value` in `revise_unused_method.cat`).
- Sweep of all 1,151 `.cat` fixtures under `compiler/claw_tests`
  (old vs new binary, CAT0301 lines): 258 new diagnostics in
  183 files before fixture repair. The 23 fixtures the product
  suites build in `--release` (or otherwise pin) were repaired
  to actually use the dead declaration — construct the variant,
  read the field/link, use the shape — with stdout unchanged,
  so no pinned stdout moved (one HIR golden regenerated for
  the added lines in `revise_tuples.cat`). Remaining 232 diagnostics in
  160 files are recorded, not hidden: 105 in negative
  `revise_bad_*`/`bad_*` fixtures and 9 in rejected-fixture
  cases, where the declaration is scaffolding for the pinned
  rejection and the warning is harmless; 19 in the dead-code
  fixtures themselves, pinned above; and 99 in 58 check-only
  scaffolding fixtures (owned-shape layout/drop cases,
  bare-name resolution cases, name-case and boundary cases)
  whose declaration exists to exercise semantic resolution or
  layout rather than to be used. No rule was weakened for a
  fixture.

## Gate

Toolchain check shows the usual drift (no `/usr/bin/clang` 18;
LLVM SDK 23.1.3 in `workspace/tools` is present and was used
for both the compiler and `llvm-config`). Product build with
0 warnings; frontend suite green; product ctest 12/12
(including native-direct and native-direct-lld exact
debug+release runs and the default matrix). SPEC dead-code
section, STATUS dead-code row, and the frontend syntax
inventory updated to the exact scope above.

Residual, honestly: fields of `share`/view shapes are not
reported; member-name and shared-tag marking over-approximate
use (false negatives); a private type leaked through a `share`
signature in a workspace module is a semantic error today, so
that root only fires in single-file units; contract methods
remain dispatch roots and are never reported.
