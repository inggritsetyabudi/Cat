# Claw compiler

Claw is the C++20 compiler for **C@** (Cat). This directory is the compiler
implementation; it is not a second public surface. Start from the
[project README](../README.md) for the language overview and a first program.

- Build: [Building Claw](../docs/getting_started/BUILDING.md) — the product
  build is the CMake default on GNU/Linux x86_64 (exact LLVM 23.1.3 SDK
  linked in; `claw build` defaults to `llvm-direct-lld` with no external
  `clang`). `-DCLAW_WITHOUT_LLVM=ON` is the explicit frontend-only variant
  (check/fmt/doc/mir-check and IR inspection work; native build/run are
  rejected honestly — rebuild with the exact LLVM SDK 23.1.3). The legacy
  `--native-backend=clang` path and the C runtime were retired on
  2026-12-20 (Fase 3); that flag is rejected with `error[CAT0302]` naming
  the default backend. Windows has no native backend until a product
  Windows backend exists. There is no silent fallback.
- Commands: [CLI reference](../docs/getting_started/CLI.md).
- What is implemented, and its limits: [implementation
  status](../docs/compiler/STATUS.md) (dated; the one human status page).
- How the pieces fit: [Architecture](../ARCHITECTURE.md).
- Tests: [Testing](../docs/compiler/TESTING.md).
- Version: `claw --version` prints the version from
  `project(claw VERSION ...)` in the root `CMakeLists.txt` (single source)
  plus the build variant.

## Layout

- `frontend/` — lexer, parser, AST, diagnostics.
- `semantic/` — name resolution and type checking.
- `ownership/` — ownership and borrow checking.
- `ir/` — HIR, MIR, and LIR.
- `backend/` — LLVM code generation (direct module construction; the
  textual-IR emitter remains for inspection and the transitional
  `llvm-object` path until Fase 4).
- `driver/` — command dispatch, workspace loading, native build/link.
- `cmake/` — source lists and the native-object (LLVM) integration.
- `bootstrap/`, `native/` — staged areas; see their own notes before assuming support.

Workspaces need no `modules.cat` index: each `.cat` file is one module,
directories form namespaces, and root `main.cat` is the entry. See the
[language reference](../SPEC.md) for module and workspace rules.
