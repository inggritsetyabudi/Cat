# Dead-code bindings, HIR static/share, silent-fallback seal (22 Dec 2026)

Frontend-first slice closing three proven gaps from the syntax
inventory audit:

- **CAT0301 bindings.** Unused parameters (except the `self`
  receiver; assigning through a `ref mut` parameter counts as a
  read), closure parameters, scan item/index bindings, nested
  pattern bindings (payload/tuple elements), and try
  success/failure bindings are now reported like unused locals:
  amber warning in check/debug, error in `--release`. A bare name
  at the top of a `pick` branch is not reported (it may be a
  variant tag such as `None`), and neither is a capitalized nested
  name or one matching a variant declared in the module, because
  dead-code analysis runs on the AST before semantic analysis
  rewrites tags. `_` remains the intentional-unused marker
  (`_name` is not legal Cat). Fixtures whose bindings were
  genuinely unread were renamed to `_`; the tuple-destructuring
  fixture instead reads its named bindings so its drop-timing
  coverage is unchanged. No design decision is taken here beyond
  completing the ratified dead-code rule (19 Dec) to these binding
  forms; unused imports/shapes/choices/statics/methods remain
  unreported and recorded as gaps.
- **HIR declarations.** `static` declarations were dropped
  silently by the HIR emitter; they now print as `hir.static`.
  `share` is printed on functions, shapes, choices, statics, and
  shape fields, import aliases are printed, method receivers
  resolve to their receiver type (parameter types were offset by
  one), and contract method parameter names are printed.
- **Silent fallbacks sealed.** HIR declaration/statement/
  expression dispatch and the MIR expression fallback previously
  dropped unknown nodes or flowed a placeholder `<expr>` value;
  dispatch is exhaustive over the node kinds sema accepts today
  (19/19 expression kinds), so these paths were unreachable, and
  they now fail as named internal errors (compiler bug) instead
  of silently misrepresenting a future node kind.

Gate numbers are recorded in the merge report for this slice.
