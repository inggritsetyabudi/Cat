# Duplicate module names: honest rejection both backends

Legacy collectDecls was last-wins per bare name: two modules exporting `add` silently called the multiply version twice (440/120 instead of 42/120). Legacy now rejects duplicate bare function/shape/choice/static names with a rename hint, matching direct admission; identical synthetic Result/Maybe copies still allowed. Proper fix (carry call identity sema->backends) remains the next slice. Regression fixture in composition gate.
