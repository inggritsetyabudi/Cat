# Sealed MIR fallbacks (22 Dec 2026)

Frontend-first slice closing the silent MIR fallback classes the
frontend inventory recorded, following the `<expr>` seal:

- **Unit static.** `static marker: Unit = ()` printed
  `mir.static marker: Unit = <unknown_init>` and flowed into LIR
  unchanged (the backend ignored it, so the IR contract lied).
  The empty-tuple literal now lowers to the same `unit` value
  every other Unit expression carries, in MIR and LIR.
- **Named internal errors instead of placeholders.** Every
  remaining silent fallback is a `DiagnosticError` naming the
  unhandled form ("internal error: MIR has no lowering for this
  statement / declaration / static initializer / assignment
  target / call target / binary operator / empty pick / stop or
  skip with no enclosing loop"), in the same shape as the
  expression seal. Each path was audited unreachable for a
  sema-accepted program: sema admits exactly the static literal
  forms MIR lowers (plus `Pool.new`), rejects non-name/field/index
  assignment targets and `stop`/`skip` outside loops, requires a
  pick branch, and `and`/`or`/`is` lower before the operator-name
  table. `implements`/`contract` declarations and foreign
  functions keep their explicit no-MIR-declaration form.
- **Real callee names.** `Arena[Node].new()` and
  `Pool[Node, 4].new()` printed `call <callee>.new()`; the
  parameterized callee now spells its type arguments. A call
  target with no name at all is the sealed internal error above
  (closure-valued and method callees lower through their own
  paths first).
- **mir-check placeholder finding.** Any `<...>` token left in a
  MIR name, type, value, callee, label, or static initializer is
  a `placeholder-value` note finding in `claw mir-check`
  (quoted string literals are user data and exempt). Severity is
  note, never definite: the reachable case today, a closure-field
  call result typed `<unknown>` (`make().f(41)`), is a staged
  shape backend admission already rejects by name, so the
  finding keeps the placeholder visible without inventing a
  second staged diagnostic or blocking the LIR dump. Fixing that
  call's result type belongs to the closure-field slice.

Evidence: probe before, `static marker: Unit = ()` carried
`<unknown_init>` through MIR and LIR with a clean mir-check, and
the closure-field call reported `definite=0 notes=0`; after, the
static reads `= unit` in both IRs and mir-check reports the
`<unknown>` placeholder notes with `definite=0`. Fixtures
`compiler/claw_tests/ir/fixtures/static-unit.cat` and
`closure-field-call.cat` run in the mir-check suite, and the
placeholder scan has hand-built-MIR unit coverage in
`mir_analysis_tests.cpp` (including the string-literal exemption).
No G2 label is promoted by this slice.

Gate numbers are recorded in the merge report for this slice.
