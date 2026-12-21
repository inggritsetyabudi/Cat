# Legacy seal: scan Str owner borrow, internal names, dead `fail`, near-miss hints (21 Dec 2026)

Audit findings closed without new surface:

- Soundness: `scan byte over text.as_str()` did not borrow the
  `String` owner, so replacing or moving the owner mid-scan
  passed `check` and freed the byte buffer under the scan.
  The scan owner-borrow token now covers `Str` beside
  Vec/Array/Span, whatever the view form (inline `as_str()`,
  a field path, a view binding); a literal or temporary owner
  needs no token, reading the owner and replacing it after
  the scan (including after `stop`) stay legal.
- Internal names sealed: `Self` outside a contract or
  implements method signature is rejected by name with a
  tutor hint (it previously resolved as a generic type
  anywhere); bare `Fn`/`Tuple` (any casing, with or without
  bracket arguments) are rejected by name pointing at the
  written forms `fn(A) -> R` and `(A, B)`. Contract and
  implements signatures keep `Self`; a generic parameter
  named `Fn`/`Tuple` still shadows.
- The dead `fail` keyword is removed from the lexer, token
  set, and parser name tokens: `fail` is an ordinary
  identifier (binding, function name). No fixture depended
  on the keyword.
- Near-miss methods tutor instead of the bare generic
  diagnostic: `String.starts_with`/`ends_with`/`contains`/
  `get` point at `text.as_str().<method>(...)`, `slice` on
  Vec/Array points at `span(start, end)` /
  `try_span(start, end)` (on text, at the byte-range view),
  and `x.to[T]()` is rejected as staged by name (PRD
  section 22 point 13: the safe conversion returning
  `Maybe[T]` is decided, not yet implemented), with a
  range-check-then-`as` hint. No semantics changed.

Evidence: 13 new frontend cases (775 counted, up from 762) —
`revise_bad_scan_str_reassign_owner.cat`,
`revise_bad_scan_str_move_owner.cat`,
`revise_scan_str_owner_after.cat`,
`revise_bad_self_outside_contract.cat`,
`revise_bad_bare_fn_type.cat`,
`revise_bad_bare_tuple_type.cat`,
`revise_fail_identifier.cat`,
`revise_bad_string_starts_with.cat`,
`revise_bad_string_contains.cat`,
`revise_bad_string_get.cat`,
`revise_string_as_str_search.cat`,
`revise_bad_vec_slice.cat`,
`revise_bad_to_conversion_staged.cat`.
Gate: product and no-LLVM builds 0 warnings (LLVM SDK
23.1.3 clang, sanitizer clang pinned to the SDK), frontend
suite 775 counted cases, product ctest 12/12, no-LLVM
ctest 4/4. No G2 label rises; `x.to[T]()` stays staged and
nested `Self` (for example `Maybe[Self]`) stays an unknown
type, as before.
