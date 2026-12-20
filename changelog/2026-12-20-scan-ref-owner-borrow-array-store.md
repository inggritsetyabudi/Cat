# Scan owner borrow through shared refs + Array index store rule (20 Dec 2026)

Two audit findings on the collections slice (PRD section 22
point 5), both verified red before the fix:

- Ownership soundness: `scan` only took the owner borrow token for
  an owned or `ref mut` Vec/Array, so `scan n over ref names` plus
  `names.replace(...)`, `scan over ref numbers` plus `push`,
  `scan over numbers.span()` plus `push`, and
  `scan over ref holder.values` plus `holder.values.replace(...)`
  all passed check while mutating the elements under the item ref.
  An inline shared view creates no lexical borrow binding, so
  nothing stopped mutation of the owner itself. `scanBorrowsOwner`
  is now simply Vec/Array/Span regardless of view kind;
  `resolveBorrowPath` already unwraps the inline borrow/span call
  to the owner path. All four forms are now `error[CAT0202]`.
  Reading the owner, mutating a different field, and mutating
  after the scan (including after `stop`) stay legal.
- Sema: fixed Array element stores required an `IdentExpr` local
  mutable `var` binding, so a `ref mut` parameter, an Array field,
  and a `val` binding holding a `ref mut` view were rejected with
  a misleading diagnostic (a `var` view passed only by accident).
  The Array branch now mirrors the Vec rule exactly: mutable when
  the object is a `ref mut` view or `canBorrowExprAsRefMut(object)`,
  with the mirrored message and hint. Compound-op and
  supported-element checks are unchanged; a shared `ref` parameter
  and a `val` owner keep the rejection, and a store through a
  `ref mut` parameter during a scan over the same Array is
  `error[CAT0202]`.

Native admission, verified and unchanged in this slice: a store
through a `val` `ref mut` view lowers and runs; a `ref mut Array`
parameter is rejected by name (`ref Array is not supported yet`)
and a field store `box.values[2] = 7` is rejected by name (index
store object does not resolve to a stack object or address
parameter). Both stay staged honestly; the backend was not
loosened here.

Gate (local, SDK clang 23.1.3 as the build compiler; apt clang 18
missing after VM drift): product build 0 warnings, frontend 750
counted cases (9 new fixtures: 4 bad scan-ref, 1 positive scan-ref,
1 Array store pass, 3 bad Array store), ctest product 12/12
(10 passed, 2 not-run until the test target was built, then 2/2).
