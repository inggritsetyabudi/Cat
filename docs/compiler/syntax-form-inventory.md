# Syntax-form inventory (frontend-first seed, 2026-12-19)

Seeded by the legacy-retirement Fase 0 probe (retirement completed Fase 3, 2026-12-20: C runtime + `--native-backend=clang` retired, flag rejected as generic unknown build options; Fase 4 completed 2026-12-20: both tokens rejected as generic unknown build options, text emitter removed, `claw llvm` on direct builder) under Setya's
frontend-first direction (2026-12-19): completeness means every
syntax form is accounted for in sema/HIR/MIR/LIR — accepted and
validated, or honestly rejected with a coded diagnostic — before
executable production is demanded of it. Lowering follows correct
syntax acceptance; a form that sema/HIR/MIR/LIR accept but the
direct backend cannot yet lower is a lowering gap, not a reason to
reject the form in sema.

This inventory is seeded mechanically from the parser's own
vocabulary: every AST node kind in `compiler/claw_frontend/ast/ast.h`
and every keyword token in `compiler/claw_frontend/lexer/lexer.h` must
appear below. The Fase 0 probe that mechanically failed when a
new AST node or keyword was not mentioned here was removed in
Fase 4 with the text oracle it measured; keeping this inventory
complete for new syntax forms is now a review obligation, stated
honestly rather than enforced by that probe. Forms that exist in the PRD/SPEC
but have no AST node yet are listed as rejected or as gaps — that
is the point of the inventory, not a defect in it.

Status vocabulary, exactly three values:

- **accepted+validated** — sema (types, ownership/borrow, must-use,
  dead code) accepts the form and HIR/MIR/LIR carry it; evidence is
  a fixture or suite named in the row. Bounds are stated in the row;
  acceptance outside the stated bound is a separate row.
- **honestly rejected** — the form is refused with a coded,
  English, tutor diagnostic (`error[CAT....]` with `= help:` where
  the rule has a remedy), in sema unless the row says otherwise.
  Staged-but-ratified forms belong here until they are implemented;
  rejection is named, never a crash, hang, or silent miscompile.
- **not yet tracked (gap)** — no fixture or diagnostic evidence was
  found for the form at seeding time. A gap row is work to do:
  either validate it, reject it by name, or delete the row with
  evidence. Gap rows are not claims in either direction.

This is a seed, not a completeness certificate. The G2 ledger
(`docs/design/FEATURE-STATUS.md`, 490 atoms) remains the canonical
(`docs/design/FEATURE-STATUS.md`, 477 atoms) remains the canonical
per-slice label inventory; this file is the per-syntax-form view
the frontend-first direction asks for, and the two must not
contradict each other. Where a row's evidence is only a frontend
fixture, native execution is not implied.

## Declarations and modules

A source file is one module (`ModuleDecl`: imports plus
declarations, with non-fatal warnings carried on the module).

