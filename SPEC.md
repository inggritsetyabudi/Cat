# C@ Implementation Specification (Baseline Subset)

**Baseline:** local maturity state of 2026-12-18 on top of the Arena heap profile (historical G2 inventory baseline `e7789c6efedff677b81c2f883fe8498e32c30554`, 2026-10-18)

**Document date:** 2026-12-19 (decisions recorded; implementation baseline unchanged)

**Status:** implementation reference for the supported subset; not an amended PRD and not a frozen v1 language specification

This document is a practical reference for the C@ surface that is implemented and tested in this repository. It keeps design intent separate from implementation status: approved decisions remain in [`design/prd/PRD.md`](design/prd/PRD.md), the v0.1–v1.0 change plan, and the post-v1 roadmap. A feature is described as supported only when compiler paths and tests cover the stated form. The subset is deliberately bounded; pending and incomplete areas remain explicit.

## Design criteria

**Fast, Safe, Simple.** Fast: compiles straight to native machine code, lightning fast. Safe: memory safety through ownership. Simple: one best-practice way to do each thing. A feature that adds a second way to do the same thing is rejected or merged into the existing way.

## Scope and evidence

The implementation is in [`compiler/`](compiler/). Run the tracked scripts rather than relying on generated output directories:

- Frontend parsing, typing, ownership, and diagnostics: [`tests/semantic/run_frontend_tests.sh`](tests/semantic/run_frontend_tests.sh), with fixtures under [`tests/semantic/fixtures/`](tests/semantic/fixtures/).
- LLVM/backend checks: [`tests/codegen/backend/run_backend_tests.sh`](tests/codegen/backend/run_backend_tests.sh), with source fixtures under [`tests/codegen/backend/fixtures/`](tests/codegen/backend/fixtures/).
- Native execution and exact output: [`tests/codegen/native/run_native_tests.sh`](tests/codegen/native/run_native_tests.sh), with fixtures under [`tests/codegen/native/fixtures/`](tests/codegen/native/fixtures/).
- Documentation examples and command behavior: [`tests/docs/run_doc_tests.py`](tests/docs/run_doc_tests.py) and [`tests/docs/run_doc_command_tests.py`](tests/docs/run_doc_command_tests.py).

Generated `.ll` and executable files are test outputs, not language evidence that should be linked from this reference. A frontend fixture proves only the checked frontend path; it does not by itself promise LLVM or native support.

## Language names, scalars, and literals

C@ uses lowercase names for variables, functions, fields, and modules. User-defined type names begin with an uppercase letter. Generic/container type constructors are capitalized (`Array`, `Range`, `Span`, `Vec`, `Map`, `Set`, `Result`, `Maybe`); `Ok`, `Fail`, `Some`, and `None` are the only capitalized built-in variants. User-defined `choice` variants are lowercase. These naming categories are case-sensitive except for the closed scalar-name exception below.

The scalar names `Bool`, `Char`, `Unit`, `Int8`, `Int16`, `Int32`, `Int64`, `Int128`, `UInt8`, `UInt16`, `UInt32`, `UInt64`, `UInt128`, `USize`, `Float32`, `Float64`, and `Float128` accept ASCII case variants. `Int` is the alias for `Int64`, `UInt` for `UInt64`, and `Float` for `Float64`; aliases do not create new widths. The case-insensitive rule does not apply to user-defined types, generic parameters, containers, variants, fields, functions, or other identifiers.

Numeric literals support decimal, hexadecimal (`0x`), binary (`0b`), octal (`0o`), `_` separators, and type suffixes such as `255_UInt8` and `2_USize`. Scalar suffix names follow the same closed ASCII case-insensitive rule. Recognizing a scalar type name does not establish every literal, arithmetic operation, or native ABI combination for that type.

`Char` is a Unicode scalar value, not a byte or grapheme cluster. Ordinary strings are UTF-8 `Str` values. Supported escapes are `\n`, `\t`, `\r`, `\\`, `\"`, `\'`, `\0`, and Unicode scalar escapes of the form `\u{hex}`. Unknown/malformed escapes, invalid UTF-8, surrogate scalars, and values above U+10FFFF are rejected. Embedded NUL is length-aware. Raw line breaks in ordinary strings and f-string interpolation are not supported by this slice. See the [string escape contract](changelog/2026-10-16-v0.4-string-escapes-partial.md).

## Bindings and initialization

`val` declares an immutable binding and `var` declares a mutable binding. An explicitly typed `var` may be declared without an initializer, but it has no default zero value and must be assigned before every read. A moved value, an uninitialized path, or a maybe-uninitialized path is rejected. Use `ref` for a read-only borrow and `ref mut` for an exclusive mutable borrow where the tested path supports it.

