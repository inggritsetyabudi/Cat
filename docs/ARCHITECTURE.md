# C@ Compiler Architecture

**Last updated:** 2026-12-26. Implementation status lives in [`docs/compiler/STATUS.md`](compiler/STATUS.md); this document describes how the compiler is put together, not the complete language design or a production-readiness claim.

## Status and sources of truth

C@ is an in-progress systems language and compiler. The approved language direction is documented in [`docs/design/prd/PRD.md`](./design/prd/PRD.md), with version sequencing and acceptance boundaries in [`docs/design/prd/PRD-CHANGES-v0.1-to-v1.0.md`](./design/prd/PRD-CHANGES-v0.1-to-v1.0.md) and post-v1 staging in [`docs/design/roadmap/ROADMAP-v1-plus.md`](./design/roadmap/ROADMAP-v1-plus.md). Those documents describe decisions and targets; implementation status is established here from compiler code, tests, and [`docs/changelog/`](./changelog/).

The currently verified implementation includes a revised syntax subset, workspace entry validation, semantic analysis, path-oriented ownership checks, HIR/MIR/LIR lowering, LLVM IR emission, and native executable generation for tested cases. It does **not** implement every ratified or proposed language feature. In particular, the full collection/builtin surface, broad lifetime inference, and broader raw/FFI lowering remain bounded or incomplete (the final typed `Arena[T]`/`Pool[T, N]` surface is implemented natively; see STATUS). See [`docs/compiler/STATUS.md`](compiler/STATUS.md).

## System shape

```mermaid
flowchart TD
    A["C@ source (.cat) / workspace (claw.toml)"]
    B["input resolution and package/module loading"]
    C["lexer -> parser -> AST"]
    D["semantic analysis (types, names, imports, visibility, constructs)"]
    HIR["HIR (claw hir)"]
    E["ownership / borrow checking (supported checked paths)"]
    F["MIR (typed/lowered control flow, bindings, drops, choices, try)"]
    G["LIR (backend-facing blocks, layouts, ABI and safety metadata)"]
    H["LLVM IR"]
    LLVM["claw llvm output"]
    I["llvm-direct-lld only backend (direct LLVM + IR runtime + in-process LLD)"]
    J["native executable (.exe only on Windows; no extension on Linux/macOS)"]

    A --> B
    B --> C
    C --> D
    D --> E
    D --> HIR
    E --> F
    F --> G
    G --> H
    H --> I
    H --> LLVM
    I --> J
```

The stages are implemented in [`compiler/`](../compiler). The command driver is [`compiler/claw_driver/main.cpp`](../compiler/claw_driver/main.cpp) with helpers in `compiler/claw_driver/driver_output.cpp`, `driver_paths.cpp`, `driver_entry.cpp`, `driver_cli.cpp`, `driver_run.cpp`, `driver_fmt*.cpp`, and `driver_dead_code*.cpp` (shared declarations in `driver_internal.h`); it owns command dispatch, project validation, diagnostics, and orchestration. The native link boundary is [`compiler/claw_driver/native_build.cpp`](../compiler/claw_driver/native_build.cpp).

## Frontend and workspace ownership

### Input and workspace loading

[`compiler/claw_driver/workspace/`](../compiler/claw_driver/workspace) (loader sources in `workspace/config.cpp`, `workspace/workspace_helpers.cpp`, `workspace_paths.cpp`, `workspace_module.cpp`, `workspace_exports.cpp`, `workspace_imports.cpp`, and `workspace_load.cpp`; shared declarations in `workspace/workspace_internal.h`) resolves a file or workspace path, parses `claw.toml` when present, discovers the root `main.cat`, and constructs the loaded project and module graph. The current workspace contract is deliberately explicit:

- the root `main.cat` is the entry module;
- exactly one valid `fn main` is required in the entry unit;
- `main.cat` is not a normal importable module surface;
- each `.cat` file is one module, with parent directories forming its namespace;
- `share` controls importable declarations; imports are path-based and may require aliases;
- module cycles, invalid `super` paths, and private type/item leakage are rejected by the frontend tests.

