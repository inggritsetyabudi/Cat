# Canonical Cat syntax appendix (2027-01-02)

Basis: commit `2b81b550` (tree of main `7d051f12`) plus the claw-doc member lane (`///` above a contract method, share field, or choice variant attaches to that member; `claw doc` renders contract methods, contract-implementation methods, share fields, and variants under their owner with generic `implements` bounds spelled, through the `lib.cat` gate; the doc-comment entry widened, no new entry/status and no new syntax), the D5 collection-capacity lane (clear/reserve/try_reserve/shrink_to_fit on Vec/Set/Map/Queue, truncate on Vec/Queue only; the group 7 capacity entry rises R→N, 203 entries 133N/7C/61R/2?) plus the claw-doc method lane (`///` above a share method inside `implements` attaches to the method; `claw doc` renders every inherent share method of a share shape/choice under its owner with full signature, `///`, and `@since`/`@deprecated` dating -- all 33 ratified stdlib methods, through the `lib.cat` gate and per module; the doc-comment entry widened, no new entry/status and no new syntax), and before that the fast-opt main (PR #191) plus the stdlib surface ratification lane (75 ratified items stamped `@since` 0.4.0/edition 0.4, `append_show` removed, D16 renames, `File.size` fstat + reserved `seek_failed`, `args_lossy` Result, byte-range views widened to `Range[USize]`, `has_capacity`/`Map`/`Set`/`Queue` `capacity()` removed from the planned surface; no new entry/status and no new syntax), and before that the benchmark-label + Paw cache re-hash lane (PR #190) and the chars-count lane (PR #189) plus the Paw cache re-hash lane (locked cache contents re-hash against `paw.lock` at build/check time; no new entry/status and no new syntax), and before that the chars-count method union (text `len()` stays the UTF-8 byte count, `text.chars_count()` counts Unicode scalar values, stdlib `chars_count(text)`/`char_count(text)` functions removed; no new entry/status and no new syntax), the abstraction-surface lane (permukaan abstraksi, binary by name, chunk reads internal, separate spec; no new entry/status), the i76 union lanes (Paw graph identity; no new entry/status), and before that the i75 edition-naming correction on the i75 union — compatibility lane (compatibility editions in `claw.toml` — known editions `"0.3"`/`"0.4"` (named by language version while Cat is 0.x; annual names start at 1.0), absent defaults to current, unknown rejected — plus `@since(...)`/`@deprecated(...)` API dating gated at use sites with `CAT0120`/`CAT0118`/`CAT0121` and `claw doc` dating lines; one new group 10 C entry for `@since`, the `@deprecated` entry widened to the dated form, 202 → 203 entries 132N/7C/62R/2?), the i75 stdlib-package lane (the stdlib becomes the first official package `std` behind its `lib.cat` gate; extends the bundled-stdlib entry with no new entry/status and no new syntax) and the i75 duplicate-name lane (package identity is project.name, not folder name; duplicate project.name in the declared graph and duplicate module paths are tutored errors naming both paths; no new entry/status and no new syntax), the i74 Paw-hardening lane (source-form identity and adversarial fetch/lock/cache hardening; no new entry/status and no new syntax) and the i74 stdlib lane (extends the bundled-stdlib entry to `std.fs` `read_dir`/`metadata` with no new entry/status and no new syntax), the i74 release-warnings/DCE lane (warnings stay warnings in release; `CAT0301` wording only, no new entry/status and no new syntax); before that the i72 audit-fix lane (diamond path-dependency version assertions validated on every load, `claw doc` renders library-gate `share import` re-exports with origin `///` and follows the manifest entry; no new entry/status and no new syntax, 202 entries 132N/6C/62R/2?) and the i72 stdlib lane (extends the bundled-stdlib entry to `std.path` lexical operations, `std.fs` scalar path operations, and `std.process` `current_dir`/`exit` with no new entry/status and no new syntax, 202 entries 132N/6C/62R/2?; before that the i71 package lane (path dependency + `lib.cat` gate adds one group 1 N entry for `share import` re-export in a library root, 201 → 202 entries 132N/6C/62R/2?); before that i69; the i70 buffered-io lane on it extends the bundled-stdlib entry to `std.io` `BufferedReader`/`BufferedWriter` with no new entry/status and no new syntax, 201 entries 131N/6C/62R/2?; before that the i68 Drop lane adds one group 2 N entry for the builtin `Drop` contract, 200 → 201 entries 131N/6C/62R/2?; before that the i67 union — the
errno lane adds one group 9 N entry for the confined builtin
`errno()`, 199 → 200 entries 130N/6C/62R/2?, and the
process/io lane extends the bundled-stdlib entry to
`std.process`/`std.io` with no new entry/status and no new
syntax; before that the integrasi64 head and the integrasi65 union
on it — the stdlib lane adds one group 1 N entry for bundled
`std`/`core` import resolution to the Cat-written stdlib,
198 → 199 entries 129N/6C/62R/2?, the residual lane widens the
nested field assignment entry to nested tuple projections and
closes the call-result/returned-view scan, target side-scan, and
helper-after-caller dedup residuals with no new entry/status, and
the file I/O probe lane records foreign-boundary blockers with no
new entry/status; before that the integrasi64 union base —
integrasi63 plus the i62 CI flock diagnosis; the integrasi64
target lane, stage 4
bounded multi-version object index with eviction, changes no
entry/status, and the integrasi64 residual lane raises nested field
assignment R→N with side scans unconditional, span()/alias scan
places, and rare double-diagnostic dedup, no new entry; before that
the docs-English i52 language-only translation on i51, entries and
statuses then unchanged from the `2935c68e` reconciliation of
2026-12-28: i50 Queue head-offset perf lane on integrasi49 — Queue
representation a 32-byte header {ptr, len, cap, head} + threshold
compaction, push/pop amortized O(1), no new entry/status; i48 dense
holed Map/Set lane — Set/Map representation a 40-byte hashed header +
holes>live compaction, no new entry/status; integrasi 45 three-lane
union on CI-corrected integrasi 44, PR #150; synthesized-Default claim
audit + two-layer claim, perf/false-reject second sibling assign exact
+ `applyClaimSummary` without re-materialization, bench harness
compile+runtime baseline — no new entry/status; integrasi 44
three-lane union on integrasi 43; implicit claim invocation audit,
false-reject sibling assign/helper + progress exact, flat memo perf +
closure-bound regression — no new entry/status; integrasi 43
three-lane union on integrasi 42; store-through-carrier and forwarded
dispatch audit, false-reject Arena/Pool field reset by own
closure/chained generic dispatch/call-then-push sibling after
arm/wrap sibling Map literal with provably distinct keys/exact claim
depth to the parser nesting limit, persistent claim env aliases perf —
no new entry/status; integrasi 42 four-lane union on corrected
integrasi 41; dispatch/Span field store audit, false-reject
alias/insert-replace, slot-liveness perf, follow-up cross-method
self-store audit — no new entry/status; integrasi 41 three-lane union
on integrasi 40; branch Span evidence/store through Span binding
audit, false-reject builtin field of own closure, MIR delta perf — no
new entry/status; integrasi 40 five lanes; Span contract lane: the
contract-only `ref mut Span[T]` spelling, option A 2026-12-27, one new
N entry in group 7; integrasi 39 three-lane union widening the tuple
closure/dispatch entries with no new entry/status; integrasi 36 + the
Set[fn] option B decision under it; the integrasi 34 residual batch on
top of it widening the carrier closure entries with no new
entry/status: plain `fn` parameter provenance — a closure borrowing an
owner must not be paired with a callee input that may change that owner
before invocation/escape, including store/forward/generic/
container/method/maker parameters and pair summaries plus `share`
store effects; distinct sources, read-only, last-use, and disjoint
branches/fields stay exact, conflicts `CAT0202`; `fn` field/index
handle extraction is a guarded copy, writing through a `ref mut`
carrier capture to a `ref mut` parameter is `CAT0114`; implicit `fn`
provenance from a source parameter with no new syntax — a `move`
closure capturing a parameter carrier may legally return/store across
frames, the caller must not mutate/move/drop/reassign the source while
the closure lives, may-set union, hidden container/field/generic
provenance, static/global stores rejected, cross-module `share`
deterministic, unprovable recursion/ambiguity `CAT0202` with an
owning-capture tutor; the ratified design decision of 2026-12-26:
"as_c_str raw/foreign borrow only, interior NUL Result, CStr return
rejected, link libraries in claw.toml" — `Result[raw CStr, CStrError]`
confined, `[link] libraries` validated; return/callback/variadic/
search path stay rejected by name). The counts are recomputed
mechanically from the entries and the G2 ledger from its Label column;
no status is changed without probe/gate evidence. This appendix is the
canonical repository document for per-syntax-form status; it does not
replace [SPEC](../../spec/SPEC.md) as the language reference, the PRD
as design decisions, or [STATUS](../compiler/STATUS.md) as the
implementation-status summary. Its count table is guarded mechanically
by `compiler/claw_tests/docs/check_syntax_appendix.py` (run in the doc
tests) so entries and the count table cannot drift apart silently; the
same checker rejects a stale header: every basis mention before the
Delta section must match this Basis line, and a commit after the basis
that touches the appendix without changing the Basis line in the same
commit is rejected when git history is available (a slice that changes
entries raises the basis to its own slice base).

Status codes: **N** = native proven (lowering + native execution by
the sole `llvm-direct-lld` backend, per the sources); **C** =
check-staged (passes check/sema/HIR/MIR/LIR, native not yet/staged by
name in admission); **R** = rejected by name (a named diagnostic, not
a silent hole); **?** = not yet verified from the sources read. Mixed
entries are split per boundary whose sources differ; an entry's status
is the status of the boundary written in the form column, not a claim
about every combination of that form.

Source shorthands: SFI =
[syntax-form-inventory.md](../compiler/syntax-form-inventory.md);
FFI = [frontend-syntax-inventory.md](../compiler/frontend-syntax-inventory.md)
(F-* IDs); STATUS = [STATUS.md](../compiler/STATUS.md);
SPEC = [SPEC.md](../../spec/SPEC.md);
BM = [builtin-methods.md](../compiler/builtin-methods.md);
CL22 = changelog `docs/changelog/2026-12-22-*.md`,
CL23 = `2026-12-23-*.md`, CL24 = `2026-12-24-*.md`,
CL25 = `2026-12-25-*.md`, CL30 = `2026-12-30-*.md`, cited by name
(index: [changelog](../changelog/README.md)).
Staleness warning: FFI/SFI/SPEC rows that lagged STATUS/changelog on
native Array/Vec/Pool/f-string/closure and Phase 4 (FFI
F-TYPE-10/12/16, F-LEX-09, F-TYPE-18, F-EXPR-22; SFI Array/Vec/Span
and f-string rows; SPEC backend and closure/f-string rows) were
aligned on 2026-12-22 together with this appendix. Other inventory
rows may still lag; in this appendix status follows the newest
explicit source (STATUS/changelog/BM), and known lag is recorded, not
hidden.

## 1. Modules / share / import

Group concept: one file, one module; only `share` declarations cross
modules, imported per name (no qualified types).

| Form | Concept | Status | Source |
|---|---|---|---|
| file = module; `fn main()`/`-> Int32` only in the workspace root `main.cat` | single entry, cannot be imported/called | N | SFI Declarations; FFI F-DECL-21 |
| `share fn` / `share shape` / `share choice` | item export; non-share is private to the defining module | N | SFI; FFI F-DECL-11; STATUS Modules |
| `share contract Name { ... }` export-import (alias = same identity) | the contract crosses as itself + its manual implementations | N | CL22 share-contract-view-literal (`revise_cross_module_contracts` native 42/2); SFI |
| `share fn` inside an `implements` of a share shape/choice | the method is exported together with its type | N | FFI F-DECL-11; STATUS Modules |
| `import work.module.name`, `work.module.{ a, Shape }` | `work` = workspace root; shape/choice/contract must be capitalized | N | SFI; FFI F-DECL-15/16 |
| `import src.math as alias` | module/item alias, must be unique | N | SFI; FFI F-DECL-14 |
| `import super.{ sibling }` | import one level up, group braces required | N | SFI; FFI F-DECL-17 |
| `import std.string.{ StringBuilder, chars }` | bundled Cat-written stdlib as the first official package `std`: `stdlib/claw.toml` + root `lib.cat` gate re-exporting the public modules, loaded through the same package gate path as an external library (single-file and project alike, project `std/` never shadows, non-re-exported module files internal, missing module/item diagnosed by name, `import std` binds the gate, name `std` reserved, `core` reserved with no shipped modules and `std.fs` `read_dir`/`DirEntry`/`DirEntryKind` listing plus `metadata`/`Metadata` (i74, `revise_std_fs_readdir_metadata_native.cat` exact debug+release incl. symlink/dangling/non-UTF-8 trees, Linux x86_64 record/stat layout stated in the module)); `sys` root stays an opaque staged binding; public stdlib names ratified for 0.4 | N | CL30 stdlib-string-builder (`revise_std_string_builder_native.cat` + `revise_std_string_workspace/` exact debug+release, `revise_bad_std_*` frontend); same resolution carries `std.fs` File (i66), `std.process` args/env + `std.io` stdin/stdout/stderr (i67, `revise_std_process_io_native.cat` controlled argv/env/stdin exact debug+release+sanitizer), and `std.io` buffered `BufferedReader`/`BufferedWriter` (i70, `revise_std_io_buffered_native.cat` controlled stdin/stdout/stderr exact debug+release+sanitizer, EINTR fault injection, copy/private-field frontend negatives), and `std.path` lexical `join`/`parent`/`file_name`/`extension`/`is_absolute` plus `std.fs` scalar `exists`/`is_file`/`is_dir`/`create_dir`/`remove_dir`/`rename` and `std.process` `current_dir`/`exit` (i72, `revise_std_path_fs_process_native.cat` exact debug+release, exit status 7 pinned), no new syntax |
| cross-module shape/view literal | construction only in the defining module; outside via a `share fn` factory/`Type.new` | R | CL22 share-contract-view-literal; FFI F-DECL-06, F-EXPR-07 |
| non-`share` field accessed cross-module (read/write/borrow) | field private to the defining module | R | STATUS Modules; FFI F-DECL-05 |
| non-`share` `view shape` field read cross-module | view visibility exception: today reading a non-`share` field of a view from a cross-module factory passes `claw check` (workspace probe 2026-12-24, repeated 2026-12-25; by contrast a non-`share` field of an ordinary shape cross-module is rejected `CAT0110`), but its ratification has not been decided in a ratified design decision — status stays `?`, actual behavior recorded as-is | ? | STATUS Modules; CL22 share-contract residual |
| inherent `implements` on an imported type (orphan) | inherent blocks only in the type's defining module | R | STATUS Modules; FFI F-DECL-11 |
| qualified type `module.Name` (type/bound/literal/`api.Point.new()`) | not Cat syntax; import per name/alias, then the plain name | R | CL22 tutor-share-import; SFI Types |
| importing a private/nonexistent/wrongly-capitalized/`static`/re-export item | each cause rejected with its own fix tutor | R | CL22 tutor-share-import |
| `share implements` | an implements block is not an import item | R | FFI F-DECL-12; CL22 share-contract |
| `share fn` in a contract implementation | the implementation is exported as one unit; per-method share is a second way | R | CL22 share-contract |
| import cycle, duplicate alias, unresolved path | the module graph must be acyclic and resolved | R | FFI F-DECL-18 |
| `share import src.api.{ Point, make }`, `share import src.api as api` in a library root `lib.cat` | the package public API gate: only share declarations and share-import re-exports in root `lib.cat` are consumer-visible; internal submodules are not importable directly; path dependency `name = { path = "../name" }` in the one manifest `claw.toml` | N | i71 package tests (`run_package_tests.py` native exact, gate negatives) |
| re-export outside a library root (`share import` in app/internal module, importing through an intermediate module) | rejected by name tutoring the `lib.cat` gate; plain importing does not re-share | R | i71 package tests; CL22 tutor |

## 2. Declarations: val/var/fn/shape/choice/contract/static

Group concept: explicit typed declarations; `val` immutable, `var`
mutable, uninitialized requires definite assignment.

