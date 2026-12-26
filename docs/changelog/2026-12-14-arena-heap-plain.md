# Arena heap profile, plain payloads (14 Dec 2026)

ratified design decision the audit recommendation: the historical heap-growing
Arena as the first admission slice, declared experimental. The
fixed-pool v1.6 profile (user buffer, `ref[a]`, `Maybe` on pool-full)
and self-referential payloads remain separate decisions and are not
implemented; negative fixtures pin that they stay rejected.

## Contract

- `Arena.new()` takes no arguments; blocks grow without a fixed
  capacity; allocation failure aborts.
- `arena.alloc(value)` stores a plain payload only — scalar/`Char`/
  `Bool`/float leaves and shape/tuple/choice/array values whose
  contents are recursively plain — and returns a read-only `ref T`.
  Owned or borrowed payloads (`String`, `Str`, `Anchor`, nested
  `Arena`, collections, refs, `Span`, `Range`, `Unit`, unresolved
  generics) are semantic errors, because reset/free never drop
  contents and would otherwise leak or dangle silently.
- `arena.reset()` is a statement with a `ref mut Arena` receiver and
  the existing lexical borrow rules. Using it as a value is a semantic
  error (Unit bindings are unsupported by every backend today).
- The alloc/reset receiver must be a named binding or field;
  `Arena.new().alloc(...)` temporaries and discarding an `Arena`
  value are semantic errors.
- Dropping an `Arena`, including one stored in a shape field, frees
  its blocks in both backends. The text emitter previously leaked
  shape-field Arenas (`typeHasOwnedDrop` did not know `Arena`).
- Scalar literal payloads work: integer literals infer `Int32` with
  range checks, float literals `Float64`, exactly like `Anchor.new`.
  This closes the audit's emitter hole; the reset-as-value hole is
  closed by the semantic rejection above.

## Admission

The direct backend admits the `Arena` handle type (ptr, owned drop)
and the `Arena.new`/`Arena.alloc`/`Arena.reset` builtins at exactly
the text-emitter/runtime-IR ABI (`claw.runtime.arena.*`, payload
size/align, stable addresses across growth), re-verifying plain
payloads from LIR. Pick/try over a borrowed choice and local
object/scan over `ref Array` are admitted because the alloc fixture
proves them; `ref Array` parameters/returns stay rejected. No silent
fallback; rejection sentinels stay byte-identical.

## Evidence

- `revise_arena` and `revise_arena_heap` exact on llvm-direct,
  llvm-direct-lld (default, spy-empty PATH), llvm-object and legacy
  clang: reset after scope, two arenas, `ref`/`ref mut` parameters,
  Arena return, shape-field Arena, tuple/choice/array payloads,
  Int128 alignment, literal payloads, 20,000-allocation growth.
- 14 negative fixtures under `claw/tests/native/fixtures/arena_rejected`
  (reset-live, escape, move-borrowed, six payload forms, temporary
  alloc/reset, discard, reset-as-value, self-reference), pinned in
  the frontend runner and as direct-build sentinels.
- Direct ADMITTED 62 -> 64; sweep MATCH=93 REJECTED=0 REF-FAIL=10
  MISMATCH=0 (total 103); frontend 386 -> 401 counted cases.
- G2 label `G2-ARENA-HEAP-PLAIN` [diterima compiler] for this slice
  only. Arena remains experimental with no API guarantee.
