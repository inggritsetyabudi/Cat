# Return `ref Array[T, N]` native (23 Dec 2026)

Audit-queue slice: returning a `ref Array[T, N]` derived from a
borrowed parameter checked (sema/ownership already proved the
provenance) but was rejected by name at native admission
(`ref Array is not supported yet`), even though `ref`/`ref mut`
Array parameters have carried the owner's address since
2026-12-21 and a `Span` returned from a `ref Vec` parameter
already kept the caller's owner borrowed.

- A returned `ref Array[T, N]` now carries the owner's address
  back, exactly like the parameter (`direct_ref_array_is_address`,
  shared by admission and builder): the function signature's
  return ABI is one pointer, the return instruction materializes
  the owner address, and a call result identity is an address
  definition, so index/len/is_empty/scan/span/Show through the
  returned view — bound to a local, used directly off the call,
  chained through another function, or passed onward — reach the
  caller's elements. Array is inline storage, so an aggregate
  copy would detach the view from the owner and share owned
  elements with it; with the address, owned elements drop
  exactly once, with the owner. Plain and owned (`String`)
  elements, identity/chained/implicit-tail returns, `ref mut`
  downgrade to `ref`, generic `fn identity[T](xs: ref Array[T, N])`,
  a `ref self` method returning a shape's Array field, and a
  nested row (`return ref xs[0]`) all execute exact.
- Borrow provenance was already the frontend's and is unchanged:
  the caller keeps the owner borrowed while the returned view is
  live, so mutating or replacing the owner under it is rejected
  in `check` (`CAT0202`/`CAT0201`), returning a view of a local
  array is rejected in sema (`CAT0006`, must come from a ref
  parameter), all returned views must come from the same
  parameter, and returning a `ref mut` view stays rejected in
  sema (`CAT0006`, the recorded ratified design decision). The borrow still
  ends at the view's last use, and rebinding the carrier to
  another owner releases the first.
- MIR borrow gate: a carrier rebind from a call result
  (`view = identity(ref other)`) kept the carrier's first owner
  as its provenance, so mutating the first owner after the
  rebind failed the build with an internal `CAT0000` even though
  `check` passed. The store Define event now stamps the ref
  place kind from the stored value's type and provenance adopts
  the new temp's creation on a rebind, mirroring a Borrow rebind
  event. Pinned by the rebind segment of the fixture.
- Boundaries kept, stated plainly: a closure signature
  `fn(ref Array[T, N]) -> ref Array[T, N]` stays staged by name
  at admission (closure signatures are scalar/Str in this slice);
  `Maybe[ref Array[T, N]]` payloads and `foreign c` ref Array
  types stay rejected in sema (`CAT0006`). One pre-existing
  check false-reject remains, not introduced here: a downgrade
  temporary nested in another call
  (`read_all(downgrade(ref mut other))`) is rejected `CAT0202`
  because the result borrow token conflicts with its own
  `ref mut` source token; binding the downgrade first works.

Fixture: `revise_ref_array_return` (identity/chained/
implicit-tail/downgrade/generic/method-field/nested-row returns
over plain and owned elements, index/len/is_empty/scan/span/
Show through the returned view, owner mutation after the view's
last use, rebind to another owner), exact stdout debug+release
in the direct suite, S4 row and target-sanitizer subset of the
default matrix; negative companions
`revise_bad_ref_array_return_local`,
`revise_bad_ref_array_return_mutate_owner`, and
`revise_bad_ref_array_return_reassign_owner` in the frontend
suite. FEATURE-STATUS label unchanged (the collection-elements
slice was already `[diterima compiler]`; its residual text now
records the return). Syntax appendix: return `ref Array[T, N]`
R→N, 188 entries (N=113 C=8 R=65 ?=2).

Gate (local, SDK clang/clang++ 23.1.3 for the product build and
the sanitizer relink; apt clang 18 drifted away on this VM, the
SDK clang is the sanctioned local gate compiler): product build
0 warnings, frontend 959 counted cases, direct suite 134
admitted exact in debug+release / 18 defect traps / 19+15 pinned
rejections, default matrix 29 rows / 113 no-flag exact runs / 18
defect traps / 38 pinned rejections / 29 target-sanitizer
(ASan/UBSan/LSan) runs with spy log empty, ctest product 12/12
(including the direct sweep), doc tests 83 OK with the syntax
appendix check, FEATURE-STATUS validator PASS. Sanitizer scope
is the matrix subset relink (program IR + runtime IR); the
compiler's own ASan/UBSan build is the separate CI job.