Borrow checking is path-based and scoped. Ordinary `shape` declarations cannot contain borrowed fields; local view-shapes and the tested scoped forms are narrower exceptions. General interprocedural lifetime inference is not part of this reference, and `ref mut[s]` remains staged. `Vec` element borrows require a `Span` rather than direct element borrowing.

For a focused `Span[Int32]` borrow-return case, see [`revise_span_borrow.cat`](tests/semantic/fixtures/revise_span_borrow.cat); native mutable indexing has separate evidence in the [Span compound-assignment slice](changelog/2026-10-11-v0.2-index-compound-span.md). Do not mutate a `Vec` while its span is live. `scope s`, `ref[s]`, and local `view shape Name[s]` carriers have tested direct and nested generic paths. Nested generic shape literals require an expected concrete type. `Anchor.new(value)` creates a stable owned cell and `get()` yields `ref T`, within the [nested payload restrictions](changelog/2026-10-12-anchor-nested-payload-safety.md).

## Functions and signatures

A function is declared as `fn name(parameters) -> ReturnType { ... }`. Parameters and calls are positional; named arguments are not supported. Parameter types and the return type are explicit in the supported examples. `main` is the workspace entry function and takes no parameters; the tested forms return `Unit` or `Int32`. A block may use `return expression`; when a value is expected, its final expression is the block value.

```cat
fn add(left: Int32, right: Int32) -> Int32 {
    left + right
}

fn main() -> Int32 {
    val total = add(20, 22)
    println(total)
    return 0
}
```

Function types, closures, broad generic function surfaces, and arbitrary ABI combinations are outside this bounded reference unless a named fixture covers them. Direct calls, the signatures used by ownership/scoped tests, and the native paths above are supported.

`if` and `pick` values may be passed directly as call arguments; no intermediate `val` is required. Concrete parameter types still guide branch and literal checking. The dynamic parameter of builtin `print`/`println` supplies no expected type, so its argument must infer its own type. The [inline composition regression](tests/codegen/native/fixtures/revise_inline_value_composition.cat) covers direct and nested branches, `UInt8` parameters, typed tuple/array arguments, terminating branches, and owned `String` cleanup.

Builtin `print` and `println` require exactly one argument and only accept the current native runtime's scalar, string/slice, buffer, and pointer-handle domains; this is not general aggregate formatting. `Unit`, tuple, array, range, shape, choice, and `Float128` values are rejected at the argument's source location before LLVM/native generation. Unsupported print arguments must not merely pass `check` and fail later at the LLVM compiler or linker. A `Never` argument may terminate without making the print call. The [rejection matrix](tests/semantic/run_inline_value_errors.py) checks diagnostics, source locations, and absence of generated artifacts across `check`, MIR, LLVM, and native build. This boundary does not prohibit supported aggregates as arguments to ordinary typed functions.

## Operators and expression boundaries

The implemented expression subset includes arithmetic, comparisons, `not`/`and`/`or`, indexing, ranges, direct calls, assignment/compound assignment in tested forms, and `if`/`pick` values. The [operator A–B slice](changelog/2026-10-11-v0.2-operator-groups-a-b.md) establishes the following relative precedence, from stronger to weaker:

| Group | Forms | Rule |
| --- | --- | --- |
| Unary | `-`, `not`, `~` | Right-associative; `~` requires an integer |
| Multiplicative | `*`, `/`, `%` | Left-associative; `%` requires integers |
| Additive | `+`, `-` | Left-associative |
| Shift | `<<`, `>>` | Left-associative; integer operands of one type |
| Bitwise AND | `&` | Left-associative; integer operands of one type |
| Bitwise XOR | `^` | Left-associative; integer operands of one type |
| Bitwise OR | `\|` | Left-associative; integer operands of one type |
| Comparison | `==`, `!=`, `<`, `<=`, `>`, `>=`, `is`, `in` | Chained comparisons are rejected |
| Logical AND | `and` | Short-circuit |
| Logical OR | `or` | Short-circuit |

An owned temporary cannot be discarded: neither as a bare statement nor as the final expression of a statement block whose value is thrown away (`if`/`pick` branch, `loop`/`scan` body), where no drop would run and the allocation would leak. Bind it to a name, use it as a value, or write `val _ = ...` to drop it explicitly. A negated integer literal must fit its target type as a signed value: `-1` in a `UInt8`/`USize` context is rejected rather than wrapping to the maximum, while `-0`, signed minima (`-128` as `Int8`), and negated float-context literals remain valid; use an explicit `as` cast for deliberate wrapping.