| Form | Status | Evidence / bound |
| --- | --- | --- |
| `fn name(params) -> Type { ... }` (`FnDecl`) | accepted+validated | explicit param/return types; `revise_surface.cat`, frontend suite |
| `fn main()` / `fn main() -> Int32` entry | accepted+validated | root `main.cat` only in a workspace; params and other return types rejected (`revise_bad_main_parameter.cat`, `revise_bad_main_return_bool.cat`) |
| implicit return (final expression is the block value) | accepted+validated | `revise_implicit_return.cat` |
| `share fn` / `share shape` / `share choice` / `share contract` | accepted+validated | only shared declarations importable; a shared contract imports as itself (alias keeps identity) with its manual implementations; `revise_module_aliases/`, `revise_cross_module_contracts/` |
| `shape Name { field: Type }` (`ShapeDecl`) | accepted+validated | nominal; borrowed fields in ordinary shapes honestly rejected (`revise_bad_shape_ref_field.cat`) |
| `shape Name[T] { ... }` generic shape | accepted+validated | bounded instantiations; nested generic literals need an expected concrete type (`revise_nested_scoped_generic.cat`) |
| `view shape Name[s] { field: ref[s] T }` / `share view shape` | accepted+validated | local/scoped carriers, direct and nested generic paths (`revise_view_shape_scope.cat`); literals only in the defining module, cross-module construction through a shared factory (`revise_scoped_workspace/`) |
| `choice Name { variant(Payload), ... }` (`ChoiceDecl`) | accepted+validated | lowercase user variants; payloads positional only, named payload in declaration/pattern/construction honestly rejected with a shape-wrapper hint (`revise_choice_positional_payload.cat`, `revise_bad_choice_named_payload_*.cat`) |
| `contract Name { fn ... }` / `share contract Name { ... }` (`ContractDecl`) | accepted+validated | `revise_contract.cat`, `revise_share_contract.cat`; duplicate/unknown contract methods rejected; shared contracts import by name/alias |
| `implements Name { fn ... }` (`ImplementsDecl`) | accepted+validated | methods incl. `self: ref` / `ref mut`; `revise_implements.cat` |
| `implements Name with Contract { ... }` | accepted+validated | `revise_contract.cat`, `revise_implements_advanced.cat` |
| `static name: Type = literal` (`StaticDecl`) | accepted+validated | Bool/Char/Str/Unit/integer widths/USize/Float32/Float64 literal only, plus `Pool[T, N]` with a no-drop payload initialized `Pool[T, N].new()` and accessed only through `take()`; other types and non-literal initializers honestly rejected |
| `import work.module.name` / `work.module.{ a, Shape }` (`ImportDecl`) | accepted+validated | shared items only; uppercase shape/choice/contract imports; cycles/privacy/duplicates rejected |
| `import src.math as alias`, `import super.{ sibling }` | accepted+validated | `revise_module_aliases/`, `revise_super_import/`; alias must be unique |
| `foreign` declarations / PRD `foreign c` | scalar slice accepted | `foreign c` scalar signatures in code called inside `raw { }` behind safe wrappers lower natively against the default libc; `raw CStr`, variadic, and non-libc linking (claw.toml linking keys unpinned) rejected by name or unimplemented; `claw.toml` holds configuration only, and a signature-shaped entry there is a generic unknown-key config error tutoring `foreign c` |
| generic functions `fn name[T](args) with T: Contract` | accepted+validated | PRD section 22 point 1: bounds checked at the definition, explicit/inferred type arguments, instantiation tracked in HIR/MIR/LIR; monomorphization slices 1-3 lower generic free functions and generic methods at concrete type arguments/receivers natively, owned/aggregate included (`revise_monomorph_scalar.cat`, `revise_monomorph_method_owned.cat`), and a closure mentioning a type parameter instantiates per concrete type argument (`revise_monomorph_closure.cat`); a `ref T` carrier capture and an owned closure signature at an owned type argument stay rejected by name at admission (`revise_monomorph_staged.cat`, `revise_monomorph_closure_owned_signature_rejected.cat`) |
| generic `implements Box[T] with Contract with T: Bound` | accepted+validated | PRD section 22 point 2: orphan rule, overlap (incl. generic-vs-concrete) rejected, no specialization; native generic-method lowering staged by name (`generic_contracts/generic_implements.cat`) |
| `@derive(Show, Default)` / `Type.default()` / `value.show()` | accepted+validated | PRD section 22 point 3: checked per field/payload, conditional on generic parameters; `Send`/`Sync` auto-derived, manual implementation rejected; builtin scalar/text/Unit Show, `@derive(Show)` construction-form Show (2026-12-23), and builtin/container/`@derive(Default)` shape/hand-written-dispatch Default lower natively (`revise_builtin_show_default.cat`, `revise_derive_show_native.cat`, `revise_derive_default_native.cat`, `revise_default_dispatch_native.cat`); derived choice Default rejected by design, container (`Vec`/`Array`/`Span` collection literal, `Range` `1..3`)/hand-written-field/`ArenaError` Show lowers natively (`revise_container_show_native.cat`), Set/Map/Queue Show staged by name, rejected in `claw check` (`CAT0109`, `scan`/`len()` tutor) in every Show position |
| named call arguments | honestly rejected | calls are positional only (PRD); named form rejected by name with a shape-wrapper hint (`revise_bad_choice_named_payload_construct.cat`) |
| function types `fn(A) -> R` / closures `\|x\| expr`, `\|x\| -> { ... }`, `move \|x\| ...` (`ClosureExpr`) | accepted+validated | PRD section 22 point 10 frontend slice: borrow capture by default, move capture consumes, escaping borrow closure rejected, fn-type parameter/binding/field calls checked; native closure lowering on the default backend for plain and owned/aggregate borrow captures that stay local (admission proves non-escape) and owned/aggregate `move` captures (move environment drops captures exactly once, mutated captures persist through the environment slot); an owned (non-capturing or `move`) closure stored in a field, Vec/Array element, or Arena/Pool/Anchor/Maybe/Result/choice payload and returned as a binding/parameter, with each environment dropped exactly once; escaping borrow closures and owned signatures rejected by name at admission (`compiler/claw_tests/semantic/fixtures/closure_fstring/`, `compiler/claw_tests/codegen/native/fixtures/revise_closure_owned_native.cat`, `revise_closure_borrow_owned_native.cat`, `revise_closure_collection_native.cat`) |
| annotations (`@constructor`/`@test`/`@deprecated`/`@derive(Show, Default)`, `Annotation`) | accepted+validated | closed builtin list; unknown (`@sparkle`/`@inline`), a builtin annotation name missing `@`, stray arguments, duplicates, wrong target honestly rejected by name; `@constructor` generates `new` for a non-generic shape, `@test` is a dead-code root, `@deprecated` warns at call sites (`revise_annotation_builtins.cat`, `revise_bad_annotation_*.cat`) |
| doc comments `///` | accepted+validated | top-level data, `claw doc` Markdown; member/import traversal not covered (`revise_doc_comments.cat`) |
| line/block comments | accepted+validated | lexer fixtures incl. unterminated block comment rejection |