This is a file/module graph, not a separate `modules.cat` manifest model. The loader and config parser are separate from parsing a source file so `validate` can run exactly the `check` stages (MIR gate included) plus entry validation without native code generation.

### Lexer, parser, AST

[`compiler/claw_frontend/lexer/`](../compiler/claw_frontend/lexer) tokenizes source and handles literal escape support. [`compiler/claw_frontend/parser/`](../compiler/claw_frontend/parser) parses one file into the AST declared in [`compiler/claw_frontend/ast/ast.h`](../compiler/claw_frontend/ast/ast.h). The parser owns grammar recovery and constructs declarations, types, statements, expressions, `if`/`pick`, `try`, scopes, imports, shapes, choices, contracts, and implementations. Parser diagnostics retain source spans for later formatting.

### Semantic analysis

[`compiler/claw_semantic/type_checking/sema/`](../compiler/claw_semantic/type_checking/sema), together with [`compiler/claw_semantic/type_checking/types/`](../compiler/claw_semantic/type_checking/types), [`choice_utils.cpp`](../compiler/claw_semantic/type_checking/choice_utils.cpp), [`builtin_methods.cpp`](../compiler/claw_semantic/type_checking/builtin_methods.cpp), and [`numeric_literals.cpp`](../compiler/claw_semantic/type_checking/numeric_literals.cpp), resolves names and types and validates language rules. This includes nominal identity across modules, visibility, generic arguments, choice/pattern rules, `Result`/`Maybe` handling, `try` constraints, must-use checks, shape restrictions, and the currently supported builtin methods. Diagnostics are structured in [`compiler/claw_frontend/diagnostics/`](../compiler/claw_frontend/diagnostics).

Semantic analysis is instantiated per loaded unit, with imported bindings and target information supplied by the driver. It is therefore not a single global AST pass: workspace loading establishes the graph and each unit's analyzer validates its local source against that graph.

## Ownership and borrowing analysis

Ownership analysis is implemented by [`compiler/claw_ownership/`](../compiler/claw_ownership). The checker tracks binding identity and ownership-sensitive uses, including moves, drops, returned values, `Result`/`try` consumption, path-based field overlap, mutable borrowing, and escape diagnostics for the supported subset. [`scope.h`](../compiler/claw_semantic/name_resolution/scope.h) and [`scope.cpp`](../compiler/claw_semantic/name_resolution/scope.cpp) carry scope/view-shape information used by scoped references.

The user-facing model aims for explicit ownership with implicit lifetimes, no GC, and explicit unsafe boundaries. The implementation should be read as a bounded checker, not as proof that every ownership scenario is covered. Current validated paths include `ref`, `ref mut`, scoped references, local borrowed aggregates (`view shape[s]`), tested direct scoped types and nested forms such as `Box[Name[s]]`, `Anchor.new(value)`, and relevant negative tests. Generic shape literals in nested scoped forms require an expected concrete type; general lifetime inference is not implemented. The final Arena surface is implemented and admitted by the only backend: typed `Arena[T]` with `alloc` returning `Id[T]`, owned payloads (including `Unit`/zero-size and owned closures) dropped in reverse order at `reset`/scope exit, self-referential payloads through `Id[T]`, and inline `Pool[T, N]` with the identical API plus static `take()`; threading runtime remains staged (Send/Sync facts are auto-derived).

The code and test layout intentionally distinguish semantic analysis from ownership analysis. For example, the current `hir` path can emit after semantic analysis without running the ownership pass, while the checked frontend/MIR/native paths exercise ownership-sensitive behavior. Do not infer ownership coverage from a HIR dump alone.

## Intermediate representations and backend

The IR layers are explicit and inspectable:

