# Builtin Method Dispatch

Builtin method dispatch is static and compile-time only; there is no hidden dynamic dispatch. For string range views, PRD §14 is the contract authority. The canonical PRD has no method inventory section; this document is the implementation audit, not evidence by itself. A method being listed in the PRD or registered by semantic analysis does **not** by itself mean LLVM lowering or native execution is supported.

## End-to-End Verified Slice

The following `Str` methods are exercised by Cat fixtures through semantic analysis, LLVM IR verification, and native execution:

- `len() -> USize`
- `is_empty() -> Bool`
- `starts_with(prefix: ref Str) -> Bool`
- `ends_with(suffix: ref Str) -> Bool`
- `contains(part: ref Str) -> Bool`
- `text[a..b] -> ref Str` and `text[a..=b] -> ref Str` for `Range[Int32]`
- `text.get(a..b) -> Maybe[ref Str]` and the inclusive `Range[Int32]` form
- `as_str() -> ref Str` (identity borrow, no allocation) and
  `to_string() -> String` (alloc+copy into owned storage), the
  conversion pair decided 2026-12-23; `String.as_str()` borrows
  the owner the same way and `String.clone()` is its owned copy

The direct admission (product default `llvm-direct-lld`, the only backend) admits the
same verified `Str` families plus `String.len/is_empty/capacity` and
`Span.len/is_empty`; registered-but-unlowered methods below stay
rejected there with an admission diagnostic.

String indices and range endpoints count **bytes** in the UTF-8 representation, not Unicode scalar values or grapheme clusters. The normalized half-open view must begin and end at UTF-8 boundaries: the start is `a`; the effective exclusive end is `b` for `..` and `b + 1` for `..=`. Thus an inclusive range's raw `b` may be a continuation byte when it names the final byte of a complete scalar (for example, the range covering both bytes of `é`). `..` excludes its end; `..=` includes it. Inclusive endpoints are widened to `i64` before adding one, so `Int32` maximum does not wrap; the effective exclusive endpoint must still be within the byte length. Direct range indexing defects on negative, reversed, out-of-bounds, or non-boundary effective endpoints; `get` returns `None` for those ranges and never defects. Valid ranges return a borrowed view from the receiver. These checks do not perform Unicode normalization, case folding, or whole-string UTF-8 validation.

Cat has no byte-position methods on text (Setya, 2026-12-20; old names removed from the active surface 2026-12-23): first/last questions are `starts_with`/`ends_with`, an explicit `scan byte over text`, or a byte-range view, and find/count/contains questions are `contains` or the same scan (fixture `revise_str_text_walk.cat`, exact debug+release). An unknown method on `Str`/`String` is the generic unknown-method diagnostic tutoring those forms; no removed name is registered or special-cased. `starts_with`/`ends_with`/`contains`/`is_empty`/`print` are live and native but, as recorded elsewhere, not yet ratified in writing — this cleanup does not ratify them.

The search methods use exact byte matching over the UTF-8 representation. Empty prefix, suffix, or search value matches; longer prefixes/suffixes and absent values do not match. This is not Unicode normalization, case folding, or grapheme-aware matching. Tests include an exact multi-byte UTF-8 search value and calls through borrowed `ref Str` parameters.

## Implementation Audit

