# Vec/Span owned element drop glue (21 Dec 2026)

PRD section 22 points 4-5, next lowering slice: `Vec[T]` and
`Span[T]` now admit owned elements natively, closing the
explicit residual left by the Array slice
(`2026-12-20-array-len-owned-elements.md`).

- One shared collection element boundary in admission for
  `Array[T, N]` / `Vec[T]` / `Span[T]`: the element admits
  exactly when it resolves natively, drop types included
  (String, shape, choice/`Maybe`, `Anchor`, `Arena`, nested
  `Vec`/`Array`). Borrowed elements (`ref T`, `Str`, `Span`,
  view shapes, ref payloads) and `Unit` stay rejected; a
  `Vec[Pool[T, N]]` element stays rejected by name at admission
  (Pool inline lowering staged). The plain-scalar element test
  is deleted with its last caller.
- Vec drop glue is outlined per element type
  (`claw.drop.vec.*`, beside the Arena/Anchor glue): remaining
  elements drop exactly once in reverse order, then the buffer
  frees exactly once. Recursion follows the data, not the
  type: `Node { kids: Vec[Node] }`, `Array[Vec[Tree], 1]`, and
  choice payloads holding `Vec[Tree]` resolve through the heap
  indirection and drop through the glue call. Plain scalar and
  `Id[T]` elements keep the free-only drop.
- Owned `push`/`try_push`/`pop`/`replace`, indexed store
  (bounds check first, old element dropped exactly once),
  `scan` binding `ref T` at the element address (a by-value
  owned scan item is now rejected at admission instead of
  shallow-copying), and growth realloc moving owned elements
  bitwise all lower on the default backend. `pop`/`try_push`
  owned payloads bind to a local before `pick`, as the
  frontend already required.
- `Span[T]` over owned elements lowers from both owners:
  `span()` / `span(a, b)` / `try_span(a, b)`, `Span[String]`
  parameters, scan, and indexed store through a writable span
  from a named `ref mut` binding. A Span never drops its
  elements; the owner does, exactly once.
- Allocation failure is executed for owned elements:
  `Vec[String].try_push` failing the 192-byte growth realloc
  returns the element (its drop counted exactly once by an
  alloc/free report on the 5-byte buffer), leaves the Vec
  unchanged, and a retry stores it; `Vec[String].push` aborts
  with the fatal diagnostic.

Fixtures: `revise_vec_owned_elements` (literal/push/try_push/
pop/replace kept and discarded/store/scan/growth/nested
Vec/Array/shape field/ref mut parameter/early return/return/
Maybe/Anchor/Arena/recursive `Vec[Node]`/choice `Vec[Tree]`/
temporary projections), `revise_span_owned_elements`
(Vec/Array owners, range/try_span, parameter, writable store),
owned store/replace bounds-defect traps,
`revise_vec_owned_try_push_oom` / `revise_vec_owned_push_oom_abort`,
and the pinned `revise_vec_pool_element_rejected`. The three
pinned owned-Vec/Span rejection fixtures are deleted; the
owned fixtures join the default-matrix target-sanitizer subset.

Gate (local, SDK clang++ 23.1.3): product build 0 warnings,
no-LLVM frontend-only build 0 warnings, frontend 756 counted
cases (baseline 754 measured on the parent head), ctest
product 12/12, ctest no-LLVM 4/4, default matrix 26 rows / 88
exact runs / 17 defect traps / 30 pinned rejections / 12
target-sanitizer (ASan/UBSan/LSan) runs, direct sweep
PASS=134 BUILD-FAIL=13 TIMEOUT=0 total=147, alloc-fault 10
exact executions, doc tests pass, `compiler/claw_tests/run_all_tests.sh`
all suites pass (sanitizer clang pinned to the SDK).
Sanitizer scope is the matrix subset relink (program IR +
runtime IR); the compiler's own ASan/UBSan build is the
separate CI job. Base is the local Array head 6509109; rebase
after PR #65 merges.