Assignment is a statement, not a chainable value expression. `+=`, `-=`, `*=`, `/=`, and `%=` have supported identifier/field paths, with a separate bounded mutable `Span[Int32]` indexed path; `&=`, `|=`, `^=`, `<<=`, and `>>=` follow the same paths for integer targets. Bitwise operators `&`, `|`, `^`, `~`, `<<`, and `>>` (Setya, 2026-12-19) require integer operands of one type and yield that type; they bind tighter than comparison, so `a & b == c` means `(a & b) == c`, unlike C. A shift count that is negative or at least the type width is a non-recoverable runtime defect in every mode: stderr receives `fatal: shift count is negative or at least the integer width; the shift count must be smaller than the width.`, followed by a newline, and the process aborts with a nonzero status, without passing an invalid count to LLVM. `>>` is arithmetic on signed types and logical on unsigned types. Bool, Char, and float operands are rejected in `check`; use `and`/`or`/`not` for Bool logic. Postfix `!` and a complete overload system must not be inferred from the approved future operator table; `as` casts are implemented for numeric targets (see Modules and workspaces below). `in` and ranges have their own implemented slices. Unsupported operand/type combinations remain errors rather than implicit conversions. Evidence: [`revise_bitwise_operators.cat`](tests/semantic/fixtures/revise_bitwise_operators.cat), [`revise_bitwise_is_annotation.cat`](tests/codegen/native/fixtures/revise_bitwise_is_annotation.cat), and the overshift defect suite `tests/codegen/native/run_shift_defect_tests.py`.

Built-in integer `/` and `%`, including the supported `/=` and `%=` paths, check the evaluated divisor before division or remainder, for `Int8`–`Int128`, `UInt8`–`UInt128`, `USize`, and the `Int`/`UInt` aliases. A zero divisor is a non-recoverable runtime defect: stderr receives `fatal: integer division or remainder by zero; the divisor must be nonzero.`, followed by a newline, and the process aborts with a nonzero status. No result is produced, execution does not continue, and there is no stack unwinding or promised destructor cleanup. The numeric exit code is platform-dependent. This also applies to literal or locally constant zero expressions when executed; an unevaluated short-circuit operand or branch does not fail. Static initializers still require a single literal, so a static arithmetic expression is rejected at compile time by the existing rule.

The product default is `llvm-direct-lld` (direct LLVM construction, IR runtime, in-process LLD, no external clang) on GNU/Linux x86_64; `--native-backend=clang` is the explicit legacy path. There is no selectable debug/release language profile. Its signed `MIN / -1` result wraps to `MIN`, and `MIN % -1` is `0`, including compound forms, without passing an invalid pair to LLVM `sdiv`/`srem`. This is the pre-decision behavior: PRD section 22 (Setya, 2026-12-19) decides overflow panics in all modes including release, with explicit `checked_*`/`wrapping_*`/`saturating_*` methods, superseding the release-wrapping policy; that decision is **not yet implemented**, so the wrapping behavior described here is current implementation, not the decided contract. There is still no selectable debug/release language profile: building the compiler itself with CMake Debug or relinking its IR at `-O0` does **not** select a Cat debug profile. No profile flag or debug/unwind implementation is added here. Floating-point division retains IEEE-754 behavior without integer guards; valid `Float32`/`Float64` arithmetic remains unchanged. `Float128` lowering remains outside the supported backend subset. Custom operator methods are not changed. See the [integer division/remainder change](changelog/2026-10-18-integer-division-by-zero.md) for evidence and boundaries.

`..` creates an exclusive range and `..=` an inclusive range. `in` and `scan` require compatible element and endpoint types. `if` used as a value requires `else`, and all reachable branch values must have a compatible type. `pick` used as a value must be exhaustive. The implementation supports the tested short-circuit and ownership boundaries; arbitrary expression combinations, dynamic dispatch, and a complete operator-overload library are not promised.