## Types (`TypeNode`)

| Form | Status | Evidence / bound |
| --- | --- | --- |
| scalar names, ASCII case variants, `Int`/`UInt`/`Float` aliases | accepted+validated | closed list only; user/container names stay case-sensitive |
| `Bool`, `Char`, integer widths, `USize`, `Float32`, `Float64` | accepted+validated | arithmetic/comparison bounds per operator rows |
| `Float128` type name | honestly rejected | sema knows the name; native lowering staged to v0.4, rejected with a hint on every backend |
| `Unit` as return type | accepted+validated | return position only |
| stored `Unit` (binding/param/field/payload/tuple/generic/borrow) | honestly rejected | sema rejection with span; Unit-as-a-value is escalated to Setya |
| `Str` / `String` | accepted+validated | borrowed literal vs owned; no implicit conversion either way |
| `ref T`, `ref mut T` | accepted+validated | path-based borrow checking; no lifetime surface in diagnostics |
| `ref[s] T` scoped borrow | accepted+validated | tested direct/nested scoped paths |
| `ref mut[s] T` | honestly rejected | staged; rejected by name |
| tuple type `(A, B)` | accepted+validated | plain and selected owned fields; arbitrary owned aggregate cleanup not claimed |
| `Array[Int32, N]`, `Array[UInt8, N]`, `Array[Id[T], N]` | accepted+validated | N is a compile-time literal, part of the type |
| `Array[T, N]` for other `T` (incl. drop) | accepted+validated | PRD section 22 point 5; native lowering for natively resolved elements including owned drop, unresolved elements honestly rejected by name at admission |
| `Vec[T]` / `Span[T]`, T plain scalar or `Id[T]` | accepted+validated | Bool/Char/all integer widths/USize/Float32/Float64/Id[T] |
| `Vec[T]` / `Span[T]`, other owned/aggregate/nested T | accepted+validated | native lowering for natively resolved elements including owned; borrowed/Float128 elements rejected in `check` by name |
| `x.span(a, b)` / `x.try_span(a, b)` / `x.replace(i, v)` | accepted+validated | PRD section 22 points 4-5; native lowering on the default backend for natively resolved elements, owned included |
| `Range[T]`, T integer width or `Char` | accepted+validated | construction, `in`, `scan`; mixed/float endpoints rejected |
| `Result[T, E]`, `Maybe[T]` | accepted+validated | must-use; `Ok`/`Fail`/`Some`/`None` are the only capitalized built-in variants |
| `Anchor[T]` | accepted+validated | stable owned cell, bounded payloads; nested owned payload restrictions rejected by name |
| `Arena[T]` / `Id[T]` / `ArenaError` | accepted+validated | final Arena surface, PRD section 21; Pool[T, N] identical API, inline native lowering on the default backend (static Pool with a no-drop payload admitted through `take()`; drop payloads rejected by name); no bump arena |
| `Set[T]` / `Map[K, V]` types | accepted+validated | frontend-tracked; literals/methods/storage honestly rejected by name (hash/equality contract not yet ratified) |
| `Queue[T]` type and methods | honestly rejected | staged; `check` rejects by name (outside the section 22 decision) |
| user generic type `Name[T]` | accepted+validated | shape/choice instantiations within tested bounds |
| qualified type syntax `module.Name` | honestly rejected | import the type by name or alias; no qualified form |