- **HIR (high-level IR):** [`compiler/claw_ir/hir/hir.h`](../compiler/claw_ir/hir/hir.h) and `hir.cpp` print a representation close to the analyzed AST. It is useful for frontend/semantic inspection.
- **MIR (mid-level IR):** [`compiler/claw_ir/mir/mir.h`](../compiler/claw_ir/mir/mir.h) and [`compiler/claw_ir/mir/`](../compiler/claw_ir/mir) represent typed operations such as bindings, stores, returns, drops, branches, scans, picks, `try`, choice construction, and calls. MIR carries binding keys and ownership-relevant operations used by later stages.
- **LIR (lowered/backend IR):** [`compiler/claw_ir/lir/lir.h`](../compiler/claw_ir/lir/lir.h) and the `compiler/claw_ir/lir/` sources (`lir_helpers.cpp`, `lir_calls.cpp`, `lir_lower.cpp`, `lir_format.cpp`, `lir_program.cpp`; shared declarations in `lir_internal.h`) provide backend-facing basic blocks, calls, control flow, layouts, linkage, safety tags, and ABI metadata. The MIR formatter and golden tests make this lowering inspectable.

[`compiler/claw_backend/codegen/`](../compiler/claw_backend/codegen) lowers the backend representation to LLVM IR. Lowering is the direct builder under `compiler/claw_backend/codegen/direct/` (admission + LLVM Module API construction); `claw llvm` prints that builder's verified IR, exactly what a debug build lowers (`--release` prints the exact merged whole-program module a release build links). The text emitter was removed in Fase 4 (2026-12-20). A build writes the executable and its implicit `.cat.o` object only -- no `.ll` file and no materialized IR text; `claw llvm [--release] <input>` prints IR on demand (the exact whole-program module with `--release`).

## Runtime and ABI boundary

There is no C runtime: it was retired on 2026-12-20 (Fase 3) together with the legacy clang backend path, and there is no backend-selection flag (unknown options are generic errors) (the only backend is the default `llvm-direct-lld`). The product runtime is emitted by Claw itself as LLVM IR (a separate runtime object in debug builds; merged into the one whole-program module, internalized outside the audited preserve list, in release builds) (byte/integer output, heap allocation/free for `Anchor`, buffer/slice representations, Arena support, and defect traps; only libc is called), so no runtime source is bundled or copied beside the compiler. The `compiler/claw_runtime/` tree holds staged future runtime areas only. Fase 4 slices 2-4 completed 2026-12-20: `llvm-direct`/`llvm-object` tokens retired (no deprecation pause; generic unknown build options since 2026-12-23), external-`clang` link tail and text emitter removed, `claw llvm` prints the direct builder's verified IR (same admission as build), the old IR-command alias retired (a generic unknown command since 2026-12-23), frontend-only variant rejects `claw llvm` honestly. The only backend is `llvm-direct-lld` (no external `clang`).

The type system records layout and ABI metadata in [`compiler/claw_semantic/type_checking/types.h`](../compiler/claw_semantic/type_checking/types.h). Current pass categories are `Void`, `Scalar`, `Direct`, `Indirect`, and `Borrow` (with `Unknown` for unresolved cases). LIR carries pass kinds for parameters and return values. LLVM type lowering uses that metadata to choose direct values, indirect storage/pointers, or borrow-pointer forms; aggregate and choice layouts are represented explicitly rather than treated as an undocumented C ABI.

This is an internal compiler ABI for the generated code, not a promise of a stable external C ABI. `foreign c` and `raw` are explicit language boundaries, and the documented native support is limited to the currently typed/tested subset. Do not treat the IR-runtime functions, generated symbol names, or LIR pass categories as a versioned public ABI.

## Native toolchain

The project is built as a C++20 CMake target. [`CMakeLists.txt`](../CMakeLists.txt) builds the `claw_frontend` library from frontend, analysis, IR, codegen, workspace, and diagnostics sources, then links the `claw` executable with `Threads::Threads`. The current [CI matrix](../.github/workflows/ci.yml) uses Clang, CMake, and Ninja on Linux; Windows jobs are parked disabled and Windows has no native backend until a product Windows backend exists. See [Building](getting_started/BUILDING.md).

