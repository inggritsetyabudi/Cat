# Claw memory-safety invariants — theorem, assumptions, and guarantee limits

**Document status:** written formal argument, first 2026-12-23,
updated 2026-12-25.
**Implementation basis assessed:** `main` `01a75566` (PR #133,
integration batch 27); this document's initial basis `80c39a6` (PR #94) is
mentioned only as audit history. **Not a machine-checked formal proof.** There is no proof
assistant, machine-verified model, or verification of the compiler
against a formal semantics in this repo; formal verification of the borrow
checker is a v2.0 roadmap item
([ROADMAP-v1-plus.md](roadmap/ROADMAP-v1-plus.md) §9), not yet
done. This document states exactly the guarantee the Cat design
*targets*, the per-layer invariants that must enforce it, the evidence
available for each invariant, and — equally important — the gaps
that keep that guarantee from **holding unconditionally today**.

This document changes no language decision. The normative decisions
remain [PRD.md](prd/PRD.md) and [SPEC.md](../../spec/SPEC.md);
implementation status remains [STATUS.md](../compiler/STATUS.md) and
the G2 ledger [FEATURE-STATUS.md](FEATURE-STATUS.md). If this document
conflicts with the code, the code and tests win and this document
is what must be fixed.

## 1. The claimed safety theorem

### 1.1 Definitions

- **Safe program**: a Cat program containing no `raw` block,
  no `foreign c` declaration/call, and linking no foreign
  library (`claw.toml` declares no signatures;
  signature-shaped entries there are a generic config error). All
  code that runs is Cat code compiled by Claw plus the runtime
  IR the compiler itself emits.
- **Passes**: `claw check` *and* `claw build` (debug or
  `--release`) both succeed in producing an executable. `check`
  alone is **not enough** for this theorem, but no longer because of
  the MIR gate: since integration batch 18 `claw check` runs sema +
  the ownership checker over the AST, then lowers MIR for every unit on exactly
  the build path and runs the same `enforceMirCheck` without
  LIR/codegen (`compiler/claw_driver/main.cpp`), so definite MIR
  findings are rejected by `check` with the same code/span/tutor as
  build. What remains build-path-only is backend admission
  (`compiler/claw_backend/codegen/direct/admission_*.cpp`,
  including rejection of the staged native subset) and warning promotion
  on release builds. The 2026-12-23 audit found six borrow patterns
  that then passed `check` and were only rejected at build; that class
  is closed by frontend rejection plus this MIR gate in `check`
  (§6 item 2), so that history is no longer current behavior.
- **Target**: GNU/Linux x86_64, the only proven target.
  The sole backend is `llvm-direct-lld` (LLVM 23.1.3 linked
  into Claw, LLD in-process, no external `clang`, no
  silent fallback).

### 1.2 Theorem statement (design contract)

> For every safe program that passes on the target above, execution
> of its executable — on any input, debug or release — never:
>
> 1. reads or writes freed memory
>    (use-after-free), frees the same memory twice
>    (double-free), or frees memory it does not own;
> 2. reads or writes outside the bounds of a valid allocation/object
>    (out-of-bounds) silently;
> 3. reads a value that is uninitialized, already moved
>    (moved), or already dropped;
> 4. holds two overlapping mutable borrows, or a read borrow
>    overlapping its owner's mutation, at the same
>    time (`ref mut` exclusivity aliasing);
> 5. suffers a data race (safe programs are single-threaded;
>    there is no threading surface, see §5);
> 6. interprets a value's bits as another type (type confusion),
>    including violating the UTF-8 invariant of `String`/`Str` and the
>    `choice`/`Maybe`/`Result` discriminant;
> 7. accesses an Arena/Pool element outside a memory-valid slot
>    (the stale/foreign `Id` contract in release is discussed in §5 —
>    that is a contract-permitted logic bug, not an invalid memory
>    access).
>
> Every design-predictable runtime failure — integer overflow,
> division/modulo by zero, shift beyond width, narrowing cast,
> out-of-bounds index/span, stale/foreign `Id` on debug `get`/`get_mut`,
> full Pool, OOM on an infallible operation — ends as a
> **controlled trap**: the process stops before the invalid access
> happens, rather than continuing with corrupted memory. Named traps
> print a `fatal:`/`panic:` message to stderr then `abort()`,
> including index/span/range traps naming the index/range and
> its length (the OOB trap-message slice, 2026-12-23). Main-thread
> stack exhaustion ends as `fatal: stack overflow; …` then
> `_exit(101)` through the B7 guard, with the discrimination limits of §5.

What this theorem does **not** claim: termination, program logic
correctness, absence of leaks on every path (abort/panic and `Anchor`
cycles can leave unreachable allocations), time/memory bounds,
security against side-channel attacks, and behavior
after the process receives an external signal.

### 1.3 Theorem status on 2026-12-25: not yet unconditional

The theorem above is the contract that must be enforced; this document
must not be read as a claim that the implementation already
meets it unconditionally. Two borrow-class counterexamples
found by audit have been closed and became regression fixtures:

1. Borrow audit 2026-12-23: a `Span[T]` in a user-defined `choice`
   payload was not registered as a borrow of its owner,
   so a program passed `check`+`build` and then read freed
   memory. Closed by PR #101 (borrowed payloads
   rejected CAT0114).
