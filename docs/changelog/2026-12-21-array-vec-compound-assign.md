# Compound indexed assignment on Array/Vec elements (21 Dec 2026)

Audit slice: `a[i] += x` on a fixed `Array` element was rejected
in sema by name (`Compound assignment to fixed Array elements is
out of scope`), while the same form on `Vec` and `Span` elements
already executed on the default backend. The MIR lowering already
evaluated object and index once, loaded bounds-checked, applied
the binary operator, and stored through the index-store path; only
the sema rejection kept Array elements out.

- Compound indexed assignment now shares the plain indexed-store
  rule for `Array`: mutable storage or a `ref mut` view, judged on
  the owner place. Every compound operator (`+= -= *= /= %= |=
  &= ^= <<= >>=`) executes end to end on the default backend for
  plain numeric elements (integer widths and `Float32`/`Float64`),
  on a local owner, through a `ref mut Array`/`ref mut Vec`
  parameter, on Array/Vec fields of a local owner and through a
  `ref mut` shape parameter, on a nested Array element, and
  through a `val` binding holding a `ref mut` view. `Vec`
  compound assignment, previously covered only by `+=`, is pinned
  for the full operator set by the same fixture.
- Evaluation order is the MIR order, stated plainly: object and
  index evaluate exactly once, the element load is bounds-checked
  (an out-of-range index traps before the right-hand side runs),
  then the right-hand side evaluates, the operator applies with
  the usual overflow, division-by-zero, and overshift defects in
  debug and `--release`, and the result stores through the
  index-store path. A right-hand side that grows the `Vec` still
  stores into the current buffer.
- Boundaries kept, rejected by name in `check`: compound
  assignment on owned (`String`), `Char`, or `Bool` elements
  (numeric-target rule), through a shared `ref` or a by-value
  parameter, on a `val` owner, while the owner is borrowed, and
  on an uninitialized Array (the compound form reads the element).

Fixture: `revise_array_vec_compound_assign` (exact stdout in the
direct suite, debug and `--release`), OOB trap
`revise_array_compound_assign_oob` in the defect set, Array/Vec
compound overflow traps in `run_overflow_tests.py`, and five new
frontend rejection fixtures plus the two former out-of-scope
fixtures repurposed as mutable-storage rejections.

Gate (local, SDK clang/clang++ 23.1.3 because `/usr/bin/clang` 18
and ninja are missing after VM drift; `libzstd.a` restored from
the Ubuntu archive package and a `libxml2.so` symlink added so
the SDK link succeeds; CI runners are the clean clang-18 proof):
product and no-LLVM builds 0 warnings, frontend 798 counted
cases, ctest product 12/12, ctest no-LLVM 4/4, overflow 4 success
runs and 50 defect traps.