| Receiver/methods | Semantic registration | LLVM/native status |
|---|---|---|
| `Str.len`, `Str.is_empty` | Registered | Existing native fixture covers them |
| `Str.as_str`, `Str.to_string`, `String.as_str`, `String.clone` | Registered (conversion pair, Setya 2026-12-23) | End-to-end on the default backend: `as_str` borrows without allocating (identity on a `Str`, bound to the same source — replacing/moving that owner while the view is live is rejected), `to_string` alloc+copies into an owned `String` free of its source; `String.to_string` is not a second spelling of `clone()` and is rejected with that tutor. Fixtures `revise_str_string_conversion.cat`, `revise_str_string_workspace/`, `revise_bad_str_as_str_*`, `revise_bad_string_to_string.cat` |
| `String.from` | Registered as staged for non-`Str` sources (Setya 2026-12-23) | `check` rejects every call by name (`CAT0006`): a `Str` argument (literal included) is tutored to `value.to_string()`, the one `Str`-to-`String` spelling; `Char`/`UInt8`/`Span[UInt8]`/`String` and wrong arity name the staged status because no non-`Str` source is ratified yet (UTF-8 validation/failure shape undecided; `String` copy is `clone()`). No MIR tag or backend path remains. Fixtures `revise_bad_string_from_*` |
| `Str.starts_with`, `Str.ends_with`, `Str.contains` | Registered | End-to-end verified in the current dispatch slice; lowered to bounded native runtime helpers |
| `Str.as_c_str`, `String.as_c_str` | Registered as staged; `check` rejects these calls by name | PRD section 15 example only: NUL-termination guarantee, interior-NUL policy and result ownership/mutability are not ratified, so no `raw CStr` value can be produced yet; no lowering in any backend (changelog 2026-12-23-foreign-c-cstr-seal) |
| `Str[Range[Int32]]`, `Str.get(Range[Int32])` | Registered/typed as borrowed `ref Str` and `Maybe[ref Str]` | End-to-end LLVM/native coverage for exclusive, inclusive, empty, byte-boundary, invalid-safe, and defecting direct ranges |
| `Span.len`, `Span.is_empty` | Registered | LLVM lowering branches exist and direct admission accepts them; `Array.span()` constructs `Span[Int32]`/`Span[UInt8]` from a borrowed fixed array and is executed through `main` on the default backend (2026-12-15 maturity pass); returning a Span of a local array is rejected |
| Unknown method on `Span` | Not registered; generic unknown-method diagnostic | Sub-spans are `values.span(start, end)` / `values.try_span(start, end)` on the owner (PRD section 22 point 4), never made from the span itself; the generic diagnostic tutors that, plus indexing/`scan` on the span |
| `Array.span(a, b)`, `Vec.span(a, b)`, `Array.try_span(a, b)`, `Vec.try_span(a, b)` | Registered arity-aware beside no-arg `span()` with element-shaped signatures (span/try_span borrow the receiver) | Half-open range view end-to-end on the default backend for any natively resolved element, owned included; `span(a, b)` out of range traps like index bounds in all modes (coordinator choice, not yet separately ratified), `try_span` returns `Maybe[Span[T]]` and never traps; the Maybe carrier keeps the owner borrowed; a Span never drops its elements |
| `Array.len`, `Array.is_empty` | Registered | Compile-time `N` from `Array[T, N]` on the default backend (never empty); plain/owned/field/ref/temporary receivers |
| `Array.replace(i, v)`, `Vec.replace(i, v)` | Registered with element-shaped signatures (replace takes `ref mut`) | Native on the default backend: Array and Vec over any natively resolved element (owned included); bounds-checked in every mode, old element moves out |
| `Vec.len`, `Vec.is_empty`, `Vec.capacity`, `Vec.span()` | Registered | End-to-end on the default backend for `Vec` over any natively resolved element (plain scalars, `Id[T]`, owned drop types; fixtures `revise_vec_literal.cat`, `revise_vec_plain_scalars.cat`, `revise_vec_owned_elements.cat`); element types that do not resolve natively are rejected by name at native admission (`Vec[Pool[T, N]]` resolves and lowers) |
| `Vec.push`, `Vec.try_push`, `Vec.pop` | Registered with element-shaped signatures on a `ref mut` receiver (ratified 2026-12-19, PRD section 2) | End-to-end on the default backend for any natively resolved element, owned included (fixtures `revise_vec_push_pop.cat`, `revise_vec_owned_elements.cat`): geometric growth (0 to 4, then doubling), exact `capacity()` not a contract, `push` aborts on OOM, `try_push` returns `Maybe[T]` (`None` stored, `Some(value)` on allocation failure), `pop` returns `Maybe[T]` (`None` when empty), both must-use, and a live span blocks growth through the ordinary exclusive borrow. The `try_push` OOM return and `push` abort are executed by LD_PRELOAD fault injection on the default backend over plain and owned elements (`native-alloc-fault`, fixtures `revise_vec_try_push_oom.cat`, `revise_vec_owned_try_push_oom.cat`) |
| Other `Vec` methods registered in semantic analysis (`has_capacity`, `reserve`, `shrink_to_fit`, `clear`, `truncate`) | Registered as staged; `check` rejects these calls by name with a hint pointing at push/try_push/pop | No lowering in any backend and no ratified contract yet, so they never pass `check` and fail in a backend |
| `Queue.truncate(USize)` | Not registered; `check` rejects these calls | No complete native implementation or defined element-destruction contract; `Queue` storage/codegen is also absent |
| `Map`/`Set`/`Queue` `len`, `is_empty`, `capacity`, `has_capacity`, `clear`, `reserve`, `shrink_to_fit` | Registered as staged; `check` rejects these calls by name | No storage representation or lowering; rejected in sema rather than failing in a backend |
| Collection literal `vec[...]` | Implemented end to end for any natively resolved element, owned/aggregate/nested included; empty `vec[]` needs a typed `Vec[...]` context | One heap allocation, `len == cap ==` element count, bounds-checked indexing, `scan`, move/drop on the default backend |
| Collection literals `set(...)`, `map{...}` and `Queue.new()` | `check` rejects these by name as staged | Set/Map literals and the undecided Queue form have no native lowering yet; `Vec`/`Set`/`Map` have no constructor names at all (PRD section 2, literals only), so an unknown associated name on them is the generic builtin-type diagnostic tutoring the literal |
| `Arena[T].new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/reset/len`, `Id[T]` `==`/`!=` | Registered with element-shaped signatures (`alloc`/`try_alloc`/`get_mut`/`try_get_mut`/`reset` on a `ref mut` receiver, must-use `try_alloc`/`try_get`/`try_get_mut`) | End-to-end on the default backend: `alloc` returns plain `Id[T]` and aborts on OOM, `try_alloc` returns `Maybe[Id[T]]`, `get`/`get_mut` return direct borrows, `try_get`/`try_get_mut` return `Result[ref T, ArenaError]` and never panic (generation+tag checked in all modes), owned payloads dropped exactly once in reverse allocation order (fixtures `compiler/claw_tests/semantic/fixtures/arena_final/`, OOM paths executed by `native-alloc-fault`) |
| `Pool[T, N].new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/reset/len`, static `POOL.take()` | Registered with the identical Arena signatures; capacity is a positive compile-time literal in the type, inline layout cycles rejected | End-to-end on the default backend: inline `{tag, generation, len}` header plus `N` payload slots inside the owner value, never heap-allocated like `Arena[T]`; pool-full aborts `alloc` / `None` from `try_alloc` (moved owned payload dropped exactly once), owned payloads dropped in reverse order at `reset`/scope exit, stale/foreign debug panic, `try_get`/`try_get_mut` discriminate `ArenaError` in all modes; `static` Pool with a no-drop payload is admitted through `take()` (the general exclusive-access rule for statics with mutating methods; second `take()` panics); a drop payload such as `Pool[String, N]` and `Unit` payload still rejected by name (fixtures `revise_pool_native.cat`, `revise_pool_basic.cat`, `revise_pool_field_param.cat`, panic/rejection companions) |
| Other archived section 31 APIs (for example `Vec.map/filter`, string transforms, and map lookup/update) | Archive inventory only; the canonical PRD has no method inventory and does not ratify these names or semantics | Planned; not claimed as supported. `Vec.push/try_push/pop` are implemented (row above) |

