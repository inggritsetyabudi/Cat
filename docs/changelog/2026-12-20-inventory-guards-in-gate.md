# Syntax-inventory guards restored into the gate (20 Dec 2026)

Fase 4 deleted the text-vs-direct divergence probe together with the
text oracle it measured — and with it `inventory_gaps()`, the guard
that kept `docs/compiler/syntax-form-inventory.md` covering every AST
node kind and keyword. The frontend inventory audit
(`compiler/claw_tests/semantic/audit_frontend_inventory.py`) was never in any gate
either. Completeness tracking silently stopped being mechanical.

- Restored the guard as `compiler/claw_tests/semantic/run_syntax_inventory_guard.py`
  (same extraction and keyword-spelling registry as the probe's),
  registered in ctest for both build variants and in
  `compiler/claw_tests/run_all_tests.sh`. A negative check (fake AST node) fails it.
- Wired the frontend inventory audit into the same gates
  (`--quiet` added for gate output). On restoration it found 21 names
  the inventory never mentioned — closure/f-string/bitwise node and
  token names, the annotation `At` token, and `TypeBound`, all from
  the final-decisions slices. The rows that already classified those
  forms (F-LEX-09, F-EXPR-19, F-EXPR-22, F-DECL-03, F-DECL-20) now
  name them; no status changed. Mechanical counts refreshed in the
  inventory: 58 AST structs, 95 TokenKind (38 keywords), 14 CAT
  codes, 645 semantic fixtures, 110 form rows.
- PRD section 22 implementation notes that still said "kedua backend"
  now name the default backend only (legacy retired Fase 3/4).

Gate: no-LLVM ctest 4/4 (mir-analysis, syntax-form-inventory,
frontend-inventory-audit, native-no-llvm-rejection); product-variant
ctest 3/3 for mir-analysis + both guards (12 tests registered);
frontend suite 713 counted cases; doc suite 83 tests OK. The full
product `claw` relink is blocked locally by toolchain drift
(`libzstd.a` missing after VM reset; restore needs the main session),
and this slice changes no compiler code — CI on a clean runner is
the product-build proof. No G2 label rises.