2. Adversarial borrow re-audit 2026-12-24 on main
   `cec4b64` (PR #115), 157 new probes (123 dangerous, 34 valid/conservative): borrow
   results (`Span`/`Str`/`ref`) from methods defined in another
   module were not bound to their owner on the caller side, because
   the exported signature summary did not carry the borrow source
   proven by body analysis in the defining module. The caller
   could `push` until realloc or replace the owner while the view
   lived; read-UAF was proven in debug and release (garbage values and
   invalid UTF-8 bytes), including generic methods and
   argument-sourced ones. Closed by this re-audit slice, then
   made precise by the 2026-12-24 residual slice: the export summary
   proves the borrow source from the defining body (a syntactic
   provenance walk; argument-sourced `view_of`, a static `label`
   binds no owner) and marks it
   proven, and the ownership checker trusts only that proven
   source. Since the 2026-12-25 return-merge slice that proven source
   is a complete parameter may-set: functions/methods/
   generics/share that return a carrier from several
   parameters, branches, explicit returns, subset forwarding,
   var rebinds (conditional = union, unconditional = replace),
   or recursion (least fixpoint of source equations, so
   a parameter never reached by a base return does not
   participate) name all their sources in the signature summary,
   and the caller binds exactly those owners — mutation of
   a non-source input while the carrier lives is valid, mutation of any
   source is rejected. The export walk proves the same may-set
   across modules. Since the 2026-12-25 contract-subset slice
   bound dispatch carries its source equations: at the
   generic definition its summary stays conservative over all
   borrow-typed inputs (it must hold for every impl),
   but at a concrete or partial instantiation its exact subset
   is proven from the source equations of the single implementation body
   chosen by the overlap rule — including generic
   impls, nested generic forwarding, recursion, bound
   operators, and cross-module share export equations — so
   mutation of an input the chosen implementation never
   returns is valid, while mutation/move of a chosen source
   stays rejected. Narrowing comes only from impl-body proof:
   dispatch not resolved to exactly one impl, an impl
   whose equations are unproven, and an unknown input
   selected by an equation all fall back to the complete conservative
   set, not a guessed subset. Unproven sources — an export whose walk fails, a closure,
   foreign — stay conservative: all candidate owners
   (receiver + borrow-typed arguments) are bound until the
   view's last use, the same set the MIR gate
   stamps.
   Carrier returns `Maybe[Span]`/`Maybe[Str]`/
   `Result[ref T, ArenaError]` from methods and forwarding
   through a generic bound are valid and bound to the same owner;
   `if`/`pick` branch merges are valid when the candidate may-set
   union is proven complete, however many owners
   it names — two distinct owners, an unproven call whose
   borrow-typed inputs (the same set as the MIR
   stamp) name several owners, and a payload-less side
   (`None`/`Fail(...)`/`Some("static")`, no owner) —
   and the merge receiver (binding/assignment/by-value
   argument/`pick` scrutinee/`try`) binds one token per
   candidate, so mutation/move of any candidate while the
   carrier lives is rejected `CAT0202`/`CAT0201` in `check`;
   only unproven provenance (foreign/closure results,
   unknown inputs) stays conservatively rejected so the
   multi-candidate guard is not bypassed, fixtures
   `revise_borrow_carrier_merge_none` +
   `revise_borrow_carrier_merge_call_candidate` +
   `revise_borrow_carrier_merge_mayset` +
   `revise_bad_borrow_carrier_merge_*` and the return pair
   `revise_borrow_return_merge_mayset` +
   `revise_borrow_return_merge_workspace` +
   `revise_bad_borrow_return_merge_*`; an
   `Ok(ref place)` payload stores the owner place's address,
   not a copy. The provenance walk proves a sibling method
   only when the receiver's nominal type is its impl type
   and a builtin method only on a builtin receiver; a carrier
   nested in another type constructor
   (`Vec[Maybe[Span]]`, including generic substitution) is
   rejected because its owner is untracked. Fixtures:
   `revise_bad_cross_module_method_span_push`,
   `revise_bad_cross_module_method_ref_reassign`,
   `revise_bad_cross_module_method_arg_source`, the valid pair
   `revise_cross_module_method_borrow`.
   A carrier containing only `fn` in its payload
   (`Span[fn]`, `Maybe[Span[fn]]`, `ref Vec[fn]`, `ref fn`,
   `Map.get`/`Arena.get` results with `fn` payload) borrows
   *its owner place* alongside the capture owner marked
   on it: proven-empty closure provenance
   (non-capturing closure elements) never proves the
   carrier borrows no owner. In the frontend,
   such a carrier's candidate set names the lexical/place owner
   token plus the capture token; member/index/explicit-`ref` derivation and proven
   call/operator sources add the storage-owner place token when
   their capture set is proven empty. At the MIR gate,
   a provenance event from the storage-owner place or an explicit
   `ref` roots the view result at that place alongside its capture
   root, so owner push/insert/reset/rebind/move
   while the view lives is a definite conflict at both layers
   (`CAT0202` in `check` for receiver mutation). Fixtures:
   `revise_bad_span_fn_*`, `revise_bad_try_span_fn_*`,
   `revise_bad_ref_vec_fn_push`,
   `revise_bad_ref_fn_rebind_while_live`,
   `revise_bad_map_fn_get_insert`,
   `revise_bad_arena_fn_get_reset`,
   `revise_bad_closure_capture_span_fn_push`, the exact valid pair
   `revise_span_fn_borrow`, MIR unit
   `testCarrierProvenance` case `Span[fn]`.

After that slice, the re-audit found no new counterexample
among its 157 probes (88/89 dangerous single-file probes
rejected in `check`, the only one that ran was a stale-Id `get`
ending in a controlled panic per contract; multi-module and
pick/scan/closure/branch transfer probes were all
rejected in `check`; valid paired programs ran exactly in debug and
release except staged surfaces rejected by name). That is
test evidence on the audit corpus, not a machine-checked formal proof:
the honest statement remains *the theorem is a design target whose
known counterexamples have been closed and re-audited
clean on that corpus*, not an unconditional guarantee for
all programs. Argument-weakening gaps are detailed in §6.

## 2. Assumptions and trusted base

The theorem is conditional on the following components behaving per
their specifications. A bug in any of them voids the guarantee without
violating any layer invariant in §3:

| Component | What is trusted | Notes |
|---|---|---|
| LLVM 23.1.3 (optimizer + x86_64 codegen) | IR passing `llvm::verifyModule` (`compiler/claw_backend/codegen/native_object.cpp`, `compiler/claw_native/src/runtime_object.cpp`) is compiled preserving IR semantics, including the `take()` atomic and traps | The LLVM verifier checks IR shape, not Cat program correctness. An LLVM miscompile = outside the guarantee |
| In-process LLD + CRT linking | Symbols, relocations, and startup (`_start`/CRT) are correct; the produced executable is the lowered program | Only the default libc is linked; `claw.toml` link keys are not yet pinned |
| libc (glibc) | `malloc`/`free`/`realloc`, `abort`, `fputs`/`fflush`, and the functions the runtime IR calls behave per the C contract | The allocator is part of the trusted base: the runtime relies on `malloc` returning non-overlapping memory of the requested size or NULL |
| System V AMD64 ABI | Argument/return classification, alignment, and the layout the backend emits match what the runtime IR and libc assume | Canonical layout is computed by the compiler (`compiler/claw_semantic/type_checking/types/types_layout.cpp`); the Cat-internal ABI is not yet stable across versions and is not a public guarantee |
| Linux OS/kernel + x86_64 hardware | Process memory protection, signal semantics (`SIGABRT`/`SIGILL`/`SIGSEGV`), a stack growing to the rlimit bound | Main-thread stack overflow is caught by the B7 guard into `fatal: stack overflow; …` + `_exit(101)`; its discrimination limits are in §5 |
| C++ bootstrap compiler | Claw itself (C++20) suffers no UB while compiling; the host compiler building Claw is correct | The compiler is tested under ASan/UBSan/LSan in CI, but that is testing, not proof of UB absence. `compiler/claw_bootstrap/` and `compiler/claw_runtime/` currently hold only staged READMEs — there is no C runtime; the product runtime is IR emitted by `compiler/claw_native/` |
| Program source | The source bytes are what the user intended; no hostile modification of the executable/`target/` between build and run | Outside this document's threat model |

## 3. Per-layer invariants

The real pipeline (`compiler/claw_driver/main.cpp`): lexer/parser →
sema → ownership checker (AST) → MIR → MIR gate at the
MIR→LIR boundary → LIR → backend admission → direct LLVM builder + runtime
IR → `verifyModule` → object → LLD. `claw check` stops after the
same MIR gate over every unit, without LIR/codegen. HIR (`compiler/claw_ir/hir/`)
is a text emitter for inspection (`claw hir`), **not** a layer
programs pass through toward codegen; safety invariants must not
depend on it.

### 3.1 Lexer/parser (`compiler/claw_frontend/`)

- **P1 — Hostile input does not crash the compiler.** Malformed source
  (invalid UTF-8, NUL, unterminated literals, binary garbage) is rejected
  with a coded diagnostic, not a segfault/hang. Nesting depth
  is bounded at 256 by `DepthGuard`
  (`compiler/claw_frontend/parser/parser.h`), so parser recursion
  over deeply nested input stops with error CAT0002.
- **P2 — Literals are valid in range and encoding.** Integer/
  float literals outside the target type's range, invalid escapes, and `Char`
  surrogates are rejected in the frontend; string/char literals are valid UTF-8 /
  Unicode scalars from birth
  (`compiler/claw_frontend/lexer/literal_escapes.cpp`). This is the foundation of
  the UTF-8 invariant in §1.2 item 6: there is no safe way to create
  an invalid `String`/`Str`/`Char` from a literal.
- **P3 — Only ratified syntax forms an AST.**
  Forms outside the ratified syntax are rejected — generically for
  non-keywords in the wrong position, with a tutor for design-forbidden
  forms such as `*deref`; an unknown annotation is an error. The parser
  does not accept a form whose safety semantics are undecided
  and then guess its meaning.

### 3.2 Sema (`compiler/claw_semantic/`)

- **S1 — Every expression has a resolved type or the program is
  rejected.** There is no silent coercion that changes representation:
  implicit narrowing (e.g. `Int64` to an `Int32` parameter) is rejected,
  indices must be `USize`, `String`/`Str` cannot be integer-indexed
  (UTF-8), `Char` arithmetic is undecided and therefore not
  silently accepted.
- **S2 — Owned layout is finite and known.** Owned layout cycles
  without indirection are rejected ("Owned type layout cycle
  requires indirection", `sema_top_level.cpp`); the size/alignment of
  every type reaching the backend is computable
  (`types_layout.cpp`). Without this, allocation and recursive drop have
  no bound.
- **S3 — Borrows are not stored in owned payloads.** A generic type whose
  payload contains a view (`Str`, `Span`, `ref`) is rejected CAT0114
  ("cannot store a borrowed view inside its payload",
  `types/types_catalog.cpp`), except the ratified tracked forms:
  `Maybe[Str]`, `Maybe[Span[T]]` (`try_span` results),
  `Result[ref T, ArenaError]` (`try_get` results), and named-scope
  `view shape[s]` fields. Ordinary shapes may not store
  borrowed fields. **This is the invariant that once leaked for user `choice`
  payloads (§1.3):** the guard in `types_catalog.cpp`
  works over parameterized type nodes and `choice` payload declarations
  did not pass the same guard for `Span[T]`;
  that gap was closed by PR #101 (borrowed payloads rejected CAT0114,
  regression fixture), so the current wording is that the invariant is enforced,
  not an open counterexample.
- **S4 — `pick` is exhaustive, must-use is enforced.** `pick` over
  `choice`/`Maybe`/`Result`/tuple must cover every variant
  (pattern matrix, `sema_pick_patterns.cpp`); `Result`/`Maybe` values
  discarded as statements are rejected. This prevents reading an
  inactive variant's payload and silently discarding an error/`Id`.
- **S5 — Contracts and generics are checked at the definition.** `with T: …` bounds
  are checked against the generic body, the orphan rule and `implements`
  overlap are rejected, `@derive` checks every field/payload;
  `@derive(Default)` on a `choice` is rejected by name by design
  (ratified design decision 2026-12-23) in sema with `CAT0109`
  tutoring a manual impl (`sema/sema_derive.cpp`), so it already appears in
  `check` even without any `default()` use; the old gap that
  only admission caught is closed (§6 item 4).
  `Send`/`Sync` are derived automatically from type contents and cannot
  be implemented by hand (`sema_contracts.cpp`); this fact does not yet
  enforce anything because threading does not exist (§5).
- **S6 — The `raw`/`foreign` boundary is closed in sema.** Foreign calls
  only inside `raw { }`; `foreign c` signatures only recognized FFI
  scalars (Int32/Int64/UInt32/UInt64/USize/Float32/Float64,
  scalar/`Unit` returns); `Bool`/`Char`/small integers/aggregates/
  callbacks/variadics are rejected by name; raw-address values outside
  `raw` are rejected. A safe program per the §1.1 definition never touches
  this surface at all.
- **S7 — Modules and visibility.** Import cycles are rejected CAT0003,
  non-`share` fields are private across modules for read and write,
  cross-module shape literals are rejected, `fn main` only at the workspace
  root. This is a program-integrity invariant, a prerequisite for
  per-module analysis in later layers to see the whole program.

### 3.3 Ownership + AST borrow checker (`compiler/claw_ownership/`)

The main checker today is path-based/lexical plus last-use and
rebind-kill; the PRD §22 item 5 specification is full CFG dataflow
borrow, with the lexical checker as scaffold. The safety argument
may claim only what the existing checker
plus the MIR gate (§3.4) enforce, not the final specification.

- **O1 — Move is a single ownership transfer.** An owned value
  already moved cannot be read/moved again before
  reinitialization on every path (CAT0201, including the
  "possibly moved" form at branch/loop/scan/short-circuit joins).
  Partial moves of owned fields are rejected by name (not yet a contract), not
  half-accepted.
- **O2 — Definite assignment.** `val`/`var` without an initializer may
  only be read after being proven filled on every path; `val` exactly
  once (CAT0200), including the skip-join path of the right operand of
  `and`/`or`: an assignment in a right operand that may not be evaluated
  does not make a later read definite
  (`ownership_expressions.cpp`, post-operator join). The 2026-12-23 dataflow
  audit gap at this point (10/65 probes, one root cause,
  passing `check` and only rejected at admission) was closed by the
  2026-12-23 short-circuit definite-assignment slice; admission L2 remains
  a second net, not the sole rejecter.
- **O3 — Borrow exclusivity.** While a borrow (`ref`, `ref mut`,
  `Str`, `Span`, borrow closure captures, method/`try_get` results)
  still lives by last-use, its owner may not be mutated,
  moved, reassigned, `push`ed (realloc), `reset`, or
  dropped; two overlapping `ref mut` and a `ref`+`ref mut` pair
  over the same path are rejected CAT0202, including same-call argument
  aliasing and field-vs-whole. Carrier rebind on every path
  kills the old borrow; rebind on some paths does not.
- **O3a — Plain `fn` parameter pairs.** A closure whose
  implicit provenance borrows an owner may not enter a
  call together with another input (including a method receiver,
  the owned owner, a generic, a container/field that may
  hold a closure, or a maker `fn() -> fn() -> T` whose
  result borrows the maker's environment) if the callee may
  change, move, or drop that owner before the closure's
  last invocation/escape completes; the conflict is
  `CAT0202`. Local callee bodies are rechecked with
  seed guards, `share`/imports carry summaries of conflict
  pairs, changed paths, and store effects from the exported
  body, and a callee without a proven summary is conservative.
  Distinct sources, read-only, proven last-use, and disjoint
  branches/fields stay exact; if the caller uses the
  closure after the call, owner mutation in the callee conflicts
  even after the callee's last use. Extracting an `fn` handle
  copies the guard, and writing through a `ref mut` carrier capture
  to a `ref mut` parameter is rejected `CAT0114`
  because the environment holds only a snapshot of the view bits.
  Its gate is AST ownership; MIR/admission is not a dedicated
  backstop for this pair and is not claimed to close it.
- **O4 — Borrows do not escape.** A borrow may not be returned
  past its owner's scope, stored into an outer variable/field/collection/
  `Arena`/`Maybe`/`Array`/payload, or captured by an escaping
  closure (escaping closures must `move`). The tracked §3.2-S3 exceptions
  are the only permitted storage forms,
  and their provenance stays bound to the owner. The §1.3 counterexample
  was an O4 violation through a `choice` payload.
- **O5 — Drop is scheduled exactly once in the AST.** Cleanup for
  reassign, block end, `return`, `stop`/`skip`, and discarded owned
  temporaries is scheduled explicitly; Arena/Pool payload drop order
  is reverse allocation order at `reset`/scope end.
  This schedule is *rechecked* in MIR and admission — the argument does not
  depend on a single layer.
- **O6 — `static` exclusivity through `take()`.** A static with mutating
  methods (including `Pool`) is accessed only through `take()` once
  per program; a second call panics in every mode (atomic flag
  in the builder, §3.6). Statics with a drop requirement are rejected by name.

### 3.4 MIR + MIR gate (`compiler/claw_ir/mir/`)

- **M1 — MIR is an explicit CFG.** Control (branches, loops, `pick`,
  `try`, short-circuit, scan) becomes blocks and terminators; there is
  no implicit jump invisible to analysis.
- **M2 — Definite gate.** `buildLirProgram`
  (`compiler/claw_ir/lir/lir_program.cpp`) runs
  `enforceMirCheck` on *every* program heading to lowering,
  and `claw check` runs the same gate over every unit
  without LIR/codegen (since integration batch 18, M3):
  structural validation (`mir/validation/mir_validation.cpp` — duplicate
  labels, unresolved jump targets, instructions after a
  terminator, empty `pick`, `try` without a failure target) plus
  move/drop/borrow dataflow analysis
  (`mir/analysis/move_analysis/`, `drop_analysis/`,
  `borrow_check/`). **Definite** findings stop the build:
  borrow conflicts as user diagnostic CAT0202, the rest
  as compiler internal errors. **Note** findings ("maybe-…")
  do not block — a deliberate boundary and at the same time an argument
  gap (§6): the MIR gate proves the absence of definite violations,
  not the absence of possible violations; possible ones must
  already have been rejected by the AST checker or admission.
- **M3 — Borrow provenance is tracked in MIR (MS-06, enforced
  2026-12-23).** Carriers, inherited `pick`/`try` tokens, closure
  captures, parameter roots, and builtin/foreign arguments carry
  their borrow origin, so owner mutation through a
  helper/method/closure-call invisible to the AST checker
  is still caught as a definite conflict. Since 2026-12-25
  sources previously without a stamp are also tracked:
  borrow operator results (`a + b -> Str/Span/Maybe[Span]/
  Result[ref T, ArenaError]`, implicit method calls — proven exact/static
  sources or a candidate may-set of both operands,
  mirrored by frontend candidate tokens for merge/binding/
  by-value argument/scrutinee; previously source-owner mutation
  under an operator result passed `check`), borrowed
  field/index projections (view-shape field `ref[s] Str`,
  carrier fields), payload-less scoped carrier variants
  (`Maybe[Name[s]]` static `None`), `move` closure carrier
  captures, and recursive carriers (`Maybe[ref T]` for all T,
  `Box[Name[s]]`, `Maybe[Name[s]]`). Foreign remains scalar
  only (no borrow carrier can be born from it) and
  borrow-returning builtins are stamped with the exact/static receiver;
  MIR-layer residuals guarded by the frontend on probes:
  `move` closures with mixed owned+carrier captures and closures
  with carrier captures inside containers (`Vec[fn]`).
  Fixtures `revise_borrow_carrier_stamp_provenance` +
  `revise_bad_borrow_carrier_stamp_operator_*`, unit
  `testStampedProvenanceSources`, changelog
  `2026-12-25-mir-stamp-provenance-operator-field.md`. Including the
  anonymous temporary borrow escape class: a borrow from a user method
  over a temporary receiver (`make().view()`) stored into a
  named binding, rebound/stored into an earlier-declared binding or aggregate,
  or returned is a
  definite `temporary-borrow-escape` finding framed as
  tutored `CAT0202` ("keep the owner in its own variable
  first, then borrow from that variable"), not an internal
  error; transient use inside its creating statement/`pick`/`scan`
  stays valid. Evidence: unit
  `testTemporaryBorrowEscape` in
  `compiler/claw_tests/ir/mir_closure_provenance_tests.cpp`,
  fixtures `mir-temporary-borrow-escape.cat` and
  `mir-temporary-borrow-transient.cat` (definite 0) in
  `run_mir_check_tests.sh`, changelog
  `2026-12-23-mir-temporary-borrow-escape.md`. That fixture's binding
  form is now rejected earlier in frontend `check`
  (tutored `CAT0114`, check/build parity), so it no longer
  reaches the MIR definite finding; the MIR layer remains the second
  gate for forms that reach it. That residual was closed
  2026-12-24: `claw check` now lowers MIR for every unit on exactly
  the build path and runs the same `enforceMirCheck` without
  LIR/codegen, so MIR-only-visible classes — proven:
  a temporary borrow stored into a `Maybe[Str]`/`Maybe[Span[T]]`
  carrier (including in branches/loops and
  imported modules) and a closure returning a temporary
  borrow — are rejected by `check` with the same code, span, and tutor
  as build (`CAT0202`; the span points at the defining module's
  file). The valid named-owner pair still passes
  `check` and runs exactly; `CAT0301` remains a warning in
  `check`. Evidence: fixtures
  `mir-temporary-borrow-maybe-escape.cat`,
  `mir-temporary-borrow-closure-escape.cat`,
  `mir-temporary-borrow-maybe-named.cat` (valid), and
  `mir-check-imported-escape/` in `run_mir_check_tests.sh`,
  changelog `2026-12-24-check-mir-gate.md`. What remains is
  not an MIR class: rejections existing only in backend admission/the staged
  native subset remain build-only (warnings, dead code included,
  are warnings in every profile since 2027-01-01 and never reject
  a release build), so a green `check` is not a promise of build
  success — only a promise of no definite MIR findings.
- **M4 — Sealed fallback.** Forms that cannot be lowered to MIR are
  rejected by name, not replaced by a silent placeholder (MIR
  fallback seal, 2026-12-22). Incomplete MIR never
  reaches LIR disguised as a whole program.

### 3.5 LIR + backend admission (`compiler/claw_ir/lir/`, `claw_backend/codegen/direct/admission_*.cpp`)

- **L1 — LIR carries explicit layout, ABI, and `raw` tagging.**
  Aggregate passing classification, linkage, and raw-region boundaries stay
  visible to the backend; admission rejects forms that cannot be
  proven safe to lower, by name, not by fallback.
- **L2 — Ownership-state verification over the CFG (admission does not
  trust the frontend).** `admission_ownership.cpp` runs a
  per-identity must-analysis (`Unknown`/`Uninit`/`Live`/`Dropped`/
  `Maybe`): use/drop of an `Uninit`/`Dropped`/`Maybe` value is rejected,
  a move into storage kills the source, a borrow store does not kill the
  owner. This is the second net that once caught the O2
  short-circuit gap and escape patterns passing `check` before both were
  closed in the frontend/MIR gate; now an invalid program
  reaching it is still rejected before codegen, though some of
  its diagnostics still read "unsupported for native
  compilation" (§6 item 10).
- **L3 — Foreign/raw admission.** Opaque/raw-only external calls
  outside `raw` and signatures outside the recognized boundary are rejected
  by name at admission (`admission_foreign.cpp`). Since the ratified design decision
  of 2026-12-26 that boundary includes a `raw CStr` parameter
  borrowed from `as_c_str()` -> `Result[raw CStr, CStrError]`:
  sema confines the payload to a foreign argument in `raw` only
  while the owner is not mutated/moved/dropped (store/return/
  closure/generic/annotation rejected `CAT0115`), the builder proves
  termination + absence of interior NUL with an O(n) scan without
  allocation/copy (`Fail(InteriorNul)`/`Fail(NotTerminated)`),
  and admission accepts a `CStr` argument only on an external call
  in a raw region; `raw CStr` returns/callbacks/variadics
  stay rejected by name in sema at declaration and at admission
  as a second net. Full payload provenance is proven by
  sema/ownership, not admission alone.
- **L4 — Closed monomorphization.** The generic instantiations
  lowered are the registered concrete set; unused templates
  are discarded; type arguments that cannot be resolved natively
  (Float128, view, raw) are rejected by name at admission, not
  approximately lowered.

### 3.6 LLVM builder + runtime IR (`claw_backend/codegen/direct/builder_*.cpp`, `compiler/claw_native/`)

- **B1 — Trap before invalid access, every mode.** Index/`span(a,b)`/
  `replace` and the text range `text[a..b]` are bounds-checked in debug
  and release (`builder_iteration.cpp::build_bounds_check`,
  `index_address`, `builder_ownership.cpp::build_str_range_view`);
  failure goes to a named runtime defect function
  (`claw.runtime.defect.index_out_of_bounds` /
  `span_out_of_bounds` / `str_range_out_of_bounds`) printing
  `fatal: …` with the index/range and length to stderr then
  `abort()` (SIGABRT), the same style as overflow. The printed values
  are already materialized for their bounds compare, so the
  success path pays nothing beyond the compare already
  present.
  Integer overflow, division/modulo by zero, shift ≥ width/negative, and
  narrowing/sign-changing integer casts go to named runtime defect functions
  (`fatal: …` + `abort()`, `runtime_memory.cpp`) in every
  mode including release; only explicit `checked_*`/`wrapping_*`/
  `saturating_*` choose other behavior. Float→int cast saturation
  (NaN→0) is ratified semantics,
  not a silent wrap.
- **B2 — Failed allocation = named abort or `None`/`Fail`, never
  an invalid pointer.** Infallible operations (`push`, `alloc`,
  `String`/`Anchor`/closure-env) use `mallocOrFatal`:
  NULL → `fatal:` message + abort. Fallible operations (`try_push`,
  `try_alloc`) return `None` and drop the already-moved owned payload
  exactly once. Capacity outside the platform allocation range is
  rejected before `malloc`, not a size overflow.
- **B3 — Arena/Pool: `try_*` never panics, `get`/`get_mut`
  per contract.** `try_get`/`try_get_mut` check
  generation+tag+bounds in every mode and return
  `Result[ref T, ArenaError]`. `get`/`get_mut` check
  generation+tag in debug (named panic) and only bounds in release
  (`runtime_memory.cpp` arena.check, `builder_builtin.cpp` pool
  get) — exactly the PRD §21/§22 item 14 contract, discussed as a guarantee
  limit in §5. A full Pool = OOM: `alloc` named abort,
  `try_alloc` `None`. `reset` drops owned payloads exactly once in
  reverse order; `reset` safety against live borrows
  is proven by the ordinary borrow checker (O3), not a runtime check.
- **B4 — Atomic `take()`.** The static exclusive claim uses
  `AtomicRMW Xchg` AcquireRelease over one flag per static
  (`builder_builtin.cpp`); a second claim panics by name in every mode.
  This is the only runtime synchronization; no other thread can
  be born from a safe program.
- **B5 — Emitted drop follows the verified schedule.**
  The builder drops exactly the values admission proves `Live`,
  including collection elements in reverse order and closure environments
  exactly once; values already moved into storage are not dropped
  again from their source (L2). Since i68 the builtin `Drop`
  contract makes this directly observable: a shape's user
  `drop(self: ref mut)` runs exactly once per owned value, before
  its fields in declaration order, through the same schedule and
  glue; a `Drop` shape is never plain-copy (no second owner can
  be copied out of a borrow) and never static, explicit `drop()`
  is rejected, and a defect inside the user drop aborts by name
  with no unwinding.
- **B6 — Modules verified before objects.** `verifyModule` over the
  program module and the runtime module; failure stops the build.
  This catches malformed IR, not Cat semantic errors —
  do not read more into it than that.
- **B7 — Named stack-overflow guard, zero per-call overhead.**
  The `main` wrapper calls `claw.runtime.stack_guard.install`
  once before user code: a `SIGSEGV` handler on a 64 KiB alternate
  signal stack (`sigaltstack` + `sigaction` `SA_SIGINFO|
  SA_ONSTACK`, runtime IR `runtime_stack_guard.cpp`, GNU/Linux
  x86_64 only). A fault that looks like main-thread stack
  exhaustion — hardware code `SEGV_MAPERR`/`SEGV_ACCERR`, an address near
  the fault stack pointer, and (when the stack bound is obtained at
  install from `__libc_stack_end` − `RLIMIT_STACK`, without
  allocation) just below the stack's lower bound within range of
  one giant frame — ends as
  `fatal: stack overflow; …` to stderr via `write(2)` then
  `_exit(101)`, async-signal-safe, without unwinding/cleanup (the same
  fail-stop class as B1/B2). There is no call-site check,
  so the success path pays nothing beyond the one install
  at program start. Other `SIGSEGV`s keep their original behavior
  as far as distinguishable: a handler installed before the program
  starts is chained, `SIG_IGN` is preserved, otherwise the
  default action is restored and the signal re-raised so the process
  still dies by `SIGSEGV` without a stack-overflow message. Existing
  named traps (OOB/overflow/div0/shift) are untouched:
  they `abort()` (SIGABRT), not SIGSEGV. Discrimination limits
  and coverage are stated in the §5 recursion item.

- **B8 — Zero-size dummy slots are never read/written
  as values.** Zero-size types (Unit, empty shapes, shapes with
  all zero-size fields, their generic instantiations; author's decision
  2026-12-25) have size 0/alignment 1 and are valid in
  every container/generic. Their initial representation is an internal
  1-byte-stride dummy slot from one source of truth
  (backend `direct_slot_stride`, frontend mirror
  `storedSlotStrideBytes` for inline Array/Pool): zero-size value
  load/store accesses 0 bytes (a 0-byte aggregate in IR),
  `Arena`/`Pool`/`Anchor` alloc skips the zero-size payload
  store, zero-size derive hash/equality are
  constant/`true` without operand loads (parallel to Unit), drop is
  a no-op because a 0-byte type has no owned fields, and
  zero-size Array `Default` does not zero its dummy.
  Buffer growth may copy slots bitwise like other slots
  (realloc), but dummy contents are never interpreted,
  compared, or dropped. Therefore uninitialized dummy contents
  cannot leak into a program value, and
  replacing the representation with count-only without allocation
  (a following optimization) does not change the guaranteed semantics.
  Evidence: store/load/drop/hash/equality/scan/get/
  pop/replace path audit in the 2026-12-25 changelog, fixture
  `revise_zero_size_containers.cat` exact in debug+release,
  OOM fault-injection with a balanced alloc/free report, and
  sanitizer on that fixture.

### 3.7 Driver (`compiler/claw_driver/`)

- **D1 — One build path, no silent fallback.** `claw build`
  without flags = `llvm-direct-lld`; legacy backend tokens are generic
  unknown build options; the no-LLVM variant rejects build/run/`claw llvm`
  honestly. A program is never silently compiled by another
  path with different guarantees.
- **D2 — Dead code: warning in every profile.** `CAT0301`
  (unused function/declaration/import) is a warning in check,
  debug, and release alike per the ratified design rule of
  2027-01-01 (LLVM DCE removes it from the release binary); this
  is a hygiene rule, not a memory-safety support, and must not be
  counted as safety evidence.
- **D3 — Honest artifacts.** Admission rejection leaves no
  half-finished executable disguised as success; a failed link
  names the missing symbol.

## 4. Proof obligations: what supports each invariant

The §3 argument is a chain: each layer may assume the previous
layer's invariants only if that layer enforces them, and
critical layers (drop, borrow, ownership state) are rechecked in
the next layer. The following table distinguishes the **kinds** of evidence
existing today. Evidence kinds must not be conflated:

1. **Machine-checked formal proof** — a proof assistant/machine-verified
   model over a formal semantics. **Does not exist, for any
   invariant.** Roadmap v2.0.
2. **Written formal argument** — this document: invariants stated
   exactly, each layer's obligations pointed at real modules/functions.
   Its strength is claim precision and traceability, not
   machine certainty; the §1.3 counterexamples show a written argument
   can be wrong at a point its author did not think of.
3. **Compile-time-checked invariants** — checkers/gates inside the compiler
   (sema, ownership, definite MIR gate, admission). This is per-program
   enforcement, as strong as the checker implementation's correctness.
4. **Runtime-checked invariants** — bounds checks, debug generation/tag
   checks, defect traps, the atomic `take()` flag. Valid per execution,
   including release for those named all-mode.
5. **Sanitizer** — CI runs the full suite with an ASan/UBSan/LSan-instrumented
   compiler (jobs `linux-sanitizers`,
   `linux-product-sanitizers` in `.github/workflows/ci.yml`) and
   a target-sanitizer subset: the combined program+runtime module
   (the same release whole-program transformation, or the library form
   with `share` exports preserved for the C harness suite) is marked
   `sanitize_address` by the `claw-runtime-ir` helper
   then relinked as one module with clang ASan/LSan at `-O0`,
   so program and runtime code memory accesses are truly
   instrumented (a separate program/runtime relink without the attribute
   instruments no access at all — measured 2026-12-25 and the
   whole sanitizer relink suite migrated to the combined module
   2026-12-26; `-fsanitize=undefined` over IR creates no
   UBSan checks in LLVM 23, so it is not a UBSan coverage claim; LLD and
   the prebuilt LLVM archive are not instrumented). A sanitizer finds bugs on
   the corpus run; it does not prove bug absence outside the
   corpus.
6. **Property/fuzz** — the deterministic gate
   `compiler/claw_tests/fuzz/run_property_fuzz_gate.py` (ctest
   `property-fuzz-gate`, also in `run_all_tests.sh`): a fixed-seed
   structured generator for valid programs (exact stdout),
   dangerous programs that must be rejected with a code, and named-trap
   programs (overflow/OOB/div-zero), plus seeded mutations
   (truncation, random bytes, nesting, moderately giant literals, broken UTF-8)
   and garbage input that must end quickly without a compiler
   crash, hang, or diagnostic flood; a regression corpus of seeds
   that once failed is kept in `compiler/claw_tests/fuzz/corpus/`.
   The 2026-12-24 expansion (427 → 628 cases, the old stream byte-identical):
   a `--release` path for valid exact + named traps (including
   the stack guard, full Pool, second `take()`, stale/OOB ids pinned by
   name), a multi-module `share`/`import` generator (valid and dangerous
   cross-module `Span`/`ref` borrows), an
   `Arena`/`Pool` generator (alloc/get/reset/`take()`, stale/foreign ids) and
   closures (borrow/`move` capture, dangerous escapes must be rejected
   with a CAT code; direct single-scope storage rejected by `check`
    `CAT0114` and escape through a parameter/bound-contract
    dispatch rejected in `check` as `CAT0202`
    with a span from the frontend's instantiation-sensitive param-escape
    summary since the 2026-12-24 slice;
    the fuzz `closure-reject-build` family is empty because of it), plus seeded
   mutations over that new structured source. The expansion
   2026-12-25 (628 → 778 cases, the first 628 byte-identical):
   random Set/Map/Queue operations against a Python model (insertion
   order/FIFO pinned by a final scan), zero-size containers in
   every container + dangerous twins mutating an owner under a
   live borrow, bare-case collection literal elements from a sibling
   (both orders, separate Map key/value pools) + their rejected
   twins, single-candidate call carrier merges with a
   payload-less branch + candidate/two-candidate/branch-local candidate
   mutation, and closure escape through bound dispatch beyond
   the single forwarding form (two hops, nested generic impl
   forwarding, two bounds in one function) with a storing instantiation
   as the rejected twin, plus mutations over that new valid
   source. The second 2026-12-25 slice (778 → 850 cases, the first 778
   byte-identical): Set/Map shape keys with a constant manual `Hash`
   (total collision, only manual `Equal` distinguishes, on some
   fields so duplicates carry different owned payloads and a scan proves the first
   key/payload is retained) against a Python model — duplicate
   insert/remove/reinsert/get/scan/insertion order/drop,
   including zero-size/`Unit` fields, a manual zero-size `OnlyUnit` key,
   a nested `Vec[String]` payload inside a key, and
   growth of 36–60 colliding keys — each case exact in debug with a
   `--release` twin, plus named traps from a trapping manual `Hash`/
   `Equal` (`UInt64` overflow at
   insert/probe, division by zero at duplicate insert) in both modes,
   plus mutations over that new valid source. The third 2026-12-25 slice
   (850 → 922 cases, the first 850 byte-identical) closes the constant-hash
   choice/generic key residual: manual `choice` keys
   (`Equal` distinguishes variant then id, an owned tag outside `Equal`,
   `alpha(k)`/`beta(k)` coexisting, a duplicate alpha
   retaining the stored tag) and generic `Wrap[T]` keys
   with unconditional `Hash`/`Equal` impls over `T` (only id
   distinguishes; `Wrap[String]`/`Wrap[Int32]`/zero-size
   `Wrap[Empty]`/nested `Wrap[Vec[String]]` and
   `Wrap[Wrap[String]]`) against a Python model, each case exact in
   debug + a `--release` twin, named manual choice/generic `Hash`/`Equal`
   traps in both modes, plus mutations over that new valid
   source. Accepted mutants are still only built, not
   executed.
   Its coverage-guided pair since the same slice:
   `compiler/claw_tests/fuzz/fuzz_check.cpp` (a libFuzzer harness
   over lex/parse/sema/ownership/MIR/LIR, ASan/UBSan no-recover,
   only coded `DiagnosticError` rejections expected;
   a crash/sanitizer report/hang is a finding with an artifact) with
   driver `run_coverage_fuzz_gate.py` (ctest `coverage-fuzz-gate`
   in a dedicated `build-fuzz` build with `-DCLAW_BUILD_FUZZ_HARNESS=ON`
   instrumenting `claw_frontend`; also in
   `run_all_tests.sh` when `CLAW_FUZZ_EXE` is set, a loud skip
   when not): the campaign seed and input count are fixed and recorded,
   the seed corpus is generated deterministically from the property gate's valid
   source, the corpus directory grows in temp not the repo, and
   a finding's canonical reproduction is its standalone artifact.
   This is still not a continuous fuzzing campaign: seed and
   case/input counts are fixed so it finishes in CI and failures
   reproduce exactly; native codegen is outside the harness
   (LLVM/LLD process state), and coverage beyond the generator
   families, moderate mutations, and that pinned campaign is not
   claimed. Old seed regression fixtures also remain in the frontend
   suite (e.g. the seed 20261217 hang input).
7. **Ordinary test cases** — counted frontend fixtures (suite
   `compiler/claw_tests/semantic/run_frontend_tests.sh`), exact native
   fixtures in debug+release, the acceptance matrix
   (`native-default-matrix`: exact run, boundary traps, pinned staged
   rejections, sanitizer subset), `native-alloc-fault`
   (an `LD_PRELOAD` allocator interposer failing exactly one
   growth allocation to prove the `try_*` OOM path and
   infallible abort), MIR analysis tests
   (`compiler/claw_tests/ir/`), and doc tests + the appendix guard.
   Tests prove behavior on their cases; generalization to all
   programs is the §3 argument, not the tests.

| Invariant | Enforcement (compile/runtime) | Strongest supporting evidence today |
|---|---|---|
| P1–P3 | Parser/lexer reject by name | 2026-12-23 false-accept audit malformed probes (96 probes, 0 compiler crash/hang, nesting 10,000 rejected CAT0002); broken-input robustness suite `compiler/claw_tests/semantic/run_robustness_tests.py` (no crash/hang/diagnostic flood, runs in `run_all_tests.sh`); frontend fixtures |
| S1–S2, S4, S7 | Sema rejects by name | Frontend fixtures; audit probes (layout cycle, non-exhaustive pick, import cycle, must-use) |
| S3/O4 | Sema CAT0114 + ownership escape | Fixtures + borrow audit probes 81/97 rejected in `check`; the choice-`Span` counterexample that once voided it closed by PR #101 as a rejection fixture (§1.3) |
| S5 | Generic/derive definition sema | generic_contracts fixtures; `@derive(Default)` choice rejected by sema `CAT0109` in `check` (§6 item 4 closed) |
| S6/L3 | Sema + foreign admission | 2026-12-23 FFI audit: 72 probes, 70 correct, 2 dead `raw CStr` declaration false-accepts — sealed at sema declaration (§6 item 4 closed); 2026-12-26 confined native borrowed `raw CStr` parameter `as_c_str()` + `[link] libraries`, return/callback/variadic stay `CAT0115`, exact debug+release fixtures; exact boundary ABI |
| O1, O3, O5 | Ownership checker CAT0201/CAT0202 | Borrow/dataflow audit probes; last-use/rebind fixtures; MIR gate M2–M3 as second checker |
| O2 | Ownership CAT0200 + admission L2 | Uninit fixtures; the 2026-12-23 audit short-circuit gap closed by the ownership skip-path join, admission stays the second net (§6 item 3 closed) |
| O6/B4 | Static sema + builder atomic | Static Pool `take()` fixtures; double-`take()` probe rejected at build |
| M1–M4 (MS-06 in M3) | Definite gate on every build and every `claw check` (all units, no codegen) | MIR analysis tests including `testTemporaryBorrowEscape`; fixture `mir-temporary-borrow-escape.cat` rejected by frontend `CAT0114` in check/mir-check/lir + `mir-temporary-borrow-transient.cat` definite 0; `Maybe`/closure/import carrier escapes rejected by `check`+lir `CAT0202` and the named-owner pair passes, in `run_mir_check_tests.sh`; `claw mir-check` reports definite vs note |
| L1, L4 | Admission rejects by name | Pinned staged-rejection matrix; direct native fixture sweep |
| L2 | Admission must-analysis | Once caught the 6 `check`-passing patterns + the O2 gap in the 2026-12-23 audit (both now closed earlier); native fixtures |
| B1 | Runtime bounds/traps in every mode | False-accept audit: 25 named traps + 11 messageless SIGILL traps — those 11 are now named with index/length (2026-12-23 slice); exact stderr boundary-trap matrix in debug+release |
| B2 | `mallocOrFatal` / `try_*` | `native-alloc-fault` fault injection; full-Pool audit. True large-scale OOM not probed |
| B3 | Runtime generation/tag/bounds checks | arena_final + native fixtures; audit: `try_get` Fail in every mode, release `get` bounds-only per contract |
| B5 | Drop schedule + L2 | Exact native fixtures; whole-program sanitizer subset. Since i68 exactly-once drop is observed directly through the user `Drop` destructor (core/container/generic/workspace exact debug+release+sanitizer, panic-in-drop abort, `std.fs` close-on-drop 5000 open/drop under `ulimit -n 64`); subtle leaks beyond those paths still tested only for no-crash/no-double-free |
| B6, D1–D3 | LLVM verifier, driver | Product ctest; legacy-token fixtures as generic unknown options; Linux CI |

## 5. Explicit guarantee limits

Beyond the following limits, the §1.2 theorem does not hold and must not be
quoted as if it did:

- **`raw` and `foreign c`.** Once a program contains `raw`, the
  guarantee falls for the whole process, not just that block: foreign
  code can write any memory, violate aliasing, return
  bits that are not a valid value of the return type, or never return.
  The compiler guarantees only the boundary shape (recognized scalar
  signatures, calls confined in `raw`, no silent ABI
  truncation — proven exact in the FFI audit) and that a program
  *without* `raw` cannot reach that surface. Signature correctness
  against the actual C symbol (e.g. declaring
  `abs` as `Int64`) is the user's responsibility, like
  `unsafe` in other languages. `abs(INT_MIN)` follows glibc behavior
  over C UB; the compiler forwards the bits correctly, that is the whole
  claim. Foreign Float32 is not yet proven to run natively (libm is not
  linked; evidence is IR declaration only).
- **OOM, panic, abort.** A controlled trap stops the process;
  there is no unwinding, no guarantee cleanup/destructors run
  on abort, and allocations can leak because the process dies. That is
  deliberate (fail-stop), not violated safety — but a
  program needing recovery must use the
  `try_*`/`Result`/`Maybe` forms, not rely on traps.
- **ABI.** The Cat-internal ABI (layout, passing classification, symbol names)
  is not yet stable and not a public contract; mixing objects from different
  compiler versions, or guessing layout from outside, is outside the guarantee.
  The foreign boundary is only recognized scalars plus the confined borrowed
  `raw CStr` parameter from `as_c_str()` (2026-12-26); aggregates/
  `Bool`/`Char`/small integers/callbacks/variadics/`raw CStr` returns
  are not yet a contract. C writing through that borrowed pointer
  violates the raw/foreign contract, it is not a feature.
- **Trusted-base bugs.** LLVM/LLD miscompiles, glibc/allocator bugs,
  kernel/hardware bugs, and UB in the C++ bootstrap compiler void the
  guarantee (§2). CI sanitizers reduce the last risk, they do not
  remove it.
- **Threading does not exist yet.** There is no spawn/channel surface; `Send`/`Sync`
  facts are derived but do not yet enforce anything.
  The theorem's absence of data races comes from the absence of threads,
  not from concurrency proof. Threads born from foreign/`raw` code
  or signals mutating process memory are outside the
  guarantee. When threading arrives (after v1), the theorem must be
  restated, not silently extended.
- **Recursion and stack.** Since 2026-12-24 (ratified design decision)
  main-thread stack exhaustion ends in the named trap
  `fatal: stack overflow; …` + `_exit(101)` through the
  `SIGSEGV`+`sigaltstack` handler (B7), in debug and release, without
  per-call overhead; before that, infinite recursion died by
  silent `SIGSEGV`. This is a fail-stop diagnostic, not a stack
  availability guarantee: no depth bound is promised,
  no unwinding/recovery, and maximum valid depth still
  depends on frame size and the process `RLIMIT_STACK`. The honest
  discrimination limit: a stray fault that happens to fall in the
  detection window (near the stack pointer and just below the main
  stack's lower bound) cannot be distinguished from stack exhaustion and
  is reported as stack overflow; conversely a single giant
  frame jumping far past that window, overflow in a
  thread born from foreign/`raw` code (the alternate stack is only
  for the main thread; Cat has no threading yet), or a failed
  install (`sigaltstack`/`sigaction` rejected — the program runs
  without the guard, it is not failed) still ends in the original `SIGSEGV`
  without a message. The handler is process-wide: it replaces a
  `SIGSEGV` handler installed before `main` but
  chains it for non-overflow faults (and preserves
  `SIG_IGN`); foreign code installing its own handler
  after the program starts overwrites this guard. Only GNU/Linux
  x86_64 is proven; other platforms are not claimed. The memory
  guarantee still does not cover stack availability.
- **Arena/Pool `get`/`get_mut` in release are bounds-check only.**
  Per the ratified contract: the caller guarantees the `Id` is valid;
  a stale/foreign `Id` in release reads/writes the slot's current occupant
  (a logic bug, proven in audit), in debug a named panic.
  The fully guaranteed path in every mode is
  `try_get`/`try_get_mut`. Quoting the theorem to claim release `get`
  rejects stale `Id`s is a contract misreading.
- **Unique zero-size element addresses are not promised.** Today's 1-byte
  dummy slot happens to give distinct addresses per element
  in most containers, but that is internal representation,
  not language layout/ABI: programs have no address
  or byte-capacity operation to observe it, and the following
  count-only optimization may give all zero-size elements
  the same address or no address. Quoting the theorem to
  claim `Empty` element addresses differ is a contract
  misreading; only value, len, order, and the ordinary borrow
  rules are guaranteed (`CAT0202` owner mutation under a live
  borrow still applies to zero-size elements). Zero-size
  `foreign c` stays outside the boundary: rejected by name `CAT0115`
  at declaration, the internal dummy is not C layout.
- **Other platforms.** Windows/macOS/AArch64 are not yet proven; Windows
  CI is parked disabled and there is no Windows native backend yet. The theorem
  is only for GNU/Linux x86_64.
- **Staged/by-name-rejected forms.** Features outside the native subset
  (Float128, `Queue` literals, some closures/generics, and
  the like per the syntax appendix; Set/Map/Queue themselves are already
  native per that appendix) are rejected by name in
  check/admission. That rejection is safe, but a program
  needing them is outside the theorem because it never becomes an
  executable.
- **Diagnostic quality is not part of the theorem.** Messages can be rough,
  spans off, or frame a by-design rejection as a
  backend limitation (§6) without violating memory safety.
  Conversely, good diagnostics are not safety evidence.

## 6. Argument vs implementation gaps (state on 2026-12-25)

An honest list on basis `main` `01a75566` (integration batch 27). Items
already closed since the initial basis `80c39a6` are marked closed with
their evidence, not deleted, so the audit history stays readable; items
without that mark are still open. This document must be updated on
the merge of each fix, with its counterexample becoming a named
regression fixture.

1. **Soundness counterexample: `choice`-payload `Span[T]` (S3/O4)
   — closed by PR #101.** Read-UAF proven in debug+release in the
   2026-12-23 audit (§1.3), the only proven theorem violation
   in that audit, from one root cause; the
   `Maybe[choice-Span]` variant and double payloads also passed then.
   The fix rejects borrowed `choice` payloads CAT0114, parallel to
   the `ref`/`Str` treatment in the same position, and the form is now a
   rejection regression fixture.
2. **`check` weaker than build — closed for the MIR-gate
   class (2026-12-24).** The six 2026-12-23 audit borrow escape patterns
   (a closure stored out of its owner's scope through an outer
   var/`Maybe[fn]`/`Array[fn]`/generic identity/choice
   payload, and double `take()`) were already rejected by the frontend in
   `check` first; the residual after that was the MIR-gate-only-visible
   class (a temporary borrow stored into a `Maybe`
   carrier, a closure returning a temporary borrow,
   including in imported modules), which passed `check` and was rejected by
   build on basis `941f1e1`. Now `claw check` runs the
   same MIR gate as build over every unit (M3),
   so there is no more false green from that class. The remaining
   check/build differences are deliberate and not an MIR class:
   staged native-subset admission and warning promotion on
   release builds exist only in build.
3. **Short-circuit definite assignment (O2) — closed 2026-12-23.**
   Previously an assignment in the right operand of `and`/`or` counted as certain;
   a later read passed `check` and `mir-check` (note
   `maybe-use-of-uninitialized`, definite=0) and was only rejected by
   build admission. Now ownership joins the right operand's skip path
   (`ownership_expressions.cpp`), so a possibly-unfilled read
   is rejected in `check`; changelog
   `2026-12-23-short-circuit-definite-assignment.md` records
   its root and fixtures.
4. **Seals not tight in `check` — closed.** Previously
   `@derive(Default)` on a `choice` passed `check` and build without
   use and a `default()` use failed at admission without a
   CAT code; now sema rejects it `CAT0109` with a manual-impl tutor at
   declaration (`sema/sema_derive.cpp`). Previously a never-called
   `foreign c` `raw CStr` declaration passed check+build because
   admission only checked reachable calls; now sema
   seals it at declaration, used or not
   (`sema/sema_top_level.cpp`). Both were seal-consistency defects,
   not UAF, and both now match SPEC's wording.
5. **Messageless index/span traps (B1) — closed by the 2026-12-23
   slice.** Previously 11 OOB probes ended in SIGILL with empty output in every
   mode. Now Array/Vec/Span indices (read/write/compound),
   `replace`, `span(a,b)`, and the text range `text[a..b]` end in
   `fatal: … out of bounds: …` with the index/range and length on
   stderr then `abort()`, debug and release, pinned by exact stderr
   in the direct suite + matrix (21 defect fixtures). Very deep
   recursion that once died by messageless SIGSEGV is now caught by the
   B7 stack guard (ratified design decision 2026-12-24): `fatal: stack
   overflow; …` + `_exit(101)`, debug and release, with the honest
   discrimination limits in §5 — not a stack-availability guarantee.
6. **The MIR gate is definite-only (M2).** "Maybe" findings do not
   block the build; the argument depends on the AST checker and
   admission catching the possible ones. Any violation class
   passing all three at once is a hole — item 1 is its real
   example at the sema/ownership layer, and there is no mechanical evidence
   that no other class exists. One formerly untracked
   class is now definite and blocking: anonymous temporary
   borrow escape (MS-06 in M3, 2026-12-23); that closes that
   class, not the maybe boundary in general.
7. **The borrow checker is not yet full CFG dataflow.** The PRD specification
   is dataflow; the main implementation is lexical/path-based +
   last-use/rebind-kill + the MIR gate. Recorded residual false-rejects
   were closed 2026-12-24 with a dangerous pair fixture
   each: two-phase borrow of a `ref mut` receiver in
   ident/member-chain place form
   (`v.push(v[0].clone())` valid; a live Span, an explicit `ref`
   argument aliasing the receiver, a receiver-root move in an
   argument, and a self-capture closure stored into its own Vec
   stay rejected), a direct temporary carrier as a
   by-value argument (`pass_result(h.result_ref())` valid; a carrier
   from a temporary owner, mutation under a forwarded
   carrier, and local-owner escape stay rejected),
   loop-recreate of a closure/carrier into an outer var through the same flow
   evidence in `check` and the MIR gate (owner mutation before the
   recreated closure's last call and use in the loop condition
   stay rejected; a closure capturing a loop-local owner
   and stored into an outer var stays rejected in both `check`
   and native admission as an escape, not a false-reject
   this slice opened), nested/indexed `ref mut`-to-`ref`
   downgrade (two live downgrades for the same call
   stay rejected because the second callee can mutate
   under the first view), and rebind/definite-assign in scan
   over non-empty `vec[...]`/`"..."` literals that must-enter
   like Array/range literals (scan over a Vec variable or
   Span stays maybe-empty because its type carries no length
   evidence, and conditional rebind in a literal scan stays
   rejected), and carrier merges in `if`/`pick` expressions
   whose candidate may-set union is proven complete
   (including two distinct owners and an unproven many-candidate
   call; the receiver binds all candidates,
   unproven provenance stays conservative), and
   flow-sensitive per-program-point MIR provenance for
   payload-less carrier rebinds (rebind to `None`/`Fail` on
   every path then owner mutation before the carrier is used
   again, and owner mutation in a branch where the carrier is
   `None`, are now valid; joins/back-edges that may still
   hold `Some(view)`, carrier copies, and unknown rebinds
   still bind the owner), and multi-source carrier
   returns (proven per-parameter may-set summaries including
   subset forwarding, var rebind, recursion/forward
   reference through least fixpoint, and share exports through
   the may-set walk; bound-contract dispatch is conservative over all
   borrow-typed inputs at the generic definition, its exact subset
   proven per instantiation from the single implementation body's
   equations, unresolved dispatch
   or an unproven impl stays conservative, and closure/foreign
   results stay unproven). Other false-rejects outside that list may
   still exist; a false-reject does not violate the theorem, but
   pressures users into workarounds and signals analysis precision
   is not final — the same precision that, wrong in the other direction, becomes a
   false-accept.
8. **Drop/leak evidence.** Since i68 the user `Drop`
   destructor observes exactly-once drop directly on the paths
   its fixtures cover (scope/move/assign-over/containers/
   generic/cross-module, panic abort, descriptor leak under a
   hard limit); beyond those paths the evidence is still
   no-crash, the sanitizer subset, and OOM fault injection.
   Leaks on subtle conditional joins and large-scale OOM are
   not yet measured. Indirect whole-value replacement during
   drop through a `ref mut self` helper is not rejected (the
   direct form is), so that one path can skip a user drop.
9. **Not covered by the 2026-12-23 audit:** borrows through deeper generic
   shape/contract bounds, `view shape[s]` escape beyond
   assignment, deep Anchor aliasing, DA/move across
   closure/generic/Arena-Id/Array-`replace`, full multi-module/share,
   random fuzzing, and release
   for all probes (only a subset). Absence of findings in these areas
   is absence of probes, not evidence.
10. **Diagnostics.** 2026-12-23 diagnostics audit: 12/72 scenarios materially
    defective (including items 4–5), the old semantic bucket held 42/93
    coded diagnostics (replaced by the `CAT01xx` taxonomy 2026-12-24), spans often point at a keyword/receiver,
    dead-code warning cascades precede the main error. No
    "lifetime" wording, compiler panic, or non-English language
    on probes. This is tutor-quality debt, recorded so it is not
    claimed done.

## 7. How to read Cat safety claims after this document

- The valid claim today: *"The Cat design targets the §1.2 theorem;
  the §3 invariants are enforced by the named checkers/gates/runtime,
  including the same MIR gate in `claw check` and build;
  its supporting evidence is tests/sanitizer/fault-injection/targeted audits
  (§4); known borrow-class counterexamples are closed
  as fixtures and the re-audit is clean on its corpus (§1.3),
  but the theorem does not yet hold unconditionally (§6 items 6–10).
  There is no machine-checked formal proof."*
- Invalid claims: "formally proven", "Rust-level memory
  safety" without naming the §5–§6 limits, "green `claw check`
  means safe" (admission/native subset and release warning
  promotion remain build-only), or quoting the theorem
  for programs
  with `raw`/`foreign`, targets other than GNU/Linux x86_64, or
  Arena/Pool release `get` over a possibly stale `Id`.
- Every change touching a §3 layer must state
  which invariant it changes/strengthens and add its counterexample
  fixture; a §6 item fix must update this document
  in the same merge. The theorem may only be stated to hold
  unconditionally after the §1.3 counterexamples are closed as rejection
  fixtures and the borrow audit is repeated clean on a new basis.