| Form | Concept | Status | Source |
|---|---|---|---|
| `fn name(params) -> Type { ... }`, omitted return = `Unit` | explicitly typed function, positional arguments only | N | SFI; FFI F-DECL-01 |
| last block expression = value (implicit return) | the tail expression is the block result | N | SFI (`revise_implicit_return.cat`) |
| `val name = expr` / `val name: Type = expr` | immutable binding | N | SFI Statements; FFI F-STMT-01 |
| `var name = expr` / `var name: Type = expr` | mutable binding | N | FFI F-STMT-03 |
| `var name: Type` uninitialized | definite assignment: must be filled on every path before a read, no zero default; assignment in the conditional right operand of `and`/`or` (may not evaluate), a read after it is `CAT0200` | N | SPEC Bindings; STATUS Ownership; CL22 uninit (`revise_uninit_native.cat`); CL23 short-circuit DA |
| `val name: Type;` deferred, filled exactly once | exactly once on every path, then immutable; a deferred view acquires its borrow at that assignment | N | SPEC Bindings; STATUS Ownership (partial drop flag) |
| possibly-uninitialized read / `val` filled twice | `CAT0200` possibly-uninitialized, distinct from maybe-moved `CAT0201` | R | SPEC Bindings; STATUS Ownership |
| uninitialized declaration never filled | `warning[CAT0301]` in every profile, release included | R | SPEC Bindings |
| `val _ = expr` | explicit discard, owned dropped exactly once | N | SFI; FFI F-STMT-01 |
| `val (a, b) = tuple` destructuring (nested) | unpacks a concrete plain tuple; owned/view boundaries rejected by name | N | SFI; FFI F-STMT-04 |
| `shape Name { field: Type }` | nominal product type; borrowed fields forbidden in an ordinary shape | N | SFI; FFI F-DECL-05 |
| `view shape Name[s] { field: ref[s] T }` | locally scoped borrow-carrying shape | N | SFI; FFI F-DECL-06 |
| `choice Name { variant(Payload), ... }` | sum type, user variants lowercase, positional payloads only; payload-less variants (all/mixed) native in annotated bindings/parameters/returns/shape fields/Vec-Array-Map elements/pick/`is`/derive Show, a comparison operand `color == green` takes its expected type from the other choice operand, collection-literal elements (`vec`/`Array`/`set`, `map` keys/values in separate pools) from the sibling element that determines the element type, a `pick` scrutinee from its branch patterns when exactly one visible choice is consistent with the patterns and the scrutinee case (`pick green { green { ... } red { ... } blue { ... } }`; an ambiguous name is selected by another pattern, generic choice type arguments are bound by nested patterns/bare payloads/concrete payloads, nested `if`/`pick` scrutinees/generic calls and cross-module `share` choices included), a `try` operand from the `Result` determined by the declared binding type, the propagated failure type, and the `Ok`/`Fail` payloads, a method receiver when method/arity/arguments/expected result select exactly one candidate (`green.show()`, `none.code()` vs `none.code(5)`, `none.label()`; a collection-literal element only when the method binds its element, `vec[green].len()` stays rejected), the left operand of `is` together with its tag (`none is other` vs `none is level`), closure bodies/returns from the expected `fn`/sibling closures/sibling returns/generic bindings (`apply` with a bare closure and a concrete fallback, a bare return beside a concrete return), both comparison/operator operands (`green == red`, `green + red`, a typed operand forwarding the method parameter type), `Show` positions (`println(green)`, f-string), and an expected type forwarded through index/closure call (`vec[green][0]`, a direct literal closure call); a bare case name with no unique determiner (including a scrutinee with no determining/ambiguous pattern, an ambiguous receiver/`is`/comparison/`Show`, a closure with no binder, and a generic type argument bound by nothing) is rejected with one root `CAT0116` naming its candidates + an annotation tutor (not `Undefined variable`, not a cascade per nested case), a cross-choice mismatch is `CAT0101` naming both sides, an unknown method/tag on a single candidate is `CAT0103`, wrong capitalization is named with its exact spelling, a local variable sharing a case name always wins | N | SFI; FFI F-DECL-07; CL24 choice-payloadless (`revise_choice_payloadless_native.cat` exact debug+release + 4 bad bare-variant/carrier fixtures) |
| named choice payload (declaration/pattern/construction) | rejected + a wrap-in-shape hint | R | SFI; FFI F-DECL-07 |
| borrowed choice payload (`ref`/`Str`/`Span[T]`, including nested `Maybe[Span[T]]`/`Maybe[Str]`/`Result[ref T, ArenaError]` and a second payload) | choice payloads must be owned like ordinary shape fields; borrows are not tracked into a choice, so rejected `CAT0114` with a store-owned/keep-local tutor | R | CL23 choice-span-payload (`revise_bad_choice_span_payload.cat` + 3 similar fixtures) |
| `contract Name { fn ... }` signatures only | behavior contract; a method body is not a default method; the contract declaration itself is not a native form (its implementations' method dispatch is N in the `implements ... with Contract` row) | C | FFI F-DECL-08 (MIR has no contract-declaration representation, only a `contract=` tag on fn/call; `claw mir` probe 2026-12-25) |
| method body inside a `contract` | implementations belong in `implements` | R | FFI F-DECL-08 |
| `implements Name { fn ... }` (`self`/`self: ref`/`ref mut`) | inherent/contract methods, static dispatch | N | SFI; FFI F-DECL-09 |
| concrete `implements Name with Contract { ... }` | contract implementation for a concrete type | N | SFI; STATUS Modules (cross-module native) |
| `implements Name with Drop { fn drop(self: ref mut) { ... } }` | builtin cleanup contract (i68): only a normal shape in its defining module; compiler-called exactly once per owned value (scope reverse order, move receiver, assign-over, field/index store, early return/`try`/loop/`skip`/`stop`, maybe-moved/deferred, every container), user drop before fields in declaration order, generic impl per concrete instantiation, `T: Drop` bound, cross-module share; explicit `drop()` `CAT0109`, never plain-copy, never static, whole-`self` replacement in drop rejected, defect in drop aborts named with no unwinding; `std.fs` `File` close-on-drop, `std.io` `BufferedWriter` flush-on-drop (i70) | N | `revise_drop_native.cat` + `revise_drop_container_native.cat` + `revise_drop_generic_native.cat` + `revise_drop_workspace/` + `revise_std_fs_close_on_drop_native.cat` exact debug+release+sanitizer, `drop-panic` debug+release, `native-drop-ulimit` 5000 open/drop under `ulimit -n 64`, `revise_bad_drop_*` frontend negatives; changelog 2026-12-31-i68 |
| `static name: Type = literal` scalar whitelist | program constant Bool/Char/Str/Unit/integer/USize/Float | N | SFI; FFI F-DECL-13 |
| `static` `Pool[T, N]` drop-free payload + `take()` (including in a closure body) | exclusive access once per program lifetime, atomic flag, second panics; the static is not captured by the closure, the outlined body names the module static directly like a named `fn`, a same-named local binding stays a normal capture | N | STATUS Arena final; BM Pool; `revise_static_closure_take_native.cat` exact, integrasi 29 batch |
| `static` of another type / non-literal initialization / Pool drop payload | a static is never dropped, so a drop payload is invalid | R | SFI; STATUS Arena final |
| body-less top-level `fn`/implements method | body-less is legal only for contract methods + `foreign c` | R | FFI F-DECL-02 |
| named argument in a call | positional calls only, wrap-in-shape hint | R | SFI; FFI F-DECL-01 |
| reserved builtin type name declared by the user | Arena/Id/Vec/Result etc. reserved | R | FFI F-DECL-22 |
| doc comment `///` above a declaration, a `share import`, or a member inside an `implements`/`contract`/`shape`/`choice` body | top-level/member data, `claw doc` Markdown (a share shape/choice/contract renders its public members -- inherent share methods, contract methods, contract-implementation methods as `Owner.method (Contract)`, share fields, choice variants -- with signatures under its heading, generic `implements` bounds spelled, undocumented members included by signature, private fields and private-contract implementations omitted; gate re-exports render with origin `///`; manifest entry decides the documented file; a `///` on a private member or with no following member warns `CAT0007`) | C | SFI; FFI F-LEX-02 (not a native form); i72 package/doc tests; doc-command member tests 2027-01-02 |
| comments `//`, nested `/* */` | ordinary lexical comments | N | FFI F-LEX-01 |

## 3. Types and generics

Group concept: explicit types with no lifetime on the surface;
generics checked at definition; slices 1-3 monomorphization native
for free fns and generic methods on concrete type arguments/receivers
including owned/aggregate, and closures mentioning a type parameter
are instantiated per concrete type argument (group 8).

| Form | Concept | Status | Source |
|---|---|---|---|
| `Bool`, `Char`, integers Int8..Int128/UInt8..UInt128, `USize`, `Float32`, `Float64` | closed-list scalars, ASCII capitalized variants + `Int`/`UInt`/`Float` aliases | N | SFI Types; FFI F-TYPE-01, F-LEX-04 |
| case-free builtin names: `int32`, `string`, `vec[int32]`, `result[int32, string]`, `arena[int32].new()`, `with T: show`, `@derive(show)` | all closed-list builtin types/contracts identical in any capitalization, one identity; `claw fmt` writes the lowercase form; user types stay PascalCase, capitalized imports unchanged (ratified design decision, 2026-12-23) | N | CL23 builtin-type-case (`revise_builtin_type_case_all.cat`, `revise_builtin_case_native.cat` exact) |
| `Float128` | known name, lowering staged v0.4 | R | SFI; FFI F-TYPE-03 (rejected by name in admission) |
| `Unit` return + stored `()` value (binding/field/collection element) | Unit value one way, 1-byte dummy slot in collections | N | FFI F-TYPE-02 (native exact 2026-12-21); STATUS Annotations |
| borrowed `Str` vs owned `String` | static borrowed literal vs owned move-only, no implicit conversion | N | SFI; FFI F-TYPE-04 |
| `ref T` / `ref mut T` | shared/exclusive borrow with no written lifetime | N | SFI; FFI F-TYPE-06 |
| scoped `ref[s] T` | borrow bound to a named scope | N | SFI; FFI F-TYPE-07 |
| `ref mut[s] T` | staged, not v1 surface | R | SFI; FFI F-TYPE-08 |
| tuple `(A, B)`, singleton `(A,)`, projection `.0` | anonymous product; owned aggregate cleanup bounded | N | SFI; FFI F-TYPE-05 (owned boundary named) |
| must-use `Result[T, E]`, `Maybe[T]`; `Ok`/`Fail`/`Some`/`None` | explicit error/optional, must be used | N | SFI; FFI F-TYPE-14 |
| integer/`Char` `Range[T]` | same-kind endpoints; float/mixed rejected | N | SFI; FFI F-TYPE-11 |
| `Anchor[T]` | stable owned heap cell, bounded payload | N | SFI; FFI F-TYPE-15 |
| `shape Name[T]`, `choice Name[T]`, user `Name[T]` | concrete generic instantiation; a nested literal needs an expected type | N | SFI; FFI F-TYPE-09 (expected-type boundary) |
| `fn name[T](...) with T: Contract` | bound checked at definition; called on a concrete scalar/owned/aggregate/text type argument + a builtin or user contract bound, monomorphized native, a closure mentioning a type parameter instantiated per concrete argument; carrier return from bound dispatch: the generic definition summary is conservative over all borrow-typed inputs, the exact source subset is proven per instantiation from the single implementation's body equations (non-source mutation legal, source mutation/move `CAT0202`/`CAT0201`, including generic impls/recursion/bound operators/cross-module share, and implementation field paths: a carrier proven to borrow `self.values` leaves disjoint fields and non-source arguments free to mutate, an alias of the borrowed field stays `CAT0202`; integrasi 30 batch `revise_borrow_field_disjoint_native.cat` exact debug+release); a return that can only possibly carry a borrow (`T`, `Maybe[T]`) proves its exact source from the body equations — `first[T](left, _) -> T` non-source mutation legal exact direct/wrapped/forwarded, source mutation `CAT0201`, an owned instantiation is not guarded by the conservative summary (integrasi 31 batch, `revise_borrow_generic_return_exact_native.cat` exact debug+release) | N | CL22 monomorph-scalar-native, monomorph-method-owned-native; CL23 monomorph-closure-native; CL25 borrow-return-contract-subset; FFI F-DECL-03 |
| `implements Box[T] with Contract with T: Bound` | orphan rule + overlap rejected, no specialization; a method called on a concrete receiver is monomorphized native (including a fixed impl argument `Pair[T, Int32]`); a generic method with its own type parameter (`fn id[T]` in inherent/contract) is staged, rejected by the parser `CAT0002` with an `implements`-block/top-level generic fn tutor, its surface not yet decided | N | CL22 monomorph-method-owned-native; SFI; FFI F-DECL-10 |
| `T.default()` on a generic parameter | inside a monomorphized generic fn/method it becomes the concrete builtin Default (including substituted `String`/`Vec[T]`) | N | CL22 monomorph-scalar-native, monomorph-method-owned-native |
| generic shape literal in a generic context (`Box { value: value }` with expected `Box[T]`) | the expected type names the type argument (generic `fn`/`implements` return, nested field, assignment target, explicit generic call argument); checked against the bound at definition, monomorphized native per concrete instantiation including an owned `T` field, `Pair[T, U]`, a `T` collection, cross-module share; with no expected type, or a type argument spelled in the literal, still rejected by name | N | CL23 generic-shape-literal-native |
| generic `@constructor` | today's path is a concrete constructor per instantiation, or a manual generic `fn new` building the literal | R | CL22 tutor-share-import |
| local annotation `val copy: T` / `Box[T]` in a generic context | rejected by name + inference tutor | R | CL22 tutor-share-import |
| `Self` outside contract/implements; bare names `Fn`/`Tuple` | the legal forms are `fn(A) -> R` and `(A, B)` | R | FFI F-TYPE-20 |
| user-written `Never` | internal type of a non-returning branch | R | FFI F-TYPE-17 |
| function type `fn(A) -> R` | typed function value, parameter/binding/field | N | SFI closure row; FFI F-TYPE-18 (partially native, see group 8) |
| `Send`/`Sync` derived automatically from contents | manual implementation rejected; threading after v1 | C | SFI derive row; STATUS Annotations |

## 4. Expressions / operators / auto-deref

Group concept: strictly typed expressions, overflow a defect in every
mode, access through `ref` with no `*` operator.

| Form | Concept | Status | Source |
|---|---|---|---|
| Bool/int literals (decimal/0x/0b/0o, `_`, suffix)/float/Char/string+escapes | literals range-checked against the target type | N | SFI Expressions; FFI F-LEX-05..08 |
| identifier, `self` | bound name with per-category capitalization rules | N | FFI F-EXPR-02, F-LEX-03 |
| field/method/index auto-deref through `ref`/`ref mut` | the borrow reads automatically, one way with no `*` | N | SPEC Bindings; CL22 auto-deref |
| plain auto-deref: scalar arithmetic/bitwise/unary/comparison + plain copy-out (initialization/assignment/return/argument/field/payload/element) | plain data copies out of a borrow (scalars of every width/Bool/Char/Unit and plain aggregates shape/Array/Tuple/Maybe/choice whose every part is plain), the borrow is not stored into a plain slot and the copied result slot is not a borrow carrier | N | CL22 auto-deref (`revise_auto_deref_native.cat` exact); CL25 fieldcopy (`revise_plain_copy_out.cat`, `revise_fieldcopy_native.cat` exact) |
| explicit `*value` deref | there is no deref operator, auto-deref tutor | R | SPEC Bindings; CL22 auto-deref |
| owned aggregate copy-out through a borrow (`return h.name` via `ref Holder`) | copying = moving out of borrowed storage | R | CL22 auto-deref |
| numeric `+ - * / %`; overflow/`MIN / -1`/division by zero a defect in every mode | `%` integer only; `MIN % -1` = 0 | N | SFI; FFI F-EXPR-10; STATUS Integer overflow |
| text `a + b` (`Str`/`String` both sides) | `+` does not join text: the joined result is new storage and cannot be a `Str` view of one of two sources; one root diagnostic `CAT0101` tutors the f-string `f"{first}{second}"` allocating an owned `String` (declare the result/return `String`), a one-source view (the operand/its span), and `view.to_string()` for an owned copy of one view; other arithmetic operators on text name the operator/type + tutor `==`/`!=`, `len()`, f-string | R | integrasi 29 batch (`revise_bad_text_plus_join.cat` one error; the legal pair `revise_text_join_native.cat` exact debug+release) |
| `Char` arithmetic | Char is a Unicode scalar, not an integer; open decision | R | SFI; STATUS Maturity pass |
| non-associative `== != < <= > >=` | numeric/Char all; Bool/Str equality only; chains rejected | N | SFI; FFI F-EXPR-11 |
| short-circuit `and` / `or` / `not` | Bool logic with ownership boundaries | N | SFI; FFI F-EXPR-09/11 |
| numeric unary `-x` | unsigned/Char negation rejected | N | SFI; FFI F-EXPR-09 |
| bitwise `& \| ^ ~ << >>` + compound `&= \|= ^= <<= >>=` | precedence above comparison; overshift a runtime defect in every mode | N | SFI; FFI F-EXPR-19 |
| `value is variant` | choice variant test → Bool, no binding/consumption | N | SFI; FFI F-EXPR-20 |
| numeric cast `x as Type` | target must be a plain numeric name; `Char` is not a target | N | SFI; FFI F-EXPR-13 |
| `x as ref T` / `x as Int64[Int32]` non-plain target | rejected by name spelling the full form + tutor | R | FFI F-EXPR-13 |
| safe integer conversion `x.to[T]()` → must-use `Maybe[T]` | `None` out of range; `to[Char]`/float rejected by name | N | STATUS Integer overflow; FFI F-BUILTIN-03 |
| `checked_*`/`wrapping_*`/`saturating_*` (add/sub/mul/div/rem/neg) | explicit overflow per user choice | N | STATUS Integer overflow; FFI F-BUILTIN-09 |
| range `a..b`, `a..=b`, `x in range` | same-kind endpoints, non-associative | N | SFI; FFI F-EXPR-12 |
| call `f(args)`, method `x.m(args)`, `Name.new(...)`, `Ok(v)` | positional static dispatch | N | FFI F-EXPR-15 |
| method receiver through a type/contract name `Point.get()` | receiver methods only on values; a `self`-less associated fn through the type | R | STATUS Modules; SFI method row |
| field `x.field`, nested `x.inner.left` (including through a borrow) | projection carries the real field address in the owner | N | SFI field row; STATUS Maturity pass Phase 1 |
| bounds-checked index `xs[i]`; `text[a..b]` UTF-8 view | collection index/Str byte range `Range[USize]` | N | SFI; FFI F-EXPR-14; BM Str |
| borrow `ref place` / `ref mut place` / `ref[s] place` | borrow of a place, not a temporary | N | SFI; FFI F-EXPR-08 |
| shape literal `Name { field: value }` in the defining module | complete construction checked by sema | N | SFI; FFI F-EXPR-07 |
| `print(x)` / `println(x)` one scalar/Str/String argument | bounded output domain; aggregate/Unit/Float128 rejected in the argument | N | SFI Builtin; FFI F-BUILTIN-01 |
| `Str.len/is_empty/starts_with/ends_with/contains/get(range)` | byte-based text methods, `get` never defects; an unknown method on `Str`/`String` (including the old byte-position names removed entirely on 2026-12-23) is the general coded error `CAT0103` (local/builtin typo; a method absent from an imported type's `share` surface is today coded `CAT0110` — the `CAT0110` vs `CAT0103` choice for that imported case is an open decision, recorded as-is and not decided here) with a `starts_with`/`ends_with`/`contains`, `scan byte over text`, and byte-range view tutor — not a special named rejection | N | BM; FFI F-BUILTIN-04; CL23 byte-method-surface-cleanup; CL24 diagnostic-unknown-method-code |
| `String.as_str/clone/len/is_empty/capacity` | explicit owned UTF-8; owned copy `clone()`, view `as_str()` | N | SFI Builtin; FFI F-BUILTIN-02; CL23 str-string-conversion |
| `String.from(...)` | only non-`Str` sources (ratified design decision, 2026-12-23); a `Str`/literal argument rejected `CAT0113` with a `value.to_string()` tutor, non-`Str` sources (`Char`/`UInt8`/`Span[UInt8]`/`String`) not yet ratified so staged by name, not silently accepted | R | CL23 string-from-staged (`revise_bad_string_from_*`); PRD §12 |
| `Str.as_str()` identity borrow, `Str.to_string()` owned copy | as_str allocation-free bound to the same source (owner mutation/move rejected); to_string alloc+copy free of the source, dropped once | N | CL23 str-string-conversion (`revise_str_string_conversion.cat` + workspace exact debug+release) |
| `String.to_string()` | not a second spelling of clone; tutor `clone()` / `as_str().to_string()` | R | CL23 str-string-conversion |
| `Char.from(UInt32) -> Maybe[Char]` | `None` for surrogates and > U+10FFFF | N | SFI Builtin; FFI F-BUILTIN-03 |
| postfix `x!` | rewrite/macro staged v1.x, generic rejection | R | SFI; FFI F-EXPR-21 (generic, not named — recorded as-is) |
| raw string, multiline string | not in v1 | R | FFI F-LEX-10; SFI f-string row |
| generic `of` | excepted in a ratified design decision (2026-12-20), the generic adjustment form not yet decided; today `of` is an ordinary identifier (`val of = 41` passes check, probe 2026-12-24 repeated 2026-12-25) and no generic `of` form is accepted/rejected by name (its generic form is the generic parse error `CAT0002`, probe 2026-12-25) | ? | SFI Keywords; FFI F-LEX-11 |
| semicolon statement separator | not Cat syntax | R | SFI Statements |

## 5. Control flow and patterns

Group concept: explicit flow with no exceptions; exhaustive `pick` is
the only pattern matching.

| Form | Concept | Status | Source |
|---|---|---|---|
| `if cond { } else { }` statement and value (else required for a value) | Bool branch, ownership join checked | N | SFI; FFI F-EXPR-17, F-STMT-15 |
| `loop { }`, `loop cond { }`, `stop`, `skip` | explicit looping, stop/skip targets checked | N | SFI; FFI F-STMT-10 |
| `scan item over iterable`, `scan item, i over iterable` | iterates Range/Array/Vec/Span/Str only; `i: USize` | N | SFI; FFI F-STMT-11 |
| `scope s { ... }` | scoped borrow region, escape rejected | N | SFI; FFI F-STMT-12 |
| `pick value { pattern { ... } }` statement and value | exhaustive, missing cases named, unreachable branches rejected; a borrowed scrutinee (`ref`/`ref mut`) binds an owned-containing payload as a read-only `ref payload` (plain payload copies, wildcard does not drop, the owner is guarded while the binding lives and intact afterwards), an owned scrutinee still moves/consumes; `try` over a borrowed owned-payload value stays rejected by name | N | SFI; FFI F-EXPR-18; `revise_pick_ref_owned_payload_native.cat` exact debug+release + `revise_pick_ref_*`/`revise_bad_pick_ref_*` fixtures; scrutinee reinitialization: payload-less/plain cases do not move the scrutinee, so a pick whose consuming case writes the holder back (`Maybe[Wrap[Pool]]`, WrapWrap, statement/expression) may legally be read again exact, with no/conditional write-back and a read inside the case stays `CAT0201` (integrasi 30 batch, `revise_pick_reinit_native.cat`); a remaining wildcard form covering only payload-less/plain variants is equally legal, a wildcard that can still hit an owned payload still consumes, `CAT0201` (integrasi 32 batch) |
| `pick` over a temporary/projection with an owned payload (`pick make()`, `pick table.remove(...)`, `pick run()` Result) | staged boundary named `CAT0201`, the same in check/validate/build: move the choice to a local variable first, then pick the local (legal pair exact); a plain-payload temporary, a borrowed `ref payload` scrutinee, and borrow carriers (`Result[ref mut Maybe[...], ArenaError]` from `try_get_mut`, `Maybe[ref Payload]` from `Map.get`) stay in the pick row above | R | integrasi 29 batch adversarial audit P2-4 (`revise_bad_pick_temporary_owned_payload.cat`, `revise_bad_pick_remove_temporary_owned_payload.cat`) |
| patterns `_`, binding, variant `Ok(v)`, nested `Ok(Some(x))`, tuple `(a, b)` | recursive exhaustiveness matrix | N | SFI pick patterns; FFI F-PAT-01..05 |
| literal pattern / guard / or-pattern | not Cat surface, rejected by name + hint | R | SFI; FFI F-PAT-06..08 |
| variant inside a tuple pattern | tuple fields cannot be choices yet | R | SFI; STATUS Pick patterns |
| `val x = try expr` | identical-type error propagation to a `Result`-returning fn | N | SFI; FFI F-STMT-05 |
| `val x = try expr else err { ... }` | the handler must end the path | N | SFI; FFI F-STMT-06 |
| `var x = try ...`, `return try ...`, chained `try` | `try` only as a `val` initializer, one `Result` layer | R | SFI Statements |
| `return expr` / `return` | exits the fn typed by the signature | N | SFI; FFI F-STMT-09 |
| direct/indirect fn recursion; main-thread stack exhaustion | native recursion with no per-call check; stack exhaustion = the named defect `fatal: stack overflow; ...` on stderr + exit 101 in debug and `--release` (SIGSEGV+sigaltstack handler, ratified design decision 2026-12-24), with no maximum-depth/unwinding/cleanup promise; a non-overflow SIGSEGV keeps its original behavior | N | SPEC (stack exhaustion paragraph); STATUS Stack-overflow guard; changelog `2026-12-24-stack-overflow-guard` |
| assignment `place = expr` ident/field/index | a statement, not a value; evaluation and old-value drop exactly once; an owned field through a `ref mut` owner, a field through an index `hs[0].s = ...`/`view[0].s = ...` on a `var`/`ref mut`/provably-mutable Span owner (the RHS may read the old field, a compound place is recomputed after an RHS that grows the Vec; a `val`/shared/read-only Span root stays `CAT0112`/`CAT0202`), and the whole pointee of a `ref mut` binding (`a = value`, plain `a = b` swap form) replace the declared slot, `a = ref mut y` rebind rejected, an owned pointee does not copy out | N | SFI; FFI F-STMT-07; CL25 fieldcopy (`revise_field_setter_ref_mut.cat`, `revise_fieldcopy_native.cat` exact); integrasi 29 batch `revise_index_field_assignment_native.cat` exact |
| compound `+= -= *= /= %=` ident/field/Span index | evaluate-once, overflow defect | N | SFI; FFI F-STMT-08 |
| compound index `a[i] += x` plain numeric Array/Vec | index evaluated once, bounds-check before the RHS | N | STATUS Fixed arrays |
| nested field assignment `outer.inner.x = ...`, nested tuple projection `pair.1.0 = ...` | stores through the place address on a `var`/`ref mut` owner, compound included, the old owned field/element dropped exactly once; a `val`/shared root stays `CAT0112`/`CAT0202` | N | SFI; FFI F-STMT-07; integrasi64 residual (`revise_i64_residual_native.cat` exact debug+release), nested tuple integrasi65 residual (`revise_i65_residual_native.cat` exact debug+release) |
| bare block `{ ... }` as a statement | the parser does not produce it | R | FFI F-STMT-14 (generic rejection) |
| dead code `CAT0301`: unreachable, unused binding/parameter/scan/pattern/try, unreachable private fn, unused import | warning in every profile, release included; LLVM DCE drops it from the release binary | N | SPEC Dead code; SFI dead code row; STATUS Dead code |
| dead code private shape/choice/contract/static, unread field, unconstructed variant | unified `CAT0301` reachability; share/view/derive-Show/Default provably excepted | N | CL22 dead-code-decls; SPEC Dead code |

## 6. Ownership / borrow / move

Group concept: single ownership, borrows with no written lifetime, the
compiler proves safety and tutors the fix.

| Form | Concept | Status | Source |
|---|---|---|---|
| owned value move, use-after-move `CAT0201` | the value moves once, use afterwards is a tutored error | N | STATUS Ownership; FFI F-TYPE-04 |
| shared `ref` vs exclusive `ref mut` borrow conflict `CAT0202` | one exclusive or many shared, path-based | N | FFI F-TYPE-06; STATUS Ownership |
| borrow ends at the carrier's last use (dataflow release) | owner mutation/second borrow/`Vec.push` after the view's last read is legal | N | CL22 borrow-last-use (`revise_borrow_last_use.cat` exact debug+release) |
| carrier rebind on every path (both `if` branches, every `pick` branch, loop/scan, the other branch returns/stops/dies, swapped-branch) | the rebind kills the old borrow on that path; earlier owner mutation is legal when no path reads the old view | N | CL22 borrow-reassign-kill; CL23 borrow-rebind-flow + scan-rebind-downgrade-temporary (`revise_borrow_rebind_flow.cat` + `revise_borrow_rebind_loop_flow.cat` + `revise_borrow_scan_rebind_nested.cat` exact debug+release) |
| carrier mentioned in a closure / outside loop-scan / pick-try inherited token | never released early (conservative) | R | CL22 borrow-last-use |
| shadowed carrier | stays a lexical reject (honest residual) | R | CL22 borrow-last-use residual |
| write through a scalar `ref mut` carrier | the borrow stays live while the carrier lives | N | STATUS Ownership (carrier evidence) |
| local carrier reborrow for one call | nested under its own borrow | N | STATUS Ownership |
| returning a `ref mut` view | rejected by sema `CAT0114` | R | STATUS Fixed arrays; FFI F-TYPE-06 |
| returning `ref Array[T, N]` | the result carries the caller's owner address (ptr ABI like a parameter); the owner stays borrowed while the view lives, returning a local view rejected by sema, `ref mut` stays `CAT0114`, a temporary `ref mut`→`ref` downgrade nested in another call is legal | N | STATUS Fixed arrays; CL23 ref-array-return + scan-rebind-downgrade-temporary (`revise_ref_array_return.cat` + `revise_downgrade_temporary_nested.cat` exact debug+release) |
| discarding an owned temporary / unused must-use | bind it or `val _ = ...`, preventing a silent leak | R | SFI; FFI F-STMT-16 |
| partial move of an owned field | an owned projection does not move partially | R | FFI F-EXPR-16 |
| `Span` from a `ref Vec` holding the owner | replacing the owner under a live span rejected by check | N | STATUS Vec/Span (`revise_vec_span_return.cat`) |
| owner mutation inside a `scan` over a collection/Str | the scan holds the owner's borrow token, `CAT0202` | R | STATUS Span range (closes a Str use-after-free) |
| MIR move/borrow gate (CFG dataflow second gate) | second liveness check; tracked: builtin/foreign/closure arguments/receivers, consuming pick/try scrutinees, scan borrows including parameter roots, field-path precision, carriers + their copies, pick/try inherited tokens, closure captures (multi-root), branch-merge may-sets, parameter/static-derived borrows, scan must-enter rebinds including nested in branches/pick/inner loop-scan (first-arrival liveness); a closure-call result borrow tracked as a capture+borrow-argument may-set (the owner-replacement conflict pinned fixture `revise_bad_closure_call_borrow_conflict.cat` rejected by `claw check` with the actual code `CAT0201`, probe 2026-12-25; the MIR gate also runs in `check` since the integrasi 18 batch), a method-result view rejected by the AST `CAT0202`, a static return does not borrow an owner; anonymous temporary projections + literal/temporary scans tracked rooted at the temporary slot (`$anon:%tN`, escape beyond the construct stays definite); untracked residual: sources with no provenance stamp | C | STATUS Ownership (not the primary checker); CL23 mir-dataflow-tracked-calls-scrutinee + mir-param-root-borrows + mir-borrow-provenance + closure-call-borrow-provenance + CL25 mir-anonymous-temporary-provenance |

## 7. Collections: Array/Vec/Span/Set/Map/Queue/Arena/Pool

Group concept: free-element collections including drop; Arena/Pool one
identical seven-method API through `Id[T]`; Set/Map/Queue semantics
decided in the ratified design decision of 2026-12-24
(`Hash`+`Equal`, insertion order, minimal surface) and accepted native
at that same day's integration gate (exact debug+release fixtures +
OOM fault-injection).

| Form | Concept | Status | Source |
|---|---|---|---|
| `Array[T, N]` literal `[a, b, c]`, index, scan, store, `len/is_empty` | fixed length part of the type, plain elements of every width + owned drop + zero-size (`Array[Empty, N]`, ratified design decision 2026-12-25) | N | STATUS Fixed arrays; BM Array; `revise_zero_size_containers.cat` exact debug+release |
| `Array[T, N]` element not resolved native | frontend tracked, admission rejects by name | R | SFI Array rows (element boundary) |
| `ref Array`/`ref mut Array` parameter (index/len/scan/span/store/replace) | the parameter carries the owner's address | N | STATUS Fixed arrays |
| `vec[a, b, c]`, type-context `vec[]` | Vec literal with natively resolved elements, one heap allocation | N | STATUS Vec; BM `vec[...]` |
| `Vec[T]` `len/is_empty/capacity/span/push/try_push/pop` | geometric growth; `try_push`/`pop` must-use `Maybe`; zero-size elements legal with an internal 1-byte dummy slot (2026-12-25) | N | BM Vec push; STATUS Vec growth + OOM fault-injection; `revise_zero_size_containers.cat` + alloc-fault `Vec[Empty]` |
| collection capacity family: `clear`/`reserve(additional)`/`try_reserve(additional)`/`shrink_to_fit` on `Vec`/`Set`/`Map`/`Queue`, `truncate(n)` on `Vec`/`Queue` only (D5 ratified 2027-01-01) | `ref mut` receiver; clear keeps capacity, publishes the empty state first, drops each live element/entry exactly once in reverse insertion order (holes skipped); reserve is additive and aborts on allocation failure like push/insert (USize-maximum fails deterministically and immediately), try_reserve must-use `Maybe[Unit]` (`None` = container unchanged); shrink_to_fit may reallocate, no exact capacity promised, failed shrink keeps the old capacity; truncate drops the tail exactly once, no-op at/past len; `Map`/`Set` truncate rejected by name tutoring remove/clear; Vec/Set/Map/Queue have no `new`/`from` constructor names; Set/Map are built by literal or empty through the `Default` contract (`Set[T].default()`/`Map[K, V].default()`, like `Vec[T].default()`), an unknown associated name = a generic error with a literal/default tutor; `Queue` is built with `Queue[T].default()` + `push` (decided 2026-12-24), a `Queue` literal staged by name and `Queue.new()` is not a Cat form | N | BM capacity rows; STATUS Vec/Set/Map/Queue; `revise_collection_capacity_native.cat` exact debug+release; alloc-fault try_reserve/reserve |
| `Span[T]` view, `len/is_empty`, index, scan, element store through a provably-mutable Span from `ref mut` (including `Span[fn]` and its copies, a `ref mut Span[fn]` parameter, and a plain Span/`Maybe[Span[T]]` call result whose every return path provably derives the Span from a unique `ref mut` source — local/generic/method/literal-closure forwarder, forwarding, two-source branches, recursion, `share` import with body evidence in the exported signature; including a `Span[fn]` a method derives from its own closure field, and other read/extract/view builtins over that field — `len`/`is_empty`/`capacity`/`contains`/`pop`/`remove`/`get`/`get_mut`/`try_get`/`try_get_mut` — exact, the element-capture guard still rejecting mutation of the captured owner before the last call; a `ref mut` alias to an own closure field/holder parameter and a Map/Arena `get_mut` payload parallel their direct forms — writable Span derivation + store, push/pop, element/slot assign — exact, sibling-field mutation while the alias/Span lives and two writable views stay `CAT0202`, integrasi 42 lane `revise_alias_bound_store_native.cat`) | borrow view with no element drop; `Span[Empty]` legal (2026-12-25); owner push under a live Span and store through a shared/plain/contract-dispatch Span without the spelling stay `CAT0202`/`CAT0112` | N | BM Span; STATUS Vec/Span owned; `revise_zero_size_containers.cat`; integrasi 29 batch `revise_span_fn_writable_native.cat` exact; integrasi 37 lane `revise_span_call_writable_native.cat` + `revise_imported_pair_span_workspace/` exact debug+release; integrasi 41 lane `revise_own_field_builtin_native.cat` exact debug+release; integrasi 42 lane `revise_alias_bound_store_native.cat` exact debug+release; integrasi 43 lane store claim/provenance through a `get_mut` payload, `ref mut Span[fn]` parameter, Span contract, and forwarded dispatch (nested helper/method/generic/import) keeps the same ultimate place as its direct form, legal pair exact debug+release |
| contract method `-> ref mut Span[T]` (ratified design decision 2026-12-27, option A), spelled back exactly in every implementation | contract-only spelling: an implementation must prove every return path derives the Span from a unique `ref mut` source (shared/mixed/plain `Span[T]` parameter/local owner rejected `CAT0109` with a tutor in the implementation; the spelling missing on either side is a tutored mismatch); generic bound/local/`share`-import dispatch yields a writable plain `Span[T]`, owner mutation/two live views/shared store stay `CAT0202`; the same form in an ordinary fn/inherent method stays `CAT0114`, does not become general syntax | N | PRD Span contract decision 2026-12-27; integrasi 40 lane `revise_span_contract_writable_native.cat` + `revise_span_contract_workspace/` exact debug+release, `revise_bad_span_contract_*` negatives |
| whole `x.span()` and bounded `x.span(a, b)`/`x.try_span(a, b)` | half-open view; `span(a,b)` traps OOB, `try_span` never traps | N | BM span(a,b); STATUS Span range (trap = a maintainer choice not separately ratified) |
| sub-span `Span.span(...)` | a sub-span from the owner, not from a Span; another unknown method on Span = a general error tutoring `span(a,b)`/`try_span(a,b)` from the owner | R | BM unknown Span method; STATUS Span range |
| `replace(i, v)` `ref mut` Array/Vec | takes the element out, bounds-check in every mode | N | BM replace; STATUS Span range |
| index as borrow, owned element move-out | an owned element is read through a borrow, leaves through `replace`/`pop` | N | STATUS Span range collection elements |
| borrowed/`Float128` element in Vec/Span | rejected by check by name | R | SFI Vec/Span rows; BM |
| `Set[T]`/`Map[K, V]` type + storage + shape field | hashed header `{ptr, live, cap, used, first_live}`, dense holed + holes>live compaction (40-byte frontend layout, native shape field; representation decision 2026-12-28, insertion-order semantics unchanged); keys must be `Hash`+`Equal` (builtin scalar/text/`Unit`, `@derive(Hash, Equal)` shape including with a `Unit` field, manual `implements`), `Float32/64/128` not keys, rejected with a tutor (ratified design decision 2026-12-24); a `Unit` key legal through a fixed-constant `Hash` + always-`true` `Equal` (ratified design decision 2026-12-24 closing PRD/spec-semantics conflict 11): `Set[Unit]` at most one element, `Map[Unit, V]` one key, insert replaces the value, a `Map[K, Unit]` value native | N | `revise_set_map_queue_native.cat` + `revise_smq_unit_hash_equal.cat` exact debug+release (Bag with Set/Map/Queue fields); PRD Set/Map/Queue + `Unit` `Hash`/`Equal` decisions 2026-12-24; zero-size key/element/value (`Set[Empty]` max one, `Map[Empty, V]` one key, `Map[K, Empty]`) native 2026-12-25 `revise_zero_size_containers.cat`; an owned-payload choice key (`String`) with manual Hash/Equal writable since pick-ref binds `ref payload` (2026-12-25), `revise_pick_ref_owned_payload_native.cat` exact debug+release, choice derive stays staged by name |
| `set(...)`, `map{...}`, empty `Set[T].default()`/`Map[K, V].default()`, Set/Map methods (`insert/get/get_mut/contains/remove/len/is_empty`, Set `scan` `ref T` / Map `entry: ref (K, V)`) | ratified semantics 2026-12-24: deterministic insertion order independent of hash/collision, a duplicate keeps the first key+position (Map replaces the value, returns the old must-use `Maybe[V]`; Set `insert -> Bool`, a duplicate argument dropped exactly once), `get(ref K) -> Maybe[ref V]` borrows the owner, `get_mut(ref K) -> Maybe[ref mut V]` on a `ref mut` receiver (ratified design decision 2026-12-26: the key stays read-only, the exclusive owner-bound borrow blocks insert/remove/move/reassign/another get/get_mut while it lives (`CAT0202`; owner move/reassign `CAT0201`), absent `None` must-use, order+stored key unchanged, the mutation visible to get/scan after the borrow ends; `Set` stays without `get_mut` because the element is the key, rejected by name with a remove+insert tutor; direct assignment `get_mut(...) = value` stays a separate deferred decision, rejected by name with a pick/binding tutor), a literal = sequential inserts, remove leaves a hole (holes>live compaction) and re-insert goes to the end, insert OOM aborts `fatal: collection allocation failed.` | N | `revise_set_map_queue_native.cat` + `revise_map_get_mut_native.cat` + `revise_map_get_mut_workspace/` exact debug+release; `revise_smq_set_map_queue.cat` check; alloc-fault Set/Map insert abort; changelog `2026-12-24-set-map-queue-hash-equal`, `2026-12-26-map-get-mut` |
| `Queue[T]` type, `Queue[T].default()`, `push/try_push/pop/len/is_empty`, front-to-back `scan` `ref T` | ratified semantics 2026-12-24 mirroring `Vec`: FIFO, `pop -> Maybe[T]` must-use, does not panic, `push` OOM aborts, `try_push -> Maybe[T]` returns the element on OOM without changing the queue; a `Queue` literal staged with a `Queue[T].default()` + `push` tutor, `Queue.new()` is not a Cat form; `Queue[Unit]` native exact with a dummy slot like `Vec[Unit]` (ratified design decision 2026-12-24 closing PRD/spec-semantics conflict 11; `revise_smq_unit_elements.cat`); zero-size `Queue[Empty]` native 2026-12-25 with the same internal dummy slot | N | `revise_set_map_queue_native.cat` + `revise_queue_head_native.cat` (32-byte head-offset + threshold compaction i50, push/pop amortized O(1)) exact debug+release; `revise_queue_try_push_oom.cat` fault-injection exact + alloc/free report; PRD decision 2026-12-24 + Queue representation i50 |
| `Arena[T].new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/reset/len` | homogeneous heap, `alloc` → `Id[T]`, OOM abort/`None`, reset drops in reverse exactly once; `Unit` and other zero-size payloads legal with the same dummy stride (Unit native since 2026-12-21, general zero-size 2026-12-25) | N | STATUS Arena final; BM Arena; `revise_unit_collections.cat` (Arena[Unit] alloc/get/get_mut/try_get/try_get_mut/reset exact debug+release) + `revise_zero_size_containers.cat` |
| `Pool[T, N]` API identical to Arena, inline with no heap | full = OOM, no per-slot free; a `Unit` payload (`Pool[Unit, N]`, native since 2026-12-21) and other zero-size (`Pool[Empty, N]`, 2026-12-25) legal; a carrier payload `Maybe[String]`/owned-payload choice/`Map[...]` allocs in place, mutation through a bound carrier `val cell = pool.get_mut(id)` then `cell = value` replaces the whole payload (the old dropped exactly once) or `cell.insert(...)` for a `Map`, direct `pick` over `try_get/try_get_mut` including a choice payload (integrasi 30 batch) | N | STATUS Arena final Pool; BM Pool; `revise_unit_collections.cat` + `revise_pool_unit_payload.cat` exact + `revise_zero_size_containers.cat` + `revise_pool_carrier_payload_native.cat` exact debug+release |
| `Id[T]` stored in Array/Vec/Span, `==`/`!=` | self-reference through an index+generation+tag id | N | STATUS Arena final; FFI F-BUILTIN-06 |
| exhaustive `ArenaError` pick (`StaleId`/`ForeignId`/`OutOfBounds`) | `try_get`/`try_get_mut` failure causes with no panic | N | STATUS Arena final |
| borrowed/nested-`Anchor` Arena/Pool payload | owned borrow-free payloads only; a `Unit`/zero-size payload is not this row — legal native in the Arena/Pool rows above | R | STATUS Arena final; BM Pool |

## 8. Closures / f-strings

Group concept: closures capture by borrow by default, `move` takes
ownership; f-string interpolation requires `Show` with no format
mini-language.

| Form | Concept | Status | Source |
|---|---|---|---|
| `\|x\| expr`, `\|x\| -> { ... }` plain scalar/plain aggregate borrow capture | default borrow capture, the owner stays usable | N | SFI closure row; CL22 closure-owned-captures |
| `move \|x\| ...` owned/aggregate capture (String, owned shape, owned Array/Vec, Anchor/Arena/Pool, another closure) | the heap environment owns the captures, dropped exactly once in reverse order | N | CL22 closure-owned-captures (`revise_closure_owned_native.cat` exact + sanitizer) |
| mutating a `move` capture (assign, field, `ref mut self` method, lend `ref mut`) | persistent through the environment slot across calls | N | CL22 closure-owned-captures |
| mutating a borrow capture through field/method/lend | frontend tutored error (hole closed by that slice) | R | CL22 closure-owned-captures |
| borrow capture of an owned/aggregate value that stays local (String, owned shape, owned Array/Vec, Anchor/Arena/Pool, nested closure) and a top-level borrowed-bits carrier (`Span` including `Span[fn]`, `Str`, `ref T`, read-only `ref mut T`, `Maybe[Span[T]]`/`Maybe[Str]`/`Maybe[ref T]`, `Result[ref T, ArenaError]`) | the stack environment views the owner's bits read-only, null drop header, the owner stays usable and drops once at its scope end; the frontend borrow guard holds owner mutation while the closure/its container/payload lives and ends at the call/last use of a transient non-escaping closure (immediate/argument/named/method, carrier result bound), so owner mutation afterwards is legal; storing/returning/escaping/mutating while it lives stays `CAT0202`/`CAT0201`/`CAT0114`; the frontend param-escape summary proves the closure does not escape the owner through a parameter (admission backstop); a `move` capture of a `Str`/`ref T` carrier parallels `Span`/`Maybe[Str]` native exact (if/pick merge, binding, call-only argument, local container, loop-store last-use `Str`/`Span[fn]`), while return/store through a parameter/forward to a storing helper is legal exact when the parameter source's implicit provenance is tracked (integrasi 32 batch, ratified design decision 2026-12-26: no new syntax, the compiler tracks it; the caller must not mutate/move/drop/reassign the source while the closure lives, multiple sources/branches a may-set union, container/field/generic hide provenance without removing it, static/global stores rejected, cross-module `share` deterministic from the parameter, an unprovable local source/recursion/ambiguity `CAT0202` with an owning-capture tutor, zero silent allocation/copy and zero surface lifetime; `revise_closure_provenance_native.cat` + `revise_closure_provenance_workspace/` exact debug+release, frontend negatives `revise_bad_closure_provenance_*.cat`); a plain `fn` parameter paired with an input that changes the same owner is judged exact from the local callee body or a `share` pair/store-effect summary, conservatively `CAT0202` for an unprovable callee, with distinct sources/read-only/last-use/disjoint branch-fields exact (integrasi 34 batch, `revise_closure_provparam_native.cat` + `revise_closure_provparam_workspace/` exact debug+release, negatives `revise_bad_closure_provparam_*.cat`); a `move` capture of a `ref T`/`ref mut T` carrier with an owned pointee (local, parameter, generic `ref T`, `Maybe[ref String]`, a `Map.get`/`Pool.try_get`/`try_get_mut` pattern binding, scan item) never drops the pointee — the environment slot snapshots the carrier bits, the owner drops once — and stored forms `Vec[fn]`/`Maybe[fn]`/field/`Queue[fn]`/`Arena[fn]`/`Pool[fn]` guard the owner while the container may still be called and the guard ends at the container's last use (push/field/index/nested/helper store-effect/`self` method/alloc, branches and loops), so owner mutation after the last call is legal without dropping the container; owner mutation/insert/reset while it may still be called, including through a writable `ref mut Vec[fn]`/`Span[fn]` alias, `CAT0202`/`CAT0201`, assign/mutating method through the carrier capture `CAT0114` in check; a `move` capture of a view shape transfers its owner guard (mutation while it lives `CAT0201`, forward to a storing helper follows the same implicit provenance) (integrasi 31 batch, `revise_closure_ref_owned_pointee_native.cat` exact debug+release) | N | CL23 closure-borrow-owned + CL24 closure-param-escape-summary (`revise_closure_borrow_owned_native.cat` exact + sanitizer) + CL25 span-fn-borrow-owner (`revise_span_fn_borrow.cat` exact) |
| borrow-capture closure escaping its owner (stored through a parameter/method/generic/`share`, assigned to a variable outside the owner's scope then called after the owner drops, return/store/capture) | rejected `CAT0202` in `check` (instantiation-sensitive MIR param-escape summary, including a storing implementation reachable only through generic bound-contract dispatch; a bound instantiation that only calls stays legal; direct store `CAT0114`), `move` hint | R | CL24 closure-param-escape-summary + closure-bound-dispatch-escape (pinned param/method/generic/share/bound fixtures) |
| closure stored in a shape field / literal `move` return / `fn(A) -> R` parameter / created in a loop / replaced in a `var` | first-class closure value within those bounds | N | CL22 closure-owned-captures |
| owned closure (non-capturing/`move`) stored in a `Vec`/`Array` element, read through a `Span`, `Arena`/`Pool`/`Anchor`/`Maybe`/`Result`/choice payload, nested/generic collection | the fat pointer is the element/payload slot; collection drop glue drops the environment exactly once, capture mutation persistent through the element; a stored borrow closure stays R (escape row above) | N | CL23 closure-collection (`revise_closure_collection_native.cat` exact + sanitizer) |
| returning an owned closure binding/parameter, returning a `pop`/`replace` element, storing a closure parameter into a collection | the owned value moves to the caller/collection; a borrow closure never reaches return/store because of the escape proof at its creation point | N | CL23 closure-collection |
| owned/aggregate/borrowed/nested-fn signatures (`fn(String) -> String`, `fn(ref mut Vec[T])`, `fn() -> Box[T]`/`Color`, nested `fn`, `Unit`, `Span`/`Str`, `ref Array` return), a closure in a shape field/collection element with that signature, borrowed-storage capture (`Span`, `Str` view, `Maybe[Span]`, plain `ref T`/`ref mut` carrier), used zero-size capture, Tuple/`Id` capture mutation, borrow/static closure copy, static Pool claim through a closure capture | the thunk ABI mirrors the named-fn ABI derived from the `fn(A) -> R` spelling alone: owned/aggregate indirect through the caller's result slot, a borrow address reaches the owner's storage (mutation visible to the caller), a borrowed-storage capture copies the view bits into the environment with a frontend anti-escape/owner-mutation guard; a signature not resolved native (`Float128`, raw) stays staged by name | N | integrasi 29 batch (`revise_closure_signature_native.cat` + carrier/static-copy/generic-literal fixtures exact debug+release; changelog `2026-12-26-check-build-parity-closure-signature`) |
| owned closure (`move`-capture/non-capturing) in a tuple field | direct tuple-field fat pointer: the environment drops exactly once with the tuple, capture mutation persistent, tuple closure return and destructure exact debug+release; destructuring a pair not proven independent (parameter, contract dispatch, local maker/result, branch-mixed) is legal mutually guarded — the sibling must not be consumed/mutated/dropped before the extracted closure's last use (`CAT0202`), unless stored sequentially via growth `push`/`alloc` into a local/parameter container (the carrier does not escape the frame) or an inner-scope container (the sibling used only inside the scope; use after the scope drops stays `CAT0202`), `try_push`ed into a bound result (the guard retargets to the container and the result binding), Map-`insert`ed/Vec/Array-`replace`d with the old element bound in the result (the guard retargets to the container and the old element; consuming the old element/popping the container before the sibling's last use and the unbound form stay `CAT0202`, integrasi 42 lane), wrapped into a one-entry Map literal or a literal key proven distinct from all (a duplicate/non-literal multi-entry key stays `CAT0202` because the old entry dropping the sibling's owner is unbound, integrasi 43 lane), assigned to an element/field/writable Span whose old element is a known non-capturing literal (a parameter container/unknown old element stays `CAT0202`, integrasi 44 lane), assigned aggregate-literal-wrapped (`vec[m]`/`map { 1: m }`/shape/`Some(m)`/`Anchor.new(m)`) to a container/wrapper-valued slot whose old value is wholly known harmless through a Map/Arena carrier or a direct place, to a new element from a harmless `push` into a Vec some of whose elements are unknown at its exact known-length index, to a literal-index element surviving an unknown `push`, and to a harmless literal-index `replace` (integrasi 48 lane), stored by a proven-keeping local helper (plain/generic/forwarding/method; a pop/drop/return/conditional helper and dispatch with no body proof stay `CAT0202`, integrasi 44 lane), or wrapped into an aggregate binding (`Some(m)`/shape field/`Anchor.new(m)`/tuple beside a scalar/Array element), and a view capture's owner (`val s = text.as_str()` captured by the closure) stored into the same container/wrap — the guard retargets to the adopting binding/container, so consuming/dropping/mutating/popping the adopter or an extracted element before the sibling's last use stays `CAT0202`; a tuple carrier-capture guard ends at the tuple projection's last use (`pair.0()`), the captured owner may change afterwards or be reassembled into a jointly returned tuple/shape (returning one element alone stays `CAT0202`), discarding an owned element beside an extracted closure rejected by name `CAT0202`; a proven-independent pair (literal, local call, `share` import with body evidence in the exported signature) has no mutual guard; a borrow-capture closure in a tuple `CAT0111`, move-out through a projection `CAT0201` (destructure), a tuple closure embedded into another type `CAT0113` (a direct annotated `Anchor[(fn() -> R, ...)]` payload exact like its inferred form, integrasi 48 lane), another owned field stays under the plain field rule `CAT0111` | N | integrasi 31 batch (`revise_closure_tuple_field_native.cat` exact debug+release; changelog `2026-12-26-closure-ref-pointee-provenance-tuple`); integrasi 37 lane `revise_tuple_destructure_unproven_native.cat` + `revise_imported_pair_span_workspace/` exact debug+release; integrasi 38 lane `revise_pair_sequential_store_native.cat` exact debug+release; integrasi 40 lane `revise_pair_wrap_store_native.cat` exact debug+release; integrasi 42 lane `revise_alias_bound_store_native.cat` exact debug+release; integrasi 43 lane `revise_i43_false_reject_native.cat` exact debug+release; integrasi 44 lane `revise_i44_false_reject_native.cat` exact debug+release |
| nested mutated capture (a `move` closure inside a `move` closure mutating the outer plain/copyable capture) | the inner copies the outer environment slot's value when created; inner mutation persistent across inner calls, the outer slot keeps its value for the next outer call; a nested owned capture stays `CAT0201`, borrow-capture mutation `CAT0114` | N | integrasi 30 batch (`revise_closure_nested_mutated_native.cat` exact debug+release) |
| closure in a generic fn/method mentioning type parameter `T` (borrow/`move` capture of a `T` value, `fn(T) -> T` signature, `T.default()`/`Show`/`Default`/user contract bound in the body, nested closure, return/store/mutate a `move` capture) | one outlined copy per concrete type-argument set it mentions, deduped; a `ref T` carrier capture and an owned signature on an owned argument native like their concrete counterparts (integrasi 29 batch) | N | CL23 monomorph-closure-native (`revise_monomorph_closure.cat` exact + sanitizer, cross-module workspace) |
| f-string `f"...{expr}..."`, `{{`/`}}`, nested | interpolation requires `Show`, result `String` | N | STATUS Literals + matrix S12 (builtin Show native); SFI f-string row |
| f-string interpolation of an `@derive(Show)` type | exact construction form, field/payload recursion with no quoting | N | CL23 derive-show-native (`revise_derive_show_native.cat` exact + sanitizer) |
| f-string interpolation of a hand-written `Show` type/container/`ArenaError`/`Anchor` | manual method dispatch (concrete generic included), container `[element, ...]`, and `Anchor.new(payload)` from the expansion, text identical to `value.show()` | N | CL23 container-show-native + anchor-show-native (`revise_container_show_native.cat`, `revise_anchor_show_native.cat` exact + sanitizer) |
| f-string format spec `{x:spec}` | no format mini-language | R | SFI f-string row |

## 9. Foreign / raw

Group concept: an explicit, audited unsafe boundary; signatures only
in code, `claw.toml` only linking.

| Form | Concept | Status | Source |
|---|---|---|---|
| `foreign c { fn ... }` scalar signature, called in `raw { }` | native lowering against the default libc through the external contract | N | SFI foreign row; FFI F-DECL-19; SPEC backend boundary |
| `raw { ... }` containing a scalar foreign call / contents passing ordinary admission | explicit unsafe block lowered native within that bound | N | FFI F-STMT-13; SFI raw row |
| `Str.as_c_str()`/`String.as_c_str()` -> `Result[raw CStr, CStrError]`, `foreign c` parameter `raw CStr` | ratified design decision 2026-12-26: allocation/copy-free borrow, terminated with no interior NUL, must-use `pick`/`try`, `Fail(InteriorNul)`/`Fail(NotTerminated)`, O(n) scan, the payload only a foreign argument in `raw { }` while the owner is intact; `strlen`/`puts` exact debug+release | N | SPEC backend boundary; SFI foreign row; changelog `2026-12-26-foreign-c-as-c-str-link-libraries` |
| `[link] libraries = [...]` in `claw.toml` | non-libc linking including libm, plain names validated against injection, duplicates dropped deterministically; `fabs`/`fabsf` exact debug+release; a signature entry in `claw.toml` is a generic unknown-key error tutoring `foreign c` in code | N | SPEC backend boundary; FFI F-DECL-19; changelog `2026-12-26-foreign-c-as-c-str-link-libraries` |
| builtin `errno()` -> `Int32`, called in `raw { }` | confined OS error code captured immediately after the failing foreign call in the same raw block; outside raw, with arguments, as a value, redeclared (Cat or `foreign c`), or in a closure body rejected by name; the errno pointer never reaches the surface (no raw pointer return, no USize laundering); `std.fs` `IoError` carries the code + category, EINTR retried except `close` | N | changelog `2026-12-30-i67-errno-close-on-drop`; fixtures `revise_errno_native.cat`, `revise_std_fs_errno_native.cat`, EINTR fault injection |
| `raw CStr` return, `fn(...)` callback, variadic, implicit text conversion, Bool/Char/small-integer/aggregate foreign ABI | rejected by name with a `CAT0115` tutor for the raw/foreign boundary; foreign result ownership/nullability, callbacks, variadics not yet decided | R | SPEC backend boundary; SFI foreign row; changelog `2026-12-26-foreign-c-as-c-str-link-libraries` |
| `foreign` in a language other than c / body / `self` / `share` / annotation / empty block | rejected by the parser by name | R | FFI F-DECL-19 |
| `raw CStr` annotation outside a foreign parameter, storing/returning/capturing an `as_c_str` payload, catalog `Addr`/`RawPtr`/`RawMut`/`OwnedCStr` | the payload is confined to a foreign argument in `raw`; store/return/closure/generic/annotation forms rejected by name `CAT0115`, other handles rejected by name | R | FFI F-TYPE-19 |
| link search path (`[link] search_paths`) | not yet decided; rejected staged by name, libraries resolved only from the linker's default search path | R | SPEC backend boundary; changelog `2026-12-26-foreign-c-as-c-str-link-libraries` |
| broad raw/FFI beyond the scalar slice | staged by name, not a silent hole | R | STATUS Not available; SFI raw row |

## 10. Annotations / derive

Group concept: closed-list `@` annotations; derive checked per
field/payload, derive Show format the construction form (ratified
design decision 2026-12-23), forms outside the slice rejected by name.

| Form | Concept | Status | Source |
|---|---|---|---|
| `@constructor` non-generic shape → `new` | same-module generated constructor, exported along when the shape is share | N | SFI annotations; FFI F-DECL-20; STATUS Modules |
| `@constructor` generic/view shape | rejected by name, concrete-constructor path | R | STATUS Annotations; CL22 tutor |
| `@test` fn | dead-code root; signature with no parameters, non-generic, `Unit` return (a parameter/value return including `Bool`/generic/`main` rejected `CAT0002`, no runner yet) | C | SFI annotations (frontend form, not native); CL23 test-signature |
| `@since(version = "0.4.0", edition = "0.4", description = "...")` fn/method/shape/choice/contract/static | API dating: closed named string fields validated (exact SemVer, known edition, fields agree); using the API from a package whose `claw.toml` edition targets an older language version is `error[CAT0120]` tutoring raising the edition; metadata travels through `share` exports/re-exports and renders in `claw doc` | C | compatibility decision 2027-01-01; `run_compat_tests.py`; `revise_compat_*.cat`/`revise_bad_compat_*.cat` |
| `@deprecated` / `@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement = "...", description = "...")` fn/method/shape/choice/contract/static | one-release deprecation: closed named string fields, `removed_in` exactly the next breaking release after `since` when both present; use warns `warning[CAT0118]` naming replacement/removal in every profile including `--release`, use at/after `removed_in` for the edition is `error[CAT0121]`; bare form warns without dates | C | compatibility decision 2027-01-01; SFI annotations; FFI F-DECL-20; `run_compat_tests.py` |
| `@derive(Default)` shape (including concrete-argument generic, cross-module share) + `Type.default()` | builds each field's zero/default value per field | N | CL22 derive-default-native (`revise_derive_default_native.cat` exact + sanitizer) |
| builtin scalar/text/Unit + container `Default` (empty `Vec`, per-element `Array`, `None` `Maybe`) | one `Type.default()` way for values already pinned by the contract | N | CL22 derive-default-native; STATUS Annotations |
| `@derive(Show)` / derive `value.show()` | construction form: `Point { x: 1, y: 2 }`, `ok(1)`/`none`, String/Char as-is, nested/concrete generic/tuple/Maybe/Result recursion | N | CL23 derive-show-native (`revise_derive_show_native.cat` + workspace exact) |
| container/hand-written/`ArenaError`/`Anchor` `Show` (field/payload/element/bound/f-string) | `Vec`/`Array`/`Span` as a collection literal `[element, ...]`, `Range` as `1..3`/`1..=3`, concrete generic manual method dispatch, `ArenaError` variant name, `Anchor` as its construction `Anchor.new(payload)`; `Set`/`Map`/`Queue` and `Id`/`Arena`/`Pool` stay R by name, rejected in `claw check` `CAT0109` (Set/Map/Queue have no decided text form yet, `scan`/`len()` tutor; Id opaque with no printing, PRD §21 item 2; Arena/Pool with no element-naming construction expression) | N | CL23 container-show-native + anchor-show-native (`revise_container_show_native.cat`, `revise_anchor_show_native.cat` exact + sanitizer, workspace exact) |
| builtin scalar/text `Show` (through f-string interpolation) | builtin render to an owned `String` | N | STATUS Annotations; FFI F-BUILTIN-09 |
| `@derive(Default)` choice | rejected by design in the frontend at the declaration, used or not (ratified design decision 2026-12-23): no variant is chosen for you, variant-construction/manual-impl tutor | R | CL23 derive-show-native; CL22 derive-default-native |
| hand-written `Default` (derive field/`Array` element/concrete generic impl/`T: Default` bound/cross-module share) | dispatch to the manual `default()` method exactly once per value; a manual-element `Vec`/`Maybe` stays empty/`None` with no dispatch; choice derive `Default` stays R by design; a synthesized Default (derive field/`Array` element/generic bound/import) whose implementation claims a static Pool beside a live handle is rejected `CAT0202` like its manual call, an empty/scalar default beside a handle stays legal (integrasi 45 lane `revise_default_dispatch_claim_legal_native.cat` exact debug+release) | N | CL23 default-dispatch-native (`revise_default_dispatch_native.cat` exact + sanitizer, workspace exact) |
| unknown annotation `@sparkle`/`@inline`, missing `@`, stray argument, duplicate, wrong target | closed list, named error not ignored | R | SFI annotations; FFI F-DECL-20 |

## N/C/R counts per group

Count basis: this appendix's own table entries (one entry = one form
boundary whose source names its status), counted mechanically from the
Status column above on basis `2b81b550` — claw-doc member lane 2027-01-02 (doc-comment entry widened, no entry/status change); before that the D5 collection-capacity lane 2027-01-02 (group 7 capacity entry R→N, no new entry) plus claw-doc method lane 2027-01-02 (doc-comment entry widened, no entry/status change); before that the fast-opt main, stdlib surface ratification lane 2027-01-01 (no entry/status change); before that the benchmark-label + Paw cache re-hash lane (no entry/status change); before that the chars-count method union 2027-01-01 (no entry/status change); before that the i75 edition-naming correction — compatibility lane 2027-01-01 (one new group 10 C entry for `@since`, `@deprecated` widened), the i75 stdlib-package lane 2027-01-01 (extends the bundled-stdlib entry with no new entry/status) and the i75 duplicate-name lane 2027-01-01 (duplicate-name errors change no entry/status), the i74 Paw-hardening lane 2026-12-31 (no entry/status change) and the i74 stdlib lane 2026-12-31 (extends the bundled-stdlib entry with no new entry/status), the i74 release-warnings/DCE lane 2027-01-01 (DCE changes no entry/status; before that the i72 audit-fix lane 2026-12-31, audit fixes change no entry/status; i72 extends the bundled-stdlib entry with no new entry/status; i71 adds one group 1 N entry; before that i69 plus
the i70 buffered-io lane: the stdlib entry extended to the buffered
reader/writer with no new entry/status; the count below includes the
integrasi64 residual lane's R→N raise) —
203 entries 133N/7C/61R/2?; the i75 stdlib-package/duplicate-name, i72 and i70 lanes added no entry; the i68 Drop lane added one group 2 N entry (builtin `Drop` contract); the i67 errno lane added one
group 9 N entry (confined builtin `errno()`); the
integrasi65 stdlib lane added one
group 1 N entry (bundled `std`/`core` import resolution); the
integrasi65 residual lane widened the nested field assignment entry
to nested tuple projections with no new entry/status; the
integrasi64 residual lane raised
the nested field assignment entry R→N (group 5) with no new entry;
the i48 dense holed Map/Set lane widened
the already-N Set/Map entries' coverage with no new entry/status; the
integrasi 45 union widened the already-N Default entry's coverage with
no new entry/status; the integrasi 43 union widened the already-N
Span/tuple entries' coverage with no new entry/status; the integrasi
42 lane widened the already-N Span/tuple entries' coverage with no new
entry/status; the integrasi 41 lane widened the already-N/R
Span/implements entries' coverage with no new entry/status; the
integrasi 40 lane added one new group 7 N entry (the contract
`ref mut Span[T]` spelling); the integrasi 35 lane widened
already-N/R entries' coverage with no new entry/status/ledger; the
integrasi 34 batch and its residual widened the already-N carrier
closure entries' coverage (plain `fn` parameter, closure container
alias) with no new entry/status/ledger; the integrasi 32 batch foreign
slice split three old group 9 R entries into two N entries (`as_c_str`
borrow + `[link] libraries`) and three R entries (return/
callback/variadic/ABI, annotation/payload store + raw catalog, search
path), total +2; the provenance lane widened the already-N carrier
closure entry's coverage with no new entry/status; the integrasi 31
batch lane raised the owned closure tuple-field entry R→N (group 8)
and widened the already-N carrier/generic entries' coverage (owned-
pointee `ref T` capture, view-shape guard, exact generic carrier
return) with no other new entry; the chain of count changes from
earlier bases is in the Status delta section. This is not the 110-row
FFI count nor the 112-form SFI seed, and not the G2 ledger (522 IDs:
114 `[diterima compiler]` / 284 `[diputuskan]` / 124 `[diusulkan]`,
recomputed mechanically from the ledger table rows' Label column on
basis `2b81b550` (claw-doc member lane adds no ledger row; D5 collection-capacity lane adds `G2-PRD-2-COLLECTION-CAPACITY`; claw-doc method lane adds no ledger row; stdlib ratification and benchmark-label/Paw re-hash lanes add no ledger row; chars-count method union adds `G2-TEXT-CHARS-COUNT`) plus the i74 Paw-hardening/stdlib lanes 2026-12-31 and the i74 release-warnings/DCE lane 2027-01-01 (DCE adds no ledger row), matching the ledger summary; integrasi65
added `G2-STDLIB-STRING`, i67 added `G2-STDLIB-PROCESS-IO`, i68 added `G2-DROP-CONTRACT`, i70 added `G2-STDLIB-IO-BUFFERED`, i71 added `G2-PACKAGE-PATH`, i72 added `G2-STDLIB-PATH-FS` and `G2-PAW-LOCK`, i73 added `G2-PAW-FETCH`, i74 added `G2-STDLIB-READDIR-METADATA`, i75 added `G2-STDLIB-PACKAGE` and `G2-COMPAT-EDITION`) — entry granularity here is chosen per status
boundary, so its percentages must not be read as language-completeness
percentages.

