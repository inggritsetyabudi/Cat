# C@ Compiler Architecture

**Last updated:** 2026-12-20. Implementation status lives in [`docs/compiler/STATUS.md`](./docs/compiler/STATUS.md); this document describes how the compiler is put together, not the complete language design or a production-readiness claim.

## Status and sources of truth

C@ is an in-progress systems language and compiler. The approved language direction is documented in [`design/prd/PRD.md`](./design/prd/PRD.md), with version sequencing and acceptance boundaries in [`design/prd/PRD-CHANGES-v0.1-to-v1.0.md`](./design/prd/PRD-CHANGES-v0.1-to-v1.0.md) and post-v1 staging in [`design/roadmap/ROADMAP-v1-plus.md`](./design/roadmap/ROADMAP-v1-plus.md). Those documents describe decisions and targets; implementation status is established here from compiler code, tests, and [`changelog/`](./changelog/).

The currently verified implementation includes a revised syntax subset, workspace entry validation, semantic analysis, path-oriented ownership checks, AIR/OIR/LIR lowering, LLVM IR emission, and native executable generation for tested cases. It does **not** implement every ratified or proposed language feature. In particular, the full collection/builtin surface, broad lifetime inference, Arena beyond its experimental heap profile (plain payloads only), and broader raw/FFI lowering remain bounded or incomplete. See [`docs/compiler/STATUS.md`](./docs/compiler/STATUS.md).

## System shape

```mermaid
flowchart TD
    A["C@ source (.cat) / workspace (claw.toml)"]
    B["input resolution and package/module loading"]
    C["lexer -> parser -> AST"]
    D["semantic analysis (types, names, imports, visibility, constructs)"]
    AIR["AIR (claw air)"]
    E["ownership / borrow checking (supported checked paths)"]
    F["OIR (typed/lowered control flow, bindings, drops, choices, try)"]
    G["LIR (backend-facing blocks, layouts, ABI and safety metadata)"]
    H["LLVM IR"]
    LLVM["claw llvm output"]
    I["llvm-direct-lld default (direct LLVM + IR runtime + in-process LLD); llvm-object/llvm-direct transitional (external clang link, Fase 4)"]
    J["native executable (.exe on the current documented flow)"]

    A --> B
    B --> C
    C --> D
    D --> E
    D --> AIR
    E --> F
    F --> G
    G --> H
    H --> I
    H --> LLVM
    I --> J
```

The stages are implemented in [`compiler/`](./compiler). The command driver is [`compiler/driver/main.cpp`](./compiler/driver/main.cpp) with helpers in `compiler/driver/driver_output.cpp`, `driver_paths.cpp`, `driver_entry.cpp`, and `driver_cli.cpp` (shared declarations in `driver_internal.h`); it owns command dispatch, project validation, diagnostics, and orchestration. The native link boundary is [`compiler/driver/native_build.cpp`](./compiler/driver/native_build.cpp).

## Frontend and workspace ownership

### Input and workspace loading

[`compiler/driver/workspace/`](./compiler/driver/workspace/) (loader sources in `workspace/workspace_helpers.cpp`, `workspace_paths.cpp`, `workspace_realm.cpp`, `workspace_exports.cpp`, `workspace_imports.cpp`, and `workspace_load.cpp`; shared declarations in `workspace/workspace_internal.h`) resolves a file or workspace path, parses `claw.toml` when present, discovers the root `main.cat`, and constructs the loaded project and module graph. The current workspace contract is deliberately explicit:

- the root `main.cat` is the entry module;
- exactly one valid `fn main` is required in the entry unit;
- `main.cat` is not a normal importable module surface;
- each `.cat` file is one module, with parent directories forming its namespace;
- `share` controls importable declarations; imports are path-based and may require aliases;
- module cycles, invalid `super` paths, and private type/item leakage are rejected by the frontend tests.

This is a file/module graph, not a separate `modules.cat` manifest model. The loader and config parser are separate from parsing a source file so `validate` can check the workspace entry graph without requiring native code generation.

### Lexer, parser, AST

[`compiler/frontend/lexer/`](./compiler/frontend/lexer/) tokenizes source and handles literal escape support. [`compiler/frontend/parser/`](./compiler/frontend/parser/) parses one file into the AST declared in [`compiler/frontend/ast/ast.h`](./compiler/frontend/ast/ast.h). The parser owns grammar recovery and constructs declarations, types, statements, expressions, `if`/`pick`, `try`, scopes, imports, shapes, choices, contracts, and implementations. Parser diagnostics retain source spans for later formatting.

