# Cat frontend syntax-form inventory — sema/HIR/MIR/LIR completeness audit

**Audit date:** 2026-12-19. **Basis:** `origin/main` `4f413f4`
(Merge PR #50), working branch.
**Ratified design direction 2026-12-19 16:42:** priority is completing sema,
errors/diagnostics, `dead_code`, and every agreed/written rule in
sema/HIR/MIR/LIR form covering **all** syntax forms, each
form processed/tracked perfectly; producing executable binaries is **not**
demanded now; lowering is built after syntax acceptance + a correct flow;
the C runtime/legacy must truly retire (a future
bottleneck); no lowering of standards/simplification; absolute honesty —
do not claim what is unproven.

**Authority:** the PRD (`docs/design/prd/PRD.md`) + the author's design documents are the
inventory authority; the author's recorded chat decisions
(`~/memory/topics/cat.md`, `MEMORY.md`) are also authoritative and a newer explicit
decision beats stale PRD text. Every PRD conflict
with code/SPEC/design/decisions is marked **[conflict]** with its exact source,
**not** resolved/invented/simplified in this document. `SPEC.md` is the implemented-subset reference, not a design
authority; `docs/compiler/STATUS.md` is implementation state; the G2 ledger
`docs/design/FEATURE-STATUS.md` (509 IDs: 101 `[diterima compiler]`,
284 `[diputuskan]`, 124 `[diusulkan]` at the 2026-12-26 reconciliation
on basis `ecb1fe60`) remains the per-slice
label ledger — this document is an inventory per **syntax form**, not a second
label ledger, and raises no G2 label.

## How to read

Per-layer status: `●` accepted + validated/tracked at that layer
with fixture/test evidence; `◐` partial/limited (tested subset only,
limits named); `✕` honestly rejected with a coded diagnostic;
`○` **gap**: a form accepted/named by authority but not tracked
at that layer (including silently dropped); `—` not applicable;
`?` unproven in this audit. The MIR→LIR column judges MIR
representation + LIR lowering only, **not** a native/backend execution claim
(per the frontend-first direction). The Diag column is the codes actually
produced by `compiler/claw_frontend/diagnostics/diagnostics.cpp` today
(per-stage mapping, see §Diagnostics), not ideal codes per form.

Mechanical verification: `python3 compiler/claw_tests/semantic/audit_frontend_inventory.py`
extracts AST structs, TokenKinds, keywords, MirInst/LirInst variants,
CAT codes, per-layer dispatch, and fixture counts directly from the
tree, then fails itself if any AST struct/TokenKind/CAT
code/MirInst/LirInst is not mentioned in this document or a cited fixture
does not exist. The numbers below were reconciled 2026-12-26 on
basis `ecb1fe60` (integration batch 28) with the same script; form rows
proven stale against that basis were fixed in the same reconciliation,
dated [conflict]/probe sections are read as notes of their
date, not current state.
Since 2026-12-20 this audit and the syntax-form inventory guard
(`compiler/claw_tests/semantic/run_syntax_inventory_guard.py`, restored from the
divergence probe deleted in Phase 4) run in ctest for both build variants
and in `compiler/claw_tests/run_all_tests.sh` — a new syntax form can no longer
land silently untracked. At that restoration the audit found
21 names not yet mentioned in this document (closure, f-string, bitwise,
`@` annotation, TypeBound nodes/tokens from the final-decision slice);
the related rows now mention them. Mechanical counts re-verified
2026-12-26 on basis `ecb1fe60` with
`python3 compiler/claw_tests/semantic/audit_frontend_inventory.py`:
59 AST structs, 94 TokenKinds (37 keywords), MirInst/LirInst 22/26,
32 CAT codes (including CAT0005 config and CAT0120/CAT0121 compatibility dating; CAT0008 retired 2027-01-01), 1338 semantic fixtures
(847 `revise_bad_*`), 110 form rows.

## Mechanical numbers (basis ecb1fe60, reconciliation 2026-12-26)

| Object | Count | Source |
|---|---|---|
| AST structs in `ast.h` | 59 (Expr/Stmt/Decl + supporting/pattern/type/module nodes; per-node detail printed by the audit script) | `compiler/claw_frontend/ast/ast.h` |
| TokenKind | 94 (37 keywords) | `compiler/claw_frontend/lexer/lexer.h`, keywords in `lexer.cpp` |
| MirInst / LirInst | 22 / 26 variants; MirDecl/LirDecl 4/4 | `compiler/claw_ir/mir/mir.h`, `compiler/claw_ir/lir/lir.h` |
| CAT codes in compiler | 32: CAT0000 CAT0001 CAT0002 CAT0003 CAT0004 CAT0005 CAT0007 CAT0101–CAT0121 CAT0200 CAT0201 CAT0202 CAT0301 (CAT0005 = invalid `claw.toml`/`claw.yaml` config, 2026-12-25; the old semantic bucket retired 2026-12-24; CAT0120/CAT0121 compatibility dating, 2027-01-01; CAT0008, the former release warning-promotion summary, retired 2027-01-01) | grep `compiler/**/*.cpp` |
| Semantic fixtures | 1338 `.cat` in `compiler/claw_tests/semantic/fixtures/` (847 `revise_bad_*`), reconciliation 2026-12-26 basis `ecb1fe60` | `find compiler/claw_tests/semantic/fixtures -name '*.cat'` (recursive, same as the audit) |
| Inventory form rows | 110 (`F-LEX` 12, `F-TYPE` 20, `F-DECL` 22, `F-STMT` 16, `F-EXPR` 22, `F-PAT` 9, `F-BUILTIN` 9) | this document, counted by script |

Dispatch facts determining many statuses below (from the script +
reading code):

- **LIR does not touch the AST at all** (0 AST node references);
  LIR consumes MIR through an exhaustive `std::visit` over 22 MirInst in
  `compiler/claw_ir/lir/lir_lower.cpp` — a new MIR variant not yet
  handled by LIR fails to compile. This is the strongest cross-layer guarantee.
- **MIR expr dispatch is complete** for forms sema accepts;
  the old silent fallback (`<expr>`/skipped stmt) was **sealed 2026-12-22**
  into a named internal error (`mir_seal.cpp`/`throwMirInternal`);
  BlockStmt is not a source statement (F-STMT-14).
- **HIR is an analyzed-AST text emitter, not a pipeline/ownership-check
  stage**: `emitDecl` handles Fn/Shape/Choice/Implements/
  Contract/Static then `throwUnhandledHirNode` for the unknown;
  there are `hir.implements`/`hir.contract`/`hir.static`. HIR evidence is 4 golden
  fixtures (`revise_choice_resolution`, `revise_hir_completeness`,
  `revise_numeric_literals`, `revise_tuples`).
- **Sema `analyzeDecl`** only FnDecl + ImplementsDecl methods;
  Shape/Choice/Static/Contract are handled by the top-level registration path
  (`sema_top_level.cpp`), but **ContractDecl method bodies are never
  analyzed** by sema/ownership/HIR/MIR (see F-DECL-08).
- **Ownership `checkDecl`** only FnDecl + ImplementsDecl methods.
- **The parser never constructs IfStmt/PickStmt**:
  `parseIf()`/`parsePick()` in `parser_statements.cpp` are called from
  nowhere; `if`/`pick` as statements become
  ExprStmt(IfExpr/PickExpr). Every IfStmt/PickStmt branch in
  sema/ownership/HIR/MIR/dead_code is dead code against today's
  source (tracked, but unreachable).
- **Orphan tokens:** Bang is lexed but the parser never
  consumes it (postfix `!` staged, F-EXPR-21); KwForeign has been consumed by the
  `foreign c` declaration parser since the foreign slice. KwFail was deleted 2026-12-21:
  `fail` is an ordinary identifier (`revise_fail_identifier.cat`).

## [conflict] — prominent list and its resolutions 2026-12-19

Each item: authority source vs code/SPEC state, exactly, at the
basis audit. **Reconciliation update 2026-12-19:** the author's 13 final
decisions and the Arena revision are now recorded as PRD §22 (actual Cat
syntax; source-document examples are illustration only). Items 1–8 and
10–15 are closed as **design decisions** by §22 — per-form-row implementation
gaps below are unchanged and no G2 label rises. Item 9 is partly closed (`Unit` decided
as a value; `Char` arithmetic stays open). Item 16 (C runtime/
legacy) is not covered by these decisions; **closed Phase 3 2026-12-20** (C runtime + legacy clang backend retired; no backend-selection flag, unknown options rejected generically; Phase 4 slices 2–4 done 2026-12-20: `llvm-direct`/`llvm-object` tokens retired without a deprecation pause (since 2026-12-23 generic unknown build options), the external `clang` link tail and text emitter deleted, `claw llvm` prints direct-builder verified IR (same admission as build), the old IR command alias retired (since 2026-12-23 generic unknown command), the frontend-only variant rejects `claw llvm` honestly. The sole backend is `llvm-direct-lld` (no external `clang`).). The original item
text is kept as an audit note; the **Resolution** line after
each item is the state after §22. **Reconciliation 2026-12-26:**
implementation-state sentences in the original item text ("not yet changed",
"no token", "does not exist yet") are a 2026-12-19 snapshot and mostly
superseded by 2026-12-20–25 implementation; current state is read
from the form rows below + the syntax appendix on basis `ecb1fe60`, not
from the original item text. What stays open as-is: Char arithmetic/
iteration, generic `of`, foreign CStr + link keys, non-share view
field visibility, `get_mut(...) = value`, JIT/PGO/target-CPU,
the following zero-size count-only.

1. **[conflict — closed 2026-12-24] `foreign c` (PRD §15, v1) vs code + claw.toml signatures.**
   PRD §15: "`foreign c`: becomes the official C function declaration form" and
   "claw.toml stores only link options (libraries, paths), not
   signatures. A duplicate signature in toml and source = error." Code:
   KwForeign is lexed, the parser has no foreign path (generic top-level
   error); the live path is instead dependency signatures in `claw.toml`
   (legacy), with no link keys. Recorded exactly as a conflict in
   `~/memory/topics/cat.md` (CAT FOREIGN, 2026-12-12): "Legacy vs
   PRD conflict: the PRD forbids signatures in claw.toml, the live path is from
   there, there are no link keys — [conflict] ratified design decision."
   SPEC.md/STATUS.md honestly call `foreign c` staged. No ratified design
   decision closes it yet; the full foreign escalation stands.
   **Resolution 2026-12-19 (PRD §22 item 6):** decided — signatures only in `foreign c { ... }` in code, `claw.toml` only linking. **Update 2026-12-21:** `foreign c` is parsed/tracked in the frontend (2026-12-19) and its scalar slice lowers natively against the default libc (calls only in `raw { }`). **Update 2026-12-26 (ratified design decision):** a borrowed `raw CStr` parameter from `as_c_str()` -> `Result[raw CStr, CStrError]` is native, confined to a foreign argument in `raw` (interior NUL/unterminated view a named `Fail`, no allocation/copy), `raw CStr` returns/callbacks/variadics stay `CAT0115`, and `[link] libraries = [...]` links validated plain library names including libm; search paths are undecided. **Update 2026-12-24:** signature entries in `claw.toml` were deleted outright (breaking); a signature-shaped entry is a generic unknown-config-key error tutoring `foreign c` in code. This item is closed.
2. **[conflict] Built-in v1 Annotation (PRD §15) vs no `@` token.**
   PRD §15: "For v1, only compiler built-in annotations:
   `@constructor`, `@test`, `@deprecated`" and §1 "automatic `new` through
   `@constructor` must exist before the v1 release". The lexer has no
   `@` token; no annotation form parses at all. SPEC does not
   claim it. This is an unstarted v1 obligation, not staging
   the PRD declares.
   **Resolution 2026-12-19 (PRD §22 item 7):** decided — annotations require `@`, unknown is an error, `@derive(Show, Default)` joins the built-ins. Implementation unchanged: there is no `@` token.
2. **[closed 2026-12-19] Built-in v1 Annotation (PRD §15).**
   Final ratified design decision point 7: annotations require `@`, unknown is an
   error. The closed list `@constructor`/`@test`/
   `@deprecated` is implemented (G2-PRD-6-KEPUTUSAN-FE1); `@derive`/`@inline` stay
   unknown until ratified — a direction conflict between decision-document
   point 3 and the PRD §15 closed list awaiting a design decision.
   **Update 2027-01-01:** the compatibility decision ratifies
   `@since(...)` and `@deprecated(...)` named fields in the closed
   list (bare `@deprecated` stays valid), gated against the package
   edition; `@inline` stays unknown.
3. **[conflict] Generic functions + `with` bounds (PRD §13) vs parser.**
   PRD §13 example `fn largest[T with Comparable](a: T, b: T) -> T`.
   `parseFnDeclaration` does not parse a type parameter list at
   all; `parseTypeParameterList` (shape/choice/implements/contract)
   is bare names only, without `with`. The PRD form does not parse.
   **Resolution 2026-12-19 (PRD §22 item 1):** decided — `fn f[T](...) with T: Contract`, body checked at definition, monomorphization, explicit type arguments allowed; the `[T with C]` form is superseded. Implementation unchanged.
4. **[conflict] `implements X with Add[X]` + orphan rule (PRD §13) vs
   parser/sema.** PRD §13: `implements Vector2 with Add[Vector2]`,
   orphan rule, a duplicate (Type, Contract) pair = error. The parser
   accepts only a bare contract name after `with` (no generic
   arguments); grep `orphan` in the compiler = 0 — the location rule is not
   enforced. SPEC does not claim orphan.
   **Resolution 2026-12-19 (PRD §22 item 2):** decided — constrained generic `implements`, orphan rule, overlap rejected at definition, no specialization. The exact constraint-clause placement on `implements` is pinned before the parser. Implementation unchanged.
5. **[conflict] Unnamed choice payloads (PRD §4) vs named parser.**
   PRD §4: `choice Shape { circle(Float64), rect(Float64, Float64),
   none }`. The parser requires `name: Type` per payload
   (`consumeNameToken("Expected payload name")` then `:`), so the exact PRD
   example does not parse. No ratified design decision has been found
   changing the payload form to named.
   **Resolution 2026-12-19 (PRD §22 item 8):** decided — payloads positional only, field names through a wrapper shape. Implementation is the opposite today (the parser requires named); fixture migration is its own work.
6. **[conflict] Group C/D operators (PRD §6) vs no tokens.**
   The PRD §6 normative table contains postfix `!`, unary `~`, `<<` `>>`,
   `&` `^` `|`, `is`; group C (bitwise) and D (`as`, `is`, `in`, range) are
   staged, milestone v0.5 (PRD §18). The lexer has no
   `& | ^ ~ << >>` tokens and no `is` keyword; Bang is lexed but the parser
   does not consume it. `as`/`in`/range already exist. SPEC honestly:
   "Bitwise operators, `as` casts, `is`, postfix `!` ... must not be
   inferred" (part of that sentence is now stale for `as`, which is already
   implemented — see item 12).
   **Resolution 2026-12-19 (PRD §22 item 9):** decided — bitwise above comparison, overshift panics in every mode, `>>` arithmetic signed/logical unsigned, `is` only tests `choice` variants (not a `ref` address). Implementation unchanged: there are no tokens.