`loop { ... }` repeats unconditionally; `loop condition { ... }` repeats while its condition is true. `stop` exits and `skip` advances to the next iteration. `scan item over iterable` visits a supported iterable — only Range, `Array[Int32/UInt8/Id[T], N]`, `Vec`/`Span` over plain scalar or Id[T] elements (Bool, Char, every integer width, USize, Float32, Float64), and `Str`; scanning any other parameterized type (Maybe, Result, Anchor, Set/Map/Queue, shapes) is a semantic error. The optional second binding in `scan item, i over iterable` is its zero-based `USize` index. Comparisons: numeric scalars and `Char` support all comparison operators; `Bool` and `Str` support `==`/`!=` only; aggregates, `String`, `Span`, `Unit`, and collections have no comparison operators (a custom `equal` method must return `Bool`; a custom `compare` method must return `Int32`, whose sign decides `<`/`<=`/`>`/`>=`). Char arithmetic (`+`, `-`, `*`, `/`, `%`, unary `-`, compound assignment) is rejected: Char is a Unicode scalar value, not an integer. Stored `Unit` values (binding, parameter, field, payload, tuple/generic element, borrow) are currently rejected and `Unit` is a function return type only in the implementation; PRD section 22 decides `Unit`/`()` is a storable value and a function without a return type returns `Unit` — decided, not yet implemented. `static` supports Bool, Char, Str, every integer width, USize, Float32, and Float64 with a literal initializer (including a negated numeric literal); other static types are semantic errors. A borrowed fixed array constructs a span with `borrowed.span()` (`Span[Int32]`/`Span[UInt8]`/`Span[Id[T]]`); returning a Span derived from a local array is rejected, and there is no implicit Array-to-Span coercion.

## Shapes, choices, and casing

A nominal shape is declared with `shape Name { ... }`. Its literal form (`Name { field: value }`) is restricted to the module that defines the shape; callers use the tested constructor/API form such as `Name.new(...)` when available. Borrowed fields are not permitted in ordinary shapes. A `choice` uses lowercase user-defined variants, while `Result` and `Maybe` retain the fixed capitalized variants `Ok`, `Fail`, `Some`, and `None`. Choice payloads are positional only (Setya, 2026-12-19): `choice Shape { circle(Float64), rect(Float64, Float64), none }`. A named payload in the declaration (`circle(radius: Float64)`), in a pattern (`circle(radius: value)`), or at construction (`circle(radius: 1.0)`) is rejected with a coded diagnostic pointing at the positional form; when a payload needs named fields, wrap it in a shape (`circle(Circle)`). Arguments in general are positional, and named arguments are rejected by name. `value is variant` tests which variant a choice value holds and yields `Bool` without binding the payload or consuming the value; the left side must be a choice (including `Result`/`Maybe`) declaring that variant, a binding form (`value is circle(radius)`) is rejected with a hint to use `pick`, and `is` has no ref-identity meaning. Evidence: [`revise_choice_positional_payload.cat`](tests/semantic/fixtures/revise_choice_positional_payload.cat), [`revise_is_operator.cat`](tests/semantic/fixtures/revise_is_operator.cat) and their negative companions.

Annotations start with `@` and the v1 list is closed (PRD section 15): only the compiler-builtin `@constructor`, `@test`, and `@deprecated` exist, none of them takes arguments, and an unknown annotation such as `@derive` or `@inline` is a coded error, never ignored; writing the name without `@` is also rejected by name. `@constructor` on a non-generic `shape` generates `Name.new(field, ...)` in the defining module (a hand-written duplicate `new` is the ordinary duplicate-method error; generic and view shapes are rejected by name for now). `@test` on a top-level `fn` marks a test entry point, so dead-code analysis does not report it as unused. `@deprecated` on a `fn` or method makes each call site warn (`warning[CAT0006]`). An annotation on the wrong kind of declaration is rejected with the correct target named. Evidence: [`revise_annotation_builtins.cat`](tests/semantic/fixtures/revise_annotation_builtins.cat), [`revise_annotation_deprecated.cat`](tests/semantic/fixtures/revise_annotation_deprecated.cat) and their negative companions.

Shapes with owned `String` fields retain recursive cleanup and whole-shape ownership transfer. Consuming an owned field through a projection, such as `val text = pair.first`, is rejected: per-field partial-move state and selective drop scheduling are not implemented. This boundary includes nested and temporary projections, owned method receivers, and owned operands of supported operator methods; method bodies are checked as well. Read or borrow the field, call `pair.first.clone()` for a separate owned `String`, or move the complete shape instead. Projections through a borrowed owner remain views, not ownership transfers. Plain-field reads and non-consuming owned-field access remain supported. Nested field assignment (`outer.inner.x = ...`) is not supported yet and is rejected with a hint to borrow the inner value first (`val inner = ref mut outer.inner`) or replace the whole inner field; a field and a method may share a name, with plain access reading the field and call syntax resolving the method. A `ref mut` view binding cannot be rebound to a different value. This is a compiler limitation, not a claim that the PRD forbids partial moves for shapes; it does not add shape destructuring.

