# C@ — Solution Package for All PRD Proposal Findings

**Basis:** `Proposal_PRD___Sintaks_C__yang_Janggal...md` (15 findings, 19 open decisions), `cat-language-design-summary_all.md`, and `cat-language-design-summary.md`. **Reference slogan:** Fast, Safe, Simple (main PRD lines 3–4). **Status:** FINAL REVISION. Contains the latest decisions: `vec[]`/`set()`/`map{}` collections, dataflow borrow checking, `super` retained, release policy, lowercase rule, and `rewrite` in v1.x.

**Slogan (ratified design decision): Fast, Safe, Simple.** Fast = compiled natively to the machine as fast as lightning. Safe = memory safety through ownership. Simple = exactly one best-practice way to do a thing. The binding design criterion: a feature that offers two ways to do the same thing is rejected or merged into the existing way.

**Design ratification — 11 October 2026:** every decision was explicitly ratified in the summary table, including entries marked 🟦 when the document was drafted. The 🟦 symbol only records the drafting status at that time, not a current open issue. This ratification changes neither the design substance nor the version boundaries and staging in the roadmap.

**How to read**

- **Canonical G2 status:** see the [atomic feature inventory](../FEATURE-STATUS.md). Each independently testable slice has exactly one label there; a combined heading is not an acceptance unit. Implementation evidence and doc-test status are recorded separately. Compiler acceptance does not mean bug-free or production-ready.
- **Design authority:** reasoning, brainstorming, and proactive improvement proposals are allowed. Ratified decisions and the PRD remain authoritative; a new proposal must be clearly marked as a proposal, and a material semantic change requires design ratification before implementation.
- ✅ = decided in a ratified design decision.
- 🟦 = proposal status when the document was drafted; that decision has now been ratified as noted above. This symbol is not an implementation status.
- Fence labels show current compiler support, not design-approval status: `cat proposal` means the syntax example is not yet supported; decision status and version staging are still determined by the section text and the roadmap.
- Compiler file names/lines are quoted from the proposal; the "how it works" parts explain the design and are not implementation evidence.
- Diagnostic examples are error-message **targets**, not actual compiler output.

- `[sudah]`, `[parsial]`, and acceptance notes in the old text are historical metadata about implementation boundaries, not additional G2 labels. For current status use the slices, evidence, and residuals in the ledger; historical notes are not deleted or treated as new ratification.
- Historical phrases such as "open decision", "the proposed PRD formulation", and "the old PRD has not been changed yet" record the drafting context. For decisions covered by the 11 October ratification, those phrases do not reopen the decision; genuinely unratified staging and roadmap proposals remain separate.

---

## 0. Cross-cutting safeguards (closing risk in every section)

Ringkas: Doc-tests, separation of decision from implementation, negative tests, normative tables, a deferred-decision list, and staged milestones are the cross-section safeguards.

These six mechanisms are used repeatedly. That is why the risk of each section below can be called small.

1. **Doc-tests.** A `cat` fence must pass `claw check`; `cat error: ...` must be rejected with the stated diagnostic. `cat proposal` and `text` fences are skipped and counted explicitly; an unlabeled fence or one with an unknown label fails the gate.
2. **Decision and implementation status are separate.** A doc-test tag does not state that a feature is finished; compiler support and version staging must be read from the milestones and implementation evidence.
3. **Negative tests.** Besides programs that must pass, there is a list of programs that **must be rejected** together with their error messages. For the Safe slogan, this is the evidence.
4. **Tables as the single source of truth.** Operator precedence and pattern grammar are written as tables, and the parser is built from those tables (not the other way around).
5. **Deferred-decision list.** Everything deferred has three columns: interim decision, target version, and completion condition.
6. **Staged milestones** (section 18). Large features are split so there is no single risky giant change.

---

## Summary: 19 open decisions and their answers

Ringkas: This table summarizes the answers to the 19 proposal decisions plus the additional decisions on letter casing, super imports, and release mode.

| # | Proposal question | Answer | Status |
| --- | --- | --- | --- |
| 1 | Shape construction form | `Point { x: 1 }` only in the defining module; from outside `Point.new(...)` | ✅ |
| 2 | Function named arguments | None; positional arguments | ✅ |
| 3 | Collection literals | `[a]` Array, `vec[a]`, `set(a)`, `map{k: v}`; no `.new/.from` | ✅ |
| 4 | `Array` length | `Array[T, N]`, N a compile-time constant | 🟦 |
| 5 | Required operators | All of them in the PRD, in 4 staged groups; one precedence table | 🟦 |
| 6 | `if`/`pick` as expressions | Yes; `else` required; direct `else if` | 🟦 |
| 7 | How far `pick` patterns go | Full patterns (variants, `_`, tuples, nested), staged | 🟦 |
| 8 | Variant casing | Case-sensitive; user-made variants lowercase; `Ok/Fail/Some/None` capitalized | ✅ |
| 9 | `try` form | Only as a `val` initializer; the error type must be identical | 🟦 |
| 10 | Tuples | One whole package: type, literal, `.0`, destructuring, pattern | 🟦 |
| 11 | Ranges | `Range[T]`, `..` exclusive, `..=` inclusive, used uniformly | 🟦 |
| 12 | `scan item, i` | Yes; `i: USize`, starting from 0 | 🟦 |
| 13 | `var x: T` without a value | Not automatically zero; must be filled before being read | 🟦 |
| 14 | Lifetime claim | Dataflow-based borrow checking + elision + `ref[s]` when ambiguous; `ref mut[s]` rejected in v1 | ✅ |
| 15 | `with` on generics and locality | Keep `with`; orphan rule | 🟦 |
| 16 | `slice` | Indexing with a range as the only public form | 🟦 |
| 17 | Numeric/Char/string/doc literals | All enter v1, with strict lexer rules | 🟦 |
| 18 | `foreign c`, `rewrite`, annotations | `foreign c` and built-in annotations enter v1; `rewrite` to v1.x | ✅ |
| 19 | Two PRDs | One authoritative PRD; the summary is generated automatically | 🟦 |
| + | Letter casing | Capitals only for type names (+ `Ok/Fail/Some/None`); the rest lowercase | ✅ |
| + | `import super` | Retained for files in the same folder | ✅ |
| + | Release mode | `Int*` overflow wraps without a check; index bounds checks remain; `noalias` | ✅ |

---

**Note 19 Dec 2026:** the "Release mode" row in the table above is superseded by §22 item 13 (overflow panics in all modes including release; bounds checks and overflow checks are retained in release). The complete final decisions of 19 Dec 2026 are in §22 and win over conflicting old text.

---

## 1. Shape construction and named arguments ✅

Ringkas: Function arguments stay positional; a shape literal is only valid in the defining module, while outside callers use a constructor, with @constructor as a v1 requirement.

**Rules**

- Function arguments are always positional. There are no labels.
- A shape literal `Point { x: 1, y: 2 }` is only valid in the module where the shape is defined, including `view shape` (ratified design decision 22 Dec 2026: cross-module view literals are rejected outright, without exception).
- From outside the module, the only way is `Point.new(...)` for an ordinary shape, or a `share fn` factory from the defining module for a `view shape` that does not yet have `@constructor`.
- Automatic `new` via `@constructor` must exist before the v1 release (section 15).

```cat proposal
shape Config {
    share host: String
    share port: Int32
}

implements Config {
    share fn new(host: Str, port: Int32) -> Result[Config, String] {
        if port < 1 or port > 65535 { return Fail("port tidak valid".to_string()) }
        return Ok(Config { host: host.to_string(), port: port })
    }
}

// modul lain
val c = try Config.new("a", 80) else err { return Fail(err) }
```

**How the compiler works:** the parser accepts a literal only as `Nama { field: expr }` (already present). Checks in sema: every field filled, no duplicate fields, types match, and **the calling module is the same as the shape's defining module**. LLVM: the literal becomes an `alloca` then a `store` per field, or `insertvalue` for small values.

**Target diagnostic**

```text
error: shape 'Config' tidak boleh dibuat dengan literal di luar modulnya
 --> src/main.cat:4:11
  = bantuan: gunakan Config.new(...)
```

**Risk → closure**

| Risk | Closure |
| --- | --- |
| `new` boilerplate in v0.x | Recorded as debt; `@constructor` is a v1 requirement (section 15) |
| Functions with many parameters are hard to read without labels | (a) a warning lint if parameters > 4; (b) the language server shows parameter names as inlay hints; (c) different types for different values, for example `Port` not `Int32` |
| The "options struct" idiom is blocked by the literal rule | Recorded in the deferred list: if (a)–(c) are not enough, consider an `open shape` modifier for pure data shapes (all fields `share`, no invariants) |
| Old PRD examples (`Buffer(data: ...)`, `Circle(x: ...)`, `Vector2(...)`, `Config(host: ...)`, and `Node(data: 1, next: None)` in the Arena section) | Migration direction to `Tipe.new(...)`; partial replacement snippets are in [GLOBAL-EXAMPLES.md](../GLOBAL-EXAMPLES.md). A lexical validator is not proof of full migration or compiler acceptance |

---

## 2. Collection literals and `Array` length ✅

Ringkas: Fixed-length typed arrays and collections use vec, set, and map literals; empty literals need a type context and early-stage generic lengths must be literals.

**Rules**

- **Types** (capitalized): `Array[T, N]` (fixed length, N part of the type), `Span[T]` (a view without ownership), `Vec[T]`, `Set[T]`, `Map[K, V]`, `Queue[T]`.
- **Literals** (lowercase):

| Literal | Type |
| --- | --- |
| `[1, 2, 3]` | `Array[Int32, 3]` |
| `vec[1, 2, 3]` | `Vec[Int32]` |
| `set(1, 2, 3)` | `Set[Int32]` |
| `map{1: 10, 2: 20}` | `Map[Int32, Int32]` |

- `vec`, `set`, `map` are reserved words, so `vec[`, `set(`, `map{` are always read as literals and do not clash with indexing, function calls, or shape literals.
- Empty literals (`vec[]`, `set()`, `map{}`) need a type recognizable from an annotation, a parameter, or a return type.
- Vec/Set/Map have no `new`/`from` constructor names: construction goes through the literals above, or empty through the `Default` contract (`Vec[T].default()`/`Set[T].default()`/`Map[K, V].default()`). `Queue` is built empty through `Queue[T].default()` then `push`; a `Queue` literal is staged and rejected by name with a tutor toward that form, and `Queue.new()` is not a Cat form (ratified design decision 24 Dec 2026, final part of this document).

```cat proposal
val a = [1, 2, 3]                       // Array[Int32, 3]
val v = vec[1, 2, 3]                    // Vec[Int32]
val s = set(10, 20)                       // Set[Int32]
val m = map{1: 10, 2: 20}                 // Map[Int32, Int32]
val e: Vec[Int32] = vec[]               // kosong: tipe dari anotasi
val first = v[0]                        // indexing: ada operan kiri
```

**How the compiler works**

- Lexer: `vec`, `set`, `map` become keywords. Parser: `vec [ ... ]`, `set ( ... )`, `map { k : v, ... }`.
- Sema: all elements one type; `map` keys and `set` elements must have the `Hash` and `Equal` contracts (ratified design decision 24 Dec 2026, final part of this document); an `Array` literal infers its length from the element count.
- A type argument may be an integer literal (`Array[UInt8, 4]`).
- LLVM: `Array` becomes `[N x T]`. `Vec` allocates heap once sized by the element count, then forms `{ ptr, len, cap }`.

**`Vec` growth: `push`/`try_push`/`pop` (design-ratified, 19 Dec 2026)**

- `push(value: T)` on a `ref mut` receiver, with no return value. If allocation fails, the program aborts, the same as `Arena.alloc` and `vec[...]` construction.
- `try_push(value: T) -> Maybe[T]` on a `ref mut` receiver: `None` means the element was stored; `Some(value)` means allocation failed and the element is returned to the caller, the `Vec` unchanged. Its result is must-use.
- `pop() -> Maybe[T]` on a `ref mut` receiver: `Some(value)` moves the last element out to the caller; `None` means the `Vec` is empty and it never panics. Its result is must-use.
- Geometric growth: capacity 0 becomes 4, otherwise capacity is doubled. `capacity()` may be observed, but its exact number is not a program contract; only `capacity() >= len()` is guaranteed.
- A popped element moves out and is not dropped inside the `Vec`. Remaining elements are dropped exactly once in reverse order when the `Vec` is dropped. Implementation (21 Dec 2026): owned elements are lowered natively with outlined drop glue (recursion `Node { kids: Vec[Node] }` through a glue call); plain scalar and `Id[T]` elements have no per-element drop glue.
- A still-live `Span` blocks `push`/`try_push`/`pop` through the ordinary borrow rules (an exclusive `ref mut` receiver), including a span from reborrowing the same `ref mut`, because growth can reallocate the buffer.
- `truncate`/`clear`/`reserve`/`shrink_to_fit` remain staged and are rejected by name with a hint until a real need ratifies them; only one best-practice way (Fast, Safe, Simple). **Update (D5 ratified 2027-01-01, implemented 2027-01-02):** the capacity family is live — `clear`/`reserve(additional)`/`try_reserve(additional) -> Maybe[Unit]`/`shrink_to_fit` on `Vec`/`Map`/`Set`/`Queue` and `truncate(n)` on `Vec`/`Queue` only, on a `ref mut` receiver; `clear` keeps capacity and drops each live element exactly once in reverse order, `reserve` is additive and aborts on allocation failure like `push` (an unreasonable request fails deterministically and immediately), `try_reserve` is the failure channel mirroring `try_push` (`None` leaves the container unchanged, must-use), `shrink_to_fit` may reallocate with no exact capacity promised, and `truncate` drops the tail exactly once and is a no-op at or past `len()`. The explicit contract is `spec/abstraction-surface.md`.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| `vec`/`set`/`map` cannot be variable names | A clear error message ("reserved word"); the keyword list is written in the PRD |
| Empty literals are ambiguous | An error suggesting a type annotation |
| Large const generics | Stage 1 only literal N; a function accepting any length uses `Span[T]` |
| Dynamic index bounds checks | Removed by the optimizer when proven safe; `scan` needs no check |

---

**Updated 19 Dec 2026 (§22 item 5):** the element types of `Array[T, N]`/`Vec[T]`/`Set[T]`/`Map[K, V]`/`Arena[T]` are unrestricted including drop types, indexing means borrowing, and taking an element out uses `replace`. Implementation state: `Array`/`Vec`/`Span` with unrestricted elements are lowered natively when the element type resolves natively; `Set`/`Map`/`Queue` storage semantics were decided 24 Dec 2026 (final part of this document) and accepted natively at the same day's integration gate. The position of `Unit` in all three was decided 24 Dec 2026: `Unit` has built-in `Hash`+`Equal` (a fixed constant hash, equality always `true`), so `Set[Unit]`/`Map[Unit, V]` are valid alongside the native `Queue[Unit]`/`Map[K, Unit]` values (final part of this document).

## 3. `if` and `pick` as expressions 🟦

Ringkas: if and pick can produce a value with else, uniform branch types, and an exhaustive pick, while their implementation is staged together with Never and operators.

**Rules**

- May be a value in these positions: initializer, argument, operand, `return` operand, and block tail.
- `if` as a value must have `else`. `else if` is written directly.
- All branch types must be the same. A branch ending in `return` or a defect has type `Never` (the "never returns" type), compatible with any type.
- `pick` as a value must be exhaustive (already checked by sema).

```cat proposal
fn abs(x: Int32) -> Int32 {
    if x < 0 { -x } else { x }
}

val label = if ok { "a" } else if warn { "b" } else { "c" }

val code = pick res {
    Ok(v)   { v }
    Fail(_) { return 1 }        // cabang bertipe Never
}
```

**How the compiler works:** the AST gains `IfExpr` and `PickExpr` nodes. Sema unifies branch types. LLVM: each branch `br`s to a join block using a `phi` instruction (choosing the value according to the originating branch).

**Risk → closure**

| Risk | Closure |
| --- | --- |
| Statement-vs-expression ambiguity at the end of a block | One rule: the last construction in a block whose expected type is not `Unit` is the value; otherwise it is a statement. Tested both ways |
| `if` without `else` used as a value | A dedicated error: "`if` as a value needs `else`" |
| Dependence on unary minus | Done together with operator group A (section 6) |

---

## 4. Letter rules and `pick` pattern grammar ✅

Ringkas: Names follow strict casing rules and pick patterns distinguish tags from bindings by type, with exhaustiveness and tuples and nesting staged.

**Letter rules**

| Category | Casing | Example |
| --- | --- | --- |
| User-made type names: shape, choice, contract | Capital at the start | `Point`, `Shape` |
| Built-in type/contract names from the closed list below | Free casing; ASCII case-insensitive matching, one identity | `int32`, `Int32`, `INT32`, `vec[int32]`, `result[int32, string]` |
| User-made generic type constructors | Capital at the start | `Box`, `Pair` |
| `Result` and `Maybe` variants | Capitalized (closed exception) | `Ok`, `Fail`, `Some`, `None` |
| User-made choice variants | lowercase | `circle`, `rect`, `none` |
| Everything else: variables, functions, fields, modules | lowercase | `count`, `read_file` |