5. **[closed 2026-12-19] Positional choice payloads (PRD §4).**
   Final ratified design decision point 8: payloads positional only; named in
   declaration/pattern/construction rejected with a code + shape hint. The repo
   was migrated; the PRD §4 example now parses exactly.
6. **[partly closed 2026-12-19] Group C/D operators (PRD §6).**
   Final ratified design decision point 9: bitwise `& | ^ ~ << >>` (+compound)
   and variant-test `is` implemented on the default backend, overshift defect in
   every mode. Postfix `!` still has no parser-consumed token —
   the group D remainder outside this slice.
7. **[conflict] Closures (PRD §20.5) vs no syntax.**
   PRD §20.5 decides default capture borrows (`ref`), `move`
   takes ownership, `return` exits a closure — but there is
   no closure syntax form in the PRD or parser, and the §18 milestone
   table does not schedule it. STATUS calls closures
   unavailable. Semantics decided without a form = open.
   **Resolution 2026-12-19 (PRD §22 item 10):** decided — `|x| x * 2`, `|x, y| -> { ... }`, borrow capture, `move |x| ...` owned, an escaping closure must `move`, function type `fn(Int32, Int32) -> Int32`. The frontend slice is implemented (parser/sema/ownership/HIR/MIR/LIR tag `Closure.*`, fixtures `closure_fstring/`); native lowering is rejected by name at admission.
8. **[conflict] F-strings: PRD §18 v0.4 vs ratified design decision 2026-12-18.**
   PRD §12 defers f-strings/interpolation; PRD §18 still lists
   f-strings in v0.4. The ratified design decision chat decision of 2026-12-18
   (`MEMORY.md`): "F-strings f\"\" will be discussed later when it reaches
   that stage" — newer, beats the v0.4 schedule. Code: there are no
   f-strings. Marked as a conflict so the PRD schedule is not read as
   a v0.4 promise.
   **Resolution 2026-12-19 (PRD §22 item 11):** decided — `f"...{expr}..."`, `{{`/`}}` literal, expressions must be `Show`, **no format mini-language** (an explicit revision of the `{expr:spec}` summary); the 2026-12-18 deferral and v0.4 schedule are superseded as a form decision. Implementation not started.
9. **[conflict] Char arithmetic + Unit-as-value: open, author
   escalation.** SPEC rejects Char arithmetic and stored Unit; PRD §8
   establishes `()` = Unit and one-element tuples `(a,)` without limiting
   Unit to returns only. `~/memory/topics/cat.md` (maturation 2026-12-15–16):
   "Char arithmetic rejected (enabling it needs a ratified scalar-check design),
   full Unit value is a new semantic decision". Undecided;
   today's rejection is honestly named, not a final design decision.
   **Partial resolution 2026-12-19 (PRD §22 item 12):** `Unit`/`()` decided as a storable value and a fn without a return type returns `Unit` (implementation still rejects stored `Unit`); `Char` scalar and number-unindexable `String` affirmed. **`Char` arithmetic stays open** — not decided by this item.
