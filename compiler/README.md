# Claw compiler

Claw is the C++20 compiler for **C@** (Cat). This directory is the compiler
implementation; it is not a second public surface. Start from the
[project README](../README.md) for the language overview and a first program.

- Build: [Building Claw](../docs/getting_started/BUILDING.md) — the product
  build is the CMake default on GNU/Linux x86_64 (exact LLVM 23.1.3 SDK
  linked in; `claw build` defaults to `llvm-direct-lld` with no external
  `clang`). `-DCLAW_WITHOUT_LLVM=ON` is the explicit frontend-only variant
  (check/fmt/doc/mir-check and IR inspection work; native build/run are
  rejected honestly — rebuild with the exact LLVM SDK 23.1.3). The
  legacy clang backend path and the C runtime were retired on
  2026-12-20 (Fase 3); there is no backend-selection flag (unknown options are generic errors). Windows has no native backend until a product
  Windows backend exists. There is no silent fallback.
- Commands: [CLI reference](../docs/getting_started/CLI.md).
- What is implemented, and its limits: [implementation
  status](../docs/compiler/STATUS.md) (dated; the one human status page).
- How the pieces fit: [Architecture](../docs/ARCHITECTURE.md).
- Tests: [Testing](../docs/compiler/TESTING.md).
- Version: `claw --version` prints the version from
  `project(claw VERSION ...)` in the root `CMakeLists.txt` (single source)
  plus the build variant.

## Layout

- `claw_frontend/` — lexer, parser, AST, diagnostics.
- `claw_semantic/` — name resolution and type checking.
- `claw_ownership/` — ownership and borrow checking.
- `claw_ir/` — HIR, MIR, and LIR.
- `claw_backend/` — LLVM code generation (direct module construction;
  `claw llvm [--release]` prints the verified program / whole-program
  module; the textual-IR emitter and transitional tokens were deleted
  in Fase 4, 2026-12-20).
- `claw_driver/` — command dispatch, workspace loading, native build/link.
- `claw_cmake/` — source lists and the native-object (LLVM) integration.
- `claw_native/` — the IR runtime builder and test-only sanitizer IR helper (`claw-runtime-ir`); `claw_bootstrap/` — staged bootstrap area.
- `claw_runtime/` — staged runtime areas (product runtime is emitted IR).
- `claw_tests/` — frontend, ownership, MIR, backend, CLI, and doc suites.
- `claw_tools/`, `claw_scripts/` — developer tools and maintenance scripts.

Workspaces need no `modules.cat` index: each `.cat` file is one module,
directories form namespaces, and root `main.cat` is the entry. See the
[language reference](../spec/SPEC.md) for module and workspace rules.