## Statements

| Form | Status | Evidence / bound |
| --- | --- | --- |
| block `{ ... }` (`BlockStmt`) | accepted+validated | tail-expression value rules per context |
| expression statement (`ExprStmt`) | accepted+validated | must-use and owned-temporary discard rules enforced |
| `val name = expr`, `val name: Type = expr` (`BindingStmt`) | accepted+validated | immutable; definite initialization checked |
| `var name = expr`, `var name: Type` uninitialized | accepted+validated | no default zero; read before assignment on any path rejected |
| `val _ = expr` explicit discard | accepted+validated | drops owned values exactly once; `_` exempt from dead-code |
| tuple destructuring binding `val (a, b) = ...` | accepted+validated | nested forms tested; owned/view destructuring bounds rejected by name |
| `return expr` / `return` (`ReturnStmt`) | accepted+validated | type-checked against the signature |
| assignment `place = expr` (`AssignStmt`) | accepted+validated | identifier/field/index paths within tested bounds; statement, not a value |
| compound assignment `+= -= *= /= %=` | accepted+validated | identifier/field paths plus bounded mutable Span index path; eval-once |
| nested field assignment `outer.inner.x = ...` | honestly rejected | diagnostic hints to borrow the inner value first |
| `if cond { } else { }` statement (`IfStmt`) | accepted+validated | Bool condition; ownership joins checked |
| `loop { }`, `loop cond { }` (`LoopStmt`) | accepted+validated | `stop`/`skip` targeting checked |
| `stop`, `skip` (`StopStmt`, `SkipStmt`) | accepted+validated | outside a loop/scan rejected |
| `scan item over iterable` (`ScanStmt`) | accepted+validated | Range/Array/Vec/Span/Str only; other iterables are a semantic error |
| `scan item, i over iterable` | accepted+validated | `i` is zero-based `USize` |
| `scope s { ... }` (`ScopeStmt`) | accepted+validated | scoped refs and view shapes; escape rejected |
| `pick value { Pattern { ... } }` statement (`PickStmt`) | accepted+validated | exhaustiveness with the missing case named; unreachable branches rejected |
| `val x = try expr` (`TryStmt`, shorthand) | accepted+validated | enclosing fn must return `Result` with identical error type |
| `val x = try expr else err { ... }` | accepted+validated | handler must terminate the path |
| `var x = try ...`, `return try ...`, chained `try` | honestly rejected | `try` only as a `val` initializer, one `Result` layer |
| `raw { ... }` (`RawStmt`) | honestly rejected | parses, but native lowering refuses raw regions by name; broad raw/FFI staged |
| semicolon statement separators | honestly rejected | not part of the syntax; parse diagnostic |
| dead code: unreachable statement/branch, never-read binding, unreachable private fn, unused parameters/pattern/scan/try bindings, unused imports | accepted+validated | `CAT0301` warning in check/debug, error in `--release`; `revise_dead_code.cat`, `revise_dead_code_unused_import/`, `revise_dead_code_unused_import_clean/` |
| dead code: unused shapes/choices/statics/methods | not yet tracked (gap) | deliberately uncovered by `CAT0301` today; no diagnostic evidence — frontend-first work item, needs a Setya-visible decision before widening |

## Expressions