| Group | N | C | R | ? | Total |
|---|---|---|---|---|---|
| 1 Modules/share/import | 9 | 0 | 9 | 1 | 19 |
| 2 Declarations | 17 | 2 | 9 | 0 | 28 |
| 3 Types and generics | 16 | 1 | 6 | 0 | 23 |
| 4 Expressions/operators/auto-deref | 24 | 0 | 11 | 1 | 36 |
| 5 Control flow and patterns | 16 | 0 | 5 | 0 | 21 |
| 6 Ownership/borrow/move | 8 | 1 | 6 | 0 | 15 |
| 7 Collections | 17 | 0 | 4 | 0 | 21 |
| 8 Closures/f-strings | 14 | 0 | 3 | 0 | 17 |
| 9 Foreign/raw | 5 | 0 | 5 | 0 | 10 |
| 10 Annotations/derive | 7 | 3 | 3 | 0 | 13 |
| **Total** | **133** | **7** | **61** | **2** | **203** |

Honest count note: R is large because the appendix deliberately
carries named rejections as first-class entries (frontend-first: a
recorded form = accepted or rejected by name), not because the
language is failing; C is small because many old frontend-only forms
have since risen to native or are indeed rejected by name, and mixed
entries are split. The two `?`: cross-module view field visibility and
generic `of` — both still-open ratified design decisions, not invented
statuses; their descriptions were verified accurate again at the
2026-12-25 reconciliation (probe in the last delta) without deciding
them.