Pattern names are interpreted from the expected type: in a `choice`, a name must be a declared variant, not an accidental binding; `_` is the catch-all. In other typed positions, a lowercase name can bind a value. Patterns are recursive in the tested forms: variant payloads take full patterns (`Ok(Some(inner))`, `Ok(None)`, `Ok((left, right))`, multi-payload `pair(Ok(inner), extra)`), a lowercase payload name still binds the whole payload (`Ok(inner)`), and exhaustiveness and unreachable branches are checked over the pattern matrix, with the missing case named in the diagnostic (for example ``Missing case: `Ok(None)` ``). There are no pick guards and no or-patterns; both are rejected by name. Tuple patterns remain plain concrete non-view fields only, and tuple fields cannot hold choice values yet, so a variant pattern inside a tuple pattern is not yet writable. See [nested pick patterns](changelog/2026-12-18-nested-pick-patterns.md).

Tuple literals, typed tuples, positional projections such as `.0`, nested destructuring, and recursive tuple `pick` patterns have implemented slices. Owned tuple cleanup is limited to the validated `Anchor` field cases; arbitrary owned nested aggregates are not implied. See [tuple cleanup](changelog/2026-10-11-v0.3-owned-tuple-cleanup-partial.md) and [nested destructuring](changelog/2026-10-14-v0.3-nested-tuple-destructuring.md).

## Arrays, ranges, and UTF-8 string views

`Array[T, N]` is a fixed-size array whose length is part of its type. The current supported element types are **`Int32` and `UInt8`** (plus `Id[T]` in the tested collection slice), not arbitrary `T`; PRD section 22 decides the element type is unrestricted, including drop types, with index-as-borrow and `replace` moving an element out — decided, not yet implemented. `[a, b, c]` infers the length when the elements agree; an annotation can provide the expected type. Indexing is bounds-checked, and the tested `scan item` and `scan item, i` forms iterate arrays. The index variable `i` is `USize` and starts at zero. Plain indexed stores are limited to local mutable fixed arrays; compound, global, and nested indexed stores are not generalized support.

`Range[T]` has matching endpoint type `T`; tested paths cover the signed/unsigned integer widths and `Char`. Character scans skip surrogate code points. Floating-point ranges and mixed endpoint types are rejected. String ranges are limited to `Range[Int32]` and use **byte offsets**: the normalized half-open start and end must be UTF-8 boundaries. Invalid direct string-range indexing triggers a runtime defect; `text.get(range) -> Maybe[ref Str]` returns `None` for invalid or out-of-range requests and `Some` with a borrowed view for valid ranges. Inclusive ranges normalize the exclusive end to `b + 1`. This is not a general collection slicing API.

```cat
fn sum(values: Array[Int32, 3]) -> Int32 {
    var total: Int32 = 0
    scan item over values {
        total += item
    }
    return total
}

fn main() -> Int32 {
    val values: Array[Int32, 3] = [7, 128, 255]
    println(sum(values))

    scan item, i over 0..=2 {
        println(i)
        println(item)
    }

    val text: Str = "AéB"
    println(text[0..1])
    println(text[1..=2])
    return 0
}
```

The fixed-array evidence includes [`revise_fixed_array.cat`](tests/codegen/native/fixtures/revise_fixed_array.cat) and [`revise_fixed_array_uint8.cat`](tests/codegen/native/fixtures/revise_fixed_array_uint8.cat).

`vec[a, b, c]` is the owned dynamic sequence literal for plain scalar or Id[T] elements only: Bool, Char, every integer width, USize, Float32, and Float64 (for example `Vec[Int64]`, `Vec[Float64]`, `Vec[Bool]`); `Span[T]` admits the same element boundary. Elements must have one matching type; integer literals adapt to the element type and are range-checked, and float literals infer `Float64` without a typed context. An empty `vec[]` needs a `Vec[...]` context from an annotation, parameter, or return type. Construction allocates the heap buffer once with `len == cap ==` element count (allocation failure aborts, as for `String`); `len()`, `is_empty()`, `capacity()`, bounds-checked indexing and indexed stores on mutable storage, `span()`, and `scan` work in both backends, and the buffer is freed exactly once on drop, including through shape fields, `Maybe` payloads, and `Anchor` payloads. Growth is ratified (Setya, 2026-12-19): `push(value)` on a `ref mut` receiver stores one element and aborts on allocation failure, `try_push(value) -> Maybe[T]` returns `None` when stored and `Some(value)` with the element back when allocation fails, and `pop() -> Maybe[T]` moves the last element out or returns `None` when empty and never panics; both `Maybe` results are must-use. Capacity grows geometrically (0 to 4, then doubling); `capacity()` is observable but its exact value is not a program contract, only `capacity() >= len()` is guaranteed. A popped element is moved out, never dropped inside the `Vec`; remaining elements drop exactly once in reverse order when the `Vec` drops (the current plain scalar and `Id[T]` element slice carries no drop glue, and the rule binds from the start). A live `Span`, including one reborrowed from the same `ref mut`, blocks `push`/`try_push`/`pop` through the ordinary exclusive borrow, because growth may reallocate. Other element types (owned, borrowed, generic, aggregate, nested `Vec`, or `Float128`), `set(...)`/`map{...}` literals, and `Vec` `truncate`/`clear`/`reserve`/`shrink_to_fit` remain staged and are rejected in `check` by name with a hint. A `Span` returned from a `ref Vec[...]` parameter keeps the caller's owner borrowed while the span binding is live. Evidence: [`revise_vec_literal.cat`](tests/codegen/native/fixtures/revise_vec_literal.cat), [`revise_vec_plain_scalars.cat`](tests/codegen/native/fixtures/revise_vec_plain_scalars.cat), [`revise_vec_span_return.cat`](tests/codegen/native/fixtures/revise_vec_span_return.cat), [`revise_vec_push_pop.cat`](tests/codegen/native/fixtures/revise_vec_push_pop.cat). The UTF-8 boundary evidence is in [`revise_str_range_views.cat`](tests/codegen/native/fixtures/revise_str_range_views.cat) and its negative companions; that fixture does not establish `Span` behavior.

