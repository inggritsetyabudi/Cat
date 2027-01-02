# AGENTS.md

This repository is the language project for **C@** and **Claw**, its compiler (C++20, in `compiler/`).

## Primary Rule

Work from the approved decision documents in `docs/design/`:

1. `docs/design/prd/PRD.md` — approved language-design decisions.
2. `docs/design/prd/PRD-CHANGES-v0.1-to-v1.0.md` — PRD update plan and acceptance evidence.
3. `docs/design/roadmap/ROADMAP-v1-plus.md` — post-v1 sequencing and explicitly staged proposals.

The former revised PRDs are preserved under `docs/design/archive/`; `docs/archive/ideas/` is historical background only. Neither may override the approved documents above. Preserve the source documents' own version/staging boundaries; do not silently promote a post-v1 item into v1.

Design approval is not evidence of implementation. Confirm implementation status from compiler code, tests, and `docs/changelog/`; do not infer it from `[sudah]` ("done") labels in legacy documents.

If documents conflict:
- prefer the latest explicit user decision represented in `docs/design/`
- if it remains unresolved, mark the relevant design point with `[conflict]` and explain why
- do not silently invent a third design

## Authorship and review

C@ is an author-led project by Inggrit Setya Budi: language design,
ratified decisions, supervision, and final review rest with the author.
Implementation and audit work is AI-assisted under that supervision;
assisted output is not evidence by itself. A claim stands only on the
recorded gates: build, frontend and native test suites, fuzz and
adversarial probes, documentation guards, and CI. Contributors —
human or AI-assisted — follow the same rule: mark proposals as
proposals, obtain maintainer ratification for material semantic
changes, and never present an untested slice as implemented. See
[CONTRIBUTING.md](CONTRIBUTING.md#authorship-and-ai-assisted-development).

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
- do not reintroduce legacy syntax such as `hold`, `slot`, `give`, `look`, `edit`, `when`, `otherwise`, or `realm`. Generic `of` is excepted by ratified design decision (2026-12-20): it may still be used, with usage adjusted to the current design; the adjusted surface form is an open design decision, so do not pin `of` as rejected and do not invent a form
- Cat has no byte-position methods on text (ratified design decision, 2026-12-20; the old names were removed from the active surface 2026-12-23 and must not be reintroduced in code, diagnostics, docs, or fixtures): text is UTF-8, whole text is compared with `starts_with`/`ends_with`/`contains`, bytes are walked with `scan byte over text`, ranges are byte-range views; an unknown method on text gets the generic unknown-method diagnostic tutoring those forms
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
- `compiler/claw_frontend/parser/`
- `compiler/claw_semantic/type_checking/`
- `compiler/claw_ir/`
- `compiler/claw_backend/codegen/`
- `compiler/claw_driver/`
- `compiler/claw_driver/workspace/`
- `compiler/claw_runtime/` (staged runtime areas; the product runtime is IR emitted by the compiler — the C runtime was retired 2026-12-20, Phase 3)
- `compiler/claw_tests/semantic/`
- `compiler/claw_tests/codegen/backend/`
- `compiler/claw_tests/codegen/native/`
- `compiler/claw_tests/docs/`
- `compiler/claw_tests/cli/`
- `docs/design/`
- `docs/design/archive/`
- `docs/changelog/`

The outer `README.md` is the professional user-facing language overview. Keep it aligned with the revised surface and the actual supported subset.

## Build And Test

The product build is the CMake default on GNU/Linux x86_64 (the only proven target): LLVM 23.1.3 is linked into Claw and `claw build` uses the only backend, `llvm-direct-lld` (direct LLVM module construction, IR runtime, in-process LLD, no external `clang`, no silent fallback, no backend-selection flag). `claw llvm` prints the direct builder's verified program IR and `claw llvm --release` the exact whole-program module a release build links (release-build admission); the frontend-only variant rejects `claw llvm` honestly. Do not reintroduce a C runtime, a text emitter, or an external-`clang` link tail. Completeness work is frontend-first (sema/HIR/MIR/LIR) plus the default backend. The no-LLVM build (`-DCLAW_WITHOUT_LLVM=ON`) is an explicit frontend-only variant (check/fmt/doc/mir-check and hir/mir/lir inspection work; native build/run and `claw llvm` are rejected honestly, rebuild with the exact LLVM SDK 23.1.3). Windows x86_64 has a product backend (COFF/MSVC-UCRT, laptop-proven including the stdlib parity slice); Windows CI stays parked disabled and GNU/Linux x86_64 remains the only fully proven target.

Canonical commands live in `docs/getting_started/BUILDING.md` (build) and `docs/compiler/TESTING.md` (suites); do not copy them here. In short, from the repository root:

```bash
cmake -S . -B build-product -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DCLAW_LLVM_CONFIG=/path/to/llvm-23.1.3/bin/llvm-config
cmake --build build-product --target claw --parallel 4
export CLAW_EXE="$PWD/build-product/claw"
ctest --test-dir build-product --output-on-failure
bash compiler/claw_tests/run_all_tests.sh
```

For the no-LLVM variant use a separate directory (e.g. `build-ci`) with `-DCLAW_WITHOUT_LLVM=ON` instead of `CLAW_LLVM_CONFIG`. Always set `CLAW_EXE` explicitly so runners do not pick a stale binary. The compiler version has one source: `project(claw VERSION ...)` in the root `CMakeLists.txt`; `claw --version` prints it with the build variant.

## Artifacts

Do not remove the intentional test artifacts behavior:
- backend tests keep `.ll` files in `compiler/claw_tests/codegen/backend/artifacts/`
- native tests keep `.ll` (generated explicitly via `claw llvm`, never a
  build sibling: `claw build`/`run` write no `.ll`) and `.exe` files in
  `compiler/claw_tests/codegen/native/artifacts/`

These are part of the workflow for inspection and debugging. They are
generated outputs, gitignored and untracked (nothing compares against a
committed copy); suites rewrite them every run.

## Documentation Discipline

Use `docs/design/FEATURE-STATUS.md` as the canonical G2 ledger: exactly one label per independently testable slice, `[diusulkan]` for unratified design, `[diputuskan]` for ratified semantics not yet accepted by the compiler, or `[diterima compiler]` for the implemented/tested slice only. Record implementation scope, evidence, unresolved items, and non-compiler checks separately. Never infer bug-free or production-grade quality from compiler acceptance.
Historical `[sudah]` ("done"), `[parsial]` ("partial"), ✅/🟦, and version targets retain their explanatory history but are not additional canonical labels. Staged ratified semantics are not new proposals. Explain genuine conflicts without inventing ratification.
Proactive language-design reasoning and proposals are authorized; approved decisions and PRDs remain authoritative. Clearly mark new proposals, and obtain maintainer ratification before implementing material semantic changes.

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
- product default backend `llvm-direct-lld` (no external `clang`), the only backend; `claw llvm` prints the direct builder's verified IR
- Arena final `Arena[T]`/`Id[T]` is implemented (PRD section 21); `Pool[T, N]` native inline lowering is implemented on the default backend (PRD section 22 point 14; `static` Pool with a no-drop payload plus `take()` exclusive access implemented; `Pool[String, N]` static rejected by name); the 13 final decisions of 2026-12-19 (PRD section 22) are implemented or frontend-tracked per point, with native lowering staged by name where noted in STATUS
- implementation status: `docs/compiler/STATUS.md` (dated); do not restate status here

## Near-Term Roadmap

Follow the sequencing and acceptance criteria in `docs/design/prd/PRD-CHANGES-v0.1-to-v1.0.md` and `docs/design/roadmap/ROADMAP-v1-plus.md`. Self-hosting staging is the PRD decision of 2026-12-23 (prerequisites at 0.4, lexer/parser in Cat from 0.5, fully self-hosted toward 1.0; LLVM/LLD stay foreign libraries, the C++ Claw stays bootstrap until stage2 is proven) — the roadmap's v1.1/v1.2 self-hosting placement is superseded archive. Do not treat post-v1 roadmap items as current implementation requirements. Record completed implementation work in `docs/changelog/` only after verifying the corresponding code and tests.