### Semantic analysis

[`compiler/semantic/type_checking/sema/`](./compiler/semantic/type_checking/sema/), together with [`compiler/semantic/type_checking/types/`](./compiler/semantic/type_checking/types/), [`choice_utils.cpp`](./compiler/semantic/type_checking/choice_utils.cpp), [`builtin_methods.cpp`](./compiler/semantic/type_checking/builtin_methods.cpp), and [`numeric_literals.cpp`](./compiler/semantic/type_checking/numeric_literals.cpp), resolves names and types and validates language rules. This includes nominal identity across modules, visibility, generic arguments, choice/pattern rules, `Result`/`Maybe` handling, `try` constraints, must-use checks, shape restrictions, and the currently supported builtin methods. Diagnostics are structured in [`compiler/frontend/diagnostics/`](./compiler/frontend/diagnostics/).

Semantic analysis is instantiated per loaded unit, with imported bindings and target information supplied by the driver. It is therefore not a single global AST pass: workspace loading establishes the graph and each unit's analyzer validates its local source against that graph.

## Ownership and borrowing analysis

Ownership analysis is implemented by [`compiler/ownership/`](./compiler/ownership/). The checker tracks binding identity and ownership-sensitive uses, including moves, drops, returned values, `Result`/`try` consumption, path-based field overlap, mutable borrowing, and escape diagnostics for the supported subset. [`scope.h`](./compiler/semantic/name_resolution/scope.h) and [`scope.cpp`](./compiler/semantic/name_resolution/scope.cpp) carry scope/view-shape information used by scoped references.

The user-facing model aims for explicit ownership with implicit lifetimes, no GC, and explicit unsafe boundaries. The implementation should be read as a bounded checker, not as proof that every ownership scenario is covered. Current validated paths include `ref`, `ref mut`, scoped references, local borrowed aggregates (`view shape[s]`), tested direct scoped types and nested forms such as `Box[Name[s]]`, `Anchor.new(value)`, and relevant negative tests. Generic shape literals in nested scoped forms require an expected concrete type; general lifetime inference is not implemented. Arena's experimental heap profile (plain payloads only, read-only `ref T` from `alloc`, lexical `reset`) is implemented and admitted by the default backend; the fixed-pool profile, self-referential payloads, and thread-safety remain staged design.

The code and test layout intentionally distinguish semantic analysis from ownership analysis. For example, the current `air` path can emit after semantic analysis without running the ownership pass, while the checked frontend/OIR/native paths exercise ownership-sensitive behavior. Do not infer ownership coverage from an AIR dump alone.

## Intermediate representations and backend

The IR layers are explicit and inspectable:

- **AIR (Analyzed IR):** [`compiler/ir/hir/air.h`](./compiler/ir/hir/air.h) and `air.cpp` print a representation close to the analyzed AST. It is useful for frontend/semantic inspection.
- **OIR (Ownership/operation-oriented IR):** [`compiler/ir/mir/oir.h`](./compiler/ir/mir/oir.h) and [`compiler/ir/mir/`](./compiler/ir/mir/) represent typed operations such as bindings, stores, returns, drops, branches, scans, picks, `try`, choice construction, and calls. OIR carries binding keys and ownership-relevant operations used by later stages.
- **LIR (lowered/backend IR):** [`compiler/ir/lir/lir.h`](./compiler/ir/lir/lir.h) and the `compiler/ir/lir/` sources (`lir_helpers.cpp`, `lir_calls.cpp`, `lir_lower.cpp`, `lir_format.cpp`, `lir_program.cpp`; shared declarations in `lir_internal.h`) provide backend-facing basic blocks, calls, control flow, layouts, linkage, safety tags, and ABI metadata. The OIR formatter and golden tests make this lowering inspectable.

[`compiler/backend/codegen/`](./compiler/backend/codegen/) lowers the backend representation to LLVM IR. The implementation is split between LLVM orchestration (`llvm_emit.cpp`), type/layout lowering (`llvm_types.cpp`), values (`llvm_values.cpp`), control flow (`llvm_control.cpp`), and emission (`llvm_emit_calls.cpp`, `llvm_emit_memory.cpp`, `llvm_emit_function.cpp`; shared declarations in `llvm_internal.h`). The text emitter remains for `claw llvm` inspection and the transitional `llvm-object` path (Fase 4 is separate); on the LLVM backends a sibling `.ll` (and `.cat.o`) is retained beside the requested output after success or link failure.

## Runtime and ABI boundary