## Status delta

### Four integration slices (entering basis `f774670`, on the uninit basis)

1. **Dataflow borrow last-use** (`1a3c829`): not new syntax; programs
   once rejected lexically now check + native — owner mutation, a
   second borrow, `Vec.push` after the carrier's last use (group 6 N
   coverage rises). Conservative guards stay R: a carrier in a
   closure, a carrier outside loop/scan, pick/try inherited tokens;
   swapped-branch/shadowed residuals stay lexical R. Slice gate:
   frontend 885, exact debug+release fixtures, mir-check definite=0
   (CL22 borrow-last-use). `G2-PLAN-M07` stays `[diputuskan]`.
2. **Share/import/qualified/generic diagnostics tutors** (`f1d0f09`):
   zero semantic/status change; what changed is R quality — import
   rejections distinguish causes (private/nonexistent/wrong
   capitalization/`static`/re-export), a qualified type from a
   generic parse error to a named rejection + per-name import tutor, a
   generic constructor naming the concrete path that works. The
   related group 1/3 entries stay R, now fully named.
3. **`@derive(Default)` + container Default native** (`293b7a1`):
   C→N for derive shape `Type.default()` (including concrete generic
   and cross-module share) and Vec/Array/Maybe container Default
   (group 10). Staying named R: derived Show, derived choice Default,
   generic `T.default()`, hand-written Default field. Probe before:
   check passed, admission rejected staged. Ledger +1 row
   `G2-DERIVE-DEFAULT-NATIVE` (501 IDs, 86 accepted).