## `Result`, `Maybe`, `try`, and `pick`

`Result[T, E]` has `Ok(value)` and `Fail(error)`; `Maybe[T]` has `Some(value)` and `None`. Both are must-use: ignoring them as bare statement values is rejected. Handle them, bind them, or explicitly discard them. `try` is permitted only as the initializer of a `val` and its operand must be `Result`.

The shorthand `val value = try expression` requires the enclosing function to return `Result` with an **identical error type**; it performs no implicit error conversion. In `val value = try expression else err { ... }`, the error is handled locally and the handler must terminate the current control path. The local handler is not subject to the shorthand's enclosing-error-type rule. Each `try` unwraps one `Result`; `var x = try ...`, `return try ...`, and nested expression chaining are rejected.

```cat
fn read_value(ok: Bool) -> Result[Int32, String] {
    if ok {
        return Ok(37)
    }
    return Fail(String.from("read-failed"))
}

fn use_value(ok: Bool) -> Result[Int32, String] {
    val value = try read_value(ok)
    return Ok(value + 1)
}

fn main() {
    val result = use_value(true)
    pick result {
        Ok(value) { println(value) }
        Fail(error) { println(error.as_str()) }
    }
}
```

Picking or `try`-ing an owned payload out of a borrowed `Result`/`Maybe`/choice value (`ref`/`ref mut` scrutinee or operand) is rejected: the branch binding would move data the owner still holds. Pick or `try` the owning value directly; borrowed scrutinees with plain payloads remain supported.

The complete ownership and local-error form is exercised by [`revise_try_contract.cat`](tests/codegen/native/fixtures/revise_try_contract.cat) and [`revise_try_owned_result.cat`](tests/codegen/native/fixtures/revise_try_owned_result.cat). `if` and `pick` value lowering and ownership joins are covered by [`revise_if_pick_values.cat`](tests/codegen/native/fixtures/revise_if_pick_values.cat).

## Modules and workspaces

A standalone `.cat` file can be checked or built directly. A workspace contains `claw.toml` (project name, version, edition, license, entry, and packages used) and exactly one root `main.cat`, declared as `entry = "main.cat"`; `main.cat` must not live in a subfolder and `fn main` must not be declared in any other file; directories below the root form namespaces. Each source file is one module. There is **no required `src/modules.cat` index**, and `main.cat` is entry-only: it cannot be imported and its `main` function is not an ordinary callable module function.

Legacy syntax (`realm`, `hold`, `slot`, `give`, `look`, `edit`, `when`, `otherwise`, generic `of`, `Rune` and other legacy type names) is not part of the language and is rejected. Export is `share` (`share fn`, `share shape`, `share choice`); only shared declarations can be imported. Imported shape/choice (enum) names must start with an uppercase letter. `work` names the workspace root: `import work.module.name`, `import work.module.{ name, Shape }`, and `import work.module.Shape` import shared items; every shared item is available under `work`. `as` is the import alias keyword and, with a type, the numeric casting operator (`value as Int64`; float-to-integer truncates toward zero and saturates at the destination bounds, with NaN becoming 0; integer-to-integer narrowing currently truncates; PRD section 22 decides an out-of-range narrowing conversion panics in all modes, not yet implemented). `Char` is not an `as` target: `Char.from(n)` takes a `UInt32` and returns `Maybe[Char]` (`None` for surrogates and values above U+10FFFF). Float comparisons follow IEEE-754, so `nan != nan` is true.