10. **[conflict] Debug overflow defect + `checked_*`/`wrapping_*`/
    `saturating_*` + `x.to[T]()` (PRD §6/§19/§20.2) vs code.**
    PRD: debug overflow = defect, release wrap; explicit APIs
    `checked_*` etc.; `x.to[Int8]() -> Maybe`. Code: there is no selectable
    language debug/release profile (SPEC/STATUS call it
    staged), grep `checked_`/`wrapping_`/`saturating_` in sema/IR = 0.
    Division-by-zero defect already matches PRD §6 (decision 2026-10-18).
   **Resolution 2026-12-19 (PRD §22 item 13):** decided — overflow panics in every mode including release, division by zero panics, explicit `checked_*`/`wrapping_*`/`saturating_*`, safety checks retained in release (deciding the efficiency-vs-Safe clash); the release wrapping policy is superseded. Implemented 2026-12-19 on the default backend (PR #54, `G2-PRD-22-OVERFLOW` `[diterima compiler]`); unenumerated semantic choices (add/sub/mul/div/rem/neg enumeration, `checked_rem(MIN, -1)` = `Some(0)`, sign-changing `as` cast defect, zero `checked_div`/`checked_rem` = `None`, wrapping/saturating div/rem by zero stays a defect) design-ratified 2026-12-19 23:54 WIB.
11. **[conflict] General PRD §2 collections vs plain-scalar subset.**
    PRD §2: general `Array[T, N]`, `vec[]`, `set()`, `map{}`, `Queue.new()`.
    Code: Array elements only Int32/UInt8/Id[T]; Vec/Span only
    plain scalar + Id[T]; `set(...)`/`map{...}` rejected by name as staged
    in the parser; Queue rejected staged. SPEC/STATUS are honest about this limit;
    the conflict is with the general PRD §2 surface, not with
    docs honesty. Vec push/pop was design-ratified 2026-12-19 (PRD §2
    updated) and implemented — not a conflict.
   **Resolution 2026-12-19 (PRD §22 item 5):** decided — `Array`/`Vec`/`Set`/`Map`/`Arena` elements unrestricted including reverse-order drop, indexing borrows, `replace` moves out. The frontend now tracks unrestricted elements + `replace` (drop glue/storage lowering rejected by name at admission); the `Set`/`Map` key hash/equality contract is not covered by this decision.
12. **[conflict] Stale SPEC sentence on `as`.** SPEC operator section:
    "Bitwise operators, `as` casts, `is`, postfix `!`, and a complete
    overload system must not be inferred from the approved future
    operator table." Yet SPEC itself in the module section and PRD §17/
    the ratified design decision of 2026-12-18 establish implemented `as` casting
    (saturating float→int, truncating int→int in release, Char not a
    target). That operator sentence conflicts with SPEC itself +
    code. A trivial docs fix is proposed, not done silently
    in this audit beyond recording it (see §Recommendations).
   **Resolution 2026-12-19:** that SPEC sentence has been straightened (`as` implemented) and SPEC now also records out-of-range narrowing `as` decided to panic in every mode (§22 item 13), not yet implemented.
12. **[closed 2026-12-19] Stale SPEC sentence on `as`/bitwise/`is`.**
    The SPEC operator section now documents bitwise, `is`, and
    `as` per implementation; postfix `!` stays stated as not existing.
13. **[conflict] Span sub-view (PRD §14) vs Str only.**
    PRD §14 example `val chunk = data[1..=3] // Span[Int32]`. Code:
    range indexing only `Range[USize]` over Str (+ `get`); collection Span
    range indexing is rejected; an unknown method on Span is a generic error tutoring `span`/`try_span` from the owner (`revise_bad_span_unknown_method.cat`).
    `docs/compiler/builtin-methods.md` records this PRD difference
    as "requiring design reconciliation".
   **Resolution 2026-12-19 (PRD §22 item 4):** decided — `x.span(a, b)` panics / `x.try_span(a, b)` `Maybe`, dataflow borrow, bounds checks in every mode; collection range indexing for Span superseded, the `Str` byte-range view stays. `span(a, b)`/`try_span` implementation finished 2026-12-20 on the default backend for plain-scalar/Id[T] elements (silent trap like index bounds checks, an implementation choice not separately ratified); the old whole-collection `span()` is retained (surface conflict recorded).
14. **[conflict] Built-in contracts `Show`/`Default`/`Send`/`Sync`
    (PRD §10/§20.3) vs no built-in contracts.**
    The PRD names the text-conversion contract `Show`, initial value `Default`
    (`Type.default()`), thread `Send`/`Sync`. User `contract` declarations
    exist, but no built-in contract registered under
    those names was found by this audit; `Default` is recorded by the PRD itself
    as a deferred item. Threading/channels are post-v1 roadmap.
   **Resolution 2026-12-19 (PRD §22 item 3):** decided — `Show`/`Default` stdlib contracts + checked `@derive`, `Send`/`Sync` automatic derivation never manual (`Id[T]` unconditional, `Arena[T]`/`Pool[T, N]` follow `T`), threading after v1. Implementation does not exist yet.
15. **[conflict] Dataflow borrow checking (PRD §9, v0.7) vs primary lexical
    + partial MIR gate.** PRD §9 formulates dataflow +
    liveness + elision, `ref mut[s]` rejected in v1. Code: the lexical
    checker `compiler/claw_ownership` is primary; the MIR CFG/move/borrow gate
    is a second liveness-level check with untracked counts
    (`claw mir-check`: untracked-drops/call-args/borrow-bindings);
    STATUS states this is not a finished v0.7 dataflow checker.
    Ratified design decision 2026-12-18: simple checks in semantic+HIR, the main
    CFG/dataflow checks in MIR — HIR today is a text emitter without any
    ownership check, so half that placement contract is not yet
    realized (see §HIR).
   **Design resolution 2026-12-19 (PRD §22 item 5):** the borrow specification is dataflow; the lexical checker is only a scaffold that rejects more. Implementation state (primary lexical + partial MIR gate, HIR without checks) is unchanged.
16. **[conflict — closed Phase 3 2026-12-20] C runtime/legacy vs retirement direction.** Ratified design direction
    2026-12-19 16:42: the C runtime/legacy must truly retire.
    Plan `RENCANA-PENSIUN-RUNTIME-C.md` (audit main `4f413f4`):
    the 680-line C runtime is used only by the legacy clang backend;
    the 5,114-line text emitter is also used by `llvm-object`; text-vs-direct
    divergence is not yet mechanically enumerated (known examples:
    `Span[Float64]` indexing, `Vec.len` on a parameter). While
    divergence is not exactly registered, forms living only on the
    text path are a frontend→lowering inventory gap, not
    mere backend debt.

   **Status 2026-12-19:** item 16 is not covered by the 13 decisions + Arena revision; at that time it stayed open, coded legacy deprecation warnings and Phase 0/1 divergence probes recorded in STATUS.
   **Phase 3 closure 2026-12-20:** the C runtime and legacy clang path retired; no backend-selection flag (unknown options rejected generically) (the sole backend `llvm-direct-lld`). The no-LLVM variant is frontend-only (check/fmt/doc/mir-check + IR inspection; native build/run rejected honestly, rebuild with the exact LLVM SDK 23.1.3). Phase 4 slices 2–4 finished 2026-12-20: `llvm-direct`/`llvm-object` tokens retired without a deprecation pause (since 2026-12-23 generic unknown build options), the external `clang` link tail and text emitter deleted, `claw llvm` prints direct-builder verified IR (same admission as build), the old IR command alias retired (since 2026-12-23 generic unknown command), the frontend-only variant rejects `claw llvm` honestly. The sole backend is `llvm-direct-lld` (no external `clang`). Windows has no native backend yet, Windows CI parked; the only proven target is GNU/Linux x86_64. G2 labels did not rise (74/297/124, 495 IDs). Item 16 is closed.
   **Phase 4 finished 2026-12-20:** Phase 4 slices 2–4 finished 2026-12-20: `llvm-direct`/`llvm-object` tokens retired without a deprecation pause (since 2026-12-23 generic unknown build options), the external `clang` link tail and text emitter deleted, `claw llvm` prints direct-builder verified IR (same admission as build), the old IR command alias retired (since 2026-12-23 generic unknown command), the frontend-only variant rejects `claw llvm` honestly. The sole backend is `llvm-direct-lld` (no external `clang`). G2 labels did not rise (74/297/124, 495 IDs).

## A. Lexical

TokenKinds registered here (77; new enumerators after the basis
audit are covered by the mechanical audit): KwFn KwVal KwVar KwReturn KwIf KwElse KwLoop
KwScan KwStop KwSkip KwShape KwChoice KwView KwScope KwImport KwShare
KwSuper KwAs KwOver KwPick KwRaw KwAnd KwOr KwNot KwIn KwRef
KwMut KwTry KwForeign KwStatic KwContract KwImplements KwWith KwSelf
KwTrue KwFalse LBracket RBracket LBrace RBrace LParen RParen Colon
Equal PlusEqual MinusEqual StarEqual SlashEqual PercentEqual Arrow
Comma Dot DotDot DotDotEqual Bang EqEq NotEq Less LessEq Greater
GreaterEq Plus Minus Star Slash Percent Identifier IntLiteral
FloatLiteral StringLiteral StringError CharLiteral CharError
DocComment CommentError Eof Error.

Lexer keywords (37): fn val var return if else loop scan stop skip shape
choice view scope import share super pick raw as over and or not in
ref mut try foreign static contract implements with self true
false is. `fail` is no longer a keyword (deleted 2026-12-21). The reserved literal words `vec`/`set`/`map` are not lexer keywords —
Identifiers treated specially by parser/sema (bindings with those names
rejected by sema: `revise_bad_reserved_vec_param.cat`,
`revise_bad_reserved_set_function.cat`, `revise_bad_reserved_map_binding.cat`;
the field `owner.map` stays allowed).

| ID | Form (source) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Evidence / notes |
|---|---|---|---|---|---|---|---|---|
| F-LEX-01 | comments `//`, nested block `/* */` | ● | — | — | — | — | CAT0001 | `lexer_nested_valid.cat`, `lexer_unterminated_*.cat`, `compiler/claw_tests/semantic/run_lexer_comment_tests.py` |
| F-LEX-02 | doc comment `///` attached to the following declaration or member (PRD §12) | ● | ◐ | ○ | ○ | — | CAT0007 | `revise_doc_comments.cat`; non-share/private-member/no-declaration warnings; HIR/MIR carry no documentation (claw doc renders share members incl. contract/field/variant, STATUS) |
| F-LEX-03 | identifiers + case rules (PRD §4): types capital, others lowercase, user variants lowercase, Ok/Fail/Some/None capital | ● | ● | — | — | — | CAT01xx | `revise_name_case.cat`, `revise_bad_case_*.cat`, `revise_bad_binding_true.cat`, `revise_bad_binding_false.cat`, `revise_bad_variant_true.cat` |
| F-LEX-04 | closed-list case-insensitive scalars + Int/UInt/Float aliases (PRD §4) | ● | ● | ◐ | ● | — | CAT01xx | `revise_builtin_type_name_case.cat`, `revise_bad_builtin_*_case.cat`; HIR prints the canonical sema type |
| F-LEX-05 | integer literals decimal/0x/0b/0o, `_` separators, `_Type` suffix (PRD §11) | ● | ● | ● | ● | — | CAT0001/CAT01xx | `revise_integer_radix_literals.cat`, `revise_numeric_literals.cat`, `revise_bad_integer_*.cat` (radix digits, separators, unknown suffix, per-width overflow) |
| F-LEX-06 | float literals fraction/exponent/suffix; `1.` rejected; `0..10` is not a float (PRD §7/§11) | ● | ● | ● | ● | — | CAT01xx | `revise_bad_trailing_decimal_dot.cat`, `revise_bad_float_repeated_separator.cat`; Float128 literals: F-TYPE-03 |
| F-LEX-07 | Char literals, one Unicode scalar + escapes `\n \t \r \\ \' \" \0 \u{hex}` (PRD §11) | ● | ● | ◐ | ● | — | CAT0002 | `revise_char_literals.cat`, `revise_bad_char_*.cat`; HIR prints Char's numeric value, not its literal |
| F-LEX-08 | UTF-8 Str string literals + same escapes, length-aware NUL, no raw newline (PRD §12) | ● | ● | ● | ● | — | CAT0002 | `revise_string_escapes.cat`, `revise_bad_string_*.cat`, `revise_bad_string_raw_newline.cat` |
| F-LEX-09 | f-string `f"..."` interpolation (PRD §22 item 11) | ● | ● | ● | ● | ○ | CAT01xx | nested-mode lexer (FStringStart/FStringMiddle/FStringEnd tokens, FStringError for broken forms) + `{{`/`}}`, AST FStringExpr/FStringPart, sema requires Show without a format mini-language, HIR/MIR/LIR tag `FString.format`; builtin Show interpolation lowers natively to an owned `String` on the default backend (`revise_fstring_native.cat`), user/derive Show interpolation rejected by name; fixtures `closure_fstring/` |
| F-LEX-10 | raw strings | ✕ | — | — | — | — | generic CAT0002 | PRD §12: no raw strings in v1 — a generic rejection, not named |
| F-LEX-11 | words outside the keyword vocabulary = ordinary identifiers (generic `of` excepted by the ratified design decision of 2026-12-20) | ◐ | ◐ | — | — | — | CAT0002/CAT01xx | There is no forbidden legacy-word list in the lexer: non-keyword words live as identifiers (probe P1: a free name in `val` position passes check), generic contextual rejection in declaration/type positions. `of` may be used adjusted to the current design; its adjusted form is a still-open design decision, not pinned as rejected; the MIR render `Result of T, E` is an internal representation |
| F-LEX-12 | very deep nesting/chains | ✕ | — | — | — | — | CAT0002 | parser guard 256, binary/postfix chains 512, recovery cap 100; `revise_bad_deep_nesting.cat` |

## B. Types (TypeNode)

TypeNode is one struct for everything: `name`, `params`, `isTuple`,
`isIntegerConst`, `viewKind` (`ref`/`ref mut`, design vocabulary; the legacy strings `look`/`edit` deleted 2026-12-20),
`scopeName`, `viewScope`. There is no function-type, raw-type, or
generic-bound node.

| ID | Form (source) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Evidence / notes |
|---|---|---|---|---|---|---|---|---|
| F-TYPE-01 | scalars Bool Char Unit Int8..Int128 UInt8..UInt128 USize Float32 Float64 | ● | ● | ● | ● | — | CAT01xx | SPEC closed list; stored Unit values: F-TYPE-02 |
| F-TYPE-02 | stored `Unit` / `()` (binding/param/field/payload/tuple/Maybe/ref/static) | ● | ● | ● | ● | — | CAT01xx | §22 item 12 scalar-final slice: Unit is a frontend value (`scalar_final/revise_unit_value.cat`, `revise_unit_binding.cat`, `revise_unit_tuple_element.cat`), `==`/`!=` constant lowering; Unit collection elements (`Array`/`Vec`/`Span`, Arena/Pool payloads, 1-byte dummy slot) and stored-Unit native lowering exact in debug+release 2026-12-21 (`revise_unit_collections.cat`). |
| F-TYPE-03 | `Float128` | ● | ◐ | ◐ | ○ | — | CAT01xx | name known; v0.4-staged lowering rejected by name at admission/static/Arena payload; sema accepts some positions — exact per-position limits not yet inventoried fixture-per-position |
| F-TYPE-04 | borrowed view `Str` / move-only owned `String` (PRD §12) | ● | ● | ● | ● | — | CAT01xx/CAT0200 | `revise_bad_str_*.cat` (escape, field, generic storage), `revise_bad_string_*.cat`; generic Str/String storage rejected |
| F-TYPE-05 | tuple types `(T, U)`, singleton `(T,)`, grouping `(T)` (PRD §8) | ● | ◐ | ● | ◐ | — | CAT01xx | `revise_tuples.cat` native, `revise_bad_tuple_*.cat`; owned/view/generic elements limited |
| F-TYPE-06 | `ref T` / `ref mut T` | ● | ● | ● | ● | — | CAT0200/CAT0202 | path-based borrow; ref mut returns rejected by sema; `revise_bad_ref_mut_*.cat`, `revise_field_borrow_paths.cat` |
| F-TYPE-07 | scoped `ref[s] T` + one-ref-param elision (PRD §9) | ● | ● | ● | ● | — | CAT01xx | `revise_scope_refs.cat`, `revise_scoped_type_propagation.cat`, `revise_bad_scoped_*.cat` |
| F-TYPE-08 | `ref mut[s] T` | ✕ | — | — | — | — | CAT0002 | rejected by name in the parser per PRD §9 v1: "`ref mut[s]` is not supported" |
| F-TYPE-09 | generic `Name[Args]` user shape/choice | ● | ◐ | ◐ | ◐ | — | CAT01xx | nested generics need an expected concrete type; `revise_nested_scoped_generic.cat`, `revise_bad_nested_scoped_generic_*.cat`; generic fn: F-DECL-03 |
| F-TYPE-10 | `Array[T, N]`, N a literal (PRD §2) | ● | ◐ | ● | ● | — | CAT0002/CAT01xx | unrestricted elements including drop tracked in the frontend (§22 item 5), native lowering for natively resolved elements (including owned drop), unresolved elements rejected by name at admission; `revise_span_range_frontend.cat`, `revise_bad_fixed_array_*.cat`. |
| F-TYPE-11 | integer/Char `Range[T]`; float/mixed rejected (PRD §7) | ● | ● | ● | ● | — | CAT01xx | `revise_bad_range_*.cat`; string ranges only Range[USize]: F-EXPR-14 |
| F-TYPE-12 | `Span[T]` / `Vec[T]` unrestricted elements | ● | ◐ | ● | ● | — | CAT01xx | owned/aggregate elements tracked in the frontend and native lowering for natively resolved elements (including owned); borrowed/Float128 rejected in check `revise_bad_vec_element_staged.cat`, `revise_bad_span_element_staged.cat` |
| F-TYPE-13 | `Set[T]` `Map[K,V]` `Queue[T]` | ● | ● | ● | ● | ● | CAT01xx | Set/Map/Queue type/storage/field native with insertion-order buffers (Set/Map layout 40-byte hashed, Queue 32-byte head-offset i50), literal/method/scan native exact in debug+release `revise_set_map_queue_native.cat`; Queue literals/`Queue.new()` rejected by name tutoring `Queue[T].default()` + `push` |
| F-TYPE-14 | must-use `Result[T,E]` `Maybe[T]` (PRD §5) | ● | ● | ● | ● | — | CAT01xx | `revise_maybe.cat`, `revise_error_handling.cat`, `revise_bad_unused_result.cat`, `revise_bad_unused_maybe.cat`, `revise_ignore_must_use.cat` |
| F-TYPE-15 | `Anchor[T]` stable heap cell | ● | ◐ | ● | ● | — | CAT01xx | `revise_anchor.cat`, `revise_bad_anchor_*.cat`; nested payloads limited |
| F-TYPE-16 | final `Arena[T]` `Id[T]` `ArenaError` (PRD §21, author 2026-12-19) | ● | ● | ◐ | ● | — | CAT01xx | `compiler/claw_tests/semantic/fixtures/arena_final/`; `Pool[T, N]` API identical to Arena, native inline lowering on the default backend (F-BUILTIN-06); an unknown associated name on Arena is a generic constructor error tutoring `Arena[T].new()`, `bump` is not part of the design; HIR prints it as an ordinary call/member, no special node |
| F-TYPE-17 | `Never` (return/defect branches, PRD §3) | ○ | ● | ◐ | ● | — | — | cannot be written by users — probe P2: `-> Never` rejected `error[CAT01xx]: Unknown type: Never`; sema/MIR internal |
| F-TYPE-18 | function/closure types `fn(A) -> R` | ● | ● | ● | ● | ○ | CAT01xx | §22 item 10: borrow/move capture, escape must move (direct storage CAT0114 in check, through parameter/method/generic/share/bound-contract dispatch CAT0202 in check from the MIR instantiation-sensitive param-escape summary; a bound instantiation that only calls stays valid), fn-type value calls; native lowering of plain scalar/aggregate borrow captures and owned/aggregate `move` captures (persistent mutation through the environment slot), owned borrow captures and owned/aggregate signatures rejected by name; fixtures `closure_fstring/`, `revise_closure_owned_native.cat` |
| F-TYPE-19 | raw/foreign types `raw CStr`, Addr/RawPtr/Fn (PRD §15) | ◐ | ● | ● | ● | — | CAT0115 | [conflict] item 1; `raw CStr` only a `foreign c` parameter from an `as_c_str()` -> `Result[raw CStr, CStrError]` payload confined to raw/foreign (ratified design decision 2026-12-26, native exact), annotation/return/store/capture rejected by name, Addr/RawPtr/RawMut/OwnedCStr stay rejected by name |
| F-TYPE-20 | `Self` receiver | ● | ● | ◐ | ● | — | CAT01xx | closed 2026-12-21: `Self` outside contract/implements rejected by name+tutor (`revise_bad_self_outside_contract.cat`); inside implements signatures/bodies + contract signatures stays valid; the bare internal names `Fn`/`Tuple` also rejected by name (`revise_bad_bare_fn_type.cat`, `revise_bad_bare_tuple_type.cat`), valid forms `fn(A) -> R` / `(A, B)` |

## C. Declarations (Decl: FnDecl ShapeDecl ChoiceDecl ImplementsDecl ContractDecl StaticDecl; ImportDecl; ModuleDecl)

| ID | Form (source) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Evidence / notes |
|---|---|---|---|---|---|---|---|---|
| F-DECL-01 | `fn name(params) -> T { body }`, omitted return = Unit, positional arguments (PRD §1) | ● | ● | ● | ● | ● | CAT01xx | named arguments rejected by name CAT0002 + positional/shape hint (2026-12-19, `revise_bad_choice_named_payload_construct.cat`); the PRD §1 >4-param lint does not exist |
| F-DECL-02 | body-less `fn` at top level / `implements` methods | ● | ● | — | — | — (exempt) | CAT01xx | **closed 2026-12-21**: body-less fn/implements methods rejected by name+tutor in sema (`revise_bad_fn_without_body.cat`, `revise_bad_implements_method_without_body.cat`); valid body-less only contract methods + `foreign c` signatures. Old probe P5: a ghost passed + empty MIR + owned param leaked |
| F-DECL-03 | generic fn `fn f[T](...) with T: Contract` (PRD §22 item 1) | ● | ● | ● | ● | — | CAT01xx | generic frontend slice: bounds (AST TypeBound) checked at definition, inference/explicit type arguments, instantiations tracked in HIR/MIR/LIR (`generic_contracts/`); the old `[T with C]` spelling rejected; native monomorphization lowering slices 1-3 (free fns and generic methods, concrete type arguments including owned/aggregate, builtin and user-contract bounds, closures naming a type parameter instantiated per concrete argument) execute; `ref T` carrier captures and owned signatures on owned arguments staged by name. |
| F-DECL-04 | receivers `self` / `self: ref` / `self: ref mut` / `self: Type` | ● | ● | ◐ | ● | — | CAT01xx | `revise_bad_implements_mut_on_val.cat`; HIR prints params without a special receiver marker |
| F-DECL-05 | `shape Name[T] { share? field: T }`, borrowed fields forbidden | ● | ● | ● | ● | ○ | CAT01xx | `revise_bad_shape_ref_field.cat`, `revise_bad_shape_*_name.cat` (reserved builtin names); field visibility enforced 2026-12-22: non-`share` fields are private to the defining module (cross-module read/write/borrow rejected CAT01xx + hint, view shapes temporarily excepted — a separate surface from the view literal closed 2026-12-22, undecided), `revise_cross_module_fields`, `revise_bad_cross_module_private_field_*`; zero-reference private shapes reported CAT0301 since 2026-12-22 (`revise_dead_code_decls.cat`), never-read private fields too, with share/derive-Show/view guards |
| F-DECL-06 | local `view shape Name[s] { ... }` + `share view shape` + literal `Name[s] { ... }` only in the defining module | ● | ● | ● | ● | ○ | CAT01xx | `revise_view_shape_scope.cat`, `revise_bad_view_shape_*.cat`; cross-module view literals rejected outright 2026-12-22 (ratified design decision), out-of-module construction through a `share fn` factory (`revise_scoped_workspace`, `revise_bad_cross_module_view_literal`) |
| F-DECL-07 | `choice Name[T] { tag, tag(T) }` lowercase variants, positional payloads only | ● | ● | ● | ● | ○ | CAT0002/CAT01xx | final ratified design decision 2026-12-19 point 8 closes [conflict] item 5: named payloads in declaration/pattern/construction rejected by name + wrap-in-shape hint (`revise_choice_positional_payload.cat`, `revise_bad_choice_named_payload_*.cat`); old fixtures migrated to positional; zero-reference private choices and never-constructed variants reported CAT0301 since 2026-12-22 (`@derive(Default)`/`share` guards) |
| F-DECL-08 | `contract Name[T] { fn ... }` signatures only | ● | ● | ◐ | ○ | ○ | CAT0002/CAT01xx | signatures validated; **method bodies rejected by name in the parser since 2026-12-21** (`revise_bad_contract_method_body.cat`) — a contract is not default methods, implementation lives in `implements`. HIR prints signatures; MIR has no contract representation. Old probe P6: a bad body passed check |
| F-DECL-09 | `implements Name[T] { fn ... }` methods | ● | ● | ● | ● | ○ | CAT01xx | methods analyzed + lowered in MIR as `Name.method`, HIR prints `hir.implements` + methods (the old row calling them dropped is stale, verified 2026-12-22); unreachable private inherent methods reported CAT0301 (2026-12-22), contract/share methods are dispatch roots |
| F-DECL-10 | `implements Name with Contract`, generic `implements Box[T] with Show with T: Show` (PRD §22 item 2) | ● | ● | ● | ● | ○ | CAT01xx | generic frontend slice: orphan rule, generic-vs-concrete and derive-vs-manual overlap rejected, no specialization (`generic_contracts/`); the double-`with` spelling pin awaits design ratification; generic method lowering staged by name. |
| F-DECL-11 | `share fn/shape/choice/contract` exports; only share can be imported (ratified design decision 2026-12-18; contract 2026-12-22) | ● | ● | ◐ | ● | — (exempt) | CAT0003/CAT01xx | `revise_bad_private_item_import`, `revise_bad_private_type_export`; `share fn` inside `implements` exports that method together with its shape (2026-12-21); an inherent block on an imported type = orphan rejected by name (2026-12-22, `revise_bad_cross_module_orphan_inherent`); `share contract` is exported-imported with defining-module identity (an alias = the same contract, the same name in another module = a different contract) and a manual implementation crosses together with its share shape/contract (`revise_cross_module_contracts`, `revise_cross_module_contract_bounds`, `revise_same_name_contracts`); HIR prints `share` since 2026-12-22 |
| F-DECL-12 | `share implements` rejected / `share contract` exported | ● | ● | ◐ | ● | — | CAT0002 | `share implements` stays rejected by name+tutor in the parser since 2026-12-21 (`revise_bad_share_implements.cat`) because an implements block is not an import item; `share contract` accepted and exported-imported since the ratified design decision of 2026-12-22 (`revise_share_contract.cat`, `revise_cross_module_contracts`); `share fn` in a contract implementation rejected because the implementation is exported as one unit. Old probe P7: share silently dropped, zero effect |
| F-DECL-13 | `static name: T = literal` scalar whitelist + no-drop-payload `Pool[T, N]` with `take()`, lowercase names (PRD §20.6, §22 item 14) | ● | ● | ● | ● | ○ | CAT01xx | `revise_bad_static.cat`, `revise_static_str_return.cat`, `revise_bad_maturity_static_string.cat`; HIR prints `hir.static` since 2026-12-22 (previously silently dropped); zero-reference private statics reported CAT0301 since 2026-12-22 (including a Pool never `take()`n); non-literal initialization rejected |
| F-DECL-14 | `import a.b.c` namespace + `as alias` | ● | ● | ◐ | ● | ● | CAT0003 | `revise_module_aliases/`; HIR prints import aliases since 2026-12-22; unused imports reported CAT0301 since 2026-12-22 (`revise_dead_code_unused_import/`) |
| F-DECL-15 | `import a.b.{ item, Shape as Alias }` | ● | ● | ● | ● | ● | CAT0003 | shape/choice/contract imports must be capital (ratified design decision 2026-12-18); `revise_bad_case_module_*`; unused group items reported per name CAT0301 (2026-12-22) |
| F-DECL-16 | `import work.module.name` / `work.module.{...}` / `work.module.Shape` | ● | ● | ◐ | ● | ● | CAT0003 | `work` = workspace root (ratified design decision 2026-12-18); parsed as an ordinary path, sema/workspace give it meaning; unused direct items reported CAT0301 (2026-12-22) |
| F-DECL-17 | one-level `import super.{ item }` (PRD §17) | ● | ● | ◐ | ● | ● | CAT0003 | `revise_super_import/`, `revise_bad_super_directory/`; `import super.name` without braces does not parse — probe P8: `error[CAT0002]: Expected '{' for import items`; unused super items reported CAT0301 (2026-12-22) |
| F-DECL-18 | import cycles, duplicate aliases, unresolved paths, private type leaks | ● | ● | — | — | — | CAT0003 | `revise_bad_module_cycle/`, `revise_bad_duplicate_module_aliases/` |
| F-DECL-19 | `foreign c { fn ... }` (PRD §15, §22 item 6) | ● | ● | ● | ● | — (exempt) | CAT0002/CAT0115 | ratified design decisions 2026-12-19 point 6 + 2026-12-26: signatures only in code, claw.toml `[link] libraries`; the parser rejects non-c languages/body/self/share/annotation/empty blocks by name, sema external contract raw-only (calls only in raw; proven scalars + a confined borrowed `raw CStr` parameter from `as_c_str()`, CStr returns/callbacks/variadics `CAT0115`), HIR `hir.foreign c fn`, MIR/LIR external metadata, admission+builder native lowering against the default libc and validated `[link] libraries` including libm `fabs`/`fabsf` exact in debug+release, untyped dependency calls rejected by name at admission; signature entries in `claw.toml` are a generic unknown-key error tutoring `foreign c` (`compiler/claw_tests/semantic/fixtures/foreign_c/`, `revise_foreign_c_cstr_native.cat`, `revise_foreign_c_link_m/`) |
| F-DECL-20 | annotations `@constructor/@test/@since/@deprecated` (PRD §15) | ● | ● | ● | ● | ● | CAT0002/CAT01xx | final ratified design decision 2026-12-19 point 7 closes [conflict] item 2: the `@` token (TokenKind At), the PRD §15 closed list, unknown annotations (`@inline`) a named error not ignored, missing `@` rejected by name, arguments/duplicates/wrong targets rejected; `@constructor` on a non-generic shape generates `new` in the same module, `@test` root fns are dead-code roots; compatibility decision 2027-01-01 adds `@since(...)`/`@deprecated(...)` named-field validation and edition-gated use sites (`CAT0120`/`CAT0118`/`CAT0121`) across fn/method/shape/choice/contract/static (`revise_annotation_builtins.cat`, `revise_annotation_deprecated.cat`, `revise_compat_*.cat`, `revise_bad_compat_*.cat`, `run_compat_tests.py`) |
| F-DECL-21 | `fn main` entry in root main.cat, claw.toml entry, single-file without claw.toml | ● | ● | — | ● | — (exempt) | CAT0004 | `revise_bad_double_main.cat`, `revise_bad_non_entry_main/`, `revise_bad_main_*.cat`, `revise_bad_call_main.cat`; main.cat cannot be imported |
| F-DECL-22 | reserved builtin type names (Arena/Id/Vec/Result/... user-declared) | ● | ✕ | — | — | — | CAT01xx | `revise_bad_shape_arena_name.cat` etc.; PRD §21 reserves Arena/Id |

## D. Statements (Stmt)

Complete Stmt: BlockStmt ExprStmt ReturnStmt AssignStmt BindingStmt
TryStmt IfStmt LoopStmt ScanStmt ScopeStmt StopStmt SkipStmt PickStmt
RawStmt. IfStmt/PickStmt are unreachable from the parser (see mechanical
numbers); their source form is ExprStmt(IfExpr/PickExpr).

| ID | Form (source) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Evidence / notes |
|---|---|---|---|---|---|---|---|---|
| F-STMT-01 | `val name (: T)? = expr`, `val _ = expr` explicit discard | ● | ● | ● | ● | ● | CAT01xx/CAT0200 | must-use + owned temporaries may not be discarded: `revise_bad_discarded_*.cat`, `revise_underscore_discard.cat`, `revise_bad_underscore_read.cat` |
| F-STMT-02 | `var name: T` without a value, must be filled before reading (PRD §10) | ● | ● | ● | ● | ● | CAT01xx | PRD §10 doc-test; definite initialization sema+ownership |
| F-STMT-03 | `var name = expr` / `var name: T = expr` | ● | ● | ● | ● | ● | CAT01xx | assignment to a val rejected with a hint `revise_bad_assign_immutable_hint.cat` |
| F-STMT-04 | destructuring `val (a, _, (b, c)) = tuple` | ● | ◐ | ● | ◐ | ○ | CAT01xx | val only, concrete plain non-view/non-owned; `revise_bad_tuple_destructuring_*.cat`, `revise_bad_nested_tuple_destructuring_*.cat`; never-read nested pattern bindings reported CAT0301 (2026-12-22; `_` excepted) |
| F-STMT-05 | `val x = try expr` identical-error shorthand (PRD §5) | ● | ● | ● | ● | ○ | CAT01xx | `revise_try_contract.cat` native, `revise_bad_try_error_type.cat`, `revise_bad_try_var.cat`, `revise_bad_try_return*.cat`; never-read successful try bindings reported CAT0301 (2026-12-22) |
| F-STMT-06 | `val x = try expr else err { ... }` Never handler | ● | ● | ● | ● | ○ | CAT01xx | `revise_bad_try_else_nonterminal.cat`; never-read err bindings reported CAT0301 (2026-12-22) |
| F-STMT-07 | assignment `target = expr` (ident/field/index) | ● | ◐ | ● | ◐ | ◐ | CAT01xx | nested shape field assignment stores through the place address (`revise_nested_field_assignment.cat`, integrasi64 residual), nested tuple projection assignment likewise (integrasi65 residual); direct assignment to a `get_mut(...)`/`try_get_mut(...)` result rejected `CAT0112` tutoring bind-carrier/field/`pick` (open conflict, not yet normative); indexed stores limited to local Array/Vec/Span; unsupported MIR targets silently `<unsupported>` (mir_statements.cpp) — sema must reject first, no mechanical guarantee |
| F-STMT-08 | compound `+= -= *= /= %=` evaluate-once (PRD §6 group B) | ● | ◐ | ● | ◐ | ● | CAT01xx | `revise_operator_index_compound.cat`, `revise_bad_operator_compound_*.cat`; compound reads the target for dead code |
| F-STMT-09 | `return` / `return expr` / block tail expression | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_implicit_return.cat`; return in closures: F-TYPE-18 |
| F-STMT-10 | `loop { }` / `loop cond { }`, `stop`, `skip` | ● | ● | ● | ● | ● | CAT01xx | stop/skip outside a loop rejected by sema; moves in loops `revise_bad_loop_*.cat` |
| F-STMT-11 | `scan item over iterable` / `scan item, i over iterable`, i:USize (PRD §7) | ● | ◐ | ● | ● | ○ | CAT01xx | iterable whitelist Range/Array/Vec/Span/Str; `revise_bad_maturity_scan_maybe.cat`, `revise_bad_indexed_scan_str.cat`; never-read scan item/index bindings reported CAT0301 (2026-12-22) |
| F-STMT-12 | `scope s { ... }` | ● | ● | ● | ● | ◐ | CAT01xx | `revise_bad_scope_*.cat`; dead code penetrates scope for unreachable, bindings inside stay tracked |
| F-STMT-13 | `raw { ... }` auditable unsafe boundary | ● | ◐ | ● | ● | ◐ | CAT01xx | raw-address fencing; raw contents: dead code only counts name uses, suppresses reports inside; `foreign c` calls valid only in raw (sema) and a raw block lowers natively when its contents pass ordinary admission, the legacy raw-only contract stays rejected by name |
| F-STMT-14 | bare block `{ ... }` as a statement | ○ | — | ○ | ○ | ● | generic CAT0002 | the parser produces no BlockStmt statement; HIR/MIR have no case for it (silent fallback) — consistent today, fragile if the parser changes |
| F-STMT-15 | `if`/`pick` as statements | ● | ● | ● | ● | ● | CAT01xx | through ExprStmt(IfExpr/PickExpr); IfStmt/PickStmt dead (mechanical numbers) |
| F-STMT-16 | expression statements with discarded values | ● | ● | ● | ● | ◐ | CAT01xx | must-use Result/Maybe + owned temporaries rejected; discarded plain values not reported by dead code |

## E. Expressions (Expr)

Complete Expr: BoolExpr IntExpr FloatExpr StringExpr CharExpr
TupleExpr ArrayExpr IdentExpr BinaryExpr UnaryExpr CallExpr
MemberExpr IndexExpr BorrowExpr ShapeInitExpr IfExpr PickExpr.
MIR dispatch 17/17, HIR 17/17, dead code penetrates 17/17 for
name uses (literals carry no names).

| ID | Form (source) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Evidence / notes |
|---|---|---|---|---|---|---|---|---|
| F-EXPR-01 | Bool/Int/Float/String/Char literals | ● | ● | ● | ● | — | CAT01xx | F-LEX-05..08; negated literal range-check `-1` UInt8 rejected `revise_bad_negative_unsigned_literal.cat` |
| F-EXPR-02 | identifiers, `self`, module/type names as callees | ● | ● | ● | ● | ● | CAT01xx | shadowing, same-name across modules `revise_same_name_cross_module/` |
| F-EXPR-03 | tuples `(a, b)`, singleton `(a,)`, unit `()`, grouping `(a)` | ● | ◐ | ● | ◐ | ● | CAT01xx | F-TYPE-05; owned tuple cleanup limited to Anchor |
| F-EXPR-04 | array literals `[a, b, c]`, empty needs context | ● | ◐ | ● | ● | ● | CAT01xx | `revise_bad_fixed_array_*.cat`; elements F-TYPE-10 |
| F-EXPR-05 | `vec[a, b]`, `vec[]` needs Vec context | ● | ◐ | ● | ● | ● | CAT01xx | `revise_bad_vec_*.cat`; ArrayExpr.isVec |
| F-EXPR-06 | `set(a, b)` / `map{k: v}` (PRD §2) | ● | ● | ● | ● | ● | CAT01xx | Set/Map literals native since 2026-12-24, evaluated as sequential inserts (a Set duplicate retains the first key/position, Map the last value), empty forms need typed context; Queue literals stay staged by name tutoring `Queue[T].default()` + `push`; `revise_set_map_queue_native.cat` |
| F-EXPR-07 | shape literals `Name { field: v }` / `Name[s] { ... }` only in the defining module (PRD §1) | ● | ● | ● | ● | ● | CAT01xx | complete/duplicate/typed fields checked; the defining-module rule enforced since 2026-12-21 (probe P9 closed): cross-module literals rejected CAT01xx + `Type.new(...)` hint, `share fn` methods + `@constructor` on a `share` shape exported; cross-module view literals rejected outright 2026-12-22 (ratified design decision) with a `share fn` factory hint, local view literals stay valid; `revise_cross_module_methods`, `revise_bad_cross_module_shape_literal`, `revise_bad_cross_module_view_literal`; ShapeInitField |
| F-EXPR-08 | borrows `ref expr` / `ref mut expr` / `ref[s] expr` | ● | ● | ● | ● | ● | CAT0200/CAT0202 | BorrowExpr; `revise_bad_borrow_temporary.cat`, `revise_span_borrow.cat` |
| F-EXPR-09 | unary `-x`, `not x` | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_operator_not_operand.cat`; Char unary minus rejected (item 9) |
| F-EXPR-10 | binary `+ - * / %` + division-by-zero defect + overflow panic in every mode | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_operator_modulo_float.cat`; §22 item 13 decision implemented 2026-12-19: `+ - *` checked with-overflow intrinsics, `MIN / -1` overflow defect, `MIN % -1` = 0, compound follows the same path; `run_overflow_tests.py` + `run_division_by_zero_tests.py` on the default backend + `--release`. |
| F-EXPR-11 | comparisons `== != < <= > >=` non-associative, `and`/`or` short-circuit | ● | ● | ● | ● | ● | CAT0002/CAT01xx | `revise_bad_operator_comparison_chain.cat`, `revise_bad_maturity_bool_ordering.cat`, `revise_bad_maturity_span_equality.cat`; custom equal/compare must be Bool/Int32 |
| F-EXPR-12 | `x in range`, ranges `a..b` / `a..=b` non-associative (PRD §7) | ● | ● | ● | ● | ● | CAT0002/CAT01xx | `revise_bad_range_comparison.cat`, `revise_bad_int32_range_chain.cat`; parser precedence: or<and<cmp/in<add<mul<as, range weakest — matching PRD §6 relatively for the existing groups |
| F-EXPR-13 | cast `x as Type` (ratified design decision 2026-12-18, PRD §20.2) | ● | ● | ◐ | ● | ● | CAT01xx | the parser stores the whole target TypeNode in UnaryExpr since 2026-12-22 (probe P10 closed): the target must be a plain numeric name — `x as ref T`/`ref mut T`/`ref[s] T` and `x as Int64[Int32]` rejected by name CAT01xx naming the full spelling + tutor hint, no longer silently dropped into a plain cast (`revise_bad_cast_*_target.cat`); non-numeric targets (`Vec[Int32]`, `String`, tuple, fn, raw) rejected naming the full spelling. Char is not a target, `Char.from` F-BUILTIN-03 |
| F-EXPR-14 | index `xs[i]`, `text[a..b]`, `text[a..=b]` | ● | ◐ | ● | ● | ● | CAT01xx | bounds-check; Str ranges Range[USize] UTF-8 bytes; Span ranges: [conflict] item 13; `revise_bad_str_*_range_index.cat` §22 item 4 decision: span(a, b)/try_span(a, b) for collection Spans; Str ranges stay. |
| F-EXPR-15 | calls `f(args)` positional, methods `x.m(args)`, constructors `Name.new(...)`, variants `Ok(v)` | ● | ● | ● | ● | ● | CAT01xx | CallExpr+MemberExpr; trailing argument commas do not parse (probe); `Arena[T].new()` encoded as a special parser IndexExpr |
| F-EXPR-16 | members `x.field`, tuple projections `t.0`, `x.0.1` | ● | ◐ | ● | ● | ● | CAT01xx | owned field partial moves rejected; `revise_bad_tuple_projection.cat`, `revise_bad_member_assign_immutable_hint.cat` |
| F-EXPR-17 | `if cond { } else if { } else { }` as a value, else required (PRD §3) | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_if_value_*.cat`, `revise_bad_inline_*.cat`; operand/argument/tail positions composition-tested |
| F-EXPR-18 | `pick value { pattern { } ... }` as a value, exhaustive (PRD §3/§4) | ● | ● | ● | ● | ◐ | CAT01xx | PickBranch+PickPattern; never-read nested pattern bindings reported CAT0301 (a bare name atop a branch can be a variant tag, not reported; `_` excepted); `revise_bad_pick_value_*.cat` |
| F-EXPR-19 | bitwise `& \| ^ ~ << >>` + compound `&= \|= ^= <<= >>=` (PRD §6 group C) | ● | ● | ● | ● | ● | CAT01xx | final ratified design decision 2026-12-19 point 9 closes [conflict] item 6 (bitwise): precedence above comparison (`a & b == c` = `(a & b) == c`), same-type integer operands, `>>` arithmetic signed/logical unsigned, overshift/negative runtime defect in every mode on the default backend; Amp/Pipe/Caret/Tilde/ShiftLeft/ShiftRight tokens + compound AmpEqual/PipeEqual/CaretEqual/ShiftLeftEqual/ShiftRightEqual (`revise_bitwise_operators.cat`, `revise_bitwise_is_annotation.cat`, `run_shift_defect_tests.py`) |
| F-EXPR-20 | `value is variant` choice variant test → Bool | ● | ● | ● | ● | ● | CAT0002/CAT01xx | final ratified design decision 2026-12-19 point 9 replaces the old PRD §6 ref-identity meaning: choice variants only (including Result/Maybe), no binding/consumption, non-choice/unknown-variant/binding misuse rejected by name + `pick` hint (`revise_is_operator.cat`, `revise_bad_is_*.cat`); keyword `is` (`KwIs`) |
| F-EXPR-21 | postfix `x!` rewrite/macro (PRD §15 v1.x) | ○ | ○ | ○ | ○ | — | generic CAT0002 | Bang lexed, parser does not consume it; v1.x staging declared by the PRD — a generic rejection, not named |
| F-EXPR-22 | closures / fn as values | ● | ● | ● | ● | ○ | CAT01xx | F-TYPE-18; AST ClosureExpr/ClosureParam/ClosureCapture; closure bodies outlined as separate MIR fns `closure#N` (tags `Closure.create`/`create_move`/`Closure.call`), native lowering of plain scalar/aggregate borrow captures and owned/aggregate `move` captures, the rest (owned borrow captures, owned/aggregate/borrowed signatures, payload/collection storage) rejected by name |

## F. Pick patterns (PickPatternKind: Wildcard Binding Tuple Variant)

| ID | Form (source) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Evidence / notes |
|---|---|---|---|---|---|---|---|---|
| F-PAT-01 | `_` catch-all required last for untyped exhaustiveness | ● | ● | ● | ● | — | CAT01xx | `revise_bad_pick_value_wildcard_nonfinal.cat`, `revise_bad_tuple_pick_wildcard_nonfinal.cat` |
| F-PAT-02 | lowercase binding names in non-choice positions | ● | ● | ● | ● | ○ | CAT01xx | `revise_pick_binding_*.cat`; unused bindings not reported |
| F-PAT-03 | bare variants `none` / `None`, payload `Ok(v)`, multi-payload | ● | ● | ● | ● | ○ | CAT01xx | bare names decided by sema from the type (PRD §4); `revise_bad_pick_variant_on_int.cat`, `revise_bad_choice_variant_case.cat` |
| F-PAT-04 | nested patterns `Ok(Some(x))`, `Ok((a,b))`, `pair(Ok(x), y)` | ● | ● | ● | ● | ○ | CAT01xx | exhaustiveness matrix + missing cases named; `revise_bad_pick_nested_*.cat` |
| F-PAT-05 | tuple patterns `(a, b)` in pick + destructuring | ● | ◐ | ● | ◐ | ○ | CAT01xx | concrete plain only; a variant inside a tuple cannot be written yet (tuple fields cannot be choice yet) |
| F-PAT-06 | literal patterns `1 { }` / `"x" { }` | ✕ | — | — | — | — | CAT0002 | rejected by name in the parser + if hint; `revise_bad_pick_literal_pattern.cat`; the PRD §4 grammar indeed has no literals — consistent |
| F-PAT-07 | guards `pattern if cond { }` | ✕ | — | — | — | — | CAT0002 | rejected by name in the parser "not part of Cat"; `revise_bad_pick_guard.cat` |
| F-PAT-08 | or-patterns `a or b { }` / `a \| b` | ✕ | — | — | — | — | CAT0002 | rejected by name in the parser; `revise_bad_pick_or_pattern.cat` |
| F-PAT-09 | duplicate/covered/unreachable branches | ● | ✕ | — | — | — | CAT01xx | sema error in every profile, not CAT0301 (dead-code decision 2026-12-19); `revise_bad_pick_binding_unreachable.cat`, `revise_bad_pick_nested_unreachable.cat` |

## G. Builtin surface (call forms, not new syntax)

Detailed method audit: `docs/compiler/builtin-methods.md`. Here only
the form families; sema registration ≠ proven lowering.

| ID | Form | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Evidence / notes |
|---|---|---|---|---|---|---|---|---|
| F-BUILTIN-01 | `print(x)` / `println(x)`, one limited-domain argument | ● | ● | ● | ● | ● | CAT01xx | aggregates/Unit/Float128 rejected at the argument site; `compiler/claw_tests/semantic/run_inline_value_errors.py` |
| F-BUILTIN-02 | `String.as_str`, `clone`, `len/is_empty/capacity`; `String.from(...)` staged non-`Str` | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_string_*.cat`, `revise_bad_string_has_capacity.cat`; `String.from` extended to non-`Str` sources only (ratified design decision 2026-12-23): a `Str`/literal argument rejected tutoring `value.to_string()`, no non-`Str` source ratified yet (`Char`/`UInt8`/`Span[UInt8]`/`String` staged by name, no MIR tag/backend path), `revise_bad_string_from_*` |
| F-BUILTIN-03 | `Char.from(UInt32) -> Maybe[Char]`, `x.to[T]()` | ● | ● | ● | ● | ● | CAT01xx | Char.from exists `revise_bad_char_from_arg.cat`; `to[T]` PRD §20.2/§22.13 implemented 2026-12-21 integer→integer must-use `Maybe[T]` exact in debug+release (`revise_to_conversion.cat`); `to[Char]`/float rejected by name+tutor (`revise_bad_to_char.cat`, `revise_bad_to_float.cat`, `revise_bad_to_discard.cat`) |
| F-BUILTIN-04 | Str `len/is_empty/starts_with/ends_with/contains/get(range)/as_str/to_string` | ● | ● | ● | ● | ● | CAT01xx/CAT0201 | `revise_str_search_methods.cat`, `revise_str_text_walk.cat` (the byte-position question's replacement: starts/ends/scan/range/contains native exact), `revise_bad_string_subview_method.cat` (an unknown sub-view method on String = the same generic diagnostic tutoring range views; no deleted name is special-cased, audit 2026-12-24), `revise_bad_str_unknown_method.cat` (an unknown method on text = a generic diagnostic tutoring search/scan/range; Cat has no byte-position methods, author 2026-12-20, old names deleted from the active surface 2026-12-23) + an unknown method on Span a generic error tutoring span/try_span from the owner (`revise_bad_span_unknown_method.cat`); the as_str/to_string conversion pair (ratified design decision 2026-12-23) `revise_str_string_conversion.cat` + workspace exact in debug+release, `revise_bad_str_as_str_*`, `revise_bad_string_to_string.cat` — as_str an identity borrow without allocation bound to the same source, to_string alloc+copy owned free of the source — the sole `Str`-to-`String` spelling; `String.from` only non-`Str` sources and staged by name (ratified design decision 2026-12-23, overlap conflict resolved, PRD §12) |
| F-BUILTIN-05 | Vec `len/is_empty/capacity/span/span(a,b)/try_span/push/try_push/pop/replace` | ● | ● | ● | ● | ◐ | CAT01xx | span/span(a,b)/try_span/replace native for natively resolved elements including owned; clear/truncate/reserve/try_reserve/shrink_to_fit native (D5); has_capacity removed from the planned surface, tutored to capacity()/len() |
| F-BUILTIN-06 | Arena+Pool `new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/reset/len`, static `take()`, Id `==`/`!=` | ● | ● | ◐ | ● | ◐ | CAT01xx | F-TYPE-16; Pool API identical, native inline lowering on the default backend; no per-slot `free`; a static Pool with a no-drop payload accepted through `take()` (atomic flag, second panics); drop payloads rejected by name |
| F-BUILTIN-07 | Anchor `new/get`, Array/Vec `span()`/`span(a,b)`/`try_span`/`replace` | ● | ◐ | ● | ● | ◐ | CAT01xx | F-TYPE-15; a Span returned from a local collection rejected; span/try_span/replace native for natively resolved elements including owned |
| F-BUILTIN-08 | Set/Map/Queue literals/methods/scan native (`Hash`+`Equal`+insertion order, ratified design decision 2026-12-24); empty `Set[T].default()`/`Map[K, V].default()`/`Queue[T].default()`, Queue literals staged, `Queue.new()` is not a Cat form; Vec/Set/Map/Queue have no `new`/`from` constructors | ● | ● | ● | ● | ● | CAT01xx | Set/Map/Queue literals/methods/scan/storage native exact in debug+release `revise_set_map_queue_native.cat` + OOM fault-injection (PRD final section, spec/semantics item 15); unknown associated names a generic error tutoring literal/default; `revise_bad_queue_new_staged.cat`, `revise_bad_vec_unknown_constructor.cat` |
| F-BUILTIN-09 | integer `checked_*/wrapping_*/saturating_*`, `Default.default()`, `show()`/`@derive(Show, Default)`, Send/Sync | ● | ● | ● | ● | ● | CAT01xx | §22 items 3+13: 18 methods × 11 integer types (add/sub/mul/div/rem/neg) implemented on the default backend in debug+release, checked `Maybe[T]`, float/Char/Bool/Unit receivers rejected by name; `revise_overflow_checked_methods.cat`, `revise_bad_checked_*.cat`, `scalar_final/revise_overflow_methods.cat`, `run_overflow_tests.py`. Builtin scalar/text/Unit Show, `@derive(Show)` construction form (2026-12-23), and builtin scalar/text/Unit + container Default (empty Vec/Set/Map/Queue, per-element Array, Maybe None) + per-field shape `@derive(Default)` (generic on concrete arguments) lower natively on the default backend (`revise_builtin_show_default.cat`, `revise_derive_show_native.cat`, `revise_derive_default_native.cat`), choice derive Default rejected by design, container Show (`Vec`/`Array`/`Span` collection literals, `Range` `1..3`), hand-written field dispatch, and `ArenaError` variant names native (`revise_container_show_native.cat`), `Set`/`Map`/`Queue` Show staged by name, rejected in `claw check` `CAT0109` tutoring `scan`/`len()` in every Show position (`.show()`/f-string/`@derive(Show)` field/`T: Show` bound/nested/cross-module); Send/Sync automatic derivation, manual rejected (`generic_contracts/`). |

## Diagnostics: codes, tutor, no lifetime

The exact state in `compiler/claw_frontend/diagnostics/diagnostics.cpp`
(`diagnosticCode`) and the canonical map
[diagnostic-codes.md](diagnostic-codes.md): stage families lexer
CAT0001, parse CAT0002, module CAT0003, entry CAT0004, doc CAT0007,
dead-code CAT0301, config CAT0005 (invalid `claw.toml`/`claw.yaml`, 2026-12-25), the rest CAT0000.
CAT0008, the former release warning-promotion summary, is retired
(2027-01-01): warnings stay warnings in every profile.
Semantics is no
longer one bucket (the old bucket retired 2026-12-24, ratified design decision
over the 2026-12-23 audit map): every sema report site carries an explicit
category code `Diagnostic::code` — CAT0101 type mismatch,
CAT0102 unknown name, CAT0103 unknown field/method/member,
CAT0104 call arity/form, CAT0105 duplicate declaration, CAT0106
must-use, CAT0107 out-of-range/malformed literal, CAT0108
pick/pattern, CAT0109 contract/bound, CAT0110 visibility/share,
CAT0111 invalid declaration/type form, CAT0112 invalid
statement/control context, CAT0113 named staged/unsupported
form, CAT0114 view/scope/temporary-owner rules, CAT0115 raw/foreign
boundary, CAT0116 a name used as the wrong kind,
CAT0117 type inference failure, CAT0118 deprecated use,
CAT0119 defensive residual (zero sites; reaching the formatter without an explicit
code is a compiler bug), CAT0120 API not yet available for the
edition, CAT0121 removed API (compatibility dating, 2027-01-01). The per-row code column in this inventory
writes `CAT01xx` when a row covers several semantic
categories; the exact category is in the canonical map.
Ownership is split by **message substring**: containing `mov`/`Move`
→ CAT0201, containing lowercase `borrow` → CAT0202, otherwise
CAT0200. Honest consequences:

- Sema errors are now distinguished per rule category (above),
  chosen at the report site, not guessed from message text;
  `reportError`/`reportWarning` require a code so a new site
  cannot silently fall into a generic bucket. The guard
  `check_diagnostic_codes.py` (doc tests) fails if a compiler code is
  undocumented, a CAT01xx category is unissued, or the
  old bucket reappears in `compiler/`.
- Ownership classification is fragile against message wording: a borrow message
  with a capital first letter or without the word "borrow" falls to CAT0200;
  a message containing "mov" in another word rises to CAT0201. No test
  locks the per-message mapping beyond CAT0201/CAT0002 examples in
  `compiler/claw_tests/cli/run_build_ux_tests.py` and `compiler/claw_tests/cli/fixtures/diagnostic_format.cpp`.
- The `= help:` tutor appears only when a message contains ` Hint: `
  inserted by the message author. The `Hint:` occurrence count in
  `compiler/**/*.cpp` outside claw_tests at the 2026-12-26 reconciliation
  2026: 556 (grep `Hint:`; the exact number depends on the counting method,
  not a contract). Named-rejected staged/forbidden forms
  carry their form tutor; generic rejection remains for forms
  outside the language (e.g. bare blocks, raw strings).
- `= note:`/secondary labels are rendered only by `formatBuildDiagnostic`
  (the `build` path); the `check` path uses `formatDiagnostic`, which
  drops primaryLabel/secondaryLabels. Notes the author's CLI design promises
  therefore do not appear in `check`.
- **No lifetime: proven.** Grep `lifetime` across all
  `compiler/**/*.cpp|h` finds only internal comments that in fact
  forbid it on the surface; no user diagnostic string
  mentions lifetime. Per the author's 2026-12-18 philosophy and
  `spec/ownership/README.md`.
- Diagnostic language is English (ratified design decision 2026-12-18): the audited compiler
  messages are in English; Indonesian PRD diagnostic examples are a
  historical target, not output.

## Dead code CAT0301 per form

Implementation `compiler/claw_driver/driver_dead_code.cpp`, conservative AST
analysis per unit. What is reported (proven by
`compiler/claw_tests/semantic/fixtures/revise_dead_code.cat` +
`revise_dead_code_clean.cat`, debug/release/run contract in
`compiler/claw_tests/cli/run_build_ux_tests.py`): statements after
return/stop/skip, after an if/else or pick whose every branch
leaves the block (pick needs `_` to prove untyped coverage),
after an endless loop without a stop targeting it; dead
`if true/false` branches (+ literal `not`) and `loop false` bodies; never-read
local val/var bindings (assign `=` writes, compound reads,
assign through a borrow reads); parameters (except `self`), closure
parameters, scan item/index bindings, nested pattern
(payload/tuple) bindings, and successful/failed try bindings never read
(2026-12-22; a bare name atop a pick branch is not reported
because it can be a `None` variant tag, and `_` is always excepted);
private top-level functions unreachable from
main/share/methods/contracts/statics, including dead chains; unused
imports per name (group items, aliases, modules, direct items,
super) since 2026-12-22 — a name written anywhere (type,
value, literal, static method, bound, implements, dead branch,
raw) counts as used, and shape/choice/contract imports without a
written name plausibly used through receiver methods/
fields/contracts, pick/`is` variants, derived show/default, generic
bounds, or f-strings are not reported (a false-positive guard
against impl registration crossing with the import;
`revise_dead_code_unused_import/` +
`revise_dead_code_unused_import_clean/`). Amber warning in every
profile, release included (ratified 2027-01-01, superseding the
2026-12-19 release-error rule); LLVM DCE removes the dead code
from the release binary.

What is **not** reported — gaps against the "every form
tracked" direction, some deliberate and stated by SPEC, still recorded
as completeness gaps, not hidden:

Zero-reference private declarations have been reported since 2026-12-22
(`driver_dead_code_decls.cpp`, a unified callable+declaration
reachability graph): private shape/choice/contract/statics not
referenced by reachable code (including a static Pool never
`take()`n, unused `@derive` shapes, and cascades through dead
code), never-read fields of reachable private shapes,
and never-used variants of reachable private choices
(construction, pick handling, and `is` tests are all uses
since integration batch 28, 2026-12-25).
Roots: main, `share` declarations (including private types leaking
through share signatures), `@test`/foreign fns, contract/share
methods, `implements` targets+contracts; `@derive` is not a
root for its own type. References are marked at their resolution
positions (types, shape literals, implements, bounds, construction/pick/`is`
variant tags, value names not resolving to local
bindings; local shadows/type-params are not references; dead branches and
unreachable tails revive nothing). Field guards:
`share` fields, `@derive(Show)` shapes, and view shapes are
excepted; variant guards: `@derive(Default)` choices and
`share` choices are excepted. Member names and shared variant tags only
over-approximate use. Evidence: `revise_dead_code_decls.cat`
+ `revise_dead_code_decls_clean.cat`.

| Unreported form | Recorded reason |
|---|---|
| unused contract methods | dispatch roots (bound/operator/f-string/cross-module); a deliberate gap |
| never-read `share`/view shape fields | false-positive guard; staged |
| constant conditions other than Bool literals (`if 1 < 2`, `loop 1 == 2`) | deliberate AST-only |
| raw contents beyond name-use counting | deliberate (suppress) |
| exhaustive pick without `_` whose every branch diverges | needs type info; conservative |
| plain values discarded as statements | must-use only Result/Maybe/owned |

A strength to preserve: name-based reachability only
over-approximates use (shadowing counts as use), so there are no
false positives from that path; one diagnostic per dead tail, without
cascade; dead branches are not analyzed/counted for use.

## HIR: a text emitter, not a pipeline stage

`compiler/claw_ir/hir/hir.cpp` (1012 lines) prints text from the AST + sema
types:

- ImplementsDecl/ContractDecl are printed (`hir.implements`/
  `hir.contract`); StaticDecl was silently dropped until 2026-12-22,
  now printed `hir.static`. Unknown declaration/statement/expression
  dispatch is now a named internal error, not dropped/
  a silent `<expr>` (2026-12-22); the same MIR `<expr>` fallback also
  became an internal error.
- Module import aliases are lost; `share` is not printed; the self receiver
  has no marker; try types print as a crude `Name[...]`; Char prints as a
  number; a binding without a sema type is `<unknown>`.
- BlockStmt is not a source statement; ScopeStmt branches appear on two
  emit paths (statement and block-expression).
- There is no ownership/semantic check in HIR, though the author's
  2026-12-18 placement contract says: "simple checks/early diagnostics in semantic+HIR,
  the main CFG/dataflow checks in MIR" (`~/memory/topics/cat.md`,
  `spec/ownership/README.md` points at the PRD). The HIR half of that contract
  is not yet realized: [conflict] item 15.
- Evidence is 4 golden fixtures; no gate compares HIR
  over the semantic fixture corpus.

HIR conclusion: an analyzed-AST text emitter for a viewing tool
(`claw hir`), not a pipeline stage and not an ownership check;
unknown dispatch is a named internal error, not a silent drop.
The HIR placement-contract half (early checks in HIR) stays
unrealized — that is a recorded residual, not a completion claim.

## MIR → LIR: strongly tracked, sealed fallback, second gate

MirInst (22): MirBindingInst MirStoreInst MirStoreFieldInst
MirReturnInst MirDiscardInst MirDropInst MirDropFlagInst MirBranchInst MirGotoInst
MirScanInst MirScanInitInst MirPickInst MirTryInst MirChoiceMakeInst
MirStopInst MirSkipInst MirCallInst MirFieldInst MirIndexInst
MirStoreIndexInst MirUnaryInst MirBinaryInst.
LirInst (26): LirObjectInst LirPhiInst LirBoundsCheckInst LirStoreInst
LirStoreFieldInst LirReturnInst LirDiscardInst LirDropInst LirDropFlagInst
LirBranchInst LirGotoInst LirIterNextInst LirScanInitInst LirSwitchInst
LirTryInst LirChoiceMakeInst LirBreakInst LirContinueInst LirCallInst
LirFieldInst LirIndexInst LirStrRangeViewInst LirStoreIndexInst
LirUnaryInst LirBinaryInst LirDefectInst.
MirDecl/LirDecl: MirFunction MirShape MirChoice MirStatic /
LirFunction LirShape LirChoice LirStatic. ContractDecl has no
MIR/LIR representation (method bodies lost, F-DECL-08); ImplementsDecl is
flattened into MirFunction `Name.method`.

- Exhaustive compile-time LIR visit over MirInst (the strongest mechanical
  guarantee in the frontend).
- MIR→LIR gate: CFG validation + drop-state + move-state dataflow +
  borrow-conflict liveness (`claw mir-check`), with explicit
  untracked counts. The 2026-12-23–25 slices close builtin/foreign/closure/print call
  arguments, pick/try scrutinee consumption, scan
  borrows, field-path precision, carrier/token provenance, parameter roots,
  and anonymous temporaries. STATUS is honest: MIR is the second gate, not yet
  the main/full dataflow checker; untracked residuals are sources
  without a followable provenance stamp, counted explicitly in
  `claw mir-check` reports.
- Silent MIR fallback: **sealed 2026-12-22**
  ([changelog](../changelog/2026-12-22-mir-fallback-seal.md)). Unknown stmts,
  decls, static inits, assign targets, call targets, operators, empty
  picks, and stop/skip without a loop are now named internal
  errors, not skipped/placeholders (`<expr>`,
  `<unsupported>`, `<unknown_init>`, `<callee>`; `Arena[Node].new()`
  now has its real name, static `Unit` becomes the value `unit`). Remaining
  `<...>` placeholders that still pass (a closure-field call result type
  `<unknown>` today, held by backend admission) are marked as a
  `placeholder-value` note finding in `claw mir-check`. Its mechanical guarantee
  stays a different class from the LIR visit: a throw per dispatch branch,
  not compile-time exhaustiveness.
- MIR place/use kinds (MirPlaceKind: Unknown Plain Owned Ref RefMut
  Carrier; MirUseKind: Unknown Read Borrow BorrowMut Move) mark
  operands; Unknown is a tracking hole counted by mir-check,
  not rejected.

## Appendix: supporting AST nodes

Beyond the 17 Expr / 14 Stmt / 6 Decl: AstNode (base + span), TypeNode
(F-TYPE), ImportItem (import item name + alias), ShapeInitField
(shape literal field), PickPattern + PickBranch (F-PAT), FnParam
(parameter/self/choice payload), ShapeField (field + share),
ChoiceVariant (tag + payload), ImportDecl (path/alias/items/super),
ModuleDecl (imports + declarations + doc warnings). All are named here
so the audit script fails itself if a new node appears without an
inventory row. Per-node per-layer dispatch is printed by the audit script;
its summary is printed by the audit script per layer over 59 structs
(exact cast numbers are not pinned here so they do not go silently stale;
run the script). LIR 0 AST casts (it consumes MIR, not AST).
Cast numbers are not semantic completeness evidence — supporting nodes are handled
through their parent fields — but a node without a cast in any layer
besides the parser is a gap signal its row must explain.

## Audit probes (claw check/hir/mir on basis 4f413f4)

Results for forms whose status could not be decided from reading
code alone. Filled from real runs; not claims from memory.

Probes run 2026-12-19 with `claw` basis `4f413f4` built in the
no-LLVM variant (`-DCLAW_WITHOUT_LLVM=ON`, g++, PATH=/usr/bin;
clang++/ninja missing from the VM — toolchain drift recorded). The frontend
suite on the same binary: **569 counted cases, passed (rc=0)**
(`compiler/claw_tests/semantic/run_frontend_tests.sh`, CLAW_EXE pointing at that build).
Per-probe results (minimal single-file programs except P8/P9 two-module
workspaces):

| Probe | Form | Real result |
|---|---|---|
| P1 | `val hold: Int32 = 1` | passes check — a legacy name is an ordinary identifier (F-LEX-11) |
| P2 | `fn f() -> Never` | `error[CAT01xx]: Unknown type: Never` (F-TYPE-17) |
| P3 | `fn f(x: Self) -> Int32` outside implements/contract | passed check at the basis audit; **rejected by name since 2026-12-21** (F-TYPE-20, `revise_bad_self_outside_contract.cat`) |
| P4 | `add(a: 1, b: 2)`; `add(1, 2,)` | generic CAT0002 for both (F-DECL-01, F-EXPR-15) |
| P5 | `fn ghost(x: Int32)` without a body + called | passed check at the basis audit; **rejected by name CAT01xx since 2026-12-21** (F-DECL-02) |
| P6 | contract method body: wrong type + unknown name | passed check at the basis audit; **body rejected by name CAT0002 since 2026-12-21** (F-DECL-08) |
| P7 | `share implements` + `share contract` | passed check at the basis audit; `share implements` **rejected by name CAT0002 since 2026-12-21**, `share contract` **exported-imported since 2026-12-22** (F-DECL-12) |
| P8 | `import super.math` | `error[CAT0002]: Expected '{' for import items` (F-DECL-17) |
| P9 | a `share` shape literal from the importing module | **passes check** — the PRD §1 defining-module rule is not enforced (F-EXPR-07) |
| P10 | `xs as Vec[Int32]`; `n as ref Int32` | the first rejected CAT01xx; the second **passed** at the basis audit, **rejected by name since 2026-12-22** (F-EXPR-13) |
| P11 | bare block `{ ... }` as a statement | generic CAT0002 (F-STMT-14) |
| P12 | `claw hir` over static+contract+implements+shape+fn | HIR prints only shape + fn main; static, contract, implements vanish without a marker (§HIR) |

Probes are not repo fixtures; their programs are not saved. Findings P3/P5/P6/
P7/P9/P10 are gaps tracked here, not fixes — closing them is
its own slice after the author's decision/order.

## Lowering-readiness assessment (frontend-first)

**Not ready** to state "every syntax form is processed/
tracked perfectly in sema/HIR/MIR/LIR", and therefore new lowering
on top of it would inherit silent holes. The deciding evidence is not the
fixture count (699 semantic fixtures, a frontend suite of hundreds of cases) but the
structural gaps enumerated above:

1. Three declaration forms silently vanish in HIR (Implements, Contract,
   Static) and contract bodies vanish in every layer — forms the
   parser accepts without tracking.
2. Silent MIR fallback (`<expr>`, `<unsupported>`, skipped stmts) without
   diagnostics/asserts; only LIR is mechanically exhaustive.
3. PRD v1 forms not parsed at all: foreign c,
   annotations, generic fn + with, implements with generic + orphan,
   unnamed choice payloads (the PRD example), bitwise/is, closures —
   some open [conflict]s awaiting a ratified design decision, some unworked
   milestone obligations. Lowering cannot be built for
   forms whose syntax is not yet accepted (the ratified design direction itself).
4. Per-stage coded diagnostics, not per-rule; substring ownership
   classification; uneven help tutors; notes lost in check.
5. Deliberately conservative dead code leaves classes of unreported
   forms (parameters, pattern/scan/try bindings, shape/choice/
   static, imports, methods) — honestly stated, but not yet "every
   form tracked".
6. Text/legacy-vs-direct path divergence at the audit was not mechanically
   enumerated — **closed**: Phase 0 probes enumerated, Phase 1 closed the
   pinned list, Phase 3 (2026-12-20) retired the C runtime + legacy clang.

What is **already** strong and foundational: MIR expr dispatch 17/17,
exhaustive compile-time LIR visit, the MIR CFG/move/borrow gate with
honest untracked counts, must-use + lexical ownership + definite
initialization with hundreds of negative fixtures, named staged
rejection for collections/Float128/pool-bump/literal-guard-or patterns,
grep-proven lifetime-free diagnostics, dead code without false
positives from name reachability.

Suggested closure order (frontend first, lowering after,
without lowering standards):

1. Decide the syntax-blocking [conflict]s: named choice payloads
   vs PRD, the closure form, Char/Unit (foreign c vs
   claw.toml signatures closed 2026-12-19–24). Without the author's decision,
   the parser must not invent.
2. HIR: do not silently drop declarations — print Implements/Contract/
   Static or reject by name; delete the dead ScopeStmt/IfStmt/
   PickStmt branches or revive their paths; a corpus golden gate.
3. MIR: silent fallback already sealed into named internal errors (2026-12-22); Unknown
   place/use counted and driven to zero for supported forms.
4. Parser for already-decided PRD forms: generic fn + with,
   implements with generic + orphan, annotations, bitwise/is per
   milestone — each with sema/ownership/HIR/MIR/LIR + positive/negative
   fixtures in the same slice (the project contribution standard).
5. Diagnostics: per-rule codes (not substring/per-stage), help tutors
   for generic parser rejections, notes in check.
6. Dead code: extend to parameters/patterns/scan/try/shape/choice/
   static/imports/methods with zero-false-positive evidence, or
   state it permanently out of scope by ratified design decision.
7. ~~Enumerate text-vs-direct divergence then close/decide each item
   before deleting the C runtime.~~ Done Phase 0/1/3 (2026-12-20); the remaining
   Phase 4 slices 2–4 finished 2026-12-20: `llvm-direct`/`llvm-object` tokens retired without a deprecation pause (since 2026-12-23 generic unknown build options), the external `clang` link tail and text emitter deleted, `claw llvm` prints direct-builder verified IR (same admission as build), the old IR command alias retired (since 2026-12-23 generic unknown command), the frontend-only variant rejects `claw llvm` honestly. The sole backend is `llvm-direct-lld` (no external `clang`).

This document does not change compiler behavior. The trivial docs fix
accompanying it: the SPEC sentence on `as` ([conflict] item 12)
straightened and the `docs/compiler/README.md` + `docs/README.md` indexes
point at this document.