For `claw build`, the driver performs input resolution, project loading, entry validation, semantic checks, ownership checks, and LIR lowering, then builds with the only backend, `llvm-direct-lld` (direct LLVM module construction, IR runtime, in-process LLD, no external `clang`; GNU/Linux x86_64). The legacy clang backend was retired on 2026-12-20 (Fase 3), the transitional backend tokens in Fase 4 (2026-12-20), and the last single-value selection flag on 2026-12-25: there is no backend-selection flag, and an unknown option is a generic error tutoring `claw build [--release] <input> [output]`. Plain `claw build` selects the debug/unoptimized native profile and `--release` the optimized profile; neither is complete PRD debug/release language semantics. The default output name carries the target OS executable suffix (`.exe` on Windows, no extension on Linux/macOS; `nativeExecutableSuffix` in `claw_driver/native_build.h` is the one place that decides it), and an explicit output path is used exactly as given.

The product build links the exact LLVM 23.1.3 SDK into the compiler (CMake default; `-DCLAW_WITHOUT_LLVM=ON` is the explicit frontend-only variant: check/fmt/doc/mir-check and IR inspection work, native build/run and every `llvm-*` backend are rejected honestly with a diagnostic naming the rebuild with the exact LLVM SDK 23.1.3, never a silent fallback). Admission boundaries are rejected before artifacts are overwritten; the final Arena surface is inside the admission. Windows has no native backend until a product Windows backend exists, and Windows CI stays parked disabled; GNU/Linux x86_64 is the only proven target.

## Tests and evidence

The active runners are intentionally layered:

- [`compiler/claw_tests/docs/`](../compiler/claw_tests/docs) checks tagged executable/documentation examples and the `doc` command;
- [`compiler/claw_tests/semantic/`](../compiler/claw_tests/semantic) covers parsing, semantic rules, module/workspace behavior, diagnostics, and negative cases;
- [`compiler/claw_tests/ir/`](../compiler/claw_tests/ir) checks MIR formatter/golden behavior;
- [`compiler/claw_tests/codegen/backend/`](../compiler/claw_tests/codegen/backend) checks LLVM IR markers and backend regressions;
- [`compiler/claw_tests/codegen/native/`](../compiler/claw_tests/codegen/native) builds and executes supported native fixtures, including tested workspace and scoped-type paths;
- [`compiler/claw_tests/cli/`](../compiler/claw_tests/cli) checks build-status CLI behavior;
- [`compiler/claw_tests/run_all_tests.sh`](../compiler/claw_tests/run_all_tests.sh) runs the documented suites in order.

Backend tests intentionally retain `.ll` artifacts, and native tests retain generated `.ll` and executable artifacts for inspection. Test success demonstrates the covered fixtures and assertions; it is not evidence that the language is complete or that untested programs have production guarantees.

## Known boundaries

The following boundaries are intentional and should remain visible in architecture discussions:

1. The approved PRD contains staged items and proposals that are not all implemented. Doc-test labels distinguish executable examples from proposals; they do not turn a proposal into compiler support.
2. Native coverage is a supported subset: single-file programs, simple root-entry workspaces, tested `Maybe`/`Result` paths, runtime printing, direct arithmetic/calls, and validated scoped-type fixtures. Full imported-workspace native coverage, broad aggregate construction, the complete collection/builtin surface, and broad raw/FFI lowering are not claimed.
3. General lifetime inference and every aggregate/escape pattern are not implemented; scoped support is validated only in documented cases.
4. The final `Arena[T]`/`Pool[T, N]` surface is implemented natively (owned/`Unit`/zero-size/`fn` payloads, `Id[T]` self-reference, static `take()`); no stable public ABI or API-stability guarantee is promised for it yet.
5. The only backend (`llvm-direct-lld`, GNU/Linux x86_64, the only proven target) needs no external `clang` or linker; there is no backend-selection flag (an unknown option is a generic error). No stable public ABI is promised.
6. Architecture descriptions must be checked against code, tests, and changelog entries as the compiler evolves.

## Useful entry points

- [`README.md`](../README.md) — user-facing status and language overview.
- [`AGENTS.md`](../AGENTS.md) — repository rules and verification commands.
- [`compiler/README.md`](../compiler/README.md) — compiler directory map.
- [`docs/compiler/STATUS.md`](compiler/STATUS.md) — implementation status and boundaries.
- [`docs/compiler/frontend-safety-status.md`](compiler/frontend-safety-status.md) — safety verification notes.
- [`docs/changelog/`](./changelog/) — dated implementation evidence and regressions.