| Form | Status | Evidence / bound |
| --- | --- | --- |
| `true` / `false` (`BoolExpr`) | accepted+validated | Bool equality only; ordering rejected |
| integer literals: decimal/hex/binary/octal, `_` separators, suffixes (`IntExpr`) | accepted+validated | range-checked against the target type; negated-literal rules enforced |
| float literals (`FloatExpr`) | accepted+validated | Float32/Float64 materialization; malformed forms rejected |
| string literals and escapes (`StringExpr`) | accepted+validated | `\n \t \r \\ \" \' \0 \u{hex}`, embedded NUL length-aware; invalid UTF-8/surrogates rejected |
| f-strings `f"...{expr}..."` (`FStringExpr`), multiline strings | accepted+validated | PRD section 22 point 11 frontend slice: mode lexer (nested, `{{`/`}}`), Show contract required, no format mini-language (`{x:spec}` rejected by name), result `String`; builtin, `@derive(Show)` construction-form, container, hand-written-dispatch, and `ArenaError` interpolation lower natively to an owned `String` on the default backend (`revise_fstring_native.cat`, `revise_derive_show_native.cat`, `revise_container_show_native.cat`), Set/Map/Queue Show interpolation rejected by name in `claw check` (`CAT0109`, `scan`/`len()` tutor); multiline strings remain rejected |
| char literals (`CharExpr`) | accepted+validated | Unicode scalar; surrogate/empty/multi-char rejected |
| identifiers (`IdentExpr`) | accepted+validated | casing rules per category; shadowing identity tracked |
| tuple literal `(a, b)`, projection `.0` (`TupleExpr`) | accepted+validated | nested destructuring and tuple pick patterns tested |
| one-element tuple `(a,)` | accepted+validated | PRD section 8; probe boundary case `tuple-one-element` |
| unit literal `()` stored in a binding | honestly rejected | PRD section 8 names `()` = `Unit`; stored Unit is rejected in sema (see Unit row), decision escalated to Setya |
| array literal `[a, b, c]` (`ArrayExpr`) | accepted+validated | Int32/UInt8/Id[T] elements; heterogeneous/empty/mismatched rejected |
| `vec[a, b, c]`, `vec[]` with typed context (`ArrayExpr` isVec) | accepted+validated | plain scalar/Id[T] elements; `vec[]` without context rejected |
| `set(...)`, `map{...}` literals | honestly rejected | reserved words; staged, rejected in `check` by name |
| binary arithmetic `+ - * / %` (`BinaryExpr`) | accepted+validated | numeric scalars; `%` integer-only; Char arithmetic honestly rejected (escalated to Setya) |
| comparisons `== != < <= > >=` | accepted+validated | numeric/Char all; Bool/Str equality only; chained comparisons rejected |
| `and` / `or` / `not` | accepted+validated | short-circuit with ownership boundaries |
| unary `-` (`UnaryExpr`) | accepted+validated | numeric scalars incl. Float64; unsigned/Char negation rejected |
| ranges `a..b`, `a..=b`, membership `x in range` | accepted+validated | endpoint types must match; Str ranges are `Range[Int32]` byte offsets |
| cast `value as Type` | accepted+validated | numeric casts; `Char` is not an `as` target (`Char.from` instead) |
| bitwise `& \| ^ ~ << >>`, compound `&= \|= ^= <<= >>=` | accepted+validated | integer operands of one type; precedence above comparison; overshift/negative count is a runtime defect on the default backend (`revise_bitwise_operators.cat`, `run_shift_defect_tests.py`) |
| `value is variant` (`KwIs`) | accepted+validated | tests a choice variant (incl. Result/Maybe), yields Bool, binds nothing, does not consume; non-choice/unknown variant/binding form honestly rejected (`revise_is_operator.cat`, `revise_bad_is_*.cat`) |
| postfix `!` | honestly rejected | rewrite/macro staged to v1.x; no silent parsing as something else |
| direct call `f(args)` (`CallExpr`) | accepted+validated | positional; arity/type checked; `main` not callable |
| method call `value.method(args)` (`MemberExpr` + call) | accepted+validated | static dispatch; contract and inherent methods; receiver method through the type/contract name (`Point.get()`, `Measurable.measure()`) honestly rejected, associated functions without `self` (`Point.new()`, `Type.default()`) accepted through the type path |
| field access `value.field`, nested `value.inner.left` (`MemberExpr`) | accepted+validated | sema/HIR/MIR/LIR accept nested reads through borrows; direct-backend lowering of the borrowed-nested form is the Fase 0 divergence (close-in-direct), not a sema rejection |
| index read `value[i]` (`IndexExpr`) | accepted+validated | bounds-checked; Array/Vec/Span/Str-range forms per their rows |
| borrow `ref place`, `ref mut place`, `ref[s] place` (`BorrowExpr`) | accepted+validated | temporary borrows and Vec-element borrows (use Span) rejected |
| shape literal `Name { field: value }` / `Name[s] { ... }` (`ShapeInitExpr`) | accepted+validated | defining module only, view shapes included; completeness/duplicates/types checked in sema |
| `if` as a value (`IfExpr`) | accepted+validated | requires `else`; branch types must agree |
| `pick` as a value (`PickExpr`) | accepted+validated | exhaustive; branch ownership joins checked |
| pick patterns: `_`, binding, variant, tuple, nested (`PickPatternKind`) | accepted+validated | recursive matrix exhaustiveness; missing case named |
| pick guards, or-patterns, literal patterns | honestly rejected | rejected by name |
| variant pattern inside a tuple pattern | honestly rejected | tuple fields cannot hold choice values yet; not writable, stated plainly |
| owned temporary discard (bare statement / discarded block tail) | honestly rejected | bind it or `val _ = ...`; prevents silent leaks |

