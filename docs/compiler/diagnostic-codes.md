# Diagnostic codes

Every diagnostic Claw prints carries a stable `CATxxxx` code:
`error[CAT0101]: ...` or `warning[CAT0301]: ...`. Codes are stable
once published: a code never changes meaning, and a retired code is
never reused. The message and its `= help:` tutor line teach the
legal way to write the code; the code names the rule family so
tooling and tests can match on it without parsing prose.

Semantic diagnostics carry their code explicitly from the reporting
site (`Diagnostic::code`, required by `SemanticAnalyzer::reportError`
/ `reportWarning`); the formatter never guesses a semantic category
from message text. Stage families whose code is the stage itself
(lexer, parse, module, entry, doc, dead code) are mapped by stage in
`compiler/claw_frontend/diagnostics/diagnostics.cpp`.

## Families

| Code | Family |
| --- | --- |
| `CAT0000` | Internal / summary (suppressed-diagnostics note, unclassified stage) |
| `CAT0001` | Lexer |
| `CAT0002` | Parse (including named rejections of staged or forbidden syntax) |
| `CAT0003` | Module loading and imports |
| `CAT0004` | Entry point (`main.cat` placement and signature at the driver) |
| `CAT0005` | Config (`claw.toml` invalid: bad TOML string/escape, duplicate key, non-UTF-8, wrong `entry`, unknown `edition`, non-SemVer project `version`; legacy manifest spellings such as `claw.yaml` are never parsed and are rejected by name as a workspace error (`CAT0004`)) |
| `CAT0007` | `claw doc` |
| `CAT01xx` | Semantic rules, per category below |
| `CAT0200` | Ownership: possibly-uninitialized use |
| `CAT0201` | Ownership: moved value used, assigned, or borrowed after move |
| `CAT0202` | Ownership: borrow conflict, including borrow-capture closure escape |
| `CAT0301` | Dead code (warning in every profile, release included) |

`CAT0006`, the former single bucket for every semantic error, and
`CAT0303`, the former `claw.toml` signature deprecation warning,
are retired (24 Dec 2026). `CAT0008`, the former release-build
summary that promoted warnings to errors, is retired
(1 Jan 2027): warnings stay warnings in every profile, release
included, and LLVM DCE removes dead code from the release binary.
Retired codes are never issued and never reused; they survive only
in dated changelog entries that describe the old behaviour.

## Semantic categories (`CAT01xx`)

`CAT0101`–`CAT0110` are the taxonomy proposed by the 23 Dec 2026
diagnostic audit and ratified on 24 Dec 2026.
`CAT0111`–`CAT0121` complete the map for the semantic errors that
proposal left in the retired bucket, so no user error falls back to
a generic semantic code.