4. **Owned/aggregate closure `move` capture native** (`896cf10`):
   C/R→N for owned/aggregate `move` capture + persistent mutation
   through the environment slot + plain aggregate borrow capture
   (group 8). Frontend hole closed: borrow-capture mutation through
   field/method/lend from passing check to named R. Staying R: owned
   borrow capture and the CL22 closure-owned-captures still-rejected
   list. The `G2-CLOSURE-NATIVE` label is the same, ledger counts
   unchanged by this slice.

Combined gate of the four slices (CL22 integrasi 4 batch): frontend 909 counted cases,
ctest product 12/12, no-LLVM 4/4, matrix 28 rows / 102 exact /
18 trap / 34 pinned rejection / 21 sanitizer; the compiler sanitizer
build was not run locally (CI evidence).

### Uninit / auto-deref / share-contract (main basis `e0976aa`, PR #83 and around it)

- **Uninit definite assignment**: uninitialized `var` and exactly-once
  deferred `val` rose to full N forms (including partial owned drop
  flag, literal branches, exhaustive `pick`, early return/stop,
  must-enter loop, Array scan); a possibly-uninitialized read R
  `CAT0200` separate from maybe-moved `CAT0201`; never filled
  `CAT0301`. Sources SPEC Bindings, STATUS Ownership, CL22
  uninit-definite-assignment.
- **Auto-deref without `*`**: the already-working field/method/index
  access was completed by copy-out + plain scalar operators through a
  borrow into N (`revise_auto_deref_native.cat` exact); `*value` from
  a bare parse error to named R + tutor; owned aggregate copy-out
  stays R. Sources CL22 auto-deref, SPEC Bindings.
- **Share contract + view literal**: `share contract` from R
  (`revise_bad_share_contract.cat`) to N export-import with
  defining-module identity (cross-module native proven); a
  cross-module view literal affirmed R outright with a factory hint;
  `share implements` and `share fn` in a contract implementation stay
  named R. Residual `?`: view field visibility. Source CL22
  share-contract-view-literal; ledger at the time 500 IDs, 85/291/124.

### All-paths borrow rebind (2026-12-23, basis `01bbd87`)

- **Carrier rebind follows structured flow**: may-live evidence over
  use/kill/exit events replaces the exact-same-context requirement of
  the reassign-kill slice. Rebind in both `if`/`else` branches (Span
  and scalar `ref`), every `pick` branch (statement and expression),
  expression `if`, one branch rebinding while the other
  returns/stops/no longer reads the carrier, rebind in a loop/scan
  body (the carrier dead after a conditional loop; an unconditional
  loop and Array scan dominate later reads), a loop-local carrier, and
  the swapped-branch form rose to N (`revise_borrow_rebind_flow.cat` +
  `revise_borrow_rebind_loop_flow.cat` exact debug+release); group 6
  gained one N entry (total 103/9/68/2 of 182). Guards stay R: a read
  before the rebind in a branch/loop, an RHS reading the old view,
  closure, a `pick` branch skipping the rebind, a swapped read after
  the join, a live alias, a conditional loop with a read afterwards, a
  non-rebind branch reading the old view before returning, and a
  rebind in a short-circuit right operand that may not evaluate, and a
  live alias on a carrier whose token is lost at a merge. A carrier's
  active token lost at a branch/loop merge now also releases through
  the carrier binding key on the token. Residual: shadowed carrier,
  carrier in a closure/outside a loop. G2 ledger unchanged;
  `G2-PLAN-M07` stays `[diputuskan]`. Source CL23 borrow-rebind-flow.

### Closures in collections/payloads (2026-12-23)

