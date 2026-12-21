# Native replace + Array plain-scalar elements (20 Dec 2026)

PRD section 22 point 5, next lowering slice. Three folder audits
(tests, backend/IR, semantic/ownership) preceded the change.

- `Array[T, N]` on the default backend now admits every plain scalar
  element (Bool, Char, Int8-Int128, UInt8-UInt128, USize, Float32/64)
  plus `Id[T]`, matching Vec/Span. Element size/align come from the
  resolved element type; the hardcoded Int32/UInt8/Id stride table is
  deleted, so literal field offsets cannot silently use a wrong
  stride. Drop-element Arrays stay rejected by name (general element
  drop glue staged).
- `replace(i, v)` lowers natively for Array/Vec over plain scalar or
  `Id[T]` elements: bounds-checked in every mode (out-of-range traps
  like index bounds), the new value is materialized before the swap,
  the old element returns by value. Owned-element replace stays
  rejected by name; the swap path is explicitly gated to plain/Id so
  a future owned-element admission cannot inherit a drop-skipping
  swap. Sema also fixed: `replace` on a `var` plain-element Array was
  rejected with a misleading "not `val`" diagnostic; `val`/`ref`
  receivers keep that diagnostic.
- Ownership soundness: `scan` over Array (owned or `ref mut` view) and
  over a `ref mut` Vec now takes the same borrow token Vec already
  had, so mutating/moving/replacing the owner inside the scan body is
  rejected (`error[CAT0202]`). The scan token is released by exact id
  after the loop, so mutating after `stop`/`skip` stays legal (the
  old Vec path false-rejected that).
- The four orphan fixtures from the folder audit are registered:
  three contract e2e fixtures (`compiler/claw_tests/codegen/native/e2e/`, previously
  no runner knew the directory) in the direct ADMITTED set and the
  default matrix, and `revise_bad_int32_range_char.cat` in the
  frontend range block. 884/888 fixtures were already referenced.

Gate (local, SDK clang 23.1.3; apt clang 18 and `libzstd.a` missing
after VM reset, shared libraries symlinked for the local link only —
a clean CI runner is the proof for the real archives): product build
0 warnings, frontend 741 counted cases, ctest product 12/12. No-LLVM
and run_all results are recorded in the merge report.
