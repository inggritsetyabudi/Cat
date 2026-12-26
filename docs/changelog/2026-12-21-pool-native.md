# Pool[T, N] native inline lowering (21 Dec 2026)

PRD section 22 point 14 (Arena revision): `Pool[T, N]` now lowers
natively on the default `llvm-direct-lld` backend, closing the
frontend-only residual from `2026-12-19-pool-frontend.md`. The
identical Arena API (`new`, `alloc`, `try_alloc`, `get`, `get_mut`,
`try_get`, `try_get_mut`, `reset`, `len`) executes over inline
storage; nothing heap-allocates like `Arena[T]`.

- Representation is the frontend layout model exactly: header
  `{tag, generation, len}` (one word each) then `N` payload slots
  at payload stride inside the owner value, so shape-field layouts
  match the declared LIR layout. Admission resolves `Pool[T, N]`
  when the payload resolves natively (the `Arena[T]` payload
  boundary: owned and borrow-free, drop types included; `Unit`,
  `Str`, `Span` and ref payloads stay rejected by name), caps the
  inline size, and rejects a payload cycle through `Pool` (no
  finite layout; sema names it first).
- `Pool[T, N].new()` mints a process-unique tag from the same
  runtime counter as `Arena[T]`, so an `Id[T]` issued by either
  profile is foreign to the other. Generation starts at 1 and
  rises on `reset`; `len` counts the live prefix.
- Pool-full is OOM: `alloc` aborts with
  `fatal: Pool is full; ...` (new runtime fatal), `try_alloc`
  returns `None` and drops the moved owned payload exactly once.
  No per-slot `free`, as decided.
- `get`/`get_mut` return a direct borrow into the owner's slots:
  stale/foreign ids panic in debug (`panic: pool id is stale...`,
  `panic: pool id belongs to a different pool`), release keeps
  only the bounds check (`panic: pool id is out of bounds...`).
  `try_get`/`try_get_mut` never panic and discriminate
  `StaleId`/`ForeignId`/`OutOfBounds` through `ArenaError`, with
  generation+tag checked in every mode, mirroring `arena.check` /
  `arena.try_check` ordering.
- Owned payloads drop exactly once in reverse allocation order at
  `reset` and at scope exit (live-prefix loop; plain payloads are
  a no-op). Pool values move as whole inline storage: shape
  fields, `ref`/`ref mut` parameters (borrowed Pool parameters
  carry the owner's address, like `Vec`), return by value, and
  nesting in `Vec`/`Array`/`Maybe`/`Arena`/`Pool` all lower,
  including `Vec[Pool[T, N]]` (previously the pinned admission
  rejection). A choice-payload Pool binding (`pick` `Some(inner)`)
  spills to a stack slot so mutating methods reach a real place;
  read-only methods may read an index/field projection snapshot,
  mutating methods still require a place (frontend already rejects
  mutation through a collection index).
- Field/index stores and `Array.replace` now accept an address
  place definition (Arena/Pool `get_mut` result, field/index
  address, ref payload binding), so `pool.get_mut(id).value = ...`
  and the Arena equivalent lower on the default backend instead of
  rejecting; shared-ref stores stay rejected.
- Still rejected by name, honestly: `static` Pool (the current
  static-type rule admits only scalars/text; PRD section 22
  promises a fixed address through `static` — that conflict is
  an open design decision, not resolved here) and `Pool[Unit, N]`
  payloads (same boundary as `Arena[Unit]`). Both are pinned
  rejection fixtures. `G2-PRD-22-POOL` stays `[diputuskan]` for
  the static-address part; the native slice is `G2-POOL-NATIVE`
  `[diterima compiler]`.

Evidence: `revise_pool_native.cat` (plain/owned payloads, full
pool, stale/foreign discrimination, reset reuse, shape field,
ref/ref mut parameters, move return, nested Pool, wide-alignment
and `Array[String, N]` payloads), the frontend fixtures
`revise_pool_basic.cat` / `revise_pool_field_param.cat` and
`revise_vec_pool_element.cat` now execute exact on the default in
debug and release; panic fixtures pin SIGABRT plus diagnostic for
full-pool `alloc`, stale/foreign debug `get`, and release
out-of-bounds `get`. The default-matrix gate relinks
`revise_pool_native` under target ASan/UBSan/LSan (a leak or
double drop fails it).

Gate (local, this slice): product build 0 warnings, ctest product
12/12 (default matrix 26 rows, 92 no-flag exact runs, 17 defect
traps, 30 pinned rejections, 13 target-sanitizer runs; direct
sweep PASS=140 BUILD-FAIL=14 TIMEOUT=0 total=154), frontend suite
756 counted cases, no-LLVM build 0 warnings and ctest 4/4, doc
tests green. No push, PR, or merge in this slice.
