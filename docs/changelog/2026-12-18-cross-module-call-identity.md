# Cross-module call identity: same-named functions run on both backends

Follow-up to `2026-12-18-duplicate-module-names.md`: call identity is now
carried from semantic analysis to both backends instead of rejecting
same-named functions in different modules.

- `FunctionSignature` carries the defining module's qualified symbol
  (`src.math::add`); export summaries stamp it, import aliases preserve it.
- MIR/LIR calls carry `calleeSymbol`; the source spelling stays in
  `callee` for diagnostics. MIR/LIR text shows `[symbol=...]` for
  qualified module calls and import aliases.
- `lookupCallableSignature` also resolves module members from the
  persisted imported bindings, because ownership/MIR lowering run after
  `analyze()` has exited the module scope.
- Direct admission and the legacy LLVM emitter resolve direct calls by
  exact symbol; duplicate bare names coexist, and an identity-less bare
  call that matches two modules resolves to nothing (honest rejection)
  instead of silently picking one. A duplicate symbol (same module
  name defining the same function) still rejects with a rename hint.
- A method's borrowed-return signature update no longer clobbers a
  same-named free function in `functionsByName`.

Evidence: composition fixtures `duplicate_module_names` (42/120) and
`duplicate_module_identity` (qualified calls, direct-item aliases,
same-named private helpers, same-named local `add`: 42/120/3/12/-1)
run with exact stdout on the product default and the explicit legacy
backend, plus the composition O0/O2 and target-sanitizer relinks.

Still bare-name resolved, so still honestly rejected across modules:
same-named shapes, choices, and statics. Function identity does not
claim those slices.
