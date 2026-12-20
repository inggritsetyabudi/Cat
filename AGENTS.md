# AGENTS.md

This repository is the language project for **C@** and **Claw**, its compiler (C++20, in `compiler/`).

## Primary Rule

Work from the approved decision documents in `design/`:

1. `design/prd/PRD.md` — approved language-design decisions.
2. `design/prd/PRD-CHANGES-v0.1-to-v1.0.md` — PRD update plan and acceptance evidence.
3. `design/roadmap/ROADMAP-v1-plus.md` — post-v1 sequencing and explicitly staged proposals.

The former revised PRDs are preserved under `design/archive/`; `docs/archive/ideas/` is historical background only. Neither may override the approved documents above. Preserve the source documents' own version/staging boundaries; do not silently promote a post-v1 item into v1.

Design approval is not evidence of implementation. Confirm implementation status from compiler code, tests, and `changelog/`; do not infer it from `[sudah]` labels in legacy documents.

If documents conflict:
- prefer the latest explicit user decision represented in `design/`
- if it remains unresolved, mark the relevant design point with `[conflict]` and explain why
- do not silently invent a third design

## Language Direction

C@ is aiming for:
- native performance
- explicit ownership
- implicit lifetimes
- no GC
- explicit unsafe boundaries
- diagnostics that teach without exposing lifetime jargon

Current non-negotiable design rules:
- revised syntax only: `val`, `var`, `ref`, `ref mut`, `return`, `if`, `else`, `Result[T, E]`, `Maybe[T]`, `try`, `pick`
- do not reintroduce legacy syntax such as `hold`, `slot`, `give`, `look`, `edit`, `when`, `otherwise`, or `realm`. Generic `of` is excepted by Setya (2026-12-20): it may still be used, with usage adjusted to the current design; the adjusted surface form is his open decision, so do not pin `of` as rejected and do not invent a form
- byte-position methods on text (`byte_at`, `first_byte`, `last_byte`, `find_byte`, `count_byte`, `contains_byte`) are not part of Cat (Setya, 2026-12-20): text is UTF-8, bytes are walked with `scan byte over text`, ranges are byte-range views
- normal `shape` declarations may not store borrowed fields
- `Result[T, E]` and `Maybe[T]` are must-use
- `Anchor[T]` is a stable owned heap cell, not a smart-pointer family
- `raw` is explicit and must stay auditable

## Implementation Standard

Do not implement features half-way. For any meaningful language feature, finish the relevant path end-to-end where applicable:
- parser / AST
- semantic analysis
- ownership / borrow checking
- IR lowering
- backend or native flow if the feature reaches codegen
- tests
- docs

If a feature is intentionally staged, document the boundary clearly and keep tests honest about the supported subset.

## Repo Layout

Important directories:
- `compiler/frontend/parser/`
- `compiler/semantic/type_checking/`
- `compiler/ir/`
- `compiler/backend/codegen/`
- `compiler/driver/`
- `compiler/driver/workspace/`
- `runtime/` (staged runtime areas; the product runtime is IR emitted by the compiler — the C runtime was retired 2026-12-20, Fase 3)
- `tests/semantic/`
- `tests/codegen/backend/`
- `tests/codegen/native/`
- `tests/docs/`
- `tests/cli/`
- `design/`
- `design/archive/`
- `changelog/`

The outer `README.md` is the professional user-facing language overview. Keep it aligned with the revised surface and the actual supported subset.

## Build And Test

The product build is the CMake default on GNU/Linux x86_64 (the only proven target): LLVM 23.1.3 is linked into Claw and `claw build` defaults to `llvm-direct-lld` (direct LLVM module construction, IR runtime, in-process LLD, no external `clang`, no silent fallback). The legacy `--native-backend=clang` path and the C runtime were retired on 2026-12-20 (Fase 3); selecting that flag is rejected with `error[CAT0302]` naming the default backend — do not reintroduce either. The transitional `llvm-object`/`llvm-direct` paths and the text emitter remain until Fase 4 slices 2-4 and still link through external `clang` (Fase 4 package ratified by Setya 2026-12-20: retire both tokens with coded rejections and no deprecation pause, move `claw llvm` onto the direct builder, then remove the text emitter and the `emit-llvm` alias). Slice 1 only migrated test expectations to the no-flag default (sweep: default vs `llvm-object`); do not add new test expectations pinned to the `llvm-direct` token, and do not claim the tokens or emitter are retired until slices 2-4 land. Completeness work is frontend-first (sema/HIR/MIR/LIR) plus the default backend. The no-LLVM build (`-DCLAW_WITHOUT_LLVM=ON`) is an explicit frontend-only variant (check/fmt/doc/mir-check and IR inspection work; native build/run are rejected honestly, rebuild with the exact LLVM SDK 23.1.3). Windows has no native backend until a product Windows backend exists; Windows CI stays parked disabled.