The case-insensitive built-in list (ratified design decision 23 Dec 2026, extending the scalar rule of 16 Oct 2026): scalars `Bool`, `Char`, `Unit`, `Int8`/`Int16`/`Int32`/`Int64`/`Int128`, `UInt8`/`UInt16`/`UInt32`/`UInt64`/`UInt128`, `USize`, `Float32`/`Float64`/`Float128`; text `Str`/`String`; containers `Vec`, `Array`, `Span`, `Set`, `Map`, `Queue`, `Result`, `Maybe`, `Range`; `Arena`, `Pool`, `Id`, `Anchor`, `ArenaError`; built-in contracts `Show`, `Default`, `Send`, `Sync`, `Hash`, `Equal` (the last two a ratified design decision of 24 Dec 2026); and the aliases `Int`, `UInt`, and `Float`. Matching only folds ASCII `A`–`Z` in type positions (annotation, parameter, return, field, payload, type argument, bound, `@derive`, `implements`, cast, `to[T]`, associated heads such as `arena[int32].new()` and `string.from(...)`); the internal spelling stays canonical PascalCase, with aliases `Int` → `Int64`, `UInt` → `UInt64`, and `Float` → `Float64`. `claw fmt` writes built-in names in lowercase form (`int32`, `vec[int32]`, `show`). This does not change the case sensitivity of user-made type names, generic parameters, variants, fields, functions, or other identifiers, and the capital-import rule does not change. A variable/function named the same as a lowercase built-in spelling (`string`, `result`, `show`) remains valid and shadows the associated head in its scope.

The compiler still enforces a capital at the start for type-name declarations and lowercase at the start for other name categories; a violation is an error with a suggested fix. The capital exception for variants stays limited to `Ok`, `Fail`, `Some`, and `None`. Outside the closed built-in list above, name writing remains case-sensitive.

**Pattern grammar**

```text
Pattern := _                     // buang nilai, tidak pernah mengikat nama
         | nama                  // binding (hanya di posisi non-choice)
         | tag                   // varian tanpa data
         | tag(Pattern, ...)     // varian dengan data
         | (Pattern, ...)        // tuple
```

**Distinguishing a tag from a binding (by type)**

- In a `choice`-typed position, a name **must** be a variant of that type. Not a variant = an error: "`nome` is not a variant of `Shape`; for catch-all use `_`". There is no silent fallback to a binding.
- In a position of another type (number, string, tuple, etc.), a lowercase name is a binding.
- `_` as its own branch means catch-all: it must be last and makes the `pick` exhaustive. An unreachable branch gives a warning.

```cat proposal
choice Shape { circle(Float64), rect(Float64, Float64), none }

val area = pick s {
    circle(r)   { 3.14 * r * r }      // 'circle' varian, 'r' binding (Float64)
    rect(w, h)  { w * h }
    none        { 0.0 }
}

pick result {
    Ok(v)    { use(v) }
    Fail(_)  { return 1 }
}
```

Because there is no fallback to a binding, adding a new variant to a `choice` never silently changes the meaning of an old pattern.

`choice` payloads are **positional** only (ratified final design decision, 19 Dec 2026): declaration `circle(Float64)`, pattern `circle(r)`, construction `circle(1.0)`. Named payloads in all three positions are rejected; if field names are needed, wrap in a shape, for example `circle(Circle)`. `value is variant` tests a `choice` variant and produces a `Bool` without binding the payload and without consuming the value; binding a value uses `pick`.

**How the compiler works:** a recursive Pattern parser; sema determines the type of each position, then decides tag or binding. Exhaustiveness is computed with a pattern-matrix algorithm (splitting per variant until every case is covered). The case-insensitive variant lookup in `choice_utils.cpp` is removed. Stage A: `tag`, `tag(a, b)`, `_`. Stage B: tuples and nesting (after section 8).

**Risk → closure**

| Risk | Closure |
| --- | --- |
| Old fixtures (`ok/FAIL`, `oK`) become errors | Updated in the same PR; CI ensures it |
| A mistyped variant name | An error (not a silent binding) |
| Nested exhaustiveness is error-prone | Property tests: generate random `choice` types, compare against brute-force enumeration |

---

**Reaffirmed 19 Dec 2026 (§22 item 8):** `choice` payloads are positional only as in the example above; named payloads are not a final form, and a need for field names uses a wrapper shape. The parser already accepts only positional payloads and rejects the named form with a wrapper-shape hint (point 8 implemented).

## 5. The `try` form [partial — awaiting acceptance]

Ringkas: try is restricted to a val initializer on a Result, with a shorthand requiring an identical error and a full form ending in Never; the implementation remains partial awaiting acceptance.

**Rules**

- `try` only as a `val` initializer: `val x = try <ekspresi bertipe Result>`.
- Shorthand (without `else`): the error type `E` must be **identical** to the calling function's error type.
- Full form `else err { ... }`: the block must end with type `Never` (`return`, defect, `break`, `continue`).
- `var x = try` remains rejected. Write `val t = try f()` then `var x = t`.
- One `try` opens exactly one `Result`. A chain of `Result`s is written as several `val ... = try`.

```cat proposal
fn load(p: Str) -> Result[Config, String] {
    val text = try read(p)                         // E = String, identik: shorthand sah
    val cfg  = try parse(text) else err {          // E berbeda: form penuh
        return Fail(err)
    }
    return Ok(cfg)
}
```

**Implementation status (2026-10-11):** §5 remains partial while awaiting the relevant acceptance gate. An early repro found that `try` did not consume an owned `Result` (reuse led to UAF/double-free) and the shorthand wrongly compared imported nominal generic types through aliases. Ownership move and `Ok`/`Fail` payload transfer are now applied. Nominal metadata on the export catalog and imported bindings both use normalized source paths; regressions accept an alias for the same type, reject a generic mismatch, and distinguish two modules with the same basename. A clean build, the full disposable suite, native ASan/LSan, and a fresh independent review of the latest snapshot all pass/are READY. The status remains partial until the acceptance gate is recorded; do not mark §5 finished early.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| Owned `Result` values on the `try` success/failure paths | Implementation and source-reuse, MIR/drop, and native ASan/LSan tests pass; independent review READY, acceptance still awaited |
| Nominal error-type identity through an import alias | A same-type alias is accepted; a generic mismatch and same-named types from different files remain rejected; independent review READY, acceptance still awaited |
| No automatic error conversion | There is no silent conversion (per Safe). The `Convert` contract is recorded in the deferred list |

---

## 6. Operators, precedence, associativity 🟦

Ringkas: A single table sets operator precedence and associativity in four staged groups, with overflow panicking in all modes including release (decision of 19 Dec 2026, §22).

**Normative table** (high to low)

| Level | Operator | Associativity |
| --- | --- | --- |
| 1 | postfix: `.`, `()`, `[]`, `!` | left |
| 2 | unary: `-`, `not`, `~`, `ref` | right |
| 3 | `as` | left |
| 4 | `*` `/` `%` | left |
| 5 | `+` `-` | left |
| 6 | `<<` `>>` | left |
| 7 | `&` | left |
| 8 | `^` | left |
| 9 | `\|` | left |
| 10 | `<` `<=` `>` `>=` `==` `!=` `is` `in` | **non-associative** |
| 11 | `and` | left |
| 12 | `or` | left |
| 13 | `..` `..=` | non-associative |
| 14 | `=` `+=` `-=` `*=` `/=` `%=` etc. | right (statement) |

**Decisions inside the table**

- Bitwise sits **above** comparison (like Rust), so `a & b == c` is not misread as in C.
- Comparison is non-associative: `a < b < c` is a compile error.
- `and`/`or` short-circuit (the right operand is not evaluated if the result is already certain).
- `is` only tests a `choice` variant and produces a `Bool` (ratified final design decision, 19 Dec 2026, replacing the earlier `ref` identity meaning); binding a payload uses `pick`.
- A shift (`<<`/`>>`) by a negative bit count or one equal to/exceeding the type width is a runtime defect in all modes; `>>` on a signed number is an arithmetic shift, on an unsigned number a logical shift.
- Compound assignment evaluates the left side **once**: `a[f()] += 1` calls `f` one time.

**Division by zero — decision of 18 October 2026 (maintainer authorization)**

For built-in signed and unsigned integers, `/` and `%` with a zero divisor produce a **deterministic, unrecoverable runtime defect**, in both debug and release. The same rule applies to `/=` and `%=`. A zero literal divisor, a constant-expression result, or a dynamic value receives no special compile-rejection policy: if the expression is valid under the existing context rules and is actually evaluated, execution stops the process before the invalid division/remainder operation. An expression in an unevaluated branch or short-circuit operand raises no defect. The literal-only rule on `static` initializers and other context restrictions are not relaxed.

The defect writes a division-by-zero diagnostic to stderr and stops the process with a nonzero status; it produces no value, does not continue execution, and promises no unwind or destructor cleanup. The exit number/signal is not a cross-platform contract. Lowering must not hand invalid operands to LLVM, including in an operation that ultimately does not run. This policy preserves Safe (no undefined behavior) and Simple (one rule for constant/dynamic and both profiles), without changing syntax.

Floating-point operations still follow IEEE-754; this integer defect rule is not applied to floats. Signed overflow `MIN / -1` and `MIN % -1` still follow §19: a debug defect, release quotient MIN and remainder 0. This is not a change to the already-ratified overflow rule.

**Acceptance boundary:** this decision aligns with the implementation direction of PR #23, but that PR is still open and is not yet acceptance evidence on `main`; the ledger records division by zero as a decision, not compiler acceptance. The debug target profile and overflow compliance must still be tested separately.

**Staged**

| Group | Contents |
| --- | --- |
| A | `+ - * / %`, unary `-`, `not`, comparison, `and`, `or` |
| B | compound assignment |
| C | bitwise (`& \| ^ ~ << >>`), integer types only |
| D | `as`, `is`, `in`, ranges |

**How the compiler works:** a Pratt parser (an operator parser that takes priority from a binding-power table), built directly from the table above. LLVM, **debug mode**: `Int*` uses `llvm.sadd.with.overflow` (and its counterparts), then branches to a defect, per §19. **Release mode**: an ordinary wrapping `add`, without a check and without a branch. `UInt*` always wraps (§23).

**Risk → closure**

| Risk | Closure |
| --- | --- |
| Large work | 4 groups; each group has table tests (input, expected AST tree) |
| Debug behavior differs from release on overflow | A written rule in the PRD: debug = defect (catching bugs during tests), release = defined wrapping that does not corrupt memory. For sensitive code there are `checked_*`, `wrapping_*`, `saturating_*`; a lint for `Int*` arithmetic on values from external input |

---

**Partly superseded 19 Dec 2026 (§22 items 9 and 13):** `is` only tests a `choice` variant (not comparing `ref` addresses), and ordinary operator overflow panics in all modes including release. The debug-defect/release-wrapping statements, "`UInt*` always wraps", and "`MIN / -1` wraps in release" in this section are the old policy; bounds checks and overflow checks are retained in release. The `checked_*`/`wrapping_*`/`saturating_*` family is its explicit choice.

## 7. Ranges and `scan item, i` 🟦

Ringkas: Exclusive or inclusive ranges are used uniformly for iteration, in, and slicing; scan can bind a USize index starting at zero with a safe lexer and inclusive bounds.

**Rules**

- `a..b` is exclusive at the end; `a..=b` is inclusive. Both have type `Range[T]`, `T` an integer or `Char`.
- One type is used for iteration, `in`, and slicing.
- `scan item, i over xs`: `i` has type `USize`, starting at 0, valid for any iterable.

```cat proposal
scan n over 0..5 { println(n) }               // 0 1 2 3 4
scan n over 0..=255_UInt8 { ... }             // berhenti benar, tanpa overflow
scan item, i over names { println(f"{i}: {item}") }
if x in 10..20 { ... }
```

**How the compiler works**

- Lexer: a dot after a digit counts as part of a number **only if followed by a digit**. So `0..10` lexes as `0`, `..`, `10`. The `..=` token is added.
- Inclusive iteration: check the bound before incrementing the counter, so `0..=255_UInt8` finishes.
- LLVM: a loop with a `phi` for the counter.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| `0..10` conflicts with a float literal | The lexer rule above + tests: `1.5`, `1..5`, `1.`, `x.0.1` |
| Overflow on an inclusive range | A "check first, increment afterwards" algorithm + type-boundary tests |

---

## 8. Tuples 🟦

Ringkas: Tuples support a type, literal, projection, destructuring, and pick patterns; plain nested bindings are already supported, but owned/view/generic, partial move, and assignment are not yet.

**Rules**

- Type `(T, U)`, literal `(a, b)`, one-element tuple `(a,)`, `()` = `Unit`.
- Access `t.0`, `t.1`.
- Destructuring `val (a, b) = t` and tuple patterns in `pick`, using `_` from section 4. A nested binding pattern such as `val ((a, b), c) = t` for a plain, concrete, non-view/non-owned tuple **[sudah]**. Nested destructuring over owned/view/generic fields, partial moves, and assignment remain unsupported.
- Destructuring **consumes** the tuple (full ownership). A `_` element is freed in that same statement.

```cat proposal
fn min_max(xs: Span[Int32]) -> (Int32, Int32) { ... }
val (lo, hi) = min_max(data)
val pair = (10, "hello")
println(pair.1)
```

**How the compiler works**

- Parser: `(` expr followed by a comma forms a tuple; without a comma it stays grouping.
- Lexer: after `.`, accept an integer as a projection; `x.0.1` splits into two projections, not the float `0.1`.
- LLVM: an anonymous struct `{ i32, ptr }`.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| The freeing order of `_` elements is surprising | One written rule + memory tests |
| Tuples are tempting as a shape replacement | Lint: a tuple with more than 3 elements is suggested to become a shape |

---

**Updated 19 Dec 2026 (§22 item 12):** `Unit`/`()` is a value that may be stored, not only a return type; a function without a return type returns `Unit`. Stored `Unit` is accepted and native in all containers (binding/parameter/field/payload/tuple/generic, `Vec`/`Array`/`Span`/`Set`/`Map`/`Queue` elements, `Arena`/`Pool` payloads) with built-in `Hash`+`Equal` (ratified design decision 24 Dec 2026, final part of this document); the one-byte dummy slot is an internal representation, not a language layout.

## 9. Lifetime: an accurate claim and dataflow ✅

Ringkas: Borrow checking is formulated with dataflow and liveness plus elision for common cases; named ref mut is rejected in v1 and the Safe criterion uses a negative test suite.

**Proposed PRD formulation** (replacing "full inference"):

> C@ does not use Rust-style `'a` lifetime annotations. The compiler checks borrows with **dataflow analysis**: a borrow lives until its last use in the control flow, not until the end of the block. Common cases are inferred automatically, and a scope name `[s]` is only requested when the relationship is ambiguous.

**How it works:** per function, the compiler builds a control-flow graph (CFG), computes the *liveness* of each `ref` (backward analysis: will its value still be used), then marks a borrow active from its creation until its last use. A conflict = a mutable borrow overlapping another borrow, or the owner being moved/changed while a borrow is still live.

**Elision rules (common cases without `[s]`)**

```cat proposal
fn first(xs: ref Span[Int32]) -> ref Int32 { ... }       // satu parameter ref: hasil terikat ke xs

fn pick_longer[s](a: ref[s] Str, b: ref[s] Str) -> ref[s] Str { ... }   // dua parameter ref: wajib nama
```

- `ref mut[s]` is **rejected in v1** with a message explaining why. It is registered in the deferred list with a condition: proof of mutable-borrow exclusivity.
- This does not block self-hosting: a parser and mutable state are enough held as owned values, while immutable `ref[s]` already supports views over a source.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| Dataflow is larger than per-block checking | Delivery order: the per-block version first (stricter, never letting unsafe code through), then dataflow relaxes it; relaxing does not break old code |
| The "Safe" claim is read as a mathematical proof | The formulation is replaced with a **negative test suite**: use-after-move, dangling ref, mutable aliasing, read before init, out-of-bounds index. The v1 Safe criterion = that whole suite is rejected |
| The elision rules do not exactly match sema | Match them against `sema.cpp:1960–1979` before the PRD is written; a difference becomes a bug closed by tests |

---

**Reaffirmed 19 Dec 2026 (§22 item 5):** the borrow-checker specification is dataflow as formulated here; today's lexical checker is only a scaffold that rejects more, and replacing it with dataflow does not break code that passes lexically.

## 10. Default initialization 🟦

Ringkas: var may be declared without a value but must be filled before being read; this rule is accepted on the tested slice, not a v1-gate or production-grade quality claim.

**Rule:** `var x: T` may have no value, but being read before being filled = an error (already done by the compiler). The "automatic zero" claim is removed from §24.

**Syntax status:** the initialization rule in the two doc-tests below is recorded as its own slice in the [G2 ledger](../FEATURE-STATUS.md); it is not acceptance of the whole dataflow analysis or of the v1 gate.

```cat
fn main() -> Int32 {
    var count: Int32            // sah, belum berisi
    count = 0                   // sekarang boleh dibaca
    return count
}
```

```cat error: Use of uninitialized value
fn main() -> Int32 {
    var count: Int32
    return count
}
```

An explicit default value through the `Default` contract with `Tipe.default()` is recorded as a deferred item.

**Risk → closure:** almost zero. *Definite initialization* analysis (ensuring every path fills before reading) already exists and is tested.

---

**Updated 19 Dec 2026 (§22 item 3):** `Default` is no longer a formless deferred item — it is an ordinary stdlib contract with `Tipe.default()` and can be derived through `@derive(Show, Default)`. Not yet implemented.

## 11. Numeric literals and `Char` 🟦

Ringkas: The lexer supports digit separators, radices, numeric suffixes, Unicode Char, escapes, and Float128, with a suffix-versus-separator distinction and range checking.

**Lexer rules**

| Form | Rule |
| --- | --- |
| Decimal | `1_000_000`: `_` between digits is a separator |
| Radix | `0xFF`, `0b1010`, `0o755` |
| Type suffix | `32767_Int16`, `1.25_Float32`. A numeric suffix is recognized when the whole text after `_` matches, ASCII case-insensitively, a built-in numeric scalar name (`Char`, an `Int*`/`UInt*` type, `USize`, a `Float*` type, or the alias `Int`/`UInt`/`Float`); the result type stays canonical. Otherwise `_` remains a separator, and a tail that is not a valid digit/separator produces a literal error |
| `Char` | One Unicode scalar value (U+0000–U+10FFFF without surrogates), 32-bit typed; the lexer decodes UTF-8 |
| Escapes | `\n \t \r \\ \' \" \0 \u{1F600}` |
| `Float128` | The literal is parsed with `llvm::APFloat`, LLVM type `fp128` |