- **Storing an owned closure in a collection/payload + binding/
  parameter return**: `Vec`/`Array` element, `Span` read,
  `Arena`/`Pool`/`Anchor`/`Maybe`/`Result`/choice payload,
  nested/generic collection, binding/parameter and `pop`/`replace`
  element return, and storing a parameter into a collection rose to N
  (`revise_closure_collection_native.cat` exact debug+release +
  sanitizer); group 8 gained two N entries (total 107/8/68/2 of 185).
  A stored borrow-capture closure stays named R with a `move` hint
  (literal in sema, binding/parameter route in the admission escape
  proof); the `fn` type still does not distinguish borrow/own in the
  type itself, no new syntax. Staying R: owned/aggregate/borrowed/
  nested-fn signatures, owned closure in a tuple field, nested mutated
  capture, zero-size capture. The `G2-CLOSURE-NATIVE` label is the
  same, ledger counts unchanged. Source CL23 closure-collection.

### Derived Show construction form (2026-12-23)

- **Ratified design decision 2026-12-23**: `@derive(Show)` prints
  exactly its construction form — shape `Point { x: 1, y: 2 }`, choice
  `ok(1)` / `none` (variant name as declared), field/payload recursion
  through its own `Show` with no special quoting (a `String`/`Char`
  field shown as-is). `@derive(Default)` on a choice stays rejected by
  name with a tutor to write a manual implementation; the first
  variant is not chosen for you.
- **Entry delta**: `@derive(Show)`/`value.show()` R→N and derive
  f-string interpolation R→N (the f-string entry split: derive N,
  hand-written/container staying R), group 8 gained one entry, total
  107/8/67/2 of 184. Nested, concrete-argument generic, tuple,
  `Maybe`/`Result`, and cross-module share recurse the same way
  (`revise_derive_show_native.cat` exact debug+release + sanitizer,
  `revise_derive_show_workspace/` exact). Staying named R at the time:
  container fields (`Vec`/`Array`/`Span`), hand-written `Show` fields,
  an uninstantiated generic parameter. Ledger +1 row
  `G2-DERIVE-SHOW-NATIVE` (504 IDs, 89 accepted). Source CL23
  derive-show-native.

### Closures mentioning a type parameter (2026-12-23)

- **Monomorphization slice 3**: a closure inside a generic free fn or
  generic `implements` method mentioning a type parameter — in a
  borrow/`move` capture, in a `fn(T) -> T` signature, or only in its
  body (`T.default()`, `Show`/`Default`/user contract bound, f-string,
  generic call) — is instantiated as one outlined copy per concrete
  type-argument set it mentions, deduped, nested closures recursive,
  cross-module `share`. Return/store in a `Vec`/field and `move`
  capture mutation (including a `ref mut self` bound method)
  persistent like a concrete closure; a `ref self` method on an owned
  capture now also works on its concrete counterpart. Group 8 gained
  one N entry (integrasi 9 batch combined total 112/8/66/2 of 188).
  Staying named R like their concrete counterparts: a `ref T`/`ref Box[T]`
  carrier capture (borrowed storage), an owned signature on an owned
  argument (`fn(String) -> String`), a local annotation `|x: T|` /
  `val f: fn(T) -> T` rejected by the frontend with an inference
  tutor. Ledger +1 row `G2-MONOMORPH-CLOSURE-NATIVE` (integrasi 9 batch
  combined: 506 IDs, 91 accepted). Source CL23 monomorph-closure-native.

### Container/hand-written/ArenaError Show (2026-12-23)

- **Entry delta**: hand-written/container f-string interpolation R→N
  (group 8) and group 10 gained one N entry, container/hand-written/
  `ArenaError` `Show`, integrasi 9 batch combined total 112/8/66/2 of
  188. `Vec`/`Array`/`Span` print the collection literal
  `[element, ...]`, `Range` prints `1..3`/`1..=3`, a hand-written
  `Show` field/payload/element dispatches to its method (a generic
  impl on a concrete argument included, instantiated by the
  monomorphizer Show scan when reached only through
  derive/container/bound/f-string), and `ArenaError` prints its
  variant name — all construction forms of the ratified design
  decision of 2026-12-23, no new format. Nested/recursive/concrete
  generic/tuple/Maybe/Result/`T: Show` bound and cross-module share
  recurse the same way (`revise_container_show_native.cat` exact
  debug+release + sanitizer, `revise_derive_show_workspace/` exact).
  Staying named R: `Set`/`Map`/`Queue`, view, `Id`/`Arena`/`Pool`/
  `Anchor`/closure, an uninstantiated generic parameter, hand-written
  `Default` field dispatch. Ledger +1 row `G2-CONTAINER-SHOW-NATIVE`
  (integrasi 9 batch combined: 506 IDs, 91 accepted). Source CL23
  container-show-native.

### Returning `ref Array[T, N]` (2026-12-23)

- **Entry delta**: returning `ref Array[T, N]` R→N (group 6),
  integrasi 10 batch combined total 114/8/64/2 of 188. The result
  carries the caller's owner address (ptr ABI like a `ref Array`
  parameter), not an element copy: identity/chained/implicit-tail/
  `ref mut`→`ref` downgrade/generic/method field/nested row over plain
  and owned elements work exact debug+release + sanitizer
  (`revise_ref_array_return.cat`); the owner stays borrowed while the
  returned view lives (owner mutation/replacement rejected by check),
  returning a local Array view rejected by sema, returning `ref mut`
  stays rejected by sema `CAT0114`. Ledger labels unchanged (the same
  collection-element slice). Source CL23 ref-array-return.

### Hand-written Default dispatch (2026-12-23)

- **Entry delta**: the group 10 derive-shape entry with a hand-written
  `Default` field R→N (integrasi 10 batch combined total 114/8/64/2 of
  188). A type with `implements ... with Default` is built by dispatch
  to its method exactly once per value from an `@derive(Default)`
  field, an `Array` element, a generic impl on a concrete argument
  (monomorphizer Default scan), a `T: Default` bound, and cross-module
  share; a manual-element `Vec`/`Maybe` stays empty/`None` with no
  dispatch (`revise_default_dispatch_native.cat` exact debug+release +
  sanitizer, `revise_default_dispatch_workspace/` exact). Staying R by
  design: choice derive `Default`. Staying named R: `Set`/`Map`/`Queue`,
  view, `Id`/`Arena`/`Pool`/`Anchor`/closure, an uninstantiated
  generic parameter. Ledger +1 row `G2-DEFAULT-DISPATCH-NATIVE` (507
  IDs, 92 accepted). Source CL23 default-dispatch-native.

### Nested rebind in a must-enter scan + temporary downgrade (2026-12-23)

- **Entry delta**: no new entry/status (total stays 114/8/64/2 of 188;
  G2 ledger stays 92/507). Two false-rejects closed: a carrier rebind
  nested in a must-enter `Array` scan body (both branches, `pick`,
  inner loop/scan, stop/skip/return after the rebind) is no longer a
  false definite at the MIR gate (first-arrival header liveness), and
  a temporary `ref mut`→`ref` downgrade nested in another call
  (`read_all(downgrade(ref mut other))`) is no longer `CAT0202` (the
  argument token is acquired after the argument evaluates). Guards stay
  R/`CAT0202`: skip/stop before the rebind, a downgrade under an
  already-live shared view, a downgrade followed by a same-owner
  `ref mut` argument. Source CL23 scan-rebind-downgrade-temporary.

### Generic shape literal in a generic context (2026-12-23)

- **Entry delta**: group 3 gained one N entry (total 115/8/64/2 of
  189); the generic `@constructor` entry stays separate R. A literal
  whose expected type names a type argument (`Box[T]` generic
  `fn`/`implements` return including manual `Default`/`Show` and a
  generic constructor, nested field, assignment target, `if` branch,
  explicit generic call argument) is checked against the bound at
  definition and monomorphized native per concrete instantiation: an
  owned `T` field moves in and drops once, `Pair[T, U]`, a `T`
  collection, dispatch from a derive holder, cross-module share (the
  literal built in the defining module) exact debug+release
  (`revise_generic_shape_literal_native.cat`,
  `revise_generic_shape_literal_workspace/`). Staying named R: a
  literal with no expected type (including an implicitly inferred
  generic call argument), a type argument spelled in the literal, a
  local `Box[T]` annotation, generic `@constructor`; a literal in a
  closure passes check from an expected `fn() -> Box[T]`, native
  lowering of an owned/aggregate closure signature stays staged by
  name in admission. Ledger +1 row `G2-GENERIC-SHAPE-LITERAL-NATIVE`
  (508 IDs, 93 accepted). Source CL23 generic-shape-literal-native.

### Case-free builtin type names (2026-12-23)