Canonical commands live in `docs/getting_started/BUILDING.md` (build) and `docs/compiler/TESTING.md` (suites); do not copy them here. In short, from the repository root:

```bash
cmake -S . -B build-product -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_LLVM_CONFIG=/path/to/llvm-23.1.3/bin/llvm-config
cmake --build build-product --target claw --parallel 4
export CLAW_EXE="$PWD/build-product/claw"
ctest --test-dir build-product --output-on-failure
bash tests/run_all_tests.sh
```

For the no-LLVM variant use a separate directory (e.g. `build-ci`) with `-DCLAW_WITHOUT_LLVM=ON` instead of `CLAW_LLVM_CONFIG`. Always set `CLAW_EXE` explicitly so runners do not pick a stale binary. The compiler version has one source: `project(claw VERSION ...)` in the root `CMakeLists.txt`; `claw --version` prints it with the build variant.

## Artifacts

Do not remove the intentional test artifacts behavior:
- backend tests keep `.ll` files in `tests/codegen/backend/artifacts/`
- native tests keep `.ll` and `.exe` files in `tests/codegen/native/artifacts/`

These are part of the workflow for inspection and debugging. They are
generated outputs, gitignored and untracked (nothing compares against a
committed copy); suites rewrite them every run.

## Documentation Discipline

Use `design/FEATURE-STATUS.md` as the canonical G2 ledger: exactly one label per independently testable slice, `[diusulkan]` for unratified design, `[diputuskan]` for ratified semantics not yet accepted by the compiler, or `[diterima compiler]` for the implemented/tested slice only. Record implementation scope, evidence, unresolved items, and non-compiler checks separately. Never infer bug-free or production-grade quality from compiler acceptance.
Historical `[sudah]`, `[parsial]`, ✅/🟦, and version targets retain their explanatory history but are not additional canonical labels. Staged ratified semantics are not new proposals. Explain genuine conflicts without inventing ratification.
Proactive language-design reasoning and proposals are authorized; approved decisions and PRDs remain authoritative. Clearly mark new proposals, and obtain Setya's ratification before implementing material semantic changes.

Do not claim a feature is complete in docs unless the implementation and tests actually support it.

## Current Implemented Highlights

At the time of this file:
- revised syntax is active
- workspace entry validation is active
- `Result[T, E]`, `Maybe[T]`, `try`, and `pick` are active
- path-based borrow checking is active
- `Vec` element borrows require `Span`
- `scope` and scoped refs are active
- local `view shape[s]` borrowed aggregates are active
- `Anchor.new(value)` and `anchor.get()` are active
- borrowed fields in normal `shape` are rejected
- must-use for `Result` and `Maybe` statement values is enforced
- LLVM IR and native executable generation exist for the supported subset
- product default backend `llvm-direct-lld` (no external `clang`); legacy `--native-backend=clang` and the C runtime retired 2026-12-20 (Fase 3, flag rejected `error[CAT0302]`); transitional `llvm-object`/`llvm-direct` + text emitter remain until Fase 4 slices 2-4 (external `clang` link; Fase 4 package ratified 2026-12-20, slice 1 = test expectations on the no-flag default, sweep default vs `llvm-object`)
- Arena final `Arena[T]`/`Id[T]` is implemented (PRD section 21); `Pool[T, N]` is frontend-tracked with native inline lowering staged (PRD section 22 point 14); the 13 final decisions of 2026-12-19 (PRD section 22) are implemented or frontend-tracked per point, with native lowering staged by name where noted in STATUS
- implementation status: `docs/compiler/STATUS.md` (dated); do not restate status here

## Near-Term Roadmap

Follow the sequencing and acceptance criteria in `design/prd/PRD-CHANGES-v0.1-to-v1.0.md` and `design/roadmap/ROADMAP-v1-plus.md`. Do not treat post-v1 roadmap items as current implementation requirements. Record completed implementation work in `changelog/` only after verifying the corresponding code and tests.