**Float-literal compiler status:** direct target conversion for `Float32`/`Float64`, validation before lowering, and local and `static` materialization **[sudah]** on the tested slice. The shared conversion accepts finite values including subnormals and zero with an exponent; overflow and a nonzero value rounding to zero are rejected. A literal without context still defaults to `Float64` after inference, not before the operator context is checked. This adds no implicit conversion between float widths or new cross-branch inference. `Float128` remains a v0.4 decision that is **not yet implemented**, not support inferable from the type name/layout. See the [slice evidence and limits](../../changelog/2026-10-18-target-direct-float-literals.md); the v0.4 milestone is not finished.

```cat proposal
val big   = 1_000_000
val mask  = 0xFF_UInt8        // suffix: "UInt8" adalah nama tipe
val n     = 0xAB_CD           // pemisah: "CD" bukan nama tipe
val heart = '\u{2764}'
```

**Risk → closure**

| Risk | Closure |
| --- | --- |
| `_` separator vs suffix clash, especially in hex (`F`, `D` are hex digits) | Match the whole suffix against the closed list ASCII case-insensitively; otherwise digit/separator validation still follows the radix. Table tests: `0xFF_fLoAt32` (suffix), `0xFF_F` and `0xAB_cD` (hex separator), `1_iNt8`, `1_0`, and an unknown tail that remains an error |
| A literal outside the type range | A compile error: "32768 di luar rentang Int16" |

---

## 12. Strings, interpolation, and doc comments 🟦

Ringkas: Str is a borrowed view and String is owned move-only with explicit conversion, strict borrow and collection-payload limits; f-strings are decided without a format mini-language and the builder is deferred (§22).

**Rules**

- **Implementation status:** the borrowed `Str`/owned `String` foundation below — [sudah]. F-strings/interpolation and the string builder remain deferred.

- `Str`/`str` is a **borrowed UTF-8 view** type alias `{ptr, len}` (conceptually equivalent to Rust `&str`), not an owned string. `String`/`string` is an **owned, immutable, move-only** type alias `{ptr, len, cap}`; on a 64-bit target its size is 24 bytes with alignment 8.
- A string literal has type `Str` and points to read-only static storage. A literal does not allocate heap and is not copied; there is no implicit conversion from `Str` to `String`.
- `str.to_string()` makes an explicit copy of the UTF-8 bytes into owned storage — the only `Str`-to-`String` spelling. `value.as_str()` produces a view whose life is bound automatically to the owner; `value.clone()` is an explicit owned copy. `String.from` is not a `Str` path: it is extended to non-`Str` sources only (ratified design decision 23 Dec 2026) and is staged by name until the first non-`Str` source is ratified.
- **Conversion pair (ratified design decision, 23 Dec 2026):** `Str` is borrowed/ref text and `String` is owned text. `as_str()` borrows without allocation — on a `String` it produces a view of its owner, on a `Str` an identity borrow bound to the same source (`"".as_str()` is valid); `to_string()` on a `Str` copies the viewed bytes into an owned `String` with allocation (`"".to_string()` is valid), independent of its source and dropped exactly once. `String` has no `to_string()` of its own: its owned copy is `clone()`, or borrow first through `value.as_str().to_string()`. `String.from` is extended to non-`Str` sources only (ratified design decision 23 Dec 2026, resolving the overlap conflict with `to_string()`): `String.from(view)` for a `Str` including a literal is rejected by name as `CAT0113` with a `view.to_string()` tutor. No non-`Str` source is ratified yet — `Char`, bytes/`UInt8`, and `Span[UInt8]` each need their own semantics (UTF-8 validation and failure form), and a `String` copy already has `clone()` — so today `String.from` is staged by name for every source and accepts nothing silently; the first ratified non-`Str` source activates it without changing the `Str` spelling.
- Move, owned parameters, and returning a `String` transfer ownership; every owned allocation is freed exactly once. `Str` has no destructor and never frees storage. OOM on a `String` allocation stops the process deterministically.
- The borrow checker infers the view-owner relationship without lifetime annotations in the source; a view that could escape a local owner or be used after the owner is moved/changed is rejected at compile time. A view from a temporary owner may be used directly until the end of the full expression, but may not be stored, returned, or passed through an `if` value join; store the owner `String` in a binding first. A field on a normal shape may not store a `Str`; use `String` for text that must be owned.
- A borrowed `Str` payload is rejected in `Vec`/`Set`/`Map`/`Queue` (borrowed elements are not stored). An owned `String` payload is accepted: `Vec[String]` is lowered natively with element-drop glue (21 Dec 2026); `Set`/`Map`/`Queue` storage was accepted natively at the integration gate of the ratified design decision of 24 Dec 2026 (final part of this document). Choices and shapes with an owned `String` payload/field are supported when recursive drop is available; `Maybe[ref Str]` is a limited carrier for an optional view result.
- The static string path adds no allocation, copy, or runtime dispatch; only explicit owned conversion allocates. Ownership errors must include the source location, a clear reason, an action hint, and colors following the terminal policy; `NO_COLOR` and the Windows no-ANSI policy remain respected.
- String escapes are the same as Char. There is no raw string in v1.
- F-strings/interpolation and the string builder are **deferred**: the lexer/parser, builder API, and text-conversion contract are not yet part of this foundation.
- `///` is stored as documentation data and attached to the next declaration. On a non-`share` item the result is a warning. `claw doc` builds documentation from `share` items.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| Nested `{}` and quotes inside interpolation | A modal lexer (string mode ↔ expression mode) + tests: `f"{f"{x}"}"`, `f"{{x}}"` |
| `///` without a declaration | A warning, not an error |

---

**Partly superseded 19 Dec 2026 (§22 items 11 and 12):** the f-string form is decided as `f"...{expr}..."` with `{{`/`}}` for literal braces, expressions must have the `Show` contract, and there is no `{x:spec}` format mini-language (an explicit revision of the earlier chat summary); the f-string deferral above is no longer a form decision. `String` cannot be indexed by a number. The string builder remains outside this decision. The f-string frontend slice is implemented; native lowering of built-in Show interpolation is implemented in the default backend, user/derive Show interpolation is rejected by name at admission.

## 13. Generic contracts, `with`, and `implements` location 🟦

Ringkas: Generics use with for contracts, while the orphan rule restricts implements location to the shape or contract module and rejects duplicate type-contract pairs.

**Rules**

- Keep the word `with` (matching the language style and the PRD), without switching to `:`.

```cat proposal
fn largest[T with Comparable](a: T, b: T) -> T { ... }
fn show_all[K, V](m: ref Map[K, V]) with K: Hash, K: Equal, V: Show { ... }
implements Vector2 with Add[Vector2] { ... }
```

- Type parameter := `Nama (with Kontrak (and Kontrak)*)?`. The bound is clear because `with` is a keyword.
- **Location rule (orphan rule):**
  - `implements Shape { ... }` (methods) must be in the shape's module.
  - `implements Shape with Kontrak { ... }` must be in the shape's module **or** the contract's module.
  - In a third module = an error. Two `implements` for the same (Type, Contract) pair anywhere in the program = an error.

**How the compiler works:** `parseTypeParameterList` accepts `with`; `parseImplementsDeclaration` accepts a full type (including generic arguments) after `with`. Sema checks the orphan rule using the module graph from the modularity decision.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| The orphan rule is too strict | That is its purpose: preventing implementation conflicts across different libraries. The two cases (shape module, contract module) cover almost every real need |
| Complex generic type substitution | Built in stages in v0.5; starting from one contract per parameter, then `and` |

---

**Partly superseded 19 Dec 2026 (§22 items 1 and 2):** generic constraints are written as a `with` clause after the parameter list (`fn print_all[T](items: Span[T]) with T: Show`), not inside the brackets (`[T with Comparable]`); `implements` may be generic with constraints, an overlapping (type, contract) pair is rejected at definition, and there is no specialization. The orphan rule above still applies; importing a `share contract` does not make the importing module the contract module. The `show_all` example above was updated 24 Dec 2026: the old example contract was replaced with the built-in `Hash` + `Equal` contract pair from that day's ratified design decision (final part of this document), written in the current `with`-clause form.

## 14. `slice` 🟦

Ringkas: A Str byte-range view through range indexing with bounds and UTF-8 checks, get provides Maybe; a collection Span is made with span(a, b)/try_span(a, b) (§22).

**Rules**

- One public form: indexing with a range.

```cat proposal
val part  = text[2..5]            // Str view (pinjaman dari text)
val chunk = data[1..=3]           // Span[Int32]
val safe  = text.get(2..5)        // Maybe[ref Str], tidak defect
```

- Left end `a`, right end `b`, must satisfy `a <= b <= length`; violating it = a defect, except through `get`, which returns `Maybe`.
- The `Str` index unit = bytes, and both ends must fall on a UTF-8 character boundary; otherwise, a defect.
- The result is always a **borrowed `Str` view** bound automatically to its source owner. For an owned copy: `part.to_string()`; there is no `Str.from` or `.to_owned()` conversion. Since the ratified design decision of 23 Dec 2026 (§12) the identity borrow is spelled `part.as_str()`, and `String.from(part)` is rejected with a `part.to_string()` tutor because `String.from` is only for non-`Str` sources (staged until that source is ratified).

**How the compiler works:** LLVM computes `ptr = base + a` and `len = b - a` after the bounds check (GEP + `sub`), then forms the view struct. A collection sub-view is `span(a, b)`/`try_span(a, b)` from the owner (§22 item 4), not a method on the view itself.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| A defect on slicing is dangerous for user input | `get(...)` returns `Maybe`, so a safe path is available |
| UTF-8 character boundaries | Check `(byte & 0xC0) != 0x80` at both ends; tests with multibyte strings |

---

**Partly superseded 19 Dec 2026 (§22 item 4):** a Span over a collection is made with `x.span(a, b)` (panicking out of range) or `x.try_span(a, b)` (`Maybe[Span[T]]`), with bounds checks in all modes and dataflow borrowing; range indexing to produce a `Span` (`data[1..=3]`) is no longer its public form. The `Str` byte-range view and `get(range)` above still apply and are already implemented on the tested slice.

## 15. `foreign c`, annotations, and `rewrite` 🟦

Ringkas: foreign c and built-in annotations become part of v1 with foreign only in raw and a safe wrapper; rewrite needs macro expansion and is deferred to v1.x.

**`foreign c`:** becomes the official form for declaring C functions. The parse result is filled into a raw-only *external contract* structure, the only foreign-signature path; `claw.toml` does not declare signatures.

```cat proposal
foreign c {
    fn strlen(s: raw CStr) -> USize
}

fn length(s: ref Str) -> Result[USize, CStrError] {
    val c = try s.as_c_str()
    raw { return Ok(strlen(c)) }
}
```

- A `foreign` call is only valid inside `raw { }` (per §10) and must be wrapped by a safe function.
- The ratified design decision of 26 Dec 2026 exactly: "as_c_str pinjaman raw/foreign saja, interior NUL Result, return CStr ditolak, link libraries di claw.toml." API form: `Str.as_c_str()`/`String.as_c_str()` -> `Result[raw CStr, CStrError]`, must-use, discriminated by `pick`/`try`; `CStrError` = `InteriorNul` (a NUL inside the text) or `NotTerminated` (a `Str` view whose following byte is not NUL). The `Ok` payload is a borrow without allocation/copy to the source bytes, valid only as a foreign `raw CStr` parameter argument inside `raw { }` while the owner is not mutated/moved/dropped; it is not stored in a container/field/static, not returned, not captured by a closure, not annotated. The interior-NUL scan is honestly O(n). A `raw CStr` return, callbacks, and variadics remain rejected by name as `CAT0115` with a tutor.
- `claw.toml` only stores configuration and link options, not signatures. The pinned linking form: `[link] libraries = ["m"]` (plain library names validated against injection, duplicates removed deterministically by first occurrence; search paths are not yet decided and are rejected by name as staged). A signature-shaped entry in the toml = a generic unknown-config-key error tutoring `foreign c` in code (deleted outright 24 Dec 2026).

**Annotations:** the `@` token is added to the lexer. For v1, **only compiler built-in annotations**: `@constructor`, `@test`, `@deprecated`. An annotation must start with `@` and an annotation unknown to the compiler is an error, not ignored (ratified final design decision, 19 Dec 2026).

```cat proposal
@constructor                // compiler menulis new(x, y) di modul ini
shape Point {
    share x: Int32
    share y: Int32
}
```

`@constructor` is generated in the same module, so the "literal only in the defining module" rule is not relaxed. This meets the v1 requirement to remove `new` boilerplate.

**`rewrite` (a macro with postfix `!`):** needs an expansion phase, name hygiene, and AST introspection. The work is as large as a feature of its own. ✅ Decided: enters **v1.x**, not v1.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| `foreign c` opens a Safe hole | The "only in `raw` + safe wrapper" rule + negative tests for calls outside `raw` |
| Built-in annotations grow wildly | The built-in annotation list is closed in the PRD; adding one needs a PRD change |

---

**Reaffirmed and updated 19 Dec 2026 (§22 items 6 and 7):** foreign signatures only in `foreign c { ... }` code; `claw.toml` only linking (besides project configuration §17), and signature entries in `claw.toml` were deleted outright in the execution slice of 24 Dec 2026. Annotations must start with `@`, an unknown annotation is an error, and `@derive(Show, Default)` joins the built-in annotations above. Annotations are already implemented; `foreign c` now parses and is tracked by the frontend (signatures enter the raw-only external contract, calls only in `raw { }`, signature types limited to proven scalars; `raw CStr` was then rejected by name in the frontend). **Update 21 Dec 2026:** the scalar `foreign c` slice (Int32/Int64/UInt32/UInt64/USize/Float32/Float64 parameters, scalar/Unit return, calls only in `raw { }`) is lowered natively and linked to the default libc; the `claw.toml` linking key was not yet pinned then. **Update 26 Dec 2026 (ratified design decision):** a `raw CStr` parameter from `as_c_str()` -> `Result[raw CStr, CStrError]` is native, confined to raw/foreign (interior NUL `Fail(InteriorNul)`, an unterminated view `Fail(NotTerminated)`, without allocation/copy), `raw CStr` return/callbacks/variadics remain `CAT0115`, and `[link] libraries = [...]` links non-libc libraries including libm. **Update 24 Dec 2026 (breaking, ratified design decision):** signature entries in `claw.toml` are deleted outright — `claw.toml` is only project/dependency configuration and linking; a signature-shaped entry is a generic unknown-config-key error tutoring `foreign c` in code, with no special named rejection of the old form.


**Update 1 Jan 2027 (compatibility decision, ratified):** a project
targets a language **edition** in `claw.toml` (`edition = "0.3"`
targets language version 0.3.x; `edition = "0.4"` targets 0.4.x and
is current; while Cat is 0.x editions are named by the language
version they target and annual edition names start at 1.0; an absent
edition defaults to the current edition so older projects keep working, an unknown edition is an error naming
the known editions, and a standalone `.cat` file targets the current
edition). The manifest `version` is the package's own Semantic
Version, not the language target. Breaking changes land only in a
major release — while Cat is 0.x the minor number is the breaking
number — an API is deprecated for exactly one release before
removal, and there is **no ABI promise** across releases. The closed
annotation list gains `@since(version = "0.4.0", edition = "0.4",
description = "...")` and the dated form
`@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement =
"...", description = "...")` (the bare `@deprecated` stays valid):
closed named string-literal fields, each at most once, exact
`MAJOR.MINOR.PATCH` versions, a known edition that must agree with
the version, and `removed_in` exactly the next breaking release
after `since` when both are present. Both may annotate a `fn`, a
method, a `shape`, a `choice`, a `contract`, or a `static`. Using an
API whose `@since` is newer than the using package's edition targets
is `error[CAT0120]` tutoring raising the edition; using a deprecated
API is `warning[CAT0118]` naming the replacement and removal version
when declared, and that warning stays a warning in every profile
including `--release`; using an API at or after its `removed_in` for
the edition is `error[CAT0121]`. The metadata travels through
`share` exports and re-exports, and `claw doc` renders the
since/deprecated lines. The user-facing contract is
[`docs/language/compatibility.md`](../../language/compatibility.md);
the accepted slice is `G2-COMPAT-EDITION`.

## 16. Synchronizing the two PRDs 🟦

Ringkas: The long PRD is the authoritative source and the summary document is generated automatically from Ringkas lines in UTF-8 encoding; the canonical main example and the Arena audit still follow this section's provisions.

- **One authoritative PRD** (the long one, sections 1–38). The summary document is no longer hand-written, but generated automatically from the `Ringkas:` lines written in each section of the long PRD.
- Encoding normalization to UTF-8 in the summary document (the character corruption the proposal mentioned).
- Choose one canonical `main` example: `fn main() -> Int32` with `return 0`; the `fn main() {}` form is marked "varian sah".
- Arena: the PRD marks \[sudah\], but the proposal does not audit it. Put it into the next audit (and fix the example using `Node(data: ..., next: ...)`).

**Risk → closure:** an automatic summary cannot fall behind, because it is made from the same source.

---

## 17. Modularity ✅

Ringkas: One file is a module and a folder a namespace; share governs visibility, imports have deterministic namespace, direct, and super forms, while cycles and private-type leaks are rejected.