| Code | Category | Covers |
| --- | --- | --- |
| `CAT0101` | Type mismatch | A value whose type disagrees with its context: initializer, return, assignment, argument, field, branch, condition (non-`Bool`), operator operands, index type, print of an unprintable type. |
| `CAT0102` | Unknown name | Undefined variable; unknown type name. |
| `CAT0103` | Unknown field, method, or member | Unknown field/variant/member/constructor; missing shape-literal field; unratified builtin method; member access on an opaque handle. |
| `CAT0104` | Call arity and call form | Wrong argument or type-argument count; calling a non-callable value; constructor form errors. Argument *type* mismatch is `CAT0101`. |
| `CAT0105` | Duplicate declaration | Duplicate declaration, field, variant, method, bound, parameter, import, or redeclaring a builtin/reserved name. Duplicate pick branches are `CAT0108`. |
| `CAT0106` | Must-use and discarded value | Discarded owned temporary; unused `Result`/`Maybe`; non-final expression value ignored (warning). |
| `CAT0107` | Literal range and form | Integer/float literal out of range or malformed; unknown literal suffix; negative array index literal; `Array[T, N]` / `Pool[T, N]` length or capacity not a positive literal, or overflowing the layout. |
| `CAT0108` | Pick and pattern | Non-exhaustive, unreachable, or duplicate pick branch; pattern shape and payload-count errors; tuple destructuring pattern errors; unknown variant named in a pick pattern. |
| `CAT0109` | Contract and bound | Contract not implemented; bound unsatisfied or malformed; unknown contract; overlapping or orphan implementation; `@derive` misuse; method not matching its contract. |
| `CAT0110` | Visibility and `share` | Private field or method; module member not shared or not exposed; `share` used where it has no effect; constructing a shape outside its defining module. |
| `CAT0111` | Invalid declaration or type form | Declaration name casing and reserved names; `main` signature; static form; annotation target; generic/type-argument form (`Pool` without payload, `Fn`/`Tuple` spelled as a type); layout cycles; body-less function. |
| `CAT0112` | Invalid statement or control context | `stop`/`skip` outside a loop; `try` form; assignment to immutable or invalid target; mutability of receiver/storage; scan form; `if` as a value without `else`; `Self` outside a contract or implements block. |
| `CAT0113` | Staged or unsupported form | A named staged surface rejected by name (`String.from` sources, a `Queue` literal, `Float128` elements, `to[Char]()`, forms "not part of Cat"). A staged *hint* on another category does not move the diagnostic here. |
| `CAT0114` | View, scope, and temporary-owner rule | Borrowed view escaping its owner or named scope; storing a borrowed view in an owned payload, field, or collection; returning `ref mut`; closure capture escape; static `Pool` exclusive-access (`take()`) misuse. Ownership dataflow conflicts stay `CAT02xx`. |
| `CAT0115` | Raw and foreign boundary | Raw address values or types outside `raw { }` or a safe signature; `raw CStr` outside a `foreign c` parameter signature or its confined `as_c_str()` payload use as a foreign argument in `raw { }` (store/return/closure/generic/annotation/outside-raw rejected); `raw CStr` return, callback and variadic foreign signatures; using an opaque external value as an ordinary Cat value; foreign signature type not supported. |
| `CAT0116` | Name used as the wrong kind | A type, contract, module, or function named where a value is required (or called where it is not callable); method/field read through its type name; qualified variant construction; a bare choice case named where no context determines a unique expected choice type (including a pick scrutinee whose patterns determine no unique choice, an ambiguous method receiver/`is` operand/comparison/`Show` position, a closure result without a binder, and a generic type argument nothing binds; one root diagnostic names the candidate choice(s) and tutors annotating the binding, while a sole candidate whose method/tag/operand disagrees keeps the ordinary `CAT0101`/`CAT0103` for that disagreement); reading `_`. |
| `CAT0117` | Type inference failure | Type parameter or closure parameter that cannot be inferred; empty `vec[]` or generic shape literal without a type from context; conflicting inference for one parameter. |
| `CAT0118` | Deprecated use | Using a `@deprecated` API — call, method call, type reference, shape literal, choice construction, contract bound/implementation, or static read (warning in every profile, including `--release`; names the replacement and removal version when declared). |
| `CAT0120` | API not yet available | Using an API whose `@since` version/edition is newer than the using package's `claw.toml` edition targets; the tutor names the edition to raise to. |
| `CAT0121` | Removed API | Using a `@deprecated` API at or after its `removed_in` version for the using package's edition; names the removal version and replacement. |
| `CAT0119` | Residual semantic | Defensive fallback for a semantic diagnostic that reaches the formatter without an explicit code. No reporting site issues it; `reportError`/`reportWarning` require a category, so reaching `CAT0119` is a compiler bug, not a user category. |

Boundary rules that keep the categories disjoint:

- The primary rule decides the code, not words in the tutor hint.
  An unknown builtin method whose hint mentions a staged replacement
  is `CAT0103`, not `CAT0113`.
- An unknown variant in expression position is `CAT0103`; the same
  name in a pick pattern is `CAT0108`.
- An unknown method or member on a fully visible type (a builtin
  such as `Str`/`Vec`, or a shape/choice declared in the same
  module) is `CAT0103`. A method absent from an imported type's
  shared surface is `CAT0110`: from the caller's module it is
  indistinguishable from a private (non-`share`) method, exactly
  like a module member that is not exposed. An unknown associated
  member named through the type itself (`Point.frobnicate()`) is
  `CAT0103`, as is an unknown field, whose name list is visible
  even on an imported shape.
- A bare contract name used as a value is `CAT0116`; a contract that
  is not implemented is `CAT0109`.
- Borrow conflicts proven by ownership dataflow are `CAT02xx`;
  view/scope rules proven during semantic analysis are `CAT0114`.

## Guard

`compiler/claw_tests/docs/check_diagnostic_codes.py` (run by the doc
tests) fails if a `CATxxxx` code appears in `compiler/` without a
row above, if `CAT0101`–`CAT0121` (except the defensive `CAT0119`) is documented but never issued, or
if the retired `CAT0006` reappears anywhere under `compiler/`.