`Anchor.get()` and `Vec/Array.span()` have dedicated semantic paths. `Vec.span()` lowers on the default backend as the buffer pointer + length slice for any natively resolved element, owned included, and `vec[...]` constructs such a value with reverse-order outlined element drop glue; borrowed and Float128 elements are rejected in `check`. `vec`/`set`/`map` are reserved literal words: using one as a variable, parameter, or function name is rejected in `check` (field names such as `owner.map` stay allowed). Borrowing from `Vec` elements still requires a `Span`; growing or shrinking a `Vec` while a span is live remains rejected through the ordinary exclusive borrow. The canonical PRD (section 2) ratifies `push`/`try_push`/`pop` but does not define `truncate` behavior, particularly destruction of removed owned elements, so `Vec.truncate` and `Queue.truncate` remain unavailable rather than being accepted and failing during LLVM lowering.

## PRD Difference Requiring Design Reconciliation

PRD §14 defines range indexing as a receiver-borrowed `ref Str`, and `get(range)` as `Maybe[ref Str]`; this implementation adds that focused `Range[Int32]` vertical slice. Text sub-views are range indexing or `get(range)` only — there is no other public sub-view method on text, and an unknown method on `Str`/`String` is the generic unknown-method diagnostic tutoring search, `scan byte`, and byte-range views. This change does not modify PRD status and does **not** claim that all of §14 is complete.

## Dispatch Principles

- Methods resolve from the receiver type in semantic analysis.
- Receiver borrowing and view-return provenance remain explicit in ownership analysis.
- Add methods in vertical slices: semantic validity, ownership/borrowing, IR/LLVM lowering, native execution, and positive/negative tests.
- Keep unverified entries marked as planned or incomplete; do not equate semantic registration with end-to-end support.
