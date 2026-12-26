# Fase 4 slices 2-4 — emitter retirement (20 Dec 2026)

ratified design decision the Fase 4 package on 2026-12-20; slice 1 migrated
test expectations to the no-flag default. This change completes
slices 2-4:

- Slice 2: `--native-backend=llvm-direct` retired. The token is
  recognized only to reject it with `error[CAT0302]`, the same
  coded tutor diagnostic family as the Fase 3 `clang` retirement,
  naming the default `llvm-direct-lld` backend. No deprecation
  pause.
- Slice 3: `--native-backend=llvm-object` retired the same way.
  The external-`clang` link tail (`runClangLink` and its spawn
  plumbing) and the text-IR parse-back object API are removed.
  The divergence probe and `llvm-object` reference suites were
  removed with the oracle they measured; the direct sweep is now
  default-only with a pinned build-fail set (119 PASS / 14
  BUILD-FAIL / 0 TIMEOUT over 133 top-level fixtures at pinning).
- Slice 4: `claw llvm` prints the direct builder's verified
  pre-optimization IR — same LIR, same admission, same builder as
  the default build, debug profile. A form admission rejects is
  rejected in inspection with the same diagnostic instead of being
  displayed as if it could be built. A library module without
  `fn main` still inspects: its admitted functions print with no
  entry wrapper, preserving the pre-Fase-4 inspection surface.
  The text emitter
  (`llvm_emit*`, `llvm_control`, `llvm_types`, `llvm_values`,
  `llvm_vec`, `llvm_internal.h`) is deleted. The `emit-llvm`
  alias is retired by name with a hint to `claw llvm`. The
  frontend-only no-LLVM variant rejects `claw llvm` honestly
  (IR inspection needs the builder); check/fmt/doc/mir-check and
  hir/mir/lir inspection keep working there.

The only backend is `llvm-direct-lld` (direct LLVM module
construction, IR runtime, in-process LLD, no external `clang`).
Explicit `--native-backend=llvm-direct-lld` remains accepted.
No G2 label rises (74/297/124, 495 ID). Windows has no native
backend until a product Windows backend exists; Windows CI stays
parked disabled. GNU/Linux x86_64 is the only proven target.
Honest verdict unchanged: not yet ready for perfect production
lowering; Fase 4 removes the last legacy lowering path, it does
not declare lowering complete.