Imports are explicit and path-based. `import src.math as math_ops` imports the module at `src/math.cat` under an alias; `import super.{ sibling }` addresses a sibling module from a file in the same directory. An import alias must be unique in its file. A declaration is importable only when marked `share`; private declarations do not leak through an import. Imported names are used through the module alias, and unresolved paths, duplicate names, cycles, and visibility violations are errors. The workspace must have one valid root entry and must not define a second entry through an imported file.

The tracked module fixture is [`revise_module_aliases`](tests/semantic/fixtures/revise_module_aliases/), and the workspace checks are run by the frontend/native scripts. The fixture's two module files demonstrate explicit aliases and `share`; generated build artifacts are intentionally not part of this reference.

## Dead code (`CAT0301`)

Dead code is diagnosed with the stable code `CAT0301`, in English, with a tutor `= help:` line. In `check` and debug builds it is a non-fatal amber `warning[CAT0301]`; in a `--release` build it is an `error[CAT0301]` and the build is rejected before code generation, because release treats warnings as errors and dead code must be fixed first. The analysis is deliberately conservative — every diagnostic is provable from the AST alone:

- a statement after an unconditional `return`, `stop`, or `skip`, after an `if`/`else` or `pick` whose every branch leaves the block (a `pick` needs a `_` catch-all to prove coverage without type information), or after an endless `loop`/`loop true` with no `stop` that targets it: `unreachable code: this statement can never run because ...`;
- the dead branch of `if true` / `if false` (including `not` of a literal) and the body of `loop false`;
- a local `val`/`var` binding whose value is never read (a plain `=` assignment is a write, not a read; compound assignment reads): `unused variable '<name>': its value is never read`;
- a private top-level function unreachable from `main`, `share` functions, methods, contract methods, or static initializers — including a helper called only from other dead code: `unused private function '<name>': it is not reachable ...`.

`share` declarations, `main`, body-less foreign/contract declarations, and the `_` binding are never reported; renaming a binding to `_` is the explicit "intentionally unused" marker. Not covered, on purpose: unused parameters, pattern/scan/try bindings, unused shapes/choices/statics, constant conditions beyond Bool literals, and the inside of `raw` blocks beyond counting name uses there. Duplicate or already-covered `pick` branches are not `CAT0301`: semantic analysis rejects them as errors in every profile. Evidence: [`revise_dead_code.cat`](tests/semantic/fixtures/revise_dead_code.cat) (every reported form, plus the `share`/`_` exemptions) and [`revise_dead_code_clean.cat`](tests/semantic/fixtures/revise_dead_code_clean.cat) (no false positives) in the frontend suite, and the debug-warning/release-error/`claw run` contract in [`run_build_ux_tests.py`](tests/cli/run_build_ux_tests.py).

`claw run` prints the build `Completed` summary, then a green `     Running <binary path>` line on stderr (relative to the working directory when the binary lives under it, for example `target/debug/<name>` for a project), then the program's own output. Non-interactive stderr stays free of animation and ANSI.

## Backend and implementation boundary

The compiler has tested LLVM emission and native linking for single-file revised programs, root-entry workspaces, direct calls, arithmetic, tuples, fixed arrays, integer/character ranges, `Result`/`Maybe` control flow, scoped references, and `Anchor` paths named by the suites. The product default backend is `llvm-direct-lld` without external clang; it supports a defined subset of the language today and rejects anything outside that subset with a diagnostic naming what is unsupported, with no fallback. `--native-backend=clang` is the explicit legacy path and may compile a few forms the default backend rejects; that divergence does not widen the supported default subset. This document does not promise selectable debug/release profiles.

The PR #21 borrowed `Str` / owned `String` foundation is on this baseline. String literals are static borrowed `Str`; `String.from` explicitly copies into owned storage, `as_str` borrows from the owner, and clone/move/cleanup follow the tested [ownership slice](changelog/2026-10-17-str-string-ownership.md). Generic collection storage of `Str`/`String` remains rejected pending borrow/drop propagation. No implicit borrowed-to-owned conversion, interpolation, or arbitrary owned projection is implied. Per-slice labels and evidence are maintained in the [G2 inventory](design/FEATURE-STATUS.md).