- One file = one module; a folder = a namespace; there is no `modules.cat` and no `pub` keyword.
- `share` is the only visibility rule (`share fn`, `share shape`, `share choice`, `share contract`). Without `share`, an item is only visible in that file; a `share contract` is exported-imported as the contract itself (ratified design decision 22 Dec 2026), and its manual implementation crosses together with its `share shape`/`share contract`.
- `import src.math` brings a namespace (`math.add(1, 2)`); `import src.math.{ add }` brings items directly; two modules with the same ending need an alias.
- `import super.{ ... }` is used for files in the same folder (only one level); other folders always `import src....`. The rule is deterministic, so it is not two ways to do one thing. ✅ Retained so import writing stays short.
- An import cycle = an error. A private type must not leak through a `share` signature.
- LLVM: symbols `path.modul.nama`; `share` → `external`, private → `internal`; merge all LLVM modules before optimization for v1.
- `work` is the workspace name: `import work.modul.nama`, `import work.modul.{ nama, Shape }`, `import work.modul.Shape`; every `share` item is available under `work`. Importing a shape/choice (enum)/contract must start with a capital.
- Workspace: one folder, `main.cat` at the root as the entry point holding the special `fn main()`; `fn main` must not be in another file, `main.cat` must not be in a subfolder (an error), declared `entry = "main.cat"` in `claw.toml`. A library package declares `entry = "lib.cat"`; root `lib.cat` is its public API gate — only its `share` declarations and `share import` re-exports are consumer-visible, internal submodules are not importable directly (ratified 31 Dec 2026). `claw.toml` is the one manifest (configuration, edition, project name, license, packages used); there is no `paw.toml`. Paw is the separate package manager tool that edits `claw.toml` and writes `paw.lock` (ratified 31 Dec 2026). Dependencies have exactly one source: `name = { path = "../name" }` (local library package, implemented i71), a registry version (Paw registry, staged), or a git tag/rev (Paw fetch, implemented i73); one name has one version in a graph; no build scripts and no prebuilt binaries in packages. Installed layout (ratified 31 Dec 2026): `~/.claw/` holds everything claw (shim, versioned toolchains with the stdlib inside the toolchain folder, config, compiler cache), `~/.paw/` everything Paw (binary, config, immutable checksum-named package cache, audit); `claw build` is offline and only reads the lockfile + Paw cache. Foundation implemented (i72): stdlib resolution is `CLAW_STDLIB_DIR` (exclusive override) > beside the executable (portable tarball and installed `toolchains/<version>-<triple>/bin/claw` -> `../stdlib`) > the selected toolchain under `CLAW_HOME` (default `~/.claw`; `CLAW_TOOLCHAIN`, else `default-toolchain` in `config.toml`, else the only installed toolchain; several unselected resolve to none); a version-only dependency is never an opaque binding -- it resolves through `paw.lock` (format version 1: sorted `[[package]]` entries with exact version, `registry` or `git+<url>#<40-hex revision>` source, SHA-256, locked dependencies, closed graph) to the immutable cache folder `$PAW_HOME/cache/packages/<name>-<version>-<sha256>/` (default `~/.paw`), whose `lib.cat` gate loads like a path dependency, and a missing/invalid/stale lock or missing cache package is a named diagnostic tutoring `paw fetch`. Declared version dependencies are validated even when unimported; `paw.lock` enters the build fingerprint; claw creates nothing under either home (lazy folders). `paw fetch` (i73, separate `paw` binary) fetches git dependencies pinned by tag or full revision (a branch is rejected by name) plus their transitive git dependencies, walking path dependencies read-only so their git dependencies lock too; it verifies each fetched tree is the named library package, rejects symlinks, prebuilt binaries and submodules, computes the canonical tree SHA-256 (byte-sorted relative paths, each framed path NUL size NUL contents NUL), installs read-only into the checksum-named cache atomically and idempotently (a tampered cache or a moved tag under a locked version is a named checksum conflict, never a silent rewrite), and writes the deterministic paw.lock; a registry version dependency is rejected by name until the registry exists. The Windows installer/shim form, registry, `paw add`/`update` and audit remain staged. First-stage installer implemented (i73, GNU/Linux x86_64): `install_claw.py` installs a build/tarball/folder into `toolchains/<version>-<triple>/` with a manifest of file hashes, a `bin/claw` shim script (no symlinks), and `default-toolchain` selection; identical reinstall is a no-op, same version with different content is refused, uninstall removes only installer-owned files, and no decoration folders are created. Cache identity is validated for the whole locked graph (imported or not); a cache package may not path-depend or link outside the cache, and a cyclic lock is invalid. The standard library is the first official package (ratified 1 Jan 2027): `stdlib/` is a library package named `std` (`claw.toml`, `entry = "lib.cat"`) whose root `lib.cat` re-exports the public `std.*` modules, loaded through the same package/lib.cat/share-import path as an external library; a module file the gate does not re-export is internal and not importable from outside. The only differences are location (inside the toolchain folder under `~/.claw`, versioned with the compiler) and the reserved name `std`, which no dependency may take. Package identity is project.name, never the folder name (ratified 1 Jan 2027): two folders with the same basename at different paths are distinct packages exactly when their project.name values differ, and two packages with the same project.name at different roots in one declared graph (transitively, imported or not; root-name claims, one root under two names, self-dependencies and cycles included) are a tutored error naming both paths in claw and paw fetch alike. Module paths in one package are unique: a file and a folder holding module files claiming one module path (math.cat beside math/), a same-named internal module beside the lib.cat gate, a local std module loaded beside the bundled one, a non-identifier module segment (a.b.cat for a.b), and one file reached under two module paths through a link are each a tutored error naming both paths, never a silent overwrite or split identity. Source-form identity is exact (i74): a registry version declaration never matches a git lock pin with the same version, a malformed lock is never half-read by Paw or ignored by claw, fetched source is extracted as exact committed blobs, and graph identity (one name, one package) holds across path/git/root in every walk order. User guide: `docs/getting_started/PACKAGES.md`.
- `claw run`: with a `claw.toml` = a project (entry from claw.toml/main.cat); without a `claw.toml` = single-file, one file straight to a binary; other files/folders added without a `claw.toml` are rejected with `claw init` guidance because the entry point is unknown. `claw init` creates a minimal `claw.toml` + `main.cat`.
- Legacy syntax (`realm`, `hold`, `Rune`, `slot`, `give`, `look`, `edit`, `when`, `otherwise`) is deleted, not part of the language. Generic `of` is excepted by a ratified design decision (20 Dec 2026): it may still be used with its use adapted to the current design; the surface form of that adaptation is a still-open design decision, not pinned as rejected. `as`: an alias on import, a type cast when used with a type.

---

## 18. Milestone plan

Ringkas: Milestones v0.1–0.3 mature the language and lowering, 0.4 prepares the Cat stdlib/IO/Set-Map/foreign prerequisites, self-hosting starts at 0.5 (lexer/parser in Cat) and is fully self-hosted toward 1.0 through sema/ownership/backend (ratified design decision 23 Dec 2026 at the end of this document); `rewrite` remains v1.x, and the old table below is retained as an archive of the initial order.

| Version | Contents | Completion evidence |
| --- | --- | --- |
| v0.1 | Basic consistency: doc-tests, status labels, modularity, shape rules, default init, variant casing, one authoritative PRD | Every fence classified; `cat` passes, `cat error:` rejected, `cat proposal`/`text` reported skipped |
| v0.2 | Expressions: operator groups A–B, `if`/`pick` expressions, the `Never` type, the `try` rule | Precedence table tests + branch tests |
| v0.3 | Data: tuples, ranges, `scan item, i`, `[...]` literals + `Array[T, N]` (literal N), full patterns, slicing | Exhaustiveness property tests |
| v0.4 | Literals and text: radices, `Char`, escapes, f-strings, `///` | Lexer table tests |
| v0.5 | Advanced types: operator groups C–D, generic `with`, the orphan rule, operator-overloading contracts, `@constructor` | `new` boilerplate gone |
| v0.6 | FFI: `foreign c`, built-in annotations | FFI negative tests |
| v0.7 | A dataflow-based borrow checker (CFG + liveness) replaces the per-block version | The negative test suite is still rejected; valid programs formerly rejected now pass |
| v0.8 | Release optimization: wrapping overflow without checks, `noalias` for `ref mut`, bounds checks removed when proven safe | Core benchmarks; IR compared with equivalent C |
| v0.9 | Hardening: the Safe negative test suite, parser fuzzing, Fast benchmarks, an Arena audit | Every criterion below met |
| **v1.0** | Release gate | The checklist below |
| v1.x | `rewrite` (macro); **self-hosting starts** (the compiler written in C@) | The C@ compiler builds itself |

**v1 gate checklist** (a proposal; setting it is a design decision):

- **Safe:** the whole negative test suite is rejected; no use-after-free, dangling ref, or data race without `raw`/`foreign`.
- **Simple:** no two ways to do one thing; no boilerplate the compiler can generate; every PRD example passes the doc-tests.
- **Fast:** a time difference ≤ 10% from equivalent C (clang -O3) on core benchmarks; release without overflow checks, `noalias` on `ref mut`, index bounds checks removed when proven safe; no hidden runtime cost.
- Two self-hosting prerequisites the proposal does not discuss: the standard library for file I/O, string builder, `Vec`, and `Map` must be sufficient.

---

**Partly superseded 19 Dec 2026 (§22 items 11 and 13):** f-strings are no longer merely a v0.4 schedule item — their form is decided without a format mini-language; and the v0.8 row and the Fast gate's "release without overflow checks" are the old policy, because overflow checks are retained in all modes including release. The other milestone order in the table is not changed by this decision.

**Partly superseded 23 Dec 2026 (the self-hosting decision at the end of this document):** the v1.x "self-hosting starts" row and the standard-library prerequisite item as a v1 gate are replaced by the new staging — 0.1–0.3 language and lowering maturation, 0.4 Cat stdlib/IO/Set-Map/foreign prerequisites, 0.5 lexer/parser in Cat, continuing to sema/ownership/backend, fully self-hosted toward 1.0. `rewrite` remains v1.x. The old table and items are retained as-is as an archive; the applicable reference is the self-hosting decision section of 23 Dec 2026 at the end of this document.

## 19. Decisions from gaps outside the proposal

Ringkas: This section settles super imports and noalias for ref mut; its release overflow is superseded by §22 (panic in all modes) and the Arena audit is closed by §21/§22.

1. **`import super`** ✅ retained (section 17). Note: in other languages `super` means the parent folder; if it later confuses users, the name can be changed without changing the rule.
2. **Overflow in release** ✅ wraps without checks; debug = defect; `checked_*`/`wrapping_*`/`saturating_*` explicit. Index bounds checks remain (if removed, the Safe claim falls). `ref mut` is exclusive, so its pointer is marked `noalias` in LLVM.
3. **Arena** is already marked \[sudah\] in the PRD but outside the proposal audit's scope; its example still uses the deleted named-argument syntax. It enters the v0.9 audit.

---

**Partly superseded 19 Dec 2026 (§22 items 13 and 14):** release overflow no longer wraps without checks — ordinary operators panic in all modes, and the explicit choices are `checked_*`/`wrapping_*`/`saturating_*`. The Arena audit in item 3 is already closed by §21 and revised by §22 item 14 (`Pool[T, N]` parallel to `Arena[T]`).

## 20. Closing decisions ✅ (decided so nothing hangs)

Ringkas: The closing decisions settle the Maybe form, as-narrowing rules, contract names, the v1 Fast bound, closure behavior, and static constant casing.

1. **`Maybe`**: already used by the PRD itself (`Maybe[Id[Node]]` for an optional Arena link, `Some`, `None`), so it is final: `Maybe[T]` with variants `Some(T)` and `None`.
2. **`as` for narrowing**: integer → integer that does not fit = a defect in debug and truncated in release; float → integer uses saturation (out of range becomes the boundary value, NaN becomes 0; LLVM `llvm.fptosi.sat`); `UInt32` → `Char` only through `Char.from(n)`, which returns `Maybe`. The safe conversion for external values: `x.to[Int8]()` returns `Maybe`.
3. **Contract names**: text conversion for f-strings = `Show`; initial value = `Default`; threading = `Send` and `Sync`.
4. **Fast bound for the v1 gate**: a time difference ≤ 10% from equivalent C (compiled with clang -O3) on core benchmarks.
5. **Closures**: capture borrows by default (`ref`), `move` to take ownership; `return` inside a closure exits the closure.
6. **`static` constant writing**: lowercase, following the general letter rule.

### Canonical entrypoint example and valid variant (G6)

The canonical example below returns an `Int32` exit code with an explicit `return 0`. This fence is tested on its own by the doc-tests.

```cat
fn main() -> Int32 { return 0 }
```

**Valid variant — Unit:** an omitted return type means `Unit`. This example is in a separate fence and is also tested on its own; the Int32 example passing is not used as evidence for the Unit variant.

```cat
fn main() {}
```

This evidence is only `claw check` for the two signatures above, not a native exit-code matrix or all entrypoint rules. The [named migration examples](../GLOBAL-EXAMPLES.md) are a documentation companion, not compiler acceptance.

---

**Updated 19 Dec 2026 (§22 items 3, 10, and 13):** `Show`/`Default` are stdlib contracts that can be `@derive`d with field checking; `Send`/`Sync` are derived automatically and never written manually, the threading runtime after v1. Closures have the form `|x| x * 2` / `move |x| ...`, capture by borrow by default, and a closure escaping its captured variables must `move`. Integer narrowing through `as` that does not fit panics in all modes (not truncated in release); `x.to[T]()` remains the safe conversion returning `Maybe`, and float-to-integer saturation does not change.

## 21. Final Arena: `Arena[T]` and `Id[T]`

Ringkas: The final Arena is homogeneously typed `Arena[T]`; `alloc` (a `ref mut` receiver, aborting on OOM) returns a plain `Id[T]` handle, `try_alloc` returns `Maybe[Id[T]]`, and `get`/`get_mut` return direct `ref T`/`ref mut T` borrows — not `Maybe`. A stale `Id` or one belonging to another arena is a logic bug: debug checks generation+tag then panics, release only bounds-checks, never `None` and never memory-unsafe. Owned payloads are dropped in reverse order at `reset`/drop; the inline `Pool[T, N]` parallel to `Arena[T]` is decided in §22, mixed-type bump is rejected.

> **Update after this section (24–25 Dec 2026):** `Pool[T, N]` is decided parallel to Arena in §22 item 14 (not a v1.x reserve as in item 8 below), `Unit`/zero-size payloads and function types are natively valid (item 6 already aligned), and the Arena/Pool surface is accepted by the compiler natively exact in debug+release — the **[diputuskan]** status and the item-9 acceptance slices below are decision-date records, not the current state. The applicable contract: `spec/memory_model/arena.md` + STATUS.

This section closes the remaining Arena ambiguity (section 19 item 3, the v0.9 audit): today's experimental heap profile (an untyped `Arena`, `alloc` returning `ref T`, plain payloads only, see `docs/changelog/2026-12-14-arena-heap-plain.md`) is the first acceptance slice, not the final surface. The final surface below replaces it; because the heap profile is declared experimental with no API guarantee, this replacement may be breaking. This section's semantics have **[diputuskan]** status; compiler acceptance proceeds per slice (item 9) and the existing G2 label (`G2-ARENA-HEAP-PLAIN` [diterima compiler]) is not raised by this document. The detailed normative contract: [`spec/memory_model/arena.md`](../../../spec/memory_model/arena.md). Positive/negative fixtures: `compiler/claw_tests/semantic/fixtures/arena_final/`.