- **Entry delta**: group 3 gained one N entry (integrasi 12 batch
  combined total 117/8/65/2 of 192, recomputed from the combined
  tree's entries). Ratified design decision 2026-12-23: only builtin
  types are case-free (`int32`, `string`, `bool`, `vec`, `result`, and
  their kin identical to their capitalized forms in every type
  position, builtin contract bound, `@derive`, cast, `to[T]`,
  associated head `arena[int32].new()`/`string.from(...)`/
  `int32.default()`); `claw fmt` tidies builtins to the lowercase form.
  User types stay PascalCase (`point` rejected with a tutor), the
  capitalized import rule is unchanged, `Ok`/`Fail`/`Some`/`None`
  variants stay capitalized. A variable/function sharing a lowercase
  builtin spelling (`string`, `result`, `show`) stays legal and
  shadows the associated head in its scope. Ledger: the old
  mandatory-capitalization rule atom `G2-PRD-4-CONSTRUCTOR-CASE` is
  annulled by this decision and rose to `[diterima compiler]` (508
  IDs, 94 accepted / 290 decided / 124 proposed). Source CL23
  builtin-type-case.

### Audit false-reject fixes (2026-12-23)

- **Entry delta**: no new entry/status from this slice (combined total
  on main `4065597` 117/8/66/2 of 193; G2 ledger 95/509). Four audit
  false-rejects closed with no new syntax/semantics: a `vec[...]`
  literal element starting with a variable sharing a builtin type name
  (`vec[arena.get(id).qty, 1].show()`) is no longer read as type
  arguments (a bracket group is type arguments only when it is exactly
  one whole type for the `vec` head); a `scan` over a provably
  non-empty range literal (`0..3`, `-2..=2`) is must-enter like
  `Array` for definite-assignment and rebind-kill in both the AST
  checker and the MIR gate, while a possibly-empty range still proves
  nothing; a closure borrow capture ends at its closure binding's
  last use like a `ref` carrier (direct call, plain function argument
  that cannot store the closure, copy, and a call result that may
  return it), while an escaping closure (stored/returned/captured)
  stays lexical; field access through a `ref T` call result
  (`inner.peek().value`) works native. Source CL23
  false-reject-audit-fix.

### Str/String conversion pair (2026-12-23)

- **Entry delta**: group 4 gained one N entry and one R entry in the
  conversion-pair slice, then the `String.from/...` entry was split
  into an N `String.as_str/...` entry and a staged R `String.from(...)`
  entry in the `String.from` slice (combined total with the choice
  payload slice 117/8/67/2 of 194, recomputed mechanically from the
  resulting tree's entries). Ratified design decision 2026-12-23:
  `as_str()` borrows with no allocation — on a `String` an owner view,
  on a `Str` an identity borrow bound to the same source
  (`"".as_str()` legal; replacing/moving the owner while the identity
  view lives rejected `CAT0201`, escape from a local owner rejected) —
  and `Str.to_string()` copies into an owned `String` with an
  allocation (`"".to_string()` legal, free of the source, dropped
  exactly once) through the owned alloc+copy path. Literal/variable/
  `Str` parameter/`ref Str`/`ref mut Str` receivers (share, only
  forwarding can form it today)/`String` field through `as_str()`/
  view-shape field/generic fn with a `Str` parameter/owner temporary/
  cross-module exact debug+release (`revise_str_string_conversion.cat`,
  `revise_str_string_workspace/`), sanitizer matrix subset.
  `String.to_string()` stays named R with a `clone()` tutor (one way
  per job). The overlapping `String.from`/`to_string()` conflict was
  resolved by the ratified design decision of 2026-12-23:
  `String.from` is extended to non-`Str` sources only — a `Str`
  argument including a literal rejected `CAT0113` with a
  `value.to_string()` tutor — and because no non-`Str` source has been
  ratified yet (`Char`, byte/`UInt8`, `Span[UInt8]` need UTF-8
  validation semantics/a failure form; a `String` clone is already
  `clone()`), today it is staged by name for every source
  (`revise_bad_string_from_*`), with no MIR tag/backend path and no
  silent acceptance (PRD §12). Ledger +1 row
  `G2-PRD-12-STR-STRING-CONVERSION` in the conversion-pair slice; the
  `G2-PRD-12-STRING-FROM` row rose to `[diterima compiler]` in this
  slice (509 IDs, 96 accepted / 289 decided / 124 proposed). Sources
  CL23 str-string-conversion + string-from-staged.

### Borrowed choice payload rejected (2026-12-23)

- **Entry delta**: group 2 gained one R entry (combined total of the
  integrasi 12 batch + the `String.from` slice + this slice
  117/8/67/2 of 194); G2 ledger unchanged. A 2026-12-23 borrow audit
  proved a `Span[T]` in a user choice payload passed check and escaped
  its owner (read use-after-free): `analyzeChoiceDecl` rejected only
  top-level views (`ref`/`Str`), while an ordinary shape already
  rejected all borrowed storage including a nested `Span`. Now a
  choice payload uses the same check (`typeContainsBorrowedStorage`),
  so `Span[T]`, `Maybe[Span[T]]`, `Maybe[Str]`,
  `Result[ref T, ArenaError]`, and a borrowed second payload are
  rejected `CAT0114` with a tutor at the declaration. A local `Span`
  and local `Maybe[Span[T]]` stay borrow-tracked as before (`CAT0202`
  when the owner is mutated). Source CL23 choice-span-payload.

### Dead Arena/bound names removed + legacy documents (2026-12-23)

- **Entry delta**: in the integrasi 15 batch combined tree the group 7
  R entry for Arena constructor names is gone entirely (combined total
  117/8/64/2 of 191 on main `daebbab` 117/8/67/2 of 194, after two
  group 4 R entries were removed by the integrasi 13 batch lane below;
  recomputed mechanically from the resulting tree's entries): the
  mixed-type arena method name was removed entirely from the special
  code (rejection registration, associated branch, named message) in
  this slice and the remaining dead constructor names removed by the
  integrasi 13 batch lane, so an unknown method on `Arena` is the
  generic `does not provide method` error tutoring the legal surface,
  and an unknown associated name falls to the generic constructor
  error tutoring `Arena[T].new()`. The in-brackets bound spelling
  `[T with Show]` lost its special parser branch: now the generic
  parse error `Expected ']' after type parameters`
  (`bad_bound_in_brackets.cat`), the legal bound stays the `with`
  clause after the parameter list. The legacy word-name list was
  removed from the active documents (SPEC, FFI F-LEX-11, SFI Keywords,
  invariant P3): a non-keyword word is an ordinary identifier, a
  generic contextual rejection; the legacy-syntax R entry in this
  appendix was removed by the integrasi 13 batch lane, not here, to
  avoid duplication. (The `claw.toml` signature was not yet removed at
  the time; its removal landed 2026-12-24, see the last delta.) The G2
  ledger is unchanged by this slice (509 IDs, 96 accepted / 289
  decided / 124 proposed in the combined tree after the integrasi 13
  batch lane's legacy-row removal). Source CL23
  legacy-soft-delete-gapfill.

### Anchor Show; Id/Arena/Pool Show stays R (2026-12-23)

- **Entry delta**: no new entry/status (total stays 117/8/67/2 of 194
  after the integrasi 12 batch + borrowed choice payload + staged
  String.from); the container/hand-written/`ArenaError` `Show` entry
  (group 10) and the f-string interpolation entry (group 8) were
  widened to `Anchor[T]`, which prints exactly its construction form
  `Anchor.new(payload)` when its payload is `Show` — derive field,
  container element, `Maybe` payload, hand-written/concrete generic
  payload, `T: Show` bound the same way
  (`revise_anchor_show_native.cat` exact debug+release + sanitizer,
  `anchor_show.cat` check-pass). `Id`/`Arena`/`Pool` Show stays named
  R by design — ratified design decision 2026-12-23: none of the three
  can be `Show`n in any position (`.show()`, f-string, derive field,
  generic bound), its diagnostic tutoring taking the element through
  `get(id)`/`try_get(id)` then `Show`ing that element, not the
  handle/container and not an orphan-rejected `implements`
  (`bad_id_arena_pool_show.cat`, `bad_arena_show_fstring.cat`,
  `bad_pool_show_derive_field.cat`, `bad_id_show_bound.cat`
  check-fail). This is a final decision, not a residual awaiting a
  decision. Ledger +1 row `G2-ANCHOR-SHOW-NATIVE` (510 IDs, 97
  accepted / 289 decided / 124 proposed in that slice after
  integration on the integrasi 12 batch as_str/to_string + self-hosting
  docs; integrasi 15 batch combined tree 509 IDs, 96/289/124 after the
  integrasi 13 batch lane's `G2-PRD-14-LEGACY-SLICE` row removal).
  Source CL23 anchor-show-native.

### Byte-position method surface cleanup (2026-12-23)

- **Entry delta**: no new entry/status from this slice (integrasi 15
  batch combined total 117/8/64/2 of 191 after the dead-name cleanup
  below and the group 7 Arena-constructor-name R entry removal; 194 on
  main `b18d662` before the two group 4 R entries were removed); the
  group 8 R entry that once carried the old byte-position method names
  is now only the named sub-view entry (removed entirely in the
  dead-name cleanup below), with the note that another unknown method
  on `Str`/`String` is a general error tutoring
  `starts_with`/`ends_with`/`contains`, `scan byte over text`, and a
  byte-range view. The old names are gone from the builtin table,
  special diagnostic branches, active docs, and named-rejection
  fixtures; their replacements proven native exact debug+release
  (`revise_str_text_walk.cat`: start/end through starts/ends + range
  view + scan, search/count through scan, containment through
  `contains`/scan) and the general error pinned
  (`revise_bad_str_unknown_method.cat`). Ledger unchanged (no new G2
  label; the `G2-SCALAR-FINAL` row only had its wording cleaned).
  Source CL23 byte-method-surface-cleanup.

### Dead method/constructor names removed (2026-12-23)

- **Entry delta**: two group 4 R entries removed entirely here and the
  group 7 Arena-constructor-name R entry gone entirely in the
  integrasi 15 batch combination (combined total on main `daebbab`
  117/8/64/2 of 191, from 117/8/67/2 of 194): the old named text/Span
  sub-view entry and the legacy-syntax entry. Those names are no
  longer a named-rejected surface: an unknown method on `Str`/`String`
  is a general error tutoring search/scan/range view (a sub-view
  near-miss on `Vec`/`Array`/`String` still tutors
  `span`/`try_span`/range), an unknown method on `Span` a general
  error tutoring `span(a, b)`/`try_span(a, b)` from the owner, an
  unknown associated name on Arena a generic constructor error
  tutoring `Arena[T].new()` (no Arena constructor name is
  named-rejected anymore in the combined tree), and Vec/Set/Map have
  no `new`/`from` constructor names (literal + empty `default()`;
  `Queue.new()` stays staged by name). A legacy word is an ordinary
  identifier/generic contextual rejection; the internal guardrail list
  in `AGENTS.md` is kept and no longer recorded as a syntax entry. The
  group 10 annotation entry is unchanged: `@inline` stays an unknown
  annotation, while a plain word in declaration position that is not a
  builtin annotation name is a generic declaration error. Ledger -1
  row `G2-PRD-14-LEGACY-SLICE` (509 IDs, 96 accepted / 289 decided /
  124 proposed in the combined tree on main `daebbab` 510/97/289/124).
  Source CL23 dead-name-surface-cleanup.

### `claw.toml` signature removal (2026-12-24)

- **Entry delta**: one group 9 C entry (signature in `claw.toml`)
  removed entirely (total 117/7/64/2 of 190, from 117/8/64/2 of 191):
  that form is no longer a specially accepted or named-rejected
  surface. `claw.toml` is only project/dependency configuration and
  linking (link keys not yet pinned); a signature-shaped entry is a
  generic unknown-config-key error tutoring `foreign c { ... }` in
  code, called in `raw { }` behind a safe wrapper. Breaking, ratified
  design decision 2026-12-24. G2 ledger unchanged (no new label; the
  `G2-PRD-22-FOREIGN` row's wording and evidence updated). Source
  changelog `2026-12-24-claw-toml-signature-removal`.

### Integrasi 17 batch reconciliation on basis `941f1e1` (2026-12-24)

- **Entry delta**: one new group 5 N entry (fn recursion + stack
  guard) — total 118/7/64/2 of 191, from 117/7/64/2 of 190. Recursion
  was previously only implicit in the group 2 `fn` entry; the stack
  guard ratified design decision of 2026-12-24 (SIGSEGV+sigaltstack
  handler, named fatal message, exit 101) makes it an explicitly
  recorded form boundary. Other entries' statuses unchanged; what
  changed is wording/description to match this basis compiler's
  behavior.
- **This basis's built-binary probe** (not just document text): type
  mismatch `CAT0101` and unknown name `CAT0102` (the CAT01xx taxonomy
  live, the old `CAT0006` bucket and `CAT0303` signature warning
  retired — no appendix entry still cites either); infinite recursion
  in debug and `--release` ends `fatal: stack overflow; ...` with exit
  101 on its executable, legal deep recursion 50,000 exact
  `1250025000`; a signature-shaped entry in `claw.toml` rejected with
  the generic unknown-config-key error tutoring `foreign c { ... }` in
  code; `String.from` from a `Str` or `Char` source rejected `CAT0113`
  with a `value.to_string()` tutor / staged by name; `Id`/`Arena`/
  `Pool` `.show()` rejected `CAT0109` tutoring `get(id)`/`try_get(id)`
  then `Show`ing the element; a `Span[T]` choice payload rejected
  `CAT0114`; a parameterized `@test` rejected `CAT0002`; the old
  byte-position methods and another unknown method on `Str` are the
  same general error tutoring `starts_with`/`ends_with`/`contains`,
  `scan byte over text`, a byte-range view (the old names no longer
  appear as a special named rejection).
- **Document-vs-compiler mismatch finding** (not fixed in this
  documentation lane): an unknown method (`Str`/`Vec`/user shape) has
  the actual code `CAT0110`, while
  [diagnostic-codes.md](../compiler/diagnostic-codes.md) puts unknown
  field/method/member in `CAT0103` and `CAT0110` for visibility/
  `share`; an unknown field is indeed `CAT0103` per the map. So the
  group 4 entry records the actual code `CAT0110` as-is; aligning the
  compiler code or its category map is a decision outside this lane.
- **The two `?` stay `?`**: reading a non-`share` field of a
  cross-module-factory `view shape` today passes `claw check`
  (workspace probe), and `of` today is an ordinary identifier
  (`val of = 41` passes check) with no generic form accepted/rejected
  by name. Both recorded as actual behavior; their ratification/final
  form stays a ratified design decision, not decided in this
  reconciliation.
- **G2 ledger**: recomputed mechanically from the Label column of the
  `| G2-... |` table rows on this basis — 509 IDs = 96
  `[diterima compiler]` + 289 `[diputuskan]` + 124 `[diusulkan]`,
  matching the ledger summary (the count basis now written explicitly
  in that summary). No new row/label for the stack guard or the
  CAT01xx taxonomy (the integrasi 17 batch did not add them either;
  neither is a separate G2 semantic slice in today's ledger). The
  `G2-PRD-15-CONFIG-LINK` and `G2-PRD-15-CONFIG-DUPLICATE` rows'
  wording aligned to the `claw.toml` signature removal (configuration
  + link options; a signature entry = a generic unknown-key error, not
  a special duplicate rule), mirrored in the source index.

### Follow-up legacy audit (2026-12-24)

- **Entry delta**: no new entry/status (total stays 118/7/64/2 of
  191). A re-audit of the active surface found the last soft-delete
  remains outside the tables: an old-name list in the sema
  undefined-name tutor (suppressing the generic hint) and a special
  sub-view near-miss on `Vec`/`Array`/`String` still naming a removed
  name. Both removed entirely: a name outside the keyword vocabulary
  is an ordinary identifier with the same generic tutor, and an unknown
  method on `Vec`/`Array`/`String` is a general error tutoring the
  legal way (`span`/`try_span` from the owner; search/`scan byte`/
  range view in text) with no removed name singled out. The dead
  bounds-check path for the old sub-view name in LIR/admission/
  builder/runtime was also removed; LIR bounds check is now only for
  builtin-tagged `span(a, b)`/`replace(i, v)` calls, so a user method
  that happens to share the name is an ordinary direct call proven
  native exact. The banners of two dated plan documents still naming
  retired codes/backends as live were aligned; their historical
  contents not rewritten. What is ambiguous stays a ratified design
  decision and is not changed here: whole `span()` beside
  `span(a, b)`, `@inline` named in PRD §22 item 7 vs the closed
  annotation list, `Char` arithmetic, the natively live byte scan/range
  and `starts_with`/`ends_with`/`contains` surface not yet ratified in
  writing, the raw name catalog `Addr`/`RawPtr`/`RawMut`/`OwnedCStr`
  (outside the PRD/SPEC ratified builtin list), and the CLI
  `emit-*`/`build-native` aliases. The single-valued backend-selector
  flag once recorded alongside was removed 2026-12-25 (one backend, no
  flag). Source changelog `2026-12-24-legacy-audit-slice-hint`.

### Set/Map/Queue decision (2026-12-24)

- **Entry delta**: three group 7 entries rose to native (total
  121/6/62/2 of 191, from 118/7/64/2; group 7 15/0/5/0 from 12/1/7/0):
  `Set`/`Map` type/storage/field C→N, Set/Map literal/methods/scan
  R→N, and `Queue` type/`default()`/methods/scan R→N. The ratified
  design decision approved the Set/Map/Queue recommendation of
  2026-12-24 — builtin contracts `Hash` (`hash() -> UInt64`) + `Equal`
  (`equal(ref Self) -> Bool`), builtin scalar/text + `@derive(Hash, Equal)`
  shape + manual `implements`, `Float` not a key, deterministic
  insertion order, a duplicate keeping the first key+position, minimal
  methods `insert/get/contains/remove/len/is_empty` + `scan` (`ref T`,
  Map `entry: ref (K, V)`), `Queue` mirroring `Vec`
  (`push/try_push/pop`, construction `Queue[T].default()`, a `Queue`
  literal staged by name). Empty Set/Map also through the same
  `Default` contract as Vec/Queue (`Set[T].default()`/
  `Map[K, V].default()`); no `new`/`from` constructors. Integration
  gate evidence: `revise_set_map_queue_native.cat` exact debug+release
  (manual constant-Hash collision, structurally distinct Equal,
  literal/insert duplicates, remove/reinsert, scan order, Set/Map/Queue
  shape fields, owned String), frontend counted cases, fuzz 628, and
  OOM fault-injection (Queue `try_push` returns the owned element
  exactly once; Set/Map insert and Queue push abort by name). G2
  ledger: five `G2-PRD-2-SET/MAP/QUEUE/HASH-EQUALITY/EQUALITY` rows
  rose `[diputuskan]`→`[diterima compiler]` (509 IDs, 101/284/124).
  Set/Map/Queue `Show`, `get_mut`, indexing, and a Queue literal stay
  R/staged by name.

### Builtin `Unit` `Hash`+`Equal` (ratified design decision 2026-12-24)

- **Entry delta**: no new entry/status (total stays 121/6/62/2 of 191;
  group 7 stays 15/0/5/0). What changed is coverage inside the already-N
  `Set[T]`/`Map[K, V]` and `Queue[T]` entries: the `Unit` position
  conflict (PRD/spec-semantics 11) was closed by the ratified design
  decision giving `Unit` builtin `Hash`+`Equal` — hash one fixed
  constant, equality always `true` — so `Set[Unit]` (at most one
  element), a `Map[Unit, V]` key (one key, insert replaces the value),
  direct `().hash()`/`equal(ref)`, a generic `with T: Hash`/`T: Equal`
  bound instantiated at `Unit`, and an `@derive(Hash, Equal)` shape
  with a `Unit` field are all native exact debug+release
  (`revise_smq_unit_hash_equal.cat`); the old frontend negatives
  `revise_smq_bad_unit_set/map_key` were removed because the forms are
  now legal. `Float` stays not a key. G2 ledger: no new row/label (509
  IDs, 101/284/124 unchanged); the `G2-PRD-2-HASH-EQUALITY`/
  `G2-PRD-2-EQUALITY` texts and the `G2-PRD-22-CHAR-STRING-UNIT` gap
  were aligned to this decision.

### Zero-size in every container (ratified design decision 2026-12-25)

- **Entry delta**: no new entry/status (total stays 121/6/62/2 of
  191). What changed is coverage inside the already-N container entries
  (`Array`/`Vec`/`Span`/`Set`/`Map`/`Queue`/`Arena`/`Pool`): a
  non-`Unit` zero-size type (empty shape, shape with all zero-size
  fields, its generic instantiation; size 0, alignment 1) previously
  rejected by name in admission for every container except `Arena` is
  now legal in all of them and in generic fns/methods/shapes, under the
  ratified design decision of 2026-12-25 "Keep the dummy for now, prove
  the semantics, allocation-free optimization to follow".
  `@derive(Hash, Equal)` zero-size is a fixed-constant hash + always-
  `true` equality paralleling `Unit` (`Set[Empty]` max one element,
  `Map[Empty, V]` one key). The initial representation an internal
  1-byte dummy slot from one stride source (`direct_slot_stride`), not
  layout/ABI and a unique address is not a promise; count-only
  allocation-free optimization to follow with no semantic change.
  Zero-size `foreign c` stays R (`CAT0115`) and owner mutation under a
  zero-size scan borrow stays `CAT0202`, both pinned by rejection
  fixtures; a zero-size closure capture stays R/staged by name like the
  closure row above. Evidence: `revise_zero_size_containers.cat` exact
  debug+release + `Vec`/`Queue[Empty]` OOM fault-injection; G2 ledger
  no new row/label (509 IDs, 101/284/124 unchanged), the
  `G2-PRD-22-COLLECTION-ELEMENTS` text and the
  `G2-PRD-22-CHAR-STRING-UNIT` gap aligned.

### Bare case collection-literal element from a sibling (2026-12-25)

- **Entry delta**: no new entry/status (total stays 121/6/62/2 of
  191). What changed is coverage inside the already-N `choice` entry: a
  bare case as a `vec[...]`/`[...]`/`set(...)` literal element and as a
  `map{...}` key or value now takes its expected type from a sibling
  element that already determines the element type, both orders the
  same (`vec[make(), green]` and `vec[green, make()]`); Map keys and
  values are separate determiner pools, so a value sibling does not
  determine a bare key. The same rule as branch-tail siblings and
  generic arguments (integrasi 23 batch): exactly one sibling candidate
  declaring the case determines, all-bare elements stay `CAT0116`, a
  wrong-choice sibling is a `CAT0101` mismatch naming both sides ("the
  other elements produce ..."), a local variable sharing a case name
  still wins. Evidence: `revise_bare_case_collection_native.cat` exact
  debug+release + frontend pass fixtures and three bad (both-bare,
  mismatch, Map pool). Residual positions with no expected type: method
  receiver (`green.show()`), `pick` scrutinee, and closure body stay
  `CAT0116` with an annotation tutor. G2 ledger no new row/label.

### Bare case `pick` scrutinee from patterns and `try` operand (2026-12-25)

- **Entry delta**: no new entry/status (total stays 121/6/62/2 of
  191). What changed is coverage inside the already-N `choice` entry: a
  bare case as a `pick` scrutinee now takes its expected type from its
  branch patterns when exactly one visible choice declares every
  variant pattern and the scrutinee case (`pick green { green { ... }
  red { ... } blue { ... } }`, statement and expression forms); an
  ambiguous name is selected by another pattern, a payload scrutinee
  determines an ambiguous choice from its pattern, generic type
  arguments are bound by nested patterns (`on(red)`), bare payloads
  (`on(green)`, `Some(green)`), and concrete payloads (`on(7)`), a
  nested `if`/`pick` scrutinee and a generic call receive the same
  expected type, a cross-module `share` choice is determined with its
  nominal identity. A `try` operand is the related form: `try`
  determines `Result`, its type arguments from the declared binding,
  propagated failure, and payload. With no determining pattern, two-
  choice ambiguity, and a type argument bound by nothing stay named
  `CAT0116` + annotation tutor (name uniqueness alone does not
  determine); a wrongly-capitalized scrutinee against the patterns is
  `CAT0116` naming its exact spelling; a scrutinee case of another
  choice than its patterns is a `CAT0101` mismatch naming both sides;
  disagreeing patterns stay `CAT0108` unknown variant against the
  anchor choice, now naming the conflicting pattern's owning choice; a
  borrowed payload on an inferred type (`Flag[Str]`) is `CAT0114` like
  a spelled type, except a recorded carrier. A local variable sharing
  a case name still wins. Evidence:
  `revise_bare_case_scrutinee_workspace` exact debug+release + frontend
  pass fixtures and ten bad (ambiguous, no pattern, wrong
  capitalization, mismatch, pattern conflict, two unbound arguments,
  borrowed payload, two `try`). Residual positions with no determiner:
  method receiver (`green.show()`) and closure body stay `CAT0116` with
  an annotation tutor; an owned-payload binding from a temporary
  scrutinee (bare constructor or call) stays the old ownership rule
  `CAT0201`, bind to a local first. G2 ledger no new row/label.

### Bare case method receiver, closure body/return, `is` operand, and other context positions (2026-12-25)

- **Entry delta**: no new entry/status (total stays 121/6/62/2 of
  191). What changed is coverage inside the already-N `choice` entry:
  the same expected-type rule now applies in every position whose
  context proves exactly one type. A method receiver is selected by
  method, arity, argument types, bound, mutability, and expected result
  (`green.show()`, `none.code()` Shape vs `none.code(5)` Signal,
  `none.label()`, `none.equal(other)` vs `none.equal(level(1))`,
  payload `level(3).label()`, generic `on(7).show()`/`off.at(green)`,
  `Some(green).show()`, chain `green.flip().show()`); a collection-
  literal element is determined only when the method truly binds the
  element (`vec[green].show()` yes, `vec[green].len()` no). The left
  operand of `is` is selected together with its tag (`none is other`
  vs `none is level`, `on(7) is on`, `Some(green) is Some`). A closure
  body/return is determined by the expected `fn`, an `fn` parameter,
  generic binding in both orders and expected result
  (`apply(|| green, make())`, `val c: Color = apply_only(|| green)`),
  a sibling branch/collection closure, and a concrete sibling
  return/tail; disagreeing closure returns (including concrete vs
  concrete, which previously passed check) are now one `CAT0101`. Both
  comparison/operator operands determine each other through the
  `equal`/`compare`/`add` methods (`green == red`, `none == other`,
  `green + red`, `color + green`); a `Show` position
  (`println(green)`, f-string) is selected by its contract; an expected
  type is forwarded through index and closure call (`vec[green][0]`, a
  direct literal closure call). Positions rejecting every candidate
  (condition, `not`, unary, index value, member tear-off, borrow, scan,
  range bound, `in` operand) now name the single candidate type in an
  ordinary mismatch and ambiguity stays one root `CAT0116`; an
  unannotated binding for a bare-case construct with no internal
  determiner (`Some(green)`, `Anchor.new(green)`, `vec[green]`,
  `|| green`) is one root `CAT0116` naming its determining annotation,
  not a cascade. Case-name uniqueness alone never determines a type;
  ambiguity (`none.equal(none)`, `none is none`, `none == none`,
  `off.show()` with no `T` binder) stays `CAT0116`, a cross-choice
  mismatch `CAT0101` naming both sides, an unknown method/tag on a
  single candidate `CAT0103`, a local variable/parameter sharing a case
  name always wins. Evidence: `revise_bare_case_receiver_closure_is.cat`
  frontend + 19 bad fixtures +
  `revise_bare_case_receiver_closure_is_workspace` exact debug+release
  (cross-module `share` choice with import alias, generic). Honest
  residual: an owned choice tuple stays `CAT0111` (a tuple annotation
  is not a way out), an owned shadow capture in a closure stays the
  ownership rule `CAT0201`, and a construct whose context proves no
  single type stays rejected as above. G2 ledger no new row/label.

### Header/count reconciliation on basis `1d6a88a` (2026-12-25)

- **Entry delta**: no new entry/status/count (total stays 121/6/62/2
  of 191, the same before and after this reconciliation). What was
  stale was the header: it still named the PR #121 basis while the
  entry contents had reached the integrasi 23 batch + collection
  bare-case, and the count paragraph still named the old basis chain +
  a ledger counted on that old basis. The header, count paragraph,
  source-shorthand definitions (CL24/CL25 now defined, previously CL24
  used undefined), and the two-`?` note were aligned to basis
  `1d6a88a`. No other document outside the historical changelog cites
  the appendix counts (grep for `121/6/62`, `191 entries`, and the like
  in `docs/`/`spec/`/`README.md` found only this appendix and dated
  changelogs, whose contents are records of their time and are not
  rewritten), so no other stale count citation needed aligning.
- **Checker strengthened** (`check_syntax_appendix.py`): before this
  change the checker only verified the Basis line's format, so a stale
  header passed silently. Now a basis mention before the Delta section
  must match the Basis line, and when git history is available the
  basis must be an ancestor of HEAD and every first-parent commit after
  the basis touching the appendix (including an uncommitted edit) must
  change the Basis line in the same commit; a shallow CI checkout
  (fetch-depth 1) skips the git part and is subject only to the
  consistency rule. The new checker on the pre-reconciliation file
  failed exactly on its staleness: the old count basis mention did not
  match the header, and seven commits after the old basis touched the
  appendix without changing the Basis line.
- **Re-probe of the `?`/`C` entries** (built binary on basis
  `1d6a88a`, not just text): the two `?` stay `?` — reading a
  non-`share` field of a cross-module-factory `view shape` still passes
  `claw check` (by contrast an ordinary shape's non-`share` field is
  rejected `CAT0110`), and `val of = 41` still passes while the generic
  `of` form stays the generic parse error `CAT0002`, not a named
  rejection; both ratifications/final forms stay ratified design
  decisions. The six `C` stay `C`: a signatures-only `contract`
  declaration (its implementation dispatch native exact 42, `claw mir`
  carries only a `contract=` tag on fn/call with no contract-
  declaration representation), doc comment `///` (`claw doc` prints its
  Markdown, not a native form), derived `Send`/`Sync` (a
  `with T: Send` bound passes check, a manual
  `implements ... with Send` rejected `CAT0109`, threading after v1),
  the MIR gate (STATUS: a second liveness-level check, the lexical
  checker stays primary, the same untracked residual; one entry's
  wording aligned to the probe — the owner-replacement conflict of a
  closure-call result borrow pinned fixture is now rejected by
  `claw check` with the actual code `CAT0201`, not `CAT0202` at the MIR
  gate alone as the old wording had it), `@test` (passes check,
  `claw test` stays an unknown command — no runner yet), and
  `@deprecated` (warning `CAT0118` at the call site, passes check). No
  `?`/`C` status was changed: the evidence shows the old statuses are
  still accurate, only the two wordings above were aligned.
- **G2 ledger**: recomputed mechanically from the Label column of the
  `| G2-... |` table rows on this basis — 509 IDs = 101
  `[diterima compiler]` + 284 `[diputuskan]` + 124 `[diusulkan]`,
  matching the ledger summary; that summary itself still names its
  count basis at the 2026-12-24 Set/Map/Queue gate, which stays true as
  a record of when the count last changed, so it was not changed in
  this lane. Source changelog
  `2026-12-25-syntax-appendix-basis-reconciliation`.

### Bound contract dispatch carrier source subset (2026-12-25)

- **Entry delta**: no new entry/status (total stays 121/6/62/2 of 191;
  G2 ledger stays 101/509, no label rose). What changed is coverage
  inside the group 3 generic bound entry and group 6 ownership: a
  carrier return (`Maybe[Span]`/`Str`/the like) from bound contract
  dispatch no longer binds every borrow-typed input at the concrete
  call site — its exact source subset is proven per instantiation from
  the body equations of the single implementation the overlap rule
  selects, including a generic impl (`Box[T]`/`Pair[T]` forward),
  nested generic forwarding, source-swap recursion, an argument-taking
  contract, a bound operator, a non-source temporary, and cross-module
  `share` export equations (private sibling, local impl for an imported
  contract). At the generic definition its summary stays conservative
  over all inputs; dispatch not resolved to exactly one impl, an
  unprovable impl, closure, and foreign stay fully conservative.
  Selected-source mutation/move stays `CAT0202`/`CAT0201` in `check`, a
  selected local/temporary source stays `CAT0114`. Fixture
  `revise_borrow_return_contract_subset.cat` + its workspace exact
  debug+release, 13 dangerous fixtures with exact codes. Source CL25
  borrow-return-contract-subset.

### Arena/Pool `Unit` payload aligned to native evidence (2026-12-25)

- **Entry delta**: no new entry/status (total stays 121/6/62/2 of 191;
  G2 ledger stays 101/509). The Arena/Pool payload R row previously
  also named `Unit`, while `Arena[Unit]`/`Pool[Unit, N]` have been
  native exact debug+release since 2026-12-21
  (`revise_unit_collections.cat`: alloc/get/get_mut/try_get/
  try_get_mut/reset/len; `revise_pool_unit_payload.cat`), paralleling
  spec/semantics item 12 and the already-N Arena/Pool rows for a
  zero-size payload; the integrasi 28 batch adversarial collection
  probe (66 legal programs exact, including Unit Arena/Pool) confirmed
  main `01a75566` behavior. `Unit` was removed from that R row and
  named explicitly in the Arena/Pool rows; a borrowed/nested-`Anchor`
  payload stays R. The header basis was raised `d291d89` → `01a75566`
  per the checker basis discipline.

### Unknown local-typo method `CAT0103` (2026-12-25)

- **Entry delta**: no new entry/status (total stays 121/6/62/2 of 191;
  G2 ledger stays 101/509). The group 4 `Str`/`String` entry previously
  recorded the actual code `CAT0110` and the old delta finding above
  named that mismatch as not yet fixed; both have been stale since the
  unknown method/member code alignment of 2026-12-24 (CL24
  diagnostic-unknown-method-code): an unknown method on a fully visible
  receiver — builtins like `Str`/`String`/`Vec`/`Arena`/`Pool`/`Span`
  and a local shape/choice — is coded `CAT0103` (`sema_calls.cpp`:
  foreign receiver `CAT0110`, otherwise `CAT0103`; fixtures
  `revise_bad_str_unknown_method.cat`,
  `revise_bad_shape_unknown_method.cat`). That historical delta text is
  not rewritten; this section closes it for a local typo.
- **Still open, not decided here**: a method absent from an imported
  type's `share` surface today is coded `CAT0110` (indistinguishable
  from a private method from the calling module); whether that imported
  case should be `CAT0110` (visibility/`share`) or `CAT0103` (unknown
  method) is an open decision. The group 4 entry records that actual
  behavior as-is.
- Header basis raised `01a75566` → `827b2574` per the checker basis
  discipline (an appendix edit after the basis must raise the Basis
  line in the same commit); the assessed code basis unchanged, main
  `01a75566`.

### `Map.get_mut` (2026-12-26)

- **Entry delta**: no new entry/status from this lane (total after the
  integrasi 31 batch union 195 entries 124N/6C/63R/2?; G2 ledger stays
  509 IDs 101/284/124, the `G2-PRD-2-MAP` label unchanged). What
  changed is coverage inside the already-N group 7 Set/Map methods
  entry: the ratified design decision approved
  `Map.get_mut(ref K) -> Maybe[ref mut V]` on a `ref mut` receiver in
  exactly that form — key read-only (an owned/`ref mut` key rejected by
  name with a code), exclusive owner-bound value borrow
  (insert/remove/move/reassign and another get/get_mut while it lives
  `CAT0202`, move/reassign `CAT0201`), absent `None` must-use,
  order+stored key unchanged, owned/carrier/choice/Pool values exact
  debug+release, manual Hash/Equal honored, bounded generic, a method
  of a Map-containing shape, cross-module `share`, closure capture,
  return from a `ref mut Map` fn legal exact. `Set` stays without
  `get_mut` (the element is the key; rejected by name with a
  remove+insert tutor), direct assignment `get_mut(...) = value` stays
  a separate deferred decision rejected by name with a pick/binding
  tutor. Evidence `revise_map_get_mut_native.cat` +
  `revise_map_get_mut_workspace/` exact debug+release, changelog
  `2026-12-26-map-get-mut`.

### Closure ref-pointee/provenance/tuple, integrasi 31 batch (2026-12-26)

- **Entry delta**: owned closure tuple field R→N (group 8), total
  124/6/63/2 of 195; G2 ledger stays 101/509. The carrier and generic
  entries' coverage widened with no new status: a `move` capture of an
  owned-pointee `ref T` exact with no double-drop, pick/view-shape
  store guard, assign through a carrier capture `CAT0114`, exact
  generic carrier return. Cross-frame `fn` provenance (returning a
  parameter-carrier-capture closure) stays `CAT0202` and a ratified
  design decision — evidence + options in changelog
  `2026-12-26-closure-ref-pointee-provenance-tuple`, not ratified here.
  Header basis raised `990b742e` → `305074c7` per the checker basis
  discipline.

### Implicit fn provenance, integrasi 32 batch (2026-12-26)

- **Entry delta**: no new entry/status; total stays 124/6/63/2 of 195,
  G2 ledger stays 101/509. The group 8 carrier closure entry widened:
  implicit `fn` provenance from a source parameter (ratified design
  decision) makes return/store of a `move` parameter-carrier-capture
  closure legal cross-frame exact debug+release, with a source
  mutation/move/drop/reassign guard while the closure lives, may-set
  union, hidden container/field/generic provenance, rejection of a
  static/global store and of an unprovable source `CAT0202` with an
  owning-capture tutor. Audit P2-1: an owned-pointee `ref mut String`
  capture with a read-only `len()` exact. `Vec[ref Pool]` stays
  rejected `CAT0114` borrowed view payload (`Vec[fn() -> ref Pool]`
  legal, corrected by the integrasi 33 batch P3 audit in the last
  delta) and `Maybe[fn]` keeps its provenance; no static escape hole.
  Evidence frontend fixtures `revise_closure_provenance_implicit.cat` +
  `revise_bad_closure_provenance_*.cat`, native
  `revise_closure_provenance_native.cat` +
  `revise_closure_provenance_workspace/`, changelog
  `2026-12-26-closure-implicit-provenance`. Header basis raised
  `305074c7` → `0663d229` per the checker basis discipline.

### Foreign `as_c_str` + link libraries, integrasi 32 batch (2026-12-26)

- **Entry delta**: three old group 9 R entries (`raw CStr` including
  `as_c_str`, non-libc linking, catalog raw types) split into two N
  entries and three R entries: total 195 → 197 entries,
  124N/6C/63R/2? → 126N/6C/63R/2?; G2 ledger stays 509 IDs
  101/284/124, the `G2-PRD-22-FOREIGN` label unchanged. The ratified
  design decision exactly: "as_c_str raw/foreign borrow only, interior
  NUL Result, CStr return rejected, link libraries in claw.toml." The
  `Str/String.as_c_str() -> Result[raw CStr, CStrError]` API must-use
  `pick`/`try`, `Fail(InteriorNul)`/`Fail(NotTerminated)`, O(n) scan,
  no allocation/copy, the payload confined to a foreign argument in
  `raw` while the owner is intact; `[link] libraries = [...]` plain
  names validated against injection, duplicates deterministic, libm
  `fabs`/`fabsf` exact debug+release. `raw CStr` return/callback/
  variadic/search path/`OwnedCStr` stay rejected by name. Header basis
  raised `305074c7` → `0663d229`. Evidence
  `revise_foreign_c_cstr_native.cat` + `revise_foreign_c_link_m/` exact
  debug+release, changelog `2026-12-26-foreign-c-as-c-str-link-libraries`.

### Integrasi 33 batch residual + P3 audit (2026-12-26)

- **Entry delta**: no new entry/status; total stays 197 entries
  126N/6C/63R/2?, G2 ledger stays 101/509. The group 8 carrier closure
  entry widened: a container-stored closure guards the owner until the
  container's last use, not until drop, exact debug+release
  (`revise_closure_container_last_use_native.cat`); mutate then call
  again, including through an alias, stays `CAT0202`
  (`revise_bad_closure_container_*.cat`). P3 audit correction:
  `Vec[fn() -> ref Pool]` is legal — empty declaration, literal, and
  pushing a `fn() -> ref mut Pool` grabber exact debug+release
  (`revise_fn_return_downgrade_native.cat`), because a return signature
  is handed over at the call, not stored storage; what stays `CAT0114`
  is the borrowed view payload `Vec[ref Pool]`. Downgrade only weakens
  an `fn` return `ref mut` → `ref`; `fn` parameters and containers are
  invariant, a `ref` → `ref mut` upgrade stays `CAT0101`. The
  sequential-panic claim is unchanged. Header basis raised `c32a3010`
  → `7c05a054` per the checker basis discipline.

### Integrasi 34 batch residual (2026-12-26)

- **Entry delta**: no new entry/status; total stays 197 entries
  126N/6C/63R/2?, G2 ledger stays 101/509. The group 8 carrier closure
  entry widened: a closure container alias `ref`/`ref mut`/field/
  branch/rebind and a `call_first(ref fs)` helper guard the owner
  exactly while the alias may still be called, source mutation after
  the last call legal exact debug+release
  (`revise_closure_container_alias_native.cat`); mutate then call again
  through an alias, storing a plain closure to a successor
  container/Bag through a helper, and forwarding to a successor
  parameter stay `CAT0202` (`revise_bad_closure_container_alias_*`,
  `revise_bad_closure_apply_*`,
  `revise_bad_closure_param_store_successor`). A legal store through a
  successor alias (`stash(f, r)` with `r: ref mut Vec[fn]`, then call,
  then mutate) exact since the integrasi 35 false-reject/staged lane:
  the guard tags the ultimate container (push receiver, field,
  alias-of-alias, reborrow, two-container branch, index/field assign
  through an alias), mutate-then-call and a parameter-rooted alias stay
  `CAT0202` (`revise_closure_successor_alias_native.cat` exact
  debug+release). Same lane: an owned `Anchor[fn() -> ref Pool]`
  payload exact (one claim extraction, two live claims `CAT0202`),
  `Set[fn]` rejected by name `CAT0109` with an explicit identity-
  wrapper tutor (a closure is never a key, ratified decision
  2026-12-27 option B), maker+result in one tuple/shape exact together,
  destructuring that pair rejected by name and destructuring an
  ordinary closure tuple adopting the guard
  (`revise_anchor_fn_ref_native.cat`,
  `revise_closure_maker_tuple_native.cat`). The integrasi 36
  false-reject lane closed three integrasi 35 residuals with no new
  entry/status: a call-result successor alias (identity `ref mut`
  closure, `Pool`/`Arena.get_mut`, writable Span over an
  alias/`get_mut`, `try`-bound `try_get_mut`) exact and a `ref mut`
  return carries the owner's address; moving a plain maker
  (`val m2 = m`, chain, assign, maker parameter) while the result lives
  retargets the guard; destructuring two proven-independent closures
  (literal, call, forwarding, maker closure) adopts each guard.
  Mutate-then-call, consuming a moved maker, moving to a narrower
  scope, a maker/result pair, and an unproven parameter pair stay
  `CAT0202`; `Set[fn]`/`Map[fn, V]` finally rejected `CAT0109` (never a
  key; `id` wrapper exact `revise_closure_identity_wrapper_native.cat`)
  (`revise_closure_successor_call_span_native.cat`,
  `revise_closure_maker_move_native.cat`,
  `revise_tuple_destructure_independent_native.cat` exact
  debug+release). Type-aware MIR closure escape: a scalar successor
  (`Vec[Int32]`, Bag scalar field) no longer inherits closure identity,
  a may-contain-fn result/extraction (including a shape containing
  `Vec[fn]`) stays guarded. A `move` capture of a `ref mut` Pool carrier
  and an exact `share` conflict-pair last-use summary
  (`ok_last(f, ref mut text)`) pass again — both integrasi 34 batch
  basis regressions closed by this residual audit. Perf: a nested
  binding-changing scan/loop is no longer exponential and the MIR
  must-enter scan borrow gate no longer superlinear quartic, but
  carrier-per-level depth 200 is still superlinear polynomial
  (±1.3 s Release) — not claimed linear. Header basis raised
  `fe7addac` → `0b72f7be` per the checker basis discipline. Evidence
  changelog `2026-12-26-integrasi34-residual`.

### Integrasi 37 false-reject lane (2026-12-27)

- **Entry delta**: no new entry/status; total stays 197 entries
  126N/6C/63R/2?, G2 ledger stays 101/509. The group 7 Span entry and
  group 8 closure tuple-field entry widened: destructuring a tuple
  pair not proven independent (parameter, contract, local maker/result,
  branch-mixed) is mutually guarded, consuming/mutating the sibling
  before the closure's last use and discarding an owned element beside
  an extracted closure stay `CAT0202`; a plain call-result Span proven
  writable from the callee body (local/generic/method/literal closure/
  forwarding/branch/recursion) and from import exported-signature body
  evidence, while a shared/contract Span stays read-only `CAT0202`. An
  `fn` pair through `foreign c` stays `CAT0115` in the type. Evidence
  `revise_tuple_destructure_unproven_native.cat`,
  `revise_span_call_writable_native.cat`, and
  `revise_imported_pair_span_workspace/` exact debug+release; changelog
  `2026-12-27-integrasi37-false-reject`.

### Integrasi 40 Span contract lane (2026-12-27)

- **Entry delta**: one new group 7 N entry; total 197 → 198 entries,
  126N/6C/63R/2? → 127N/6C/63R/2?, G2 ledger stays 101/509 (the
  `G2-PRD-22-SPAN` label's coverage widens, no new label). Ratified
  design decision 2026-12-27 option A: a contract method spells
  `-> ref mut Span[T]`, an implementation must spell it back exactly
  and prove every return path derives from a unique `ref mut` source;
  generic/local/`share`-import dispatch writable exact, contract
  dispatch without the spelling stays read-only, the spelling in an
  ordinary fn/inherent method stays `CAT0114`. Evidence
  `revise_span_contract_writable_native.cat` and
  `revise_span_contract_workspace/` exact debug+release, negative
  fixtures `revise_bad_span_contract_*`; changelog
  `2026-12-27-integrasi40-span-contract`. Header basis raised
  `d51b6fb2` → `c15bf348` per the checker basis discipline.