There is no C runtime: it was retired on 2026-12-20 (Fase 3) together with the legacy `--native-backend=clang` path, and selecting that flag is rejected with `error[CAT0302]` naming the default `llvm-direct-lld` backend. The product runtime is emitted by Claw itself as LLVM IR alongside the program module (byte/integer output, heap allocation/free for `Anchor`, buffer/slice representations, Arena support, and defect traps; only libc is called), so no runtime source is bundled or copied beside the compiler. The `runtime/` tree holds staged future runtime areas only. The explicit transitional `llvm-object`/`llvm-direct` paths and the text emitter remain until Fase 4 and still link through external `clang`; the no-clang claim belongs to the default backend only.

The type system records layout and ABI metadata in [`compiler/semantic/type_checking/types.h`](./compiler/semantic/type_checking/types.h). Current pass categories are `Void`, `Scalar`, `Direct`, `Indirect`, and `Borrow` (with `Unknown` for unresolved cases). LIR carries pass kinds for parameters and return values. LLVM type lowering uses that metadata to choose direct values, indirect storage/pointers, or borrow-pointer forms; aggregate and choice layouts are represented explicitly rather than treated as an undocumented C ABI.

This is an internal compiler ABI for the generated code, not a promise of a stable external C ABI. `foreign c` and `raw` are explicit language boundaries, and the documented native support is limited to the currently typed/tested subset. Do not treat the IR-runtime functions, generated symbol names, or LIR pass categories as a versioned public ABI.

## Native toolchain

The project is built as a C++20 CMake target. [`CMakeLists.txt`](./CMakeLists.txt) builds the `claw_frontend` library from frontend, analysis, IR, codegen, workspace, and diagnostics sources, then links the `claw` executable with `Threads::Threads`. The current [CI matrix](./.github/workflows/ci.yml) uses Clang, CMake, and Ninja on Linux; Windows jobs are parked disabled and Windows has no native backend until a product Windows backend exists. See [Building](./docs/getting_started/BUILDING.md).

For `claw build`, the driver performs input resolution, project loading, entry validation, semantic checks, ownership checks, and LIR lowering, then builds with the product default backend `llvm-direct-lld` (direct LLVM module construction, IR runtime, in-process LLD, no external `clang`; GNU/Linux x86_64). `--native-backend=clang` was retired on 2026-12-20 (Fase 3) and is rejected with `error[CAT0302]`; `llvm-object`/`llvm-direct` are explicit transitional paths that still link through external `clang` (Fase 4 is separate). Plain `claw build` selects the debug/unoptimized native profile and `--release` the optimized profile; neither is complete PRD debug/release language semantics. The output path defaults according to the project and receives an `.exe` extension when no extension is supplied.

The product build links the exact LLVM 23.1.3 SDK into the compiler (CMake default; `-DCLAW_WITHOUT_LLVM=ON` is the explicit frontend-only variant: check/fmt/doc/mir-check and IR inspection work, native build/run and every `llvm-*` backend are rejected honestly with a diagnostic naming the rebuild with the exact LLVM SDK 23.1.3, never a silent fallback). Admission boundaries are rejected before artifacts are overwritten; the final Arena surface is inside the admission. Windows has no native backend until a product Windows backend exists, and Windows CI stays parked disabled; GNU/Linux x86_64 is the only proven target.

## Tests and evidence

The active runners are intentionally layered:

- [`tests/docs/`](./tests/docs/) checks tagged executable/documentation examples and the `doc` command;
- [`tests/semantic/`](./tests/semantic/) covers parsing, semantic rules, module/workspace behavior, diagnostics, and negative cases;
- [`tests/ir/`](./tests/ir/) checks OIR formatter/golden behavior;
- [`tests/codegen/backend/`](./tests/codegen/backend/) checks LLVM IR markers and backend regressions;
- [`tests/codegen/native/`](./tests/codegen/native/) builds and executes supported native fixtures, including tested workspace and scoped-type paths;
- [`tests/cli/`](./tests/cli/) checks build-status CLI behavior;
- [`tests/run_all_tests.sh`](./tests/run_all_tests.sh) runs the documented suites in order.

Backend tests intentionally retain `.ll` artifacts, and native tests retain generated `.ll` and executable artifacts for inspection. Test success demonstrates the covered fixtures and assertions; it is not evidence that the language is complete or that untested programs have production guarantees.

## Known boundaries

The following boundaries are intentional and should remain visible in architecture discussions:

1. The approved PRD contains staged items and proposals that are not all implemented. Doc-test labels distinguish executable examples from proposals; they do not turn a proposal into compiler support.
2. Native coverage is a supported subset: single-file programs, simple root-entry workspaces, tested `Maybe`/`Result` paths, runtime printing, direct arithmetic/calls, and validated scoped-type fixtures. Full imported-workspace native coverage, broad aggregate construction, the complete collection/builtin surface, and broad raw/FFI lowering are not claimed.
3. General lifetime inference and every aggregate/escape pattern are not implemented; scoped support is validated only in documented cases.
4. Only Arena's experimental heap profile (plain payloads) is implemented; the fixed-pool profile and self-referential payloads are staged, and Arena carries no API stability guarantee.
5. The product default backend (`llvm-direct-lld`, GNU/Linux x86_64, the only proven target) needs no external `clang` or linker; the transitional `llvm-object`/`llvm-direct` paths still link through external `clang` until Fase 4, and the retired `--native-backend=clang` flag is rejected with `error[CAT0302]`. No stable public ABI is promised.
6. Architecture descriptions must be checked against code, tests, and changelog entries as the compiler evolves.

## Useful entry points

- [`README.md`](./README.md) — user-facing status and language overview.
- [`AGENTS.md`](./AGENTS.md) — repository rules and verification commands.
- [`compiler/README.md`](./compiler/README.md) — compiler directory map.
- [`docs/compiler/STATUS.md`](./docs/compiler/STATUS.md) — implementation status and boundaries.
- [`docs/compiler/frontend-safety-status.md`](./docs/compiler/frontend-safety-status.md) — safety verification notes.
- [`changelog/`](./changelog/) — dated implementation evidence and regressions.

## Kontrak pembagian pemeriksaan ownership (Setya, 18 Des 2026)

- Pengecekan sederhana dan diagnostik awal ownership/borrow di semantic dan HIR (`compiler/semantic/`, `compiler/ir/hir/`).
- Pemeriksaan utama yang butuh CFG, dataflow, dan analisis penggunaan variabel di MIR (`compiler/ir/mir/analysis/{move_analysis,borrow_check,lifetime_analysis,drop_analysis}`).
- Keadaan jujur saat ini: AIR adalah tahap HIR, OIR adalah tahap MIR, LIR backend-facing. Ownership checker utama masih di `compiler/ownership/` atas AST/sema (path-oriented), belum analisis MIR penuh; folder `compiler/ir/mir/{builder,representation,transform}` dan `compiler/ir/hir/{lowering,representation}` adalah penanda staged rencana itu, bukan klaim sudah ada.
- Slice MIR pertama nyata (18 Des 2026): CFG MIR (`compiler/ir/mir/analysis/mir_cfg.{h,cpp}`), validasi struktural (`compiler/ir/mir/validation/`), dan dataflow keadaan drop per binding (`compiler/ir/mir/analysis/drop_analysis/`) berjalan sebagai gate pipeline di batas MIR -> LIR dan mode internal `claw mir-check`. Temuan definite (double-drop, use-after-drop, target lompat hilang, dll.) menghentikan lowering sebagai internal error; temuan "maybe" hanya catatan. Move/borrow/lifetime utama saat itu belum pindah ke MIR karena operand MIR belum membawa penanda pass-kind/move.
- Slice MIR kedua (19 Des 2026): operand MIR kini membawa penanda kategori tempat (`MirPlaceKind`: plain/owned/ref/ref mut/carrier) dan pemakaian eksplisit (`MirUseKind` untuk `ref`/`ref mut`), di-stamp saat lowering. Dataflow keadaan move (`analysis/move_analysis/`: use-after-move, drop-after-move) dan borrow check berbasis liveness (`analysis/borrow_check/`: mutasi/move/drop pemilik selagi borrow hidup, dua `ref mut`, borrow bersama selagi `ref mut` hidup; reborrow di bawah borrow hidup dikecualikan, baca pemilik bukan konflik) berjalan di gate yang sama. Ini bukan ownership MIR penuh: checker utama yang lexical dengan diagnostik tutor tetap di `compiler/ownership/`; argumen call ke callee builtin/foreign, konsumsi scrutinee pick/try/scan, provenance borrow dari call, dan presisi path field belum dilacak di MIR (dihitung untracked di laporan `claw mir-check`). Lifetime analysis tetap staged/internal.
- Filosofi permukaan: lifetime dihilangkan dari permukaan pemakai, compiler yang menangani. Pesan error tidak membahas lifetime; error menunjuk masalahnya dengan tutor/cara yang benar. Nama internal `lifetime_analysis` boleh, bukan pesan ke pemakai.