1. **Homogeneous and typed.** One arena stores one payload type: `Arena[T]`. `Arena` without a type parameter is not a final form and is rejected with a hint to write `Arena[T]`. Heterogeneity uses several arenas, or one arena over a payload `choice`. `Arena` and `Id` are reserved built-in names; users cannot declare a type with those names.
2. **`Id[T]` is a handle, not a reference.** `alloc`/`try_alloc` return `Id[T]`: a plain value freely copied, stored in a `shape`/`choice`/tuple field, in `Array[Id[T], N]`/`Vec[Id[T]]`/`Span[Id[T]]` (literal, index, `scan`, move, buffer drop following the collection contract), wrapped in `Maybe[Id[T]]`, and compared with `==`/`!=` (arena tag, generation, slot). This is what opens the self-referential and cyclic structures today's heap profile rejects: a payload may contain an `Id[T]`/`Maybe[Id[T]]` pointing to another payload in the same arena, including cycles. `Id[T]` is opaque: no literal, constructor, field, arithmetic, ordering (`<`), or printing; the only way to obtain one is `alloc`/`try_alloc`. `Id[T]` is not a borrow: it does not block `reset`, does not extend any life, and brings no lifetime parameter to the surface.
3. **Final API.** Exactly the following surface; no `arena[id]` indexing, no per-element `remove`, no `scan` iteration over the arena (iteration uses the user's own `Id[T]` collection).

   | Operation | Receiver | Result | Meaning |
   | --- | --- | --- | --- |
   | `Arena[T].new()` | — | `Arena[T]` | A growing heap arena; allocation failure is an abort |
   | `arena.alloc(value)` | `ref mut Arena[T]` | `Id[T]` | Move `value: T` in; a new handle; OOM abort |
   | `arena.try_alloc(value)` | `ref mut Arena[T]` | `Maybe[Id[T]]` | Like `alloc`, but allocation failure is `None`, not an abort |
   | `arena.get(id)` | `ref Arena[T]` | `ref T` | A direct read borrow over the `id` payload |
   | `arena.get_mut(id)` | `ref mut Arena[T]` | `ref mut T` | A direct exclusive borrow for mutation |
   | `arena.try_get(id)` | `ref Arena[T]` | `Result[ref T, ArenaError]` | Never panics; `Fail(ArenaError)` for a stale/other-arena/out-of-bounds id, generation+tag checked in all profiles |
   | `arena.try_get_mut(id)` | `ref mut Arena[T]` | `Result[ref mut T, ArenaError]` | Like `try_get`, an exclusive borrow |
   | `arena.reset()` | `ref mut Arena[T]` | statement | Drop every payload in reverse order, raise the generation, capacity retained |
   | `arena.len()` | `ref Arena[T]` | `USize` | The number of live payloads since the last `reset` |

   `ArenaError` is a built-in payload-less `choice` with exactly three cases — `StaleId`, `ForeignId`, `OutOfBounds` — and the only way to discriminate a `try_get`/`try_get_mut` failure cause is an ordinary `pick` (directly on the `ArenaError` value or a nested `Fail(StaleId)` pattern), which must be exhaustive; there is no special method/field/comparison (Simple: one way). Checks run tag → generation → bounds, so `OutOfBounds` is unreachable through the safe surface (a matching tag+generation means a live slot; after `reset` the cause is `StaleId`), but its case must still be named by an exhaustive `pick`.

   `alloc`/`try_alloc`/`get_mut`/`reset` use a `ref mut` receiver (not `ref` as in the heap profile): arena mutation is visible on the surface, without interior mutability, and the correct pattern is to release a `get`/`get_mut` result borrow before the next `alloc`, then take it again through the `Id`. `get`/`get_mut` return a direct borrow, not `Maybe[ref T]`/`Maybe[ref mut T]`; the only must-use `Maybe` on this surface is the `try_alloc` result, the same as other `Result`/`Maybe`s. On a `try_alloc` producing `None`, the already-moved `value` is dropped exactly once.
4. **An invalid `Id` is a logic bug, not `None`.** `get(id)`/`get_mut(id)` require `id` to have been issued by this receiving arena since its last `reset`. A stale `Id` (from before `reset`) or another arena's `Id` violates that precondition: **debug** checks the arena tag and generation, then **panics**; **release** removes the tag/generation check and leaves only a slot **bounds check** against the receiving arena's `len()` — an out-of-bounds slot panics, an in-bounds slot produces a valid borrow over the live payload now occupying that slot. That release result is logically wrong but never dangling, use-after-free, or undefined behavior, and never `None`. Arena tags are not reused while the process lives, so the debug check has no ABA. An `Id[T]` with the wrong `T` remains an ordinary compile error. Compile diagnostics and panic messages are in English, without lifetime terms.
5. **Borrows remain the existing rules.** The `ref T` from `get` and the `ref mut T` from `get_mut` are ordinary borrows over the arena: while a borrow lives, `alloc`/`try_alloc`/`reset`/`get_mut` over the same arena are rejected by the compiler with an English tutor diagnostic without lifetime terms (the `spec/ownership/` contract); read borrows may live together. A writable arena no longer waits for `ref mut[s]`: exclusivity comes from the `ref mut Arena[T]` receiver on `get_mut`, and the stored handle is an `Id`, not a reference.
6. **Owned payloads, without borrows.** `T` may be any owned type containing no borrow: scalars, `shape`/`choice`/tuple/`Array`, `String`, `Anchor`, collections, another `Id[...]` (including `Id[T]` itself), and a nested `Arena[...]`. `ref`/`ref mut`/`Span`/`Str` as a payload are rejected; `Unit`/other zero-size types are valid (an internal one-byte dummy slot, decision of 24–25 Dec 2026) and a function-type `fn(...)` payload is valid for an owned/non-capturing closure (a borrow capture remains under the ordinary closure escape rules). `reset` and arena drop drop every live payload exactly once, in reverse allocation order; a cycle through `Id` causes no double-drop because `Id` is plain. Recursive drop: a payload containing an arena of its own type (`Node { children: Arena[Node] }`) is dropped exactly once at every level (outlined glue per payload type in the default backend, proven by sanitizer); a nested `Anchor` payload remains rejected by name in semantics. This replaces the heap profile's plain-payload limit, which existed only because today's reset does not drop contents.
7. **Ownership and threads.** `Arena[T]` is owned and can only be moved, not copied; discarding an arena as a statement is rejected like other owned temporaries. Moving an arena does not invalidate already-issued `Id`s. `Arena[T]` and `Id[T]` are not `Send`/`Sync` in this final form: an arena lives in its owner's thread; moving between threads is a separate threading decision, not a hole through a plain `Id`.
8. **Pool/bump reserved for v1.x.** A pool profile staying on a user buffer and heapless bump allocation are reserved for v1.x: their names are reserved, their constructors and signatures are not yet normative, and neither may be invented before its design is ratified. `try_alloc` is no longer a reserved name: it is already normative for the heap arena (`Maybe[Id[T]]`, `None` on OOM), and the heap `alloc` aborting on OOM is not changed by that v1.x profile.
9. **Compiler acceptance slices.** (S1) `Arena[T]`/`Id[T]` with plain payloads: `new`/`alloc`/`try_alloc`/`get`/`get_mut`/`reset`/`len`, direct borrows from `get`/`get_mut`, a debug generation+tag panic for a stale/other-arena `Id` and a release bounds check, `arena_final/` fixtures registered in the runner. (S2) Owned payloads with exactly-once reverse-order drop at `reset`/drop. Pool/bump is not a current acceptance slice; it waits for v1.x (item 8). Each slice gets its own G2 label when accepted; this document does not claim any slice is already accepted.

```cat proposal
shape Node {
    value: Int32
    next: Maybe[Id[Node]]
}

fn main() -> Int32 {
    var arena: Arena[Node] = Arena[Node].new()
    val tail = arena.alloc(Node { value: 2, next: None })
    val head = arena.alloc(Node { value: 1, next: Some(tail) })
    println(arena.get(head).value)
    scope link {
        val tail_node = arena.get_mut(tail)
        tail_node.next = Some(head)
    }
    arena.reset()
    println(arena.len())
    return 0
}
```

**Migration from the experimental heap profile:** `Arena` → `Arena[T]`; `val r = arena.alloc(v)` (formerly `ref T`) → `val id = arena.alloc(v)` then `arena.get(id)`, which returns a direct `ref T`; a `Maybe[ref Node]` field → `Maybe[Id[Node]]`; `alloc`/`reset` through `ref Arena` → through `ref mut Arena[T]`; a `String`/owned payload formerly rejected becomes valid in slice S2.

**Risk → closure**

| Risk | Closure |
| --- | --- |
| A stale `Id` used after `reset` | A logic bug: debug generation panic, release bounds check only; never `None`, never memory-unsafe |
| Another arena's `Id` mixed up | A logic bug: debug tag panic, release bounds check only; a wrong `T` remains a compile error |
| OOM during allocation | `alloc` aborts; `try_alloc` returns a must-use `None` |
| An `Id` cycle leaks/double-drops | Payloads are owned by the arena, dropped once in reverse order; `Id` is plain |
| A `get` result borrow live at `reset` | Rejected by the existing borrow checker, an English diagnostic without lifetime terms |
| Surface bloat (indexing, remove, iteration, early pool/bump) | Rejected explicitly in item 3; a user-owned `Id` collection for iteration; pool/bump reserved for v1.x |

---

**Partly superseded 19 Dec 2026 (§22 items 3 and 14):** `Pool[T, N]` (inline, without heap, an API identical to `Arena[T]`, a full pool being OOM semantics) is now decided, not reserved for v1.x; mixed-type bump and a ref stored inside an arena remain rejected as a design decision. `Id[T]` is unconditionally `Send`/`Sync` and `Arena[T]`/`Pool[T, N]` follow `T`, replacing item 7 above. `try_get_mut` is reaffirmed to exist (ratified design decision 19 Dec 2026 19:13 WIB) as the mirror of `try_get`: never panics, `Result[ref mut T, ArenaError]`, generation+tag checked in all modes.

## 22. Final decisions of 19 December 2026: 13 decisions and the Arena revision

Ringkas: Thirteen ratified final design decisions (19 Dec 2026) and the Arena revision settle generic fn/implements, built-in contracts, Span, unrestricted collection elements, foreign c, annotations, positional payloads, bitwise/is, closures, f-strings without format-spec, Char/Unit, overflow panicking in all modes, and Pool[T, N] parallel to Arena[T]; a decision is not implementation evidence.

**Status and authority.** This section records the ratified final design decisions of 19 December 2026 (the item 1–13 decision document and the revised Arena PRD) in actual Cat syntax (`val`/`var`, `Arena[T]`/`Id[T]`/`Pool[T, N]`/`Vec[T]`, `ref`/`ref mut`, `pick`, `Maybe[T]`/`Result[T, E]` with `Some`/`None`/`Ok`/`Fail`, `Int32`/`UInt8`, `share fn`/`share shape`, `import work.module.nama`). Code examples in the source document are illustrations in another language's style, not Cat syntax design, and are not copied here. If earlier section text conflicts with this section, this section applies; old text is marked superseded in place, not deleted. Every decision is tested against Fast, Safe, Simple. **Decided does not mean implemented:** per-slice compiler acceptance status remains in the G2 ledger ([FEATURE-STATUS.md](../FEATURE-STATUS.md)), and the items below state today's implementation state honestly.

1. **Generic functions and the `with` clause.** Type parameters use brackets after the function name, constraints are written as a `with` clause after the parameter list: `fn print_all[T](items: Span[T]) with T: Show { ... }`. The function body is checked against its constraints at definition, not at use. The compiler makes one copy per concrete type (monomorphization), without dynamic dispatch and without specialization. Type arguments are inferred from the call and may be written explicitly, for example `print_all[Int32](xs)`. The old §13 form (`fn largest[T with Comparable](...)`, constraints inside the brackets) is superseded by this form. Cost: binary size and compile time rise with the number of distinct types. Implementation: the frontend is finished (parser/sema/HIR/MIR/LIR track templates, bounds, and per-call instantiation; the body is checked against bounds at definition); native monomorphization lowering slices 1-3 run in the default backend (the only backend since Phase 3/4, 20 Dec 2026): free generic functions and generic methods on concrete type arguments/receivers — scalar, owned, aggregate, text — with built-in or user contracts as bounds, one copy per type-argument set (dedupe), unused templates removed; a closure mentioning a type parameter (capture, signature, or body only) is instantiated per concrete argument, a `ref T` carrier capture and an owned signature on an owned argument remain rejected by name at admission like their concrete counterparts. Fixtures: `compiler/claw_tests/semantic/fixtures/generic_contracts/`, `compiler/claw_tests/codegen/native/fixtures/revise_monomorph_scalar.cat`, `compiler/claw_tests/codegen/native/fixtures/revise_monomorph_method_owned.cat`, `compiler/claw_tests/codegen/native/fixtures/revise_monomorph_closure.cat`.

2. **Generic `implements` and the orphan rule.** `implements` may be generic with constraints, for example `Vec[T]` implements `Show` when `T: Show`. Orphan rule: an `implements` is valid only if the contract or the type is defined in the same module (§13 wins over the old word "paket" in this item; importing a `share contract` does not make the importing module the contract module). Two `implements` that could apply to the same (type, contract) pair are rejected at definition; there is no specialization, so there is always exactly one implementation per pair. Implementation for a third-party type uses one's own wrapper shape. The exact placement of the constraint clause on an `implements` declaration follows item 1's `with`-clause pattern and must be pinned exactly before parser work starts; what is decided here is its semantics, not the example spelling. Implementation spelling pin (19 Dec 2026): the first `with` names the contract, the second `with` is the bound clause — `implements Box[T] with Show with T: Show { ... }`; a generic inherent block carries bounds only, `implements Box[T] with T: Show { ... }`. Implementation: the frontend is finished including the orphan rule and rejection of generic-vs-concrete overlap without specialization; native lowering of generic methods remains staged and is rejected by name at admission.

3. **`Show`, `Default`, `Send`, `Sync`.** `Show` (text conversion) and `Default` (initial value, `Tipe.default()`) are ordinary contracts in the stdlib. Both can be derived with `@derive(Show, Default)`; the compiler checks that every field has that contract. **Ratified design decision 23 Dec 2026:** `@derive(Show)` prints exactly its construction form — a shape `Point { x: 1, y: 2 }`, a choice `ok(1)` / `none` (the variant name as declared), fields/payloads recursing through their own `Show` without special quoting (a `String`/`Char` field appears as-is); `@derive(Default)` on a choice remains rejected by name with a tutor to write a manual implementation — the compiler does not choose the first variant. `Send` and `Sync` are derived automatically from a type's contents and never written manually. `Id[T]` only contains numbers, so it is unconditionally `Send` and `Sync`. `Arena[T]` and `Pool[T, N]` are `Send` when `T: Send` and `Sync` when `T: Sync`; shared access only reads, changing needs an exclusive borrow (`ref mut`). This supersedes the §21 item 7 statement that `Arena[T]`/`Id[T]` are not `Send`/`Sync`. The rule is set now; the threading runtime follows the roadmap after v1. Implementation: the frontend is finished — `Show` (`fn show(self: ref) -> String`), `Default` (`fn default() -> Self`, called `Type.default()`), `@derive(Show, Default)` checked per field/payload (conditionally for generic types), `Send`/`Sync` automatically derived and rejected if written manually; native lowering of built-in scalar/text/`Unit` `Show` (rendered like f-string interpolation into an owned `String`), `@derive(Show)` shape/choice in construction form (nested, generic on its concrete type arguments, tuples and `Maybe`/`Result` recursing the same way; `.show()` and f-string interpolation), container `Show` (`Vec`/`Array`/`Span` as a collection literal `[elemen, ...]`, `Range` as `1..3`/`1..=3`), hand-written `Show` dispatch from a derive field/payload, a container element, an f-string, and a `T: Show` bound (a generic impl on concrete arguments included), and `ArenaError` as its variant name, and `Anchor[T]` as its construction form `Anchor.new(payload)` when its payload is `Show` (slice `G2-ANCHOR-SHOW-NATIVE`; **Ratified design decision 23 Dec 2026:** `Id`/`Arena`/`Pool` cannot be `Show`n — rejected by name in every position (`.show()`, f-string interpolation, an `@derive(Show)` field, a `T: Show` bound) with a tutor to take its element through `get(id)` (or `try_get(id)`) then `Show` that element, not the handle/container; `Anchor` remains construction-form `Show`), and built-in scalar/text/`Unit` `Default` (a zero initial value), containers (an empty `Vec`, `Array` per element, `Maybe` `None`), and a `@derive(Default)` shape per field (a generic shape on its concrete type arguments) are implemented in the default backend; a `choice` `Default` derive is rejected by name at admission per the 23 Dec 2026 decision above, `Set`/`Map`/`Queue` `Show` remains staged by name and is rejected in `claw check` (`CAT0109`, a `scan`/`len()` tutor, every Show position including nested and cross-module; not a backend admission rejection), view/closure/not-yet-instantiated-generic-parameter `Show` remains staged by name, and `Id`/`Arena`/`Pool` `Show` is rejected by design per the 23 Dec 2026 decision above, a hand-written contract method on a concrete type remains ordinary lowering. The list of built-in types that are `Show`/`Default` and the `Send`/`Sync` rules for borrow/raw are implementation pins in changelog 2026-12-19-generic-contracts-derive, awaiting ratification if the author wants to change them.

4. **`Span[T]`.** `Span[T]` is a borrowed view (address + length) to consecutive elements of an `Array` or `Vec`. It is made with `x.span(a, b)` (panicking if out of range) or `x.try_span(a, b)`, which returns `Maybe[Span[T]]`. A span must not live longer than its source; from a shared borrow it is read-only, from an exclusive borrow it may write. While a span lives, its source must not change size; this is enforced by the dataflow borrow checker (item 5). Bounds checks are active in all modes and removed when proven safe. The range-indexing form over a collection to produce a Span (§14, `data[1..=3]`) is superseded by `span(a, b)`/`try_span(a, b)` as the one way; the byte-range view over `Str` (§14) is a separate surface already implemented and unchanged. Implementation: `span(a, b)`/`try_span(a, b)` are tracked by the frontend (sema/HIR/MIR/LIR, reborrow borrowing the same as `span()`, `Maybe[Span[T]]` must-use and must not escape its source, LIR marking the bounds-check need for `span(a, b)`) and lowered natively in the default backend for natively-resolved elements, including owned elements (half-open, bounds checks in all modes; an out-of-range `span(a, b)` traps silently like an index bounds check — an implementation choice, not yet separately ratified; `try_span` never traps); a span never drops its elements, the owner drops exactly once. Argument-less `span()` over an `Array`/`Vec` remains as the whole-collection form already lowered for the same elements — this is a retained old surface, not a second form decided here; if one absolute way is decided later, its removal is its own slice.

5. **`Array[T, N]`, collection elements, and dataflow borrowing.** In `Array[T, N]`, `N` is a compile-time constant part of the type and `T` is unrestricted, including drop types. `Vec[T]`, `Set[T]`, `Map[K, V]`, and `Arena[T]` elements are also unrestricted; drop runs per element in reverse order. Indexing means borrowing, not moving: `names[0]` borrows an element, and taking an element out uses `replace`, for example `val old = names.replace(0, "z")`. An array literal is evaluated fully before the array forms. Bounds checks are active in all modes and removed when proven safe. The borrow-checker specification is **dataflow** (a borrow lives until its last use in the control flow, §9); today's lexical checker is only an implementation scaffold that rejects more, so a program passing lexically also passes dataflow and replacing it does not break old code. Implementation: unrestricted `Array[T, N]`/`Vec[T]`/`Span[T]`/`Set[T]`/`Map[K, V]`/`Queue[T]` elements including drop are tracked by the frontend (literal, borrow indexing, `scan` of an owned element as `ref T`, `replace` with a `ref mut` receiver, inline Array layout, a layout cycle through Array rejected by name); borrowed/`Float128` elements are rejected by name in check. Native lowering: `Array[T, N]`/`Vec[T]`/`Span[T]` accept natively-resolved elements including drop (reverse-order drop glue, `replace`/store/`scan` `ref T`, owned-element `push`/`try_push`/`pop`, recursion through `Vec[Node]`; a `Unit` element dummy slot since 21 Dec 2026), and `Set`/`Map`/`Queue` storage is a native insertion-order buffer since the integration gate of 24 Dec 2026. `set(...)`/`map{...}` literals, `Set`/`Map` methods, and `Queue` semantics were decided 24 Dec 2026 (final part of this document: `Hash`+`Equal`, deterministic insertion order, a minimal method surface, `Queue` mirroring `Vec` with a staged literal) and accepted by the compiler at that gate. The `Unit` position was decided 24 Dec 2026 (final part of this document): `Unit` gets built-in `Hash`+`Equal` — a fixed constant hash and equality always `true` — so `Set[Unit]` (at most one element), a `Map[Unit, V]` key (one key; insert replaces the value), `Queue[Unit]`, and a `Map[K, Unit]` value are all valid and native. Non-`Unit` zero-size elements (an empty shape, a shape whose fields are all zero-size, their generic instantiations) were decided 25 Dec 2026 (final part of this document): valid in all containers and generics with an internal one-byte dummy slot, a unique address not promised, a count-only no-allocation optimization to follow without changing semantics. The lexical checker is still primary (a scaffold) with a partial MIR gate; the specification remains dataflow.

6. **`foreign c` and `claw.toml`.** A foreign function signature is written only in code, in a `foreign c { ... }` block (§15). `claw.toml` only contains linking-related things (library names, search paths) besides project configuration §17; there are no dependency signature entries in `claw.toml` — one source of truth, they cannot conflict with each other. Its deletion execution landed 24 Dec 2026 (breaking): a signature-shaped entry in `claw.toml` is a generic unknown-config-key error tutoring `foreign c` in code. A foreign call remains valid only inside `raw { }` and wrapped by a safe function (§15). Implementation (19 Dec 2026, frontend-first): `foreign c { fn ... }` parses and is tracked by sema/HIR/MIR/LIR as the only typed external contract, raw-only; signature types are limited to scalars already proven at admission (Int32/Int64/UInt32/UInt64/USize/Float32/Float64) plus a `raw CStr` borrow parameter from `as_c_str()` (ratified design decision 26 Dec 2026: a must-use `Result[raw CStr, CStrError]`, interior NUL/an unterminated view as named `Fail`s, the payload confined to a foreign argument in `raw`, a `raw CStr` return/callbacks/variadics remain rejected by name as `CAT0115`); the scalar `foreign c` slice is lowered natively against the default libc (21 Dec 2026), signatures in `claw.toml` are deleted outright (24 Dec 2026), and `[link] libraries = [...]` in `claw.toml` links non-libc libraries including libm with plain anti-injection-validated names (26 Dec 2026; search paths not yet decided).

7. **Annotations.** An annotation must start with `@`: `@derive(Show)`, `@inline`, and the §15 built-in annotations (`@constructor`, `@test`, `@deprecated`). An annotation unknown to the compiler is an error, not ignored, so a typo does not pass silently. Implementation: implemented — annotations must have `@`, the closed list `@constructor`/`@test`/`@deprecated` (plus `@derive(Show, Default)` item 3), an unknown one a coded error; accepted slice G2-PRD-6-KEPUTUSAN-FE1, fixture `revise_annotation_builtins.cat` and its negatives in the frontend runner.

8. **Positional `choice` payloads.** A `choice` variant payload is positional only, consistent with positional function arguments (§1, §4): `choice Shape { circle(Float64), rect(Float64, Float64), none }`. If field names are needed: wrap in a shape, for example a `circle(Circle)` variant with `shape Circle { radius: Float64 }`. Cost: a variant with many positional fields is hard to read, so use a shape. Implementation: implemented — payloads positional only, the named form rejected with a wrapper-shape hint, and repo fixtures already migrated; accepted slice G2-PRD-6-KEPUTUSAN-FE1.

9. **Bitwise and `is`.** The bitwise operators are `&`, `|`, `^`, `~`, `<<`, `>>`, for integer types only. Bitwise precedence is higher than comparison following the §6 table, so `a & b == c` means `(a & b) == c`, unlike C. A shift by a bit count equal to or exceeding the type width is a panic in all modes. `>>` on a signed number is an arithmetic shift, on an unsigned number a logical shift. `is` only tests a `choice` variant and produces a `Bool`; binding a value uses `pick`. This supersedes §6, which set `is` to compare `ref` addresses. Implementation: implemented — integer-only bitwise above comparison, overshift a defect in all modes in the default backend, left-shift overflow (`<<`/`<<=` whose result is out of the type range; an exact boundary result such as `-1 << 31` = MIN remains valid) an overflow defect in all modes since 20 Dec 2026, `>>` arithmetic for signed and logical for unsigned, `is` only testing a `choice` variant producing a `Bool` without binding/consumption; accepted slice G2-PRD-6-KEPUTUSAN-FE1, fixtures `revise_bitwise_is_annotation.cat` and `run_shift_defect_tests.py`.

10. **Closures.** Closure syntax is `|x| x * 2` for the expression form and `|x, y| -> { ... }` for the block form. A closure captures by borrow by default; `move |x| ...` takes ownership of the captured values. A closure returned or stored longer than the captured variables must `move`; otherwise the borrow checker rejects it. `return` inside a closure exits that closure (§20 item 5 still applies). A function type for a parameter is written `fn(Int32, Int32) -> Int32`. Implementation: the frontend slice is implemented (parser/sema/ownership/HIR/MIR/LIR tags `Closure.create`/`Closure.create_move`/`Closure.call`, fixtures `closure_fstring/`); native lowering is implemented in the default backend (plain/owned/aggregate borrow captures staying local with a non-escape proof at admission, owned/aggregate `move` captures including mutation through an environment slot, scalar/Str parameters, scalar/Str/Unit return, exact debug+release), and an owned closure (non-capturing or `move`) can be stored in a field, a `Vec`/`Array` element, an `Arena`/`Pool`/`Anchor`/`Maybe`/`Result`/choice payload, returned as a binding/parameter, or stored through a parameter, with the environment dropped exactly once; a borrow-capture closure that is stored/returned/captured is rejected by name with a `move` hint. **Ratified design decision 26 Dec 2026 — implicit `fn` provenance from source parameters, without new syntax, the compiler tracking it:** a `move` closure capturing a parameter carrier (`Span`/`Str`/`ref T`/read-only `ref mut T`, including one hidden in a container/field/generic) is valid to return/store across frames; the caller must not mutate/move/drop/reassign the source while the closure lives; many sources/branches are a may-set union; a store to a static/global is rejected; cross-module `share` derives provenance deterministically from parameters; a local/recursive/ambiguous source not proven to be a parameter is rejected as `CAT0202` with an owning-capture tutor; zero silent allocation/copy, zero surface lifetime, and `check`/`validate`/`build` debug+release parity (fixtures `revise_closure_provenance_native.cat`, `revise_closure_provenance_workspace/`, negatives `revise_bad_closure_provenance_*.cat`). The `fn` type does not yet distinguish borrow/owned capture in its own type: sema tracks a borrow literal as a view and admission proves non-escape for other routes (fixture `revise_closure_collection_native.cat`, changelog 2026-12-23-closure-collection).

11. **F-strings.** The form is `f"titik = {pt}"`; `{{` and `}}` write literal braces. An expression inside `{}` must have the `Show` contract (item 3), checked at compile time, and an f-string is expanded at compile time into string addition without a runtime format parser. **There is no format mini-language** (`{x:spec}`): number formatting and width use ordinary stdlib methods. This is an explicit revision of the earlier chat summary mentioning `{expr:spec}` — a spec needs a second grammar that cannot be defined without inventing and conflicts with Simple — and supersedes the f-string deferral in §12 and the v0.4 schedule in §18 as a form decision; the frontend slice is implemented (a nested modal lexer, sema requiring `Show`, HIR/MIR/LIR tag `FString.format`, fixtures `closure_fstring/`); native lowering of built-in Show interpolation (every integer width, Bool, Char as itself, Float rendered like print, Str/String borrowed) and `@derive(Show)` interpolation in construction form (item 3, decision of 23 Dec 2026) is implemented in the default backend into an owned String, while hand-written/container Show type interpolation is rejected by name at admission (`value.show()` interpolation works).

12. **`Char`, `String`, and `Unit`.** `Char` is one Unicode scalar value, not a byte; bytes use `UInt8`. `String` is always valid UTF-8 and cannot be indexed by a number, because byte positions and character positions differ; access goes through explicit iteration (the `Str` byte-range view is an explicitly stated byte surface, not a character index; Cat has no byte-position method on text per the ratified design decision of 20 Dec 2026 — start/end questions are answered by `starts_with`/`ends_with`/`scan`/range views, find/count/contains answered by `contains`/`scan` — and its old names were deleted from the active surface 23 Dec 2026 (without built-in registration/a special diagnostic; an unknown text method is a general error tutoring those valid forms), replacing the earlier byte-method surface sentence). `Unit` is the empty value type, written `()`, and may be stored as a value; a function without a return type returns `Unit`. Implementation (19 Dec 2026, scalar-final slice): scalar `Char`, rejection of numeric indexing over `String`/`Str` with an explicit UTF-8 diagnostic (explicit byte iteration `scan`, the `Str` byte-range view, no byte-position method on text since 20 Dec 2026, its old names deleted from the active surface 23 Dec 2026; a scalar iteration surface producing `Char` is not yet decided and does not yet exist), and `Unit` as a stored value in the frontend (binding, parameter, shape field, choice payload, tuple element, `Maybe[Unit]`/`Result[Unit, E]`, Arena/Pool payload, `ref Unit`, `static`, `==`/`!=`) are implemented and tracked by HIR/MIR/LIR; `Vec[Unit]`/`Span[Unit]`/`Array[Unit, N]` collection elements and native lowering of stored `Unit` were implemented 21 Dec 2026 (a one-byte dummy slot; `Unit` equality lowered to a constant in the default backend). The ratified design decision of 24 Dec 2026 closes the `Unit` position conflict in `Set`/`Map`/`Queue` (final part of this document; spec/semantics item 11 finished): `Unit` has built-in `Hash`+`Equal` (a fixed constant hash, equality always `true`), so `Set[Unit]`/`Map[Unit, V]` are valid just like the already-native `Queue[Unit]`/`Map[K, Unit]` value, and `@derive(Hash, Equal)` on a shape with a `Unit` field is valid (that field contributes a hash constant and `true` equality). The ratified design decision of 25 Dec 2026 (final part of this document) extends it to every zero-size type: an empty shape and a shape whose fields are all zero-size have size 0/alignment 1, are valid in all containers and generics, their `@derive(Hash, Equal)` is a fixed constant hash and equality always `true` parallel to `Unit`, the initial representation an internal one-byte dummy slot (not layout/ABI, a unique address not promised), a count-only no-allocation optimization to follow, and `foreign c` remains closed to them. `Char` arithmetic is not decided by this item and remains open.

13. **Overflow and explicit arithmetic.** Overflow is never undefined behavior. Ordinary operators (`+`, `-`, `*`, `/`, negation, and narrowing conversion through `as`) are checked in **all modes**, including release: out of range means panic, and division by zero always panics (§6). There is no per-mode switch changing this behavior; this supersedes the old §6/§18/§19/§20 policy (debug defect, release wrapping without checks, integer narrowing truncated in release, `UInt*` always wrapping, and `MIN / -1` wrapping to `MIN` in release — `MIN / -1` is now overflow and panics). Other behavior is chosen explicitly through methods: `checked_*` returns `Maybe`, `wrapping_*` wraps around without checks, `saturating_*` is held at the boundary; the safe conversion from an external value remains `x.to[T]()` returning `Maybe` (§20 item 2). The compiler removes checks proven unnecessary (constants, loop bounds, an already-proven index). Floats follow IEEE 754 and do not panic; float-to-integer conversion remains saturation with NaN becoming 0 (§20 item 2). This decision settles the clash between the release-efficiency rule and the Safe pillar: safety checks (bounds checks, overflow checks) are retained in release and made as cheap as possible, not turned off. Cost: an accumulation such as `total = total + x` cannot be proven safe, so the check remains unless the user writes `wrapping_add`; its cost is not yet measured. Implementation: implemented 19 Dec 2026 in the default `llvm-direct-lld` backend (legacy clang retired Phase 3, 20 Dec 2026): ordinary operators, negation, left shift `<<`/`<<=` whose result is out of range (closed 20 Dec 2026; the honest boundary of the 19 Dec slice), and an out-of-range `as` cast are the defect `claw.runtime.defect.integer_overflow` in all modes including `--release`; the `checked_*`/`wrapping_*`/`saturating_*` family (add/sub/mul/div/rem/neg) for 11 integer types; `MIN % -1` = 0 because its result is in range; check elision only through the LLVM optimizer, no proven-safe representation in MIR/LIR yet; `x.to[T]()` is not yet implemented. Semantic choices not enumerated by this item were design-ratified 19 Dec 2026 23:54 WIB: the explicit family enumeration is add/sub/mul/div/rem/neg; `MIN % -1` = 0 and `checked_rem(MIN, -1)` = `Some(0)`; an `as` cast is also a defect for an equal-width sign change and a negative signed to a wider unsigned; `checked_div`/`checked_rem` by zero = `None`, while `wrapping_*`/`saturating_*` div/rem by zero remain a division-by-zero defect.

14. **Arena revision: `Pool[T, N]` parallel to `Arena[T]`.** An arena provides bulk allocation freed all at once; `alloc` returns `Id[T]` (index + generation), not a `ref`, and `reset` safety is proven by the existing borrow rules without additional analysis. The two types use an identical API — `alloc`, `try_alloc`, `get`, `get_mut`, `try_get`, `try_get_mut`, `reset`: `Arena[T]` is a growing heap, and `Pool[T, N]` is inline storage of `N` slots without heap with `N` a compile-time constant. A full pool is treated like OOM: `alloc` aborts, `try_alloc` returns `Maybe[Id[T]]`. A pool has no per-slot `free`; a fixed address is obtained by putting the pool in a `static`. `alloc` and `reset` need a `ref mut` receiver; `get` and `get_mut` borrow the arena, and a ref living past `alloc` or `reset` is rejected; arenas and pools are automatically dropped at scope end in the same order as `reset` (owned payloads dropped exactly once, in reverse allocation order). Self-reference goes through `Id[T]`, not a ref: storing an `Id[T]` inside a payload does not make the arena borrow itself, and no ref is stored inside an arena or pool — a fixed rule, not a deferral. Owned payloads are safe and the element type is unrestricted (item 5); there is no mixed-type arena, a mixed-type need is met by several `Arena[T]`s. A stable address is not promised for `Arena[T]` (the implementation is free to chunk or realloc because `alloc` needs `ref mut`). A stale id or an id from another arena: `get` requires a valid id — a stale or foreign id panics in debug, in release only a bounds check so misuse becomes a logic bug, not memory-unsafe; `try_get` never panics, returning `Result[ref T, ArenaError]` with the failure cause (`StaleId`/`ForeignId`/`OutOfBounds`, discriminated by an exhaustive `pick`), and generation and arena-tag checks are active in both debug and release (§21). Return and closures have no special rules; `get` produces an ordinary borrow handled by the dataflow borrow checker. This supersedes §21 item 8 (pool/bump reserved for v1.x, constructors not yet normative): `Pool[T, N]` is now decided as a type parallel to `Arena[T]`, and mixed-type bump remains rejected as a design decision. `try_get_mut` exists as part of this API (reaffirmed in the design decision of 19 Dec 2026 19:13 WIB): its semantics mirror `try_get` — `get_mut` panics on a stale id in debug because the caller guarantees a valid id, while `try_get_mut` never panics, returning `Result[ref mut T, ArenaError]` with the failure cause discriminated by an exhaustive `pick`, and generation and tag checks active in all modes. The reasons are the uniform `x`/`try_x` pattern on `alloc`/`get`/`get_mut` (Simple), no race window between `try_get` then `get_mut` (Safe), and only one lookup (Fast). Implementation: `Arena[T]`/`Id[T]` with `alloc`/`try_alloc`/`get`/`get_mut`/`try_get`/`try_get_mut`/`reset` are already implemented and tested (§21, STATUS); `Pool[T, N]` is tracked by the frontend (parser/sema/HIR/MIR/LIR tags `Pool.*`, a positive literal capacity, an inline layout cycle rejected; accepted slice G2-POOL-FRONTEND, fixture `revise_pool_basic.cat`) and its inline native lowering has been implemented in the default backend since 21 Dec 2026 (a tag+generation+len header then `N` payload slots inside the owner value, without heap; a full pool abort/`None`, owned-payload drop in reverse order at `reset`/scope end, generation+tag checks in all modes on `try_get`/`try_get_mut`; accepted slice G2-POOL-NATIVE, fixture `revise_pool_native.cat`); a `static` Pool for a fixed address was decided 21 Dec 2026 in the form of `take()`: the declaration `static pool: Pool[Node, 64] = Pool[Node, 64].new()` is accepted only if the payload `T` needs no drop — the drop need of `Pool[T, N]` follows `T` (classification follows the API, not its implementation contents; Pool has no language-level interior mutability because every change needs exclusive access), so `Pool[Node, 64]` with a plain Node passes without changing the static rule, while `Pool[String, 64]` in a `static` remains rejected because a drop-at-program-end guarantee cannot be met (panic/abort skips it and an embedded program never ends; that is a false promise and violates Safe). The old rule remains: a `static` must not have a drop effect. Exclusive access only through `var taken = pool.take()`: `take()` is a general rule for every `static` whose type has mutating methods, not a Pool exception — a static is shared by default so nothing can call `alloc` directly, `take()` takes exclusive access once for the whole program using one atomic flag per static, a second call panics in all modes, and afterwards it is an ordinary pool without extra per-call cost (Fast, Safe, Simple: one general rule without exceptions). Direct use of a static pool (method, borrow, or value) is rejected by name with a `take()` hint; a scalar/text static has no mutating methods, is still read directly, and has no `take()`. Accepted static types remain the scalar/text whitelist plus a no-drop-payload `Pool[T, N]`; a `static` Vec/shape is not also accepted. This slice's implementation: the frontend (sema/HIR/MIR/LIR tag `Pool.take`) and default-backend native lowering (zeroed inline storage at a fixed address without heap, an atomic flag per static, an identity tag minted at the first `take()`) are tested by fixture `revise_pool_static_take.cat` and the second-`take()` panic.

```cat proposal
shape Node {
    value: Int32
    next: Maybe[Id[Node]]
}

fn main() -> Int32 {
    var nodes: Arena[Node] = Arena[Node].new()
    val tail = nodes.alloc(Node { value: 2, next: None })
    val head = nodes.alloc(Node { value: 1, next: Some(tail) })
    println(nodes.get(head).value)
    nodes.reset()
    return 0
}
```

The example above is a proposal fence: its `Arena[T]` form itself is already implemented (§21), but this fence is not used as new acceptance evidence.


---

## Module decision 22 Dec 2026: `share contract` and view literals

Ringkas: `share contract` is exported-imported as the contract itself together with its manual implementation, and cross-module `view shape` literals are rejected outright.

The design decision settles two previously open things:

1. **`share contract` is exported-imported as its own slice.** A contract is an interface: without export, a manual implementation does not cross modules and library contracts such as `Show`/`Default` would stall. An importer may name the imported contract (including through an alias) in a `with T: Kontrak` bound, implement it for its own type, and use the manual implementation from the defining module. A contract's identity is its defining module, not its spelling: an alias is the same contract, a same-named contract from another module is a different contract. A manual implementation crosses together with its `share shape`/`share choice` and/or `share contract`; a private contract does not leak through a shared shape, and a private shape does not leak through a shared contract. `share implements` remains rejected because an implements block is not an importable item, and `share fn` inside a contract implementation remains rejected because the implementation is exported as one unit.
2. **Cross-module `view shape` literals are rejected outright**, without exception, the same as ordinary shape literals (§1). A local view literal in the defining module remains valid; construction from another module goes through the defining module's `share fn` factory. This decision is only about literals: the remaining `view shape` field-visibility exception is a separate surface and not yet decided.

## Deref decision 22 Dec 2026: no star operator, full auto-deref

Ringkas: Cat has no `*` deref operator; `ref` and `ref mut` dereference automatically, only one way (Simple).

Approved in this recommendation design decision on 22 Dec 2026. `ref`/`ref mut` already auto-deref for fields and methods; a Rust-style star operator would only be a second way to do the same thing. A plain scalar value behind a borrow is used directly in expressions — arithmetic, bitwise, unary, comparison, initialization, assignment, return, and call arguments read through the borrow and copy the scalar. Assignment through `ref mut` (`value = 5`, `value += 1`) writes to the owner. An owned aggregate is never copied out through a borrow, because that moves a value from borrowed storage; `*value` is rejected by the parser with a tutor message pointing at the auto-deref spelling. If a case later truly needs to distinguish the borrow from its contents, the way is a clearly named method, not a star operator ambiguous with multiplication.

## Uninit var/val decision 22 Dec 2026: definite-assignment dataflow

Ringkas: `var` and `val` may be declared without initialization, must be filled before any use, and definite-assignment dataflow proves it on every path; `val` exactly once on every path, then immutable.

The design decision settles: `var test_var: Int32` without initialization is valid and has no built-in zero value. If it is never filled, there is a warning. If forced to be used before being filled, it is rejected with a tutored error. Initialization may happen elsewhere, for example `if true { test_var = 1 }`, and after that use is valid — dataflow must understand the variable is already filled and not conclude from one path alone: a conditional branch filling only on one side, a possibly-empty scan, and a loop body reading before filling remain rejected as possibly-unfilled. A dead literal branch does not flow out, an exhaustive `pick` and early `return`/`stop` count as real paths, a conditionless loop only exits through `stop`, and a scan over an `Array` always enters at least once. Compound assignment and borrowing read the value, so they need initialization first; filling through a `ref mut` parameter does not initialize the caller's variable. `val` may also have no initialization: it must be filled exactly once on every path (a second assignment, an assignment on a path possibly already filled, and an assignment after move are rejected), after that immutable; without a type annotation, the first assignment infers the type like `var`. A deferred view (`val r: ref T; r = ref x`) obtains its borrow at that single assignment. An owned value existing on only some paths (filled in one branch or moved in one branch) is dropped through a hidden drop flag set at store and cleared at move-out: exactly once, never dropping uninit, a definite binding pays nothing, and the read path has zero runtime checks (Fast/Safe/Simple, one rule).

## Built-in type name decision 23 Dec 2026: free casing, fmt lowercase

Ringkas: built-in type/contract names have free casing and the same meaning; user-made types remain PascalCase, capital imports do not change, `claw fmt` tidies built-ins to lowercase form.

The design decision settles: for data types, letter case does not matter and the meaning is the same, because constant capitals make things hard for programmers. Its scope is limited to built-in types: `int32`, `string`, `bool`, `vec`, `result`, and the like (the §4 closed list) are exactly the same as their capitalized forms in every type position, including built-in contract bounds, `@derive(show)`, and associated heads (`arena[int32].new()`, `string.from(...)`, `int32.default()`, `x.to[int32]()`). The compiler normalizes to one canonical identity; `claw fmt` writes the lowercase form. User-made types remain PascalCase (`point` is rejected with a tutor), the capital-import rule does not change, and the built-in variants `Ok`/`Fail`/`Some`/`None` remain capitalized. A variable/function name the same as a lowercase built-in spelling remains valid and unambiguous: the binding shadows the associated head in its scope.
---

## Self-hosting decision 23 Dec 2026: starting at 0.5, fully toward 1.0

Ringkas: Cat self-hosting starts at 0.5 (the lexer/parser written in Cat after the Cat stdlib/IO/Set-Map/foreign prerequisites at 0.4) and is fully self-hosted toward 1.0 through sema/ownership/backend; finished when the bootstrap-result stage1 compiles itself into stage2, stage2 builds an equivalent stage3, and the full gate is green; LLVM/LLD remain foreign libraries and C++ Claw remains the bootstrap until stage2 is proven.

The design decision settles on 23 Dec 2026: Cat self-hosting starts at version 0.5 and is fully self-hosted toward 1.0. This decision supersedes the old self-hosting placement after v1 — the v1.x row in the §18 table, the standard-library prerequisite as a v1 gate, the v1.1 (standard library/tooling) then v1.2 (bootstrap) order in the post-v1 roadmap, and the formulation that the stdlib is written in Cat itself "approaching a major version". `rewrite` (macro) is not changed by this decision and remains v1.x. This is a staging decision, not implementation evidence: no self-hosting work is started by this note, syntax/appendix/ledger status does not change, and no target date is promised.

| Stage | Contents | Completion evidence |
| --- | --- | --- |
| 0.1–0.3 | Language and lowering maturation | The applicable language/lowering gates green |
| 0.4 | Self-hosting prerequisites: a stdlib written in Cat — file I/O, string builder, `Vec`, `Set`/`Map` — and enough `foreign` access for compiler needs | The Cat compiler can be written with only this stdlib and foreign access |
| 0.5 | Self-hosting starts: the lexer and parser written in Cat | The Cat lexer/parser pass the same gate as their bootstrap counterparts |
| after 0.5 toward 1.0 | Continue sema/ownership, then backend, written in Cat; stage1 self-compile and an equivalent stage2 proven before 1.0 | The completion definition below |
| 1.0 | Fully self-hosted | The completion definition below met |

**Completion definition.** Stage0 is the C++ Claw bootstrap compiling the Cat compiler source into stage1; that bootstrap-result stage1 compiles itself into stage2; stage2 builds a stage3 equivalent to stage2; and the full gate is green. Fully self-hosted toward 1.0 means this definition is met before 1.0 is declared, not merely that part of the compiler is already written in Cat.

**Fixed boundaries.** LLVM and LLD remain foreign libraries: what is written in Cat is the Cat compiler, not a replacement for LLVM/LLD, and the backend still uses both as foreign libraries through the same foreign boundary. C++ Claw is the bootstrap until stage2 is proven and is not deleted before that evidence exists; deleting it after the evidence is a separate decision, not an automatic consequence of this note.

---

## Set/Map/Queue decision 24 Dec 2026: `Hash` + `Equal`, insertion order, minimal surface

Ringkas: Approved in the recommendation design decision on 24 Dec 2026 — `Set`/`Map` keys use the two built-in contracts `Hash` and `Equal` (not one combined contract), iteration follows insertion order deterministically, the minimal method surface is `insert`/`get`/`contains`/`remove`/`len`/`is_empty` plus `scan`, `Queue` mirrors `Vec` (`push`/`try_push`/`pop`), `set(...)`/`map{...}` literals are `Set`/`Map` construction, and a `Queue` literal is staged (`Queue[T].default()` + `push` is the only way today).

**Honest status.** This ratified design decision of 24 Dec 2026 was accepted by the compiler at the same day's integration gate: frontend + insertion-order buffer storage + exact debug+release native lowering (`revise_set_map_queue_native.cat`) + OOM fault injection, and the five ledger labels `G2-PRD-2-SET/MAP/QUEUE/HASH-EQUALITY/EQUALITY` rose to `[diterima compiler]`. Its limits remain narrow: a Queue literal, indexing, `in`, and these containers' `Show` are not yet decided and are rejected by name (`Map.get_mut` was decided later on 26 Dec 2026, final part of this document; `Set` remains without `get_mut`; the capacity family was ratified 2027-01-01 and implemented 2027-01-02, D5); the hash-filtered linear search is not yet benchmarked. The adversarial probe list and gate results are in changelog `docs/changelog/2026-12-24-set-map-queue-hash-equal.md`.

**The `Hash` and `Equal` contracts.**

- `Hash` is a built-in contract with one method `fn hash(self: ref) -> UInt64`; `Equal` is a built-in contract with one method `fn equal(self: ref, other: ref Self) -> Bool`. Both enter the free-casing built-in list (§4) and may be written as generic bounds, for example `with K: Hash, K: Equal`.
- Built-in implementations: every integer width (`Int8`–`Int128`, `UInt8`–`UInt128`, `USize`, the `Int`/`UInt` aliases), `Bool`, `Char`, owned text `String` (hash/equality over its UTF-8 bytes), and `Unit` (ratified design decision 24 Dec 2026: its hash is one fixed constant for every `Unit` value and its equality is always `true` — the only value that exists is indeed the same as itself; no element memory is read). Consequently `Set[Unit]` is valid and contains at most one element (a second insert is an ordinary duplicate), `Map[Unit, V]` is valid with exactly one key (insert replaces the value and returns the old value like another duplicate key), and a `Unit` field on a `@derive(Hash, Equal)` shape contributes that hash constant and `true` equality. `Str` is also `Hash`/`Equal` as a borrowed value for comparison, but a borrowed element is still not stored: `Set[Str]`/`Map[Str, V]` are rejected like other borrowed elements (§22 item 5); a stored text key is `String`.
- A closure is never a key (ratified design decision 27 Dec 2026, option B): `fn(...)` has no built-in `Hash`/`Equal` and will not get them — neither code identity nor environment identity ever becomes key identity, so `Set[fn(...)]` and `Map[fn(...), V]` are rejected by name in `check` (`CAT0109`) in every key position (literal, `insert`/`contains`/`remove`/`get`, a generic bound instantiated with `fn`, an `fn` field on `@derive(Hash, Equal)`), and no `@derive`/`implements` can change that (the type and the contracts are both built-in). Identity is the programmer's explicit choice: a wrapper shape with an `id` field + a closure with hand-written `Hash`/`Equal` over `id` only, or an id key with the closure as the value (`Map[Int32, fn(...)]`); a closure remains an ordinary value in `Vec[fn(...)]`, a `Map` value, and a shape field. Evidence: `revise_bad_set_fn_key.cat`, `revise_bad_map_fn_key.cat`, `revise_bad_generic_fn_key_bound.cat`, `revise_bad_shape_derive_fn_field_key.cat` (`CAT0109` with a wrapper tutor) and `revise_closure_identity_wrapper_native.cat` exact debug+release.
- `Float32`/`Float64`/`Float128` are not keys: there is no built-in `Hash`/`Equal` for floats, so `Set[Float64]` and `Map[Float64, V]` are rejected in `check` with a tutor to use an integer/text key or wrap the bit pattern explicitly. The reason is that `NaN != NaN` and `0.0 == -0.0` make float equality unable to be a healthy key identity (Safe).
- A user-made shape gets both through `@derive(Hash, Equal)` (each may be derived on its own): the compiler checks every field has that contract, the hash combines field hashes in declaration order, and equality compares field by field. A generic shape's derive is conditional on its type parameters, the same as a `Show`/`Default` derive. A derive for `choice` is not decided here and remains staged by name; a `choice` that is a key writes manual `implements ... with Hash` and `implements ... with Equal`.
- A manual implementation is always allowed (`implements Tipe with Hash { ... }`), subject to the orphan rule and overlap ban of §22 item 2; a derive and a manual implementation for the same (type, contract) pair are an overlap and rejected.
- Contract invariant: if `a.equal(ref b)` is true then `a.hash() == b.hash()` must be true. The compiler does not prove this invariant for a manual implementation; violating it is a program logic bug (a key may not be found), never memory-unsafe — identity is always decided by `Equal`, the hash only chooses a bucket. A built-in hash value is not a program contract: do not store it or rely on it across compiler versions; only the invariant above and determinism within one execution of the same program are guaranteed.
- `Equal` adds no new operator: `==`/`!=` follow the existing rules (a hand-written/derived `equal` method returning `Bool` is the same method the operator uses on types supporting it). `Set`/`Map`/`Queue`/`Vec` themselves have no `Hash`/`Equal`/`Show` decided here, so a container as a key is rejected by name until decided separately.

**Order and duplicates.**

- Iteration order is first-insertion order, deterministic: it does not depend on hash values, collisions, capacity, or rehashing. `scan` visits elements/entries in exactly that order.
- A duplicate retains the first key and position. In a `Set`, inserting an already-present element does not change the set. In a `Map`, inserting an already-present key replaces its value, the stored key and its position do not change, and the old value is returned to the caller. A literal is evaluated as sequential inserts from left to right, so the same rule applies in a literal: `map{1: 10, 1: 20}` contains one entry keyed `1` in the first position with value `20`, and the old value `10` is dropped exactly once because there is no receiver; the second duplicate element of `set(1, 1)` is dropped exactly once.
- `remove` deletes that entry's position; re-inserting the same key after remove is a new insertion at the end of the order. There is no program-visible tombstone: the scan order after remove is the remaining entries' insertion order.

**The `Set[T]` surface** (requiring `T: Hash` and `T: Equal`, checked in `check` at the literal and every method; a borrowed/`Float128` element is rejected by name following §22 item 5; `Unit` is valid as an element through its built-in `Hash`+`Equal` — the ratified design decision of 24 Dec 2026 below — and its set contains at most one element).

- Literal construction `set(a, b, c)`; an empty `set()` needs a `Set[T]` type context from an annotation/parameter/return, or empty through the container `Default` contract `Set[T].default()` (the same as `Vec[T].default()`/`Queue[T].default()`). There are no `new`/`from` constructor names.
- `insert(value: T) -> Bool` on a `ref mut` receiver: `true` if a new element entered, `false` if already present (the set does not change and the inserted value is dropped exactly once). Allocation failure aborts, the same as `Vec` `push` and literal construction; no `try_insert` is decided.
- `contains(value: ref T) -> Bool` on a `ref` receiver; `remove(value: ref T) -> Bool` on a `ref mut` receiver: `true` if the element was present and removed (the stored element dropped exactly once), `false` if absent.
- `len() -> USize` and `is_empty() -> Bool` on a `ref` receiver.
- `scan item over set` borrows the set during the scan; the element is bound as `ref T` (plain or owned, without a copy). While a scan/get borrow lives, `insert`/`remove` are rejected by the ordinary borrow rules because their receiver is an exclusive `ref mut`.

**The `Map[K, V]` surface** (requiring `K: Hash` and `K: Equal`; `V` unrestricted including drop types; a borrowed key/value and `Float128` are rejected by name; `Unit` is valid as a key through its built-in `Hash`+`Equal` — one key, insert replaces the value — and as a value, the ratified design decision of 24 Dec 2026 below).

- Literal construction `map{k: v, ...}`; an empty `map{}` needs a `Map[K, V]` type context, or empty through the container `Default` contract `Map[K, V].default()`. There are no `new`/`from` constructor names.
- `insert(key: K, value: V) -> Maybe[V]` on a `ref mut` receiver, its result must-use: `None` for a new key, `Some(value_lama)` if the key was already present (the value replaced, the stored key and its position retained, the new key argument dropped exactly once, the old value moving to the caller and not dropped inside the map). Allocation failure aborts; there is no `try_insert`.
- `get(key: ref K) -> Maybe[ref V]` on a `ref` receiver, its result must-use: `Some` borrows the stored value while the receiver borrow lives, `None` if the key is absent; `get` never panics and inserts nothing. `contains(key: ref K) -> Bool` on a `ref` receiver. Lookup uses `ref K` of exactly the key type — looking up a `String` key with a borrowed `Str` is not decided here and must not be invented as a silent overload.
- `remove(key: ref K) -> Maybe[V]` on a `ref mut` receiver, its result must-use: `Some(value)` moves the value out (the stored key dropped exactly once, the value not dropped inside the map), `None` if the key is absent.
- `len() -> USize`, `is_empty() -> Bool` on a `ref` receiver.
- `scan entry over map` borrows the map during the scan and binds `entry` as `ref (K, V)`: `entry.0` the stored key and `entry.1` its value, both read borrows — a key can never be changed inside the map, so a stored key's hash cannot be corrupted from outside (Safe). In this 24 Dec decision there is no `get_mut` yet; changing a value is re-`insert` (the old value returns) or `remove` then `insert`. `Map.get_mut` was ratified later on 26 Dec 2026 (final part); `Set` remains without `get_mut` because its element is the key.

**The `Queue[T]` surface** (without a `Hash`/`Equal` requirement; elements unrestricted including drop, borrowed/`Float128` rejected by name; `Queue[Unit]` is valid and native with a one-byte dummy slot like `Vec[Unit]`, the ratified design decision of 24 Dec 2026 below).

- Construction `Queue[T].default()` (the container `Default` contract: an empty queue), then `push`. A `Queue` literal is staged: any literal form for `Queue` is rejected by name with a `Queue[T].default()` + `push` tutor, and `Queue.new()` is not a Cat form. Literal consistency with `vec`/`set`/`map` is a future decision, not a form promise.
- `push(value: T)` on a `ref mut` receiver adds at the back, without a return value; allocation failure aborts. `try_push(value: T) -> Maybe[T]` mirrors `Vec`: `None` stored, `Some(value)` allocation failed and the queue unchanged, must-use. `pop() -> Maybe[T]` on a `ref mut` receiver moves the frontmost element out, `None` if empty and never panics, must-use. `pop` order is FIFO, exactly the order of `push`es not yet `pop`ped.
- `len() -> USize`, `is_empty() -> Bool` on a `ref` receiver; `scan item over queue` borrows the queue and visits elements front to back as `ref T` (plain or owned) without removing them. While a scan borrow lives, `push`/`try_push`/`pop` are rejected by the ordinary borrow rules.

**The `Unit` decision in `Set`/`Map`/`Queue` (ratified design decision, 24 Dec 2026).** The conflict recorded the same day — the surface text above originally stated a `Set` `Unit` element was rejected by name and `Unit` in `Map`/`Queue` was staged, while the compiler ran `Queue[Unit]`/a `Map[K, Unit]` value natively and rejected `Set[Unit]`/a `Map[Unit, V]` key only through the `Hash`/`Equal` gate — was closed by the author choosing option (c): `Unit` gets built-in `Hash`+`Equal`. The `Unit` hash is one fixed constant for every `Unit` value and its equality is always `true`, without reading zero-size element memory. Its consequences are exactly the general semantics above, without special cases: `Set[Unit]` contains at most one element and a second insert is a duplicate (the argument dropped exactly once, `insert` returning `false`); `Map[Unit, V]` has exactly one key and insert replaces the value while returning the old value as a must-use `Maybe[V]`; `remove` then insert again works like another key; `@derive(Hash, Equal)` on a shape with a `Unit` field is valid, that field contributing the hash constant and `true` equality; a generic bound `with T: Hash`/`T: Equal` instantiated with `Unit` is valid. `Queue[Unit]` and a `Map[K, Unit]` value remain native as they are (a one-byte dummy slot like `Vec[Unit]`; §22 item 5 collection elements unrestricted, item 12 `Unit` a stored value). `Float` remains not a key. Evidence: the native fixture `revise_smq_unit_hash_equal.cat` exact debug+release beside `revise_smq_unit_elements.cat`, changelog `2026-12-24-unit-hash-equal.md`; mirrored in spec/semantics item 11 (finished).

**What deliberately does not exist.** The surface above plus the capacity family is the whole decided surface: `clear`/`reserve(additional)`/`try_reserve(additional) -> Maybe[Unit]`/`shrink_to_fit` on `Vec`/`Map`/`Set`/`Queue` and `truncate(n)` on `Vec`/`Queue` only (names and semantics ratified 2027-01-01, implemented end to end 2027-01-02, D5; explicit contract in `spec/abstraction-surface.md`; `capacity` on `Map`/`Set`/`Queue` and `has_capacity` on any receiver were removed from the planned surface permanently at the same ratification — internal policy / ambiguous name — and are tutored to `len()`; `Map`/`Set` `truncate` does not exist, tutored to `remove(ref key)`/`clear()`), while indexing `map[k]`/`set[i]`/`queue[i]`, the `in` operator for membership, and `Show` for `Set`/`Map`/`Queue` are not decided here (`Map.get_mut` was decided 26 Dec 2026, final part) and remain rejected by name with a tutor toward the surface above (`get`/`contains`/`scan`) until a real need ratifies them one by one — only one best-practice way (Simple), and no method is accepted silently then fails in the backend.

**Drop and OOM.** A dropped container drops its remaining elements/entries exactly once in the reverse order of its scan order. A value moving out (`pop`, a `Map` `remove`, the old value from a `Map` `insert`) is not dropped inside the container; a value refused entry (a `Set` duplicate, the new key on a duplicate `Map` insert, a literal duplicate) is dropped exactly once by that operation. Literal construction and growth whose allocation fails abort deterministically like `vec[...]`/`Vec.push`; only `Queue.try_push` (mirroring `Vec.try_push`) returns its element on allocation failure, and `try_reserve` (D5) returns `None` with the container unchanged while `reserve` aborts like growth.

**`Set`/`Map` representation (ratified design decision, 28 Dec 2026).** The semantics above do not change; the representation is decided as dense-with-holes + proportional-threshold compaction, insertion order retained: `remove` drops the key/value directly exactly once, then leaves a hole in the dense slot (without shifting later slots), compaction runs when holes > live (checked at `remove`, and when append finds the buffer full), moving live slots down in insertion order without clone/drop and rebuilding the hash index from stored hashes, excess capacity shrinks, and a `first_live` offset keeps take-first/repeated remove from rescanning a hole prefix repeatedly. Mutation during iteration remains forbidden by the ordinary borrow rules, so compaction is never observed by a live `scan`/`get`/`get_mut` borrow and no `ref` lives past compaction. Its complexity claim: `remove` is amortized O(1) for a healthy hash, a compaction-triggering `remove` is O(n); a hand-written constant hash remains correct through `Equal` but its probe can be O(n) per operation. The internal hashed header `{ptr, live, cap, used, first_live}` is not a program surface (`capacity` stays internal policy; `reserve`/`clear` are the D5 surface above). Evidence: fixture `revise_smq_dense_holes_native.cat` + workspace exact debug+release, the naive-model fuzz `run_smq_dense_fuzz_tests.py`, benchmark `docs/bench/RESULTS.md` part i48.

**`Queue` representation (i50, 28 Dec 2026).** The FIFO semantics above do not change; the representation is head-offset + proportional-threshold compaction: an internal header `{ptr, len, cap, head}`, live elements `[head, head + len)`, `pop` advances `head` without shifting the rest of the queue, compaction moves the live range to the front only when `head > len` (and `head >= 64`) at `pop` or when `push` finds the tail full with `head >= len` (without allocation, so `try_push` does not fail on that path), an empty queue resets `head` to 0, and capacity is retained like `Vec` `pop` (without shrink). Its complexity claim: `push`/`pop` amortized O(1), a compaction-triggering `pop`/`push` O(n); front-to-back `scan` and reverse-order drop are exactly the live range, mutation during `scan` remains forbidden by the ordinary borrow rules so compaction is not observed by a live borrow. The header is not a program surface (`capacity` stays internal policy; `reserve`/`clear`/`truncate` are the D5 surface above). Evidence: fixture `revise_queue_head_native.cat` exact debug+release, benchmark `docs/bench/RESULTS.md` part i50.

```cat proposal
@derive(Hash, Equal)
shape Point {
    x: Int32
    y: Int32
}

fn main() -> Int32 {
    var seen = set(10, 20, 10)              // Set[Int32], len 2, scan 10 lalu 20
    val added = seen.insert(30)             // true
    val again = seen.insert(20)             // false, posisi 20 tidak berubah
    var scores = map{"a".to_string(): 1}    // Map[String, Int32]
    val old = scores.insert("a".to_string(), 2)  // Some(1), kunci+posisi pertama dipertahankan
    var queue: Queue[Int32] = Queue[Int32].default()
    queue.push(1)
    val front = queue.pop()                 // Some(1)
    return 0
}
```

The example above is a proposal fence of the decided form; its acceptance evidence is the exact native fixtures and the gate in the changelog, not this example.

---

## Zero-size decision 25 Dec 2026: semantics first, dummy slot, optimization to follow

Ringkas: The design decision settles on 25 Dec 2026 — "Tetap dummy dulu, buktikan semantik, optimasi tanpa alokasi menyusul." Zero-size types are valid in all containers and generics; their initial representation is an internal one-byte dummy slot; a count-only no-allocation optimization follows without changing semantics.

**Semantics.** An empty shape (`shape Empty {}`) and a shape whose fields are all zero-size (e.g. `shape OnlyUnit { u: Unit }`, nested including a zero-size-instantiated generic shape such as `Wrap[Empty]`) have type size 0 with alignment 1. Such a type is valid as a `Vec`/`Array`/`Span`/`Set`/`Map`/`Queue`/`Arena`/`Pool` element/payload (including a `Map` key and value), a shape field, and a generic type argument on a generic fn/method/shape — one rule for all containers, without per-container exceptions (the old asymmetry where `Arena[Empty]` worked while other containers were rejected by name, recorded in changelog `2026-12-24-queue-zero-size-element-staged.md`, is closed by this decision choosing option (a), a generic dummy slot there, refined below). `@derive(Hash, Equal)` on a zero-size type is a one-fixed-constant hash and equality always `true`, parallel to `Unit` (24 Dec 2026), without reading element memory; its consequences are exactly the general semantics: `Set[Empty]` contains at most one element (a second insert an ordinary duplicate), `Map[Empty, V]` exactly one key (insert replaces the value and returns the old value), and a zero-size field in another shape's derive contributes that constant/`true`. Dropping a zero-size value is a no-op (no owned field can live in a size-0 type); container drop still frees its buffer exactly once and drops other owned elements as usual.

**A unique address is not a language promise.** A program must not depend on distinct zero-size element addresses, and this document does not promise them: the Cat surface has no address operation, so there is no address invariant to maintain. A `ref Empty` from `scan`/`get`/indexing is an ordinary borrow subject to the same borrow rules (mutating the owner while the borrow lives remains rejected, `CAT0202`); only the value and the container's order/len are guaranteed.

**Initial representation (not a language layout/ABI).** Today's implementation stores each zero-size element in an internal 1-byte-stride dummy slot — its honest cost is 1 byte per element plus container buffer allocation like other elements (growth/`try_push`/OOM behave exactly like a size-1 element: `push`/`insert` abort by name when allocation fails, `try_push` returns its element). The dummy byte is never read or written as a value: a zero-size value load/store accesses 0 bytes, hash/equality do not touch the slot, drop is a no-op; buffer growth may copy the slot bitwise like other slots, but its contents are never interpreted. This dummy stride is not a language layout, not an ABI, and is not exposed to the surface (there is no program-observable byte capacity), so the representation may be replaced without changing a valid program. One stride source of truth is used by all containers: `direct_slot_stride` in the backend (`admission.h`, the frontend mirror `storedSlotStrideBytes` in Array/Pool layout); there is no per-container stride branch.

**Optimization to follow, without changing semantics.** Its optimization target is a Rust-style count-only no-allocation representation (below): a zero-size container only stores len, without an element buffer. That is the next optimization work, not now, and it must not change the semantics above — including program-visible OOM behavior, which must be explicitly re-decided when that optimization is done (a push that does not allocate cannot fail allocation), not change silently.

**FFI is not opened.** A zero-size type remains rejected in a `foreign c` signature like other aggregates (`CAT0115`, with a conversion-in-the-wrapper tutor): an internal dummy slot is not a C layout, and there is no portable C ABI for an empty struct to promise.

**Charter: borrow the mechanism, reject the surface cost.** Rust proves count-only zero-size types (ZST) can be entirely allocation-free — that is Cat's optimization target, not its starting point, because proving semantics in all containers comes first (Safe) and a one-byte dummy is a mechanism already proven for `Unit`/`Arena[Empty]` without special per-operation branches (Fast enough for now: 1 byte/element, without extra checks). C has an empty struct as a size-0 GNU extension, but it is not portable and its address is not unique — Cat does not borrow its address/ABI promise. Zig has `void`/zero-bit types as first-class citizens — Cat borrows its courage in making zero-size valid everywhere, without adding a new surface concept: there is no address, stride, or size concept a user must learn (Simple: one rule, elements unrestricted including zero-size, §22 item 5). A boundary remaining staged by name outside this decision: a zero-size closure capture (an old closure limit, not opened here).

Evidence: the native fixture `revise_zero_size_containers.cat` exact debug+release (all containers, generic fn/method/shape, derive Hash/Equal/Show/Default, Set/Map duplicates, scan/get/pop/replace/remove and order, Arena/Pool reset and stale ids, shape fields, nested containers), `Vec`/`Queue[Empty]` OOM fault injection where `try_push` returns its element and `push`/`Set`/`Map` insert abort by name, `foreign c` rejection and owner mutation during scan (`CAT0202`) pinned, changelog `2026-12-25-zero-size-containers.md`.

---

## `Map.get_mut` decision 26 Dec 2026: mirroring `get`, `Set` still without

Ringkas: Approved in the design decision of 26 Dec 2026 `Map.get_mut(ref K) -> Maybe[ref mut V]` on a `ref mut` receiver as the mirror of `get`, the key read-only, an exclusive value borrow bound to the owner, absent `None` must-use; `Set` remains without `get_mut` because its element is the key, and direct assignment `get_mut(...) = value` remains a separate deferred decision.

Approved in the design decision of 26 Dec 2026 in the exact form
`Map.get_mut(ref K) -> Maybe[ref mut V]` on a
`ref mut` receiver, mirroring `get(ref K) -> Maybe[ref V]`. Judged
against all three: Fast — the same single lookup as `get`
(the stored hash filters, `Equal` decides), without
allocation, without rehashing, without building a new value for
a small mutation; Safe — the key stays read-only (the argument exactly
`ref K`; an owned/`ref mut` key is rejected by name with a code),
an exclusive value borrow bound to the Map owner so
insert/remove/move/reassign of the owner and another get/get_mut
while the borrow lives are rejected as `CAT0202` in `check`, the key and
stored hash are never reachable through the value borrow;
Simple — one form mirroring `get` and Arena/Pool
`try_get_mut`, absent is a must-use `None` (never
insert/panic), insertion order does not change, mutation is
visible to `get`/`scan` after the borrow ends, an owned/carrier/choice/Pool
value is replaced in place through a `Some(cell)` binding
with the old value dropped exactly once.

`Set` remains without `get_mut`: a Set element is its key,
so a mutable borrow over it could change the value its stored
hash was computed from and the element would never be
found again; `Set.get_mut` is rejected by name for that reason
with a `remove` + `insert` tutor. Direct assignment
`get_mut(...) = value` remains a separate deferred decision:
not implemented in this slice, rejected by name
with a tutor toward the valid form (bind its `Maybe`, then `pick`, or
`pick` directly, and write through the `Some(cell)` binding).

Evidence: the native fixtures `revise_map_get_mut_native.cat`
and
`revise_map_get_mut_workspace/` exact debug+release (scalar/String/shape/Vec/`Maybe`/choice/Pool
values, a constant manual Hash collision, a Hash/Equal-bounded generic
key, a method of a shape containing a Map, return from a `ref mut Map` fn, closure
capture, cross-module `share`), frontend negative fixtures
for each owner conflict and wrong key/receiver/arity
form, changelog `2026-12-26-map-get-mut`. The ledger label
`G2-PRD-2-MAP` does not change; its scope extends to this
method.

## Span contract decision 27 Dec 2026: `ref mut Span[T]` contract-only

Ringkas: option A exactly — "Span contract generik pakai ejaan
`ref mut Span[T]` khusus contract, impl wajib bukti derivasi
`ref mut`". A contract method may spell a return
`-> ref mut Span[T]`; its implementation must spell exactly
the same form and prove every return path
derives the Span from a unique `ref mut` source. Its dispatch
(generic through a bound, concrete local, cross-module import/`share`)
produces a Span that may be written exactly like
a Span from one's own `ref mut` derivation.

Judged against all three: Fast — the value crossing remains
a plain `Span[T]` (address + length), without allocation, copy,
or a new ABI; the spelling is a proof obligation in the signature,
not a borrow over a Span slot. Safe — an implementation
deriving from a shared source, a plain `Span[T]` parameter,
a local owner, or one mixed branch is rejected at definition
(`CAT0109` with a tutor), not silently downgrading dispatch
to read-only; owner mutation and a shared store under
a live dispatch Span remain a `CAT0202` borrow conflict,
and a Span from a contract without the spelling remains read-only.
Simple — one contract-only spelling; the same form in
an ordinary fn, an inherent method, or an implementation whose
contract does not spell it remains under the old rule
(`CAT0114` with a contract-spelling tutor), not becoming new general
syntax without a separate decision. `Maybe[ref mut Span[T]]`
and a `ref mut` return of another type are not also opened.

Evidence: the native fixtures `revise_span_contract_writable_native.cat`
and `revise_span_contract_workspace/` exact debug+release
(generic bound dispatch, a generic impl, a two-`ref mut`-source
branch, dispatch forwarding, a closure store through
`Span[fn]` with the source guard released after the last
call, a `share contract` import + a local impl over the imported contract
+ an exported generic forwarder), frontend negative fixtures
for a shared/mixed/plain-parameter impl, the spelling missing on
one side, an ordinary fn/inherent method, and the dangerous
owner-mutation/shared-store pair (`CAT0202`), changelog
`2026-12-27-integrasi40-span-contract`. The ledger label
`G2-PRD-22-SPAN` does not change; its scope extends to this
contract spelling.