## Builtin surface

| Form | Status | Evidence / bound |
| --- | --- | --- |
| `print(x)` / `println(x)` | accepted+validated | exactly one argument, scalar/Str/String domains; aggregates/Unit/Float128 rejected at the argument |
| `Str.len/is_empty/starts_with/ends_with/contains` | accepted+validated | byte-based; search argument is `ref Str` |
| `Str.as_str/to_string` | accepted+validated | conversion pair (Setya, 2026-12-23): as_str identity borrow without allocation bound to the same source, to_string alloc+copy into owned String free of its source; `String.to_string` honestly rejected with clone tutor; `String.from` is non-`Str`-only and staged by name (Setya 2026-12-23) |
| unknown method on `Str`/`String` | honestly rejected | generic unknown-method diagnostic tutoring `starts_with`/`ends_with`/`contains`, `scan byte over text`, byte-range views; Cat has no byte-position methods on text (Setya, 2026-12-20; old names removed from the active surface 2026-12-23, fixture `revise_bad_str_unknown_method.cat` + replacement `revise_str_text_walk.cat`) |
| `Str[a..b]`, `Str.get(range)` | accepted+validated | UTF-8 boundary rules; `get` never defects |
| `String.as_str/clone/len/is_empty/capacity` | accepted+validated | owned storage, recursive cleanup within tested bounds |
| `String.from(...)` | rejected by name (staged) | non-`Str` sources only (Setya 2026-12-23); `Str` tutored to `value.to_string()`, no non-`Str` source ratified yet (`Char`/`UInt8`/`Span[UInt8]`/`String` named staged), fixtures `revise_bad_string_from_*` |
| `Vec.len/is_empty/capacity/span/push/try_push/pop` | accepted+validated | plain scalar/Id[T] elements; growth ratified 2026-12-19 |
| `Vec.truncate/clear/reserve/shrink_to_fit/has_capacity` | honestly rejected | staged; hint points at push/try_push/pop. `Vec`/`Set`/`Map` have no constructor names (literals only, PRD section 2): an unknown associated name is the generic builtin-type diagnostic tutoring the literal; `Queue` is constructed as `Queue[T].default()` + `push` (decided 2026-12-24), its literal stays staged by name tutoring that form, and `Queue.new()` is not Cat |
| `Span.len/is_empty`, `Array.span()` | accepted+validated | Array.span only Int32/UInt8/Id[T]; no implicit Array-to-Span coercion |
| `Anchor.new/get` | accepted+validated | bounded payloads |
| `Arena[T].new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/reset/len` | accepted+validated | final Arena surface; `ArenaError` pick is exhaustive |
| `Char.from(UInt32) -> Maybe[Char]` | accepted+validated | `None` for surrogates and above U+10FFFF |
| operator methods `equal`/`compare` and custom operators | accepted+validated | return types enforced (Bool/Int32); complete overload library not claimed |
| `Map`/`Set`/`Queue` literals, methods, `scan` | honestly rejected | semantics decided 2026-12-24 (`Hash`+`Equal`, deterministic insertion order, minimal surface, Queue mirrors Vec); staged by name in check until the integration gate accepts them |

