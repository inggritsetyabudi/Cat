# Frontend Safety Status

> Catatan keselamatan frontend; status implementasi keseluruhan di [STATUS.md](STATUS.md). Verifikasi historis di dokumen ini sebagian dari era MSYS2; jalur runner dan catatan di bawah sudah disamakan dengan tree saat ini (Linux-first, Windows CI parkir nonaktif).

## Current Safety Coverage

The frontend currently enforces these core rules:
- ownership move checking for owned values
- definite initialization for locals, reassignments, moves, and current control-flow joins
- lexical `ref` / `ref mut` borrow checking for local bindings
- validation for safe borrow returns
- raw-address fencing in safe code paths
- typed external contracts: `foreign c { ... }` signatures live only in code (PRD section 22 point 6); `claw.toml` holds configuration and `[link] libraries` only — a signature-shaped entry there is a generic unknown-key config error tutoring `foreign c`
- canonical type layout, aggregate ABI pass classification, and linkage metadata across MIR and LIR
- foreign ABI hardening so `foreign c` signatures only accept the proven scalar boundary types plus the confined borrowed `raw CStr` parameter
- explicit drop scheduling for reassignment, block exit, `return`, and loop-control exits

Regression coverage now exists for:
- move errors
- lexical borrow errors
- uninitialized reads
- moved-out reads before reinitialization
- escaping borrow returns
- invalid raw-address use outside `raw`
- opaque external calls leaking into safe value flow
- typed external contracts that violate their declared raw boundary
- revised entry-point validation
- revised `Result[T, E]` and `try` diagnostics

## Still Missing Before Rust-Level Claims

The frontend is not ready to claim full Rust-level memory safety yet.

Major remaining gaps:
- richer ownership precision in more complex aliasing cases
- typed raw / FFI contracts for memory operations, effects, and non-function boundaries beyond the current function-signature layer
- threading runtime itself (the `Send`/`Sync` ability facts are already auto-derived from type contents in sema/HIR/MIR/LIR, PRD section 22 point 3; there are no `sendable`/`shareable` spellings)
- safety validation for later parallelism and runtime interaction beyond the current single-threaded assumptions
- full revised type-surface cleanup so safety docs and implementation names match everywhere

## Verification

Linux-first (GNU/Linux x86_64 is the only proven target; the historical MSYS2 UCRT64 flow is no longer the verification path). Build per [Building](../getting_started/BUILDING.md), then from the repository root:

```bash
bash compiler/claw_tests/semantic/run_frontend_tests.sh
bash compiler/claw_tests/codegen/backend/run_backend_tests.sh
bash compiler/claw_tests/codegen/native/run_native_tests.sh
```

Or run every suite in order:

```bash
bash compiler/claw_tests/run_all_tests.sh
```

## Current Notes

- MIR and LIR preserve explicit raw-region tagging across nested control-flow blocks, so unsafe boundaries remain visible before backend lowering.
- dependency-backed external calls without a `foreign c` signature are rejected by name at admission; the typed `foreign c` scalar and borrowed-`raw CStr`-parameter slice inside `raw { }` is the only external-call surface that lowers.
- `foreign c` calls carry typed signatures plus ABI and symbol metadata through MIR and LIR; the scalar slice lowers natively against the default libc, a borrowed `raw CStr` parameter from `as_c_str()` -> `Result[raw CStr, CStrError]` is confined to the foreign argument in `raw { }` (owner unmutated in scope; interior NUL / unterminated view named failures; no allocation/copy), and `[link] libraries = [...]` links validated bare non-libc names including libm; `raw CStr` return/callback/variadic and search paths stay rejected by name.
- `foreign c` signatures are forced onto the proven scalar boundary types plus the confined borrowed `raw CStr` parameter in the frontend, so internal string/view types and handles cannot masquerade as foreign values (text never converts implicitly; only the `as_c_str()` `Ok` payload crosses).
- the frontend supports the only backend (`llvm-direct-lld`); remaining cleanup is tracked in STATUS and the syntax appendix, not claimed settled here.