## Kontrak pembagian pemeriksaan ownership (keputusan desain teratifikasi, 18 Des 2026)

- Pengecekan sederhana dan diagnostik awal ownership/borrow di semantic dan HIR (`compiler/claw_semantic/`, `compiler/claw_ir/hir/`).
- Pemeriksaan utama yang butuh CFG, dataflow, dan analisis penggunaan variabel di MIR (`compiler/claw_ir/mir/analysis/{move_analysis,borrow_check,lifetime_analysis,drop_analysis}`).
- Keadaan jujur saat ini: HIR adalah tahap analyzed-AST, MIR tahap typed/lowered, LIR backend-facing. Ownership checker utama masih di `compiler/claw_ownership/` atas AST/sema (path-oriented), belum analisis MIR penuh; folder `compiler/claw_ir/mir/{builder,representation,transform}` dan `compiler/claw_ir/hir/{lowering,representation}` adalah penanda staged rencana itu, bukan klaim sudah ada.
- Slice MIR pertama nyata (18 Des 2026): CFG MIR (`compiler/claw_ir/mir/analysis/mir_cfg.{h,cpp}`), validasi struktural (`compiler/claw_ir/mir/validation/`), dan dataflow keadaan drop per binding (`compiler/claw_ir/mir/analysis/drop_analysis/`) berjalan sebagai gate pipeline di batas MIR -> LIR dan mode internal `claw mir-check`. Temuan definite (double-drop, use-after-drop, target lompat hilang, dll.) menghentikan lowering sebagai internal error; temuan "maybe" hanya catatan. Move/borrow/lifetime utama saat itu belum pindah ke MIR karena operand MIR belum membawa penanda pass-kind/move.
- Slice MIR kedua (19 Des 2026): operand MIR kini membawa penanda kategori tempat (`MirPlaceKind`: plain/owned/ref/ref mut/carrier) dan pemakaian eksplisit (`MirUseKind` untuk `ref`/`ref mut`), di-stamp saat lowering. Dataflow keadaan move (`analysis/move_analysis/`: use-after-move, drop-after-move) dan borrow check berbasis liveness (`analysis/borrow_check/`: mutasi/move/drop pemilik selagi borrow hidup, dua `ref mut`, borrow bersama selagi `ref mut` hidup; reborrow di bawah borrow hidup dikecualikan, baca pemilik bukan konflik) berjalan di gate yang sama. Ini bukan ownership MIR penuh: checker utama yang lexical dengan diagnostik tutor tetap di `compiler/claw_ownership/`. Slice berikutnya menutup argumen call builtin/foreign/closure/print, konsumsi scrutinee pick/try, scan borrow, dan presisi path field (23 Des 2026), lalu provenance carrier/token warisan pick-try/capture closure/branch-merge/parameter/static dan root parameter scan/reborrow (23 Des 2026, dua slice paralel yang digabung; sweep korpus tree gabungan: untracked-borrow-bindings 0, borrow terlacak 837 atas 468 file mencapai MIR dari 1.224 file korpus, definite 1 = true positive escape closure yang diketahui); borrow hasil call closure dilacak may-set capture+argumen, dan proyeksi temporary anonim serta scan literal/temporary tanpa root bernama dilacak ber-root slot temporary-nya sendiri (`$anon:%tN`, 25 Des 2026; menyimpan borrow-nya melampaui konstruk pembuatnya tetap escape definite), jadi residual untracked yang dihitung di laporan `claw mir-check` tinggal sumber tanpa stamp provenance yang bisa diikuti. Lifetime analysis tetap staged/internal.
- Filosofi permukaan: lifetime dihilangkan dari permukaan pemakai, compiler yang menangani. Pesan error tidak membahas lifetime; error menunjuk masalahnya dengan tutor/cara yang benar. Nama internal `lifetime_analysis` boleh, bukan pesan ke pemakai.