The following remain bounded, incomplete, or staged: `Pool[T, N]` (decided 2026-12-19 as the inline, no-heap parallel of `Arena[T]` with an identical `alloc`/`try_alloc`/`get`/`get_mut`/`try_get`/`try_get_mut`/`reset` API and pool-full as OOM semantics, PRD section 22; not yet implemented and still rejected by name today; mixed-type bump remains rejected by design); general lifetime inference; borrowed fields in normal shapes; `ref mut[s]`; `Vec`/`Span` element types beyond plain scalars and `Id[T]`, `Array` element types beyond `Int32`/`UInt8`/`Id[T]`, `Vec` `truncate`/`clear`/`reserve`/`shrink_to_fit`, and the full `Map`/`Set`/`Queue` literal and method surfaces; Float128 lowering (v0.4); complete imported-workspace native coverage; broad raw/FFI lowering and the PRD `foreign c` declaration; threading, channels, macros, and self-hosting. The final Arena surface is implemented in the default and legacy backends: typed `Arena[T]`; `alloc` on a `ref mut` receiver returning an opaque plain `Id[T]` and aborting on OOM, `try_alloc` returning `Maybe[Id[T]]`; `get`/`get_mut` returning a direct `ref T`/`ref mut T` borrow, not a `Maybe`; `try_get`/`try_get_mut` returning `Result[ref T, ArenaError]` / `Result[ref mut T, ArenaError]`, never panicking, with the failure cause discriminated by an ordinary exhaustive `pick` on the payload-less built-in choice `ArenaError` (`StaleId`/`ForeignId`/`OutOfBounds`; `OutOfBounds` is not reachable through the safe surface); `reset` on a `ref mut` receiver dropping owned payloads in reverse allocation order, recursively for payloads containing their own `Arena[T]` (a nested `Anchor` payload is still rejected by name in sema); self-referential payloads through `Id[T]`; `Id[T]` stored in `Array[Id[T], N]`, `Vec[Id[T]]` and `Span[Id[T]]`; a stale or foreign `Id` as a logic bug (debug generation+tag panic, release bounds check only, never `None`, never memory-unsafe); `Pool[T, N]` decided but not yet implemented (above). `try_get_mut` exists by Setya's decision of 2026-12-19 19:13 WIB, mirroring `try_get`: it never panics, returns `Result[ref mut T, ArenaError]` with generation+tag checked in all modes, while `get_mut` panics on a stale id in debug because the caller guarantees validity. The normative contract is PRD section 21 and [`spec/memory_model/arena.md`](spec/memory_model/arena.md), with fixtures under `tests/semantic/fixtures/arena_final/`.

## Decided 2026-12-19, not yet implemented

PRD section 22 records Setya's thirteen final decisions of 2026-12-19 and the Arena revision as decided design. None of the following is implemented unless this document already describes it above as supported; do not read a decision as acceptance. Generic functions `fn f[T](...) with T: Contract` (checked at definition, monomorphized, explicit type arguments allowed) and generic `implements` with the orphan rule, overlap rejected at definition, and no specialization. Stdlib contracts `Show`/`Default` with checked `@derive(Show, Default)`; `Send`/`Sync` auto-derived, never manual, with threading after v1 (`Id[T]` unconditional, `Arena[T]`/`Pool[T, N]` following `T`). `Span[T]` construction `x.span(a, b)` (panic) and `x.try_span(a, b)` (`Maybe`), dataflow borrow checking as the specification (the lexical checker is scaffolding), and bounds checks in all modes. Unrestricted `Array[T, N]`/`Vec`/`Set`/`Map`/`Arena` element types including drop, dropped in reverse order, index as borrow, `replace` moving out. `foreign c` signatures only in code, `claw.toml` for linking only, with removal of the legacy `claw.toml` signature entries as a separate slice. Annotations require `@` and an unknown annotation is an error. Positional-only `choice` payloads, named fields via a shape wrapper (the parser currently requires named payloads, the opposite of the decision). Bitwise `& | ^ ~ << >>` above comparison in precedence, overshift panic in all modes, arithmetic `>>` for signed and logical for unsigned, and `is` only testing a `choice` variant for use with `pick`. Closures `|x| ...` capturing by borrow, `move |x| ...` taking ownership, escaping closures required to be `move`. F-strings `f"..."` with `{{`/`}}` escapes and a required `Show` contract, with **no format mini-language** (an explicit revision of the earlier `{expr:spec}` summary). `Char` as a Unicode scalar, `String` UTF-8 and not integer-indexable, `Unit`/`()` as a value. Overflow panic in all modes including release, division by zero panic, explicit `checked_*`/`wrapping_*`/`saturating_*`, safety checks kept in release, float IEEE without panic. `Pool[T, N]` as above. Char arithmetic remains undecided.

Future documentation changes must first be backed by implementation and tests, then recorded in a dated changelog entry. This reference intentionally describes the current supported subset rather than declaring v1 complete.
