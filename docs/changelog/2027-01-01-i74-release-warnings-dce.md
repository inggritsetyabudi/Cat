# i74: warnings stay warnings in release, LLVM DCE owns dead code — 2027-01-01

Ratified by Inggrit Setya Budi on 2027-01-01, superseding the
2026-12-19 rule: a `--release` build no longer promotes source
warnings to errors. Dead code (`CAT0301`), per-unit semantic
warnings (`CAT0106`, `CAT0118`), documentation warnings
(`CAT0007`), and the shared-in-root-`main.cat` warning print as
warnings in every profile — check, debug, and release alike —
exactly once, after any stage error, and a release build with
only warnings succeeds and produces the optimized executable.
Removing dead code from that binary is the backend's job:
whole-program internalize, GlobalDCE, function/data sections,
and LLD `--gc-sections` already did it for unreachable runtime
helpers, and now also cover unreachable user code that the
frontend merely warned about.

`CAT0008`, the former release warning-promotion summary, is
retired: never issued, never reused, and guarded against
reappearing under `compiler/` by
`compiler/claw_tests/docs/check_diagnostic_codes.py`. The
compiler now issues 30 CAT codes on this lane's base (32 on
the i76 union, with CAT0120/CAT0121 compatibility dating). `--release` help text no
longer says "warnings are errors".

Evidence: `run_build_ux_tests.py` pins the new contract —
dead code plus a type/borrow/MIR error in release fails on the
real error alone with the `CAT0301` warning after it; dead code
alone and each semantic warning alone build release with the
warning and an artifact; `claw run --release` warns, completes,
and runs; the PTY progress contract holds in release. The dead
function's unique marker string is present in the debug binary
and absent from the release binary, which still runs; the same
marker proof for user code is pinned in
`run_llvm_direct_lld_tests.py` (`revise_dead_fn_dce.cat`,
including the `nm` preserve-list check on its release object).

Active documents updated: README, `docs/getting_started/CLI.md`,
`spec/SPEC.md`, `docs/compiler/diagnostic-codes.md`,
`docs/compiler/frontend-syntax-inventory.md`,
`docs/compiler/syntax-form-inventory.md`, `docs/compiler/STATUS.md`,
`docs/language/syntax-appendix.md` (wording only, basis
`7307671b` on the i76 union; 203 entries 132N/7C/62R/2?
unchanged by this lane, ledger summary reconciled to
520 IDs 112/284/124), `docs/design/memory-safety-invariants.md`
(D2), and `compiler/claw_backend/optimization/README.md`.
`docs/design/FEATURE-STATUS.md` carries no dead-code policy row,
so the G2 ledger is unchanged. Dated changelog entries keep
describing the old behaviour as historical evidence.
