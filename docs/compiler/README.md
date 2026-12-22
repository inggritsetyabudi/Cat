# Compiler notes

Internal notes for the Claw compiler. Current implementation status is
[`STATUS.md`](STATUS.md) (dated, the one human status page); the public
documentation index is [`docs/README.md`](../README.md).

- `STATUS.md` — what is implemented, its limits, and evidence pointers.
- `TESTING.md` — suites, CI-equivalent builds, artifacts.
- `builtin-methods.md` — builtin method dispatch audit (implemented vs
  registered-only).
- `frontend-syntax-inventory.md` — per-syntax-form frontend completeness
  audit (parser/sema/HIR/MIR/LIR/dead code/diagnostics, conflicts marked).
- `syntax-form-inventory.md` — seeded per-form classification guarded
  against the parser vocabulary.
- [`../language/syntax-appendix.md`](../language/syntax-appendix.md) —
  canonical syntax appendix: per-form N/C/R/? status on a recorded
  basis, counted mechanically in the doc tests.
- `frontend-safety-status.md` — safety guarantees the frontend enforces and
  what is still missing.
- `native-llvm-migration.md` — dated migration record for the LLVM backend;
  current backend contract is in the [CLI reference](../getting_started/CLI.md).
- `v0.1-v0.3-acceptance-matrix.md` — dated acceptance-evidence ledger; not a
  current-status claim.
- `roadmap-next.md` — older next-wave notes; sequencing authority is
  `docs/design/`.
- `plans/` — dated docs/design/structure plans.
