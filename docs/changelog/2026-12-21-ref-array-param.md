# ref/ref mut Array parameter admission (21 Dec 2026)

Audit-queue slice: `ref Array[T, N]` / `ref mut Array[T, N]`
parameters were frontend-tracked but rejected by name at native
admission (`ref Array is not supported yet`), and an indexed
store through an Array field (`box.values[0] = ...`, local owner
or `ref mut` shape parameter) was rejected the same way because
the field projection loaded a detached copy.

- A borrowed Array parameter now carries the owner's address,
  exactly like borrowed Vec/Pool/shape/choice
  (`direct_param_is_address`): Array is inline storage, so index
  reads, `len`/`is_empty`, `scan`, `span`/`try_span`, indexed
  stores and `replace` reach the caller's elements, and an
  owned-element copy can never drop the same elements twice.
  Plain, `Id[T]` and owned (`String`) elements all take the
  existing store/replace paths: bounds check first, old owned
  element dropped exactly once on store, `replace` swapping
  without a drop. Passing the view onward (downgrade to `ref`,
  reborrow as `ref mut`, `ref box.values`, an Arena `get_mut`
  Array payload) passes the same address.
- An Array field/index projection of a real place is itself a
  place in admission and the builder (the identity carries the
  element address inside the owner, like a ref-typed
  projection): `box.values[0] = ...`, `box.values.replace(...)`,
  `scan` over `box.values` and nested `nested[0][1] = ...` reach
  the owner. A by-value parameter is not a place even when
  passed Indirect (that address is the caller's slot), so a
  store through a copy still rejects by name at admission;
  sema already rejects mutating through a shared `ref`, a
  by-value parameter, or a `val` owner.
- Boundaries kept, stated plainly: returning a
  `ref Array[T, N]` still rejects by name at native admission;
  whole-array assignment through a `ref mut` parameter and
  copying an owned Array out of a `ref` parameter are sema
  rejections; compound indexed assignment on Array elements
  stays out of scope in sema (plain indexed assignment is the
  one way).
- Return `ref mut` aliasing probe: no hole found. A direct
  `-> ref mut T` return (plain, generic, or method) is rejected
  in sema with `error[CAT0006]`; `Maybe[ref mut T]`,
  `Result[ref mut T, E]`, tuple and choice payloads cannot
  store the borrowed view; scoped view shapes are shared-only;
  two live Arena `get_mut`/`try_get_mut` views and a second
  mutable Span returned from the same owner are rejected with
  `error[CAT0202]`. Pinned by
  `revise_bad_return_ref_mut_alias` and
  `revise_bad_span_return_alias` in the frontend suite.

Fixture: `revise_ref_array_param` (ref/ref mut parameters over
plain/`Id[T]`/owned elements, len/is_empty/scan/span/try_span/
store/replace, Array field through a `ref mut` shape parameter
and a local owner, nested Array store, Arena `get_mut` payload
passed on), exact stdout in the direct suite, S4 row and
target-sanitizer subset of the default matrix.

Gate (local, SDK clang++ 23.1.3, sanitizer clang pinned to the
SDK): product build 0 warnings, frontend 787 counted cases,
ctest product 12/12, default matrix 26 rows / 94 no-flag exact
runs / 17 defect traps / 30 pinned rejections / 15
target-sanitizer (ASan/UBSan/LSan) runs, direct sweep
PASS=143 BUILD-FAIL=14 TIMEOUT=0 total=157, doc tests 83 OK.
Sanitizer scope is the matrix subset relink (program IR +
runtime IR); the compiler's own ASan/UBSan build is the
separate CI job.