## Keywords (lexer vocabulary)

Every keyword token is accounted for above or here: `fn` `val`
`var` `return` `if` `else` `loop` `scan` `stop` `skip` `shape`
`choice` `view` `scope` `import` `share` `super` `as` `over`
`pick` `raw` `and` `or` `not` `in` `ref` `mut` `try`
`foreign` `static` `contract` `implements` `with` `self` `true`
`false`. Words outside this vocabulary are ordinary identifiers
(`revise_fail_identifier.cat` pins one former keyword living as a
plain name); using a non-keyword where a declaration or type is
expected is a generic contextual diagnostic, not a reserved-word
rejection. Generic `of` is excepted
by Setya (2026-12-20): it may still be used with usage adjusted to
the current design; the adjusted surface form is his open decision.

## Conflicts surfaced, not resolved here

Per Setya's authority rule (PRD and his design documents, plus
recorded chat decisions in `~/memory/topics/cat.md` and MEMORY.md;
a later explicit Setya decision wins over stale PRD text, and the
conflict is reported rather than silently followed either way),
these items are stopped at classification. This inventory does not
resolve them, invent a third design, or simplify them away.

- **[closed 2026-12-24] `foreign c` vs `claw.toml` signatures.**
  PRD section 15: "`foreign c`: jadi bentuk resmi deklarasi fungsi
  C" and "`claw.toml` hanya menyimpan opsi link (pustaka, path),
  bukan signature." Setya decided the point (PRD section 22 item
  6, 2026-12-19); `foreign c` parses, tracks through the
  frontend, and its scalar slice lowers natively against the
  default libc. The `claw.toml` signature entries were removed
  outright on 2026-12-24 (breaking): a signature-shaped entry is
  a generic unknown-key config error tutoring `foreign c` in
  code. The `claw.toml` linking keys remain unpinned.
- **[conflict] generic `Array[T, N]` vs the implemented element
  boundary.** PRD section 2 defines `Array[T, N]` generically
  ("`Array[T, N]` (panjang tetap, N bagian dari tipe)") and the
  v0.3 milestone row names `Array[T, N]`; SPEC.md and sema accept
  only `Int32`/`UInt8`/`Id[T]` elements and reject other widths
  by name. That rejection is an implementation staging boundary,
  not a semantic decision that other widths are invalid Cat.
  Widening it is Fase 1-style frontend work, not done here.
- **Ratified but staged operators.** PRD section 6's normative
  table includes postfix `!`, unary `~`, bitwise `<< >> & ^ |`,
  and `is` (address comparison for `ref`), staged in groups C/D.
  SPEC.md and the compiler reject them today. "Honestly rejected"
  in this inventory means staged-and-named, not unratified; the
  PRD table remains the authority for their eventual semantics.
- **Ratified/staged text and closure forms.** PRD section 12
  defers f-string interpolation explicitly ("F-string/interpolasi
  dan string builder **ditunda**"); PRD section 20 decides closure
  capture semantics ("capture default meminjam (`ref`), `move`
  untuk mengambil kepemilikan") with no closure syntax implemented
  yet; PRD section 15 makes builtin annotations (`@constructor`,
  `@test`, `@deprecated`) part of v1, which is why annotations are
  a gap row, not a rejection.
- **Escalated, undecided.** Char arithmetic and Unit-as-a-value
  are rejected today and recorded in cat.md/MEMORY.md as semantic
  decisions for Setya (Char scalar-check design; stored Unit).
  This inventory does not prejudge either.

## Known gaps at seeding

- Dead-code coverage beyond `CAT0301`'s conservative scope
  (unused shapes/choices/statics/methods) is not yet tracked;
  unused parameters, pattern/scan/try bindings, and unused
  imports are covered (2026-12-22).
- Annotations have PRD/G2 atoms but no AST node and no rejection
  fixture found at seeding: not yet tracked.
- This seed classifies forms, not every combination of forms.
  Combination coverage (form x receiver position x element type)
  is what the Fase 0 probe's generated boundary cases sample; a
  form being accepted+validated here does not claim every
  combination lowers on the default backend. The one combination
  class proven divergent today is the borrowed-nested field read
  (see `docs/compiler/STATUS.md`).
