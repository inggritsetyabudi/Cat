# 2026-12-18 default-backend matrix completion (jalur C)

Bounded scope: evidence mapping for the existing surface on the product
default (`claw build`, no flag, `llvm-direct-lld`). No new syntax, no
Arena decision, no f-string work, no G2 label change, no milestone or
bug-free claim.

## Before / after

- `native-default-matrix`: 16 rows / 31 exact-stdout runs / 2 defect
  traps / 0 pinned rejections -> 26 rows / 54 runs / 11 defect traps
  (every defect pinned by the direct suite) / 24 pinned
  staged/boundary rejections with sentinel artifacts byte-identical /
  5 target-sanitizer runs (unchanged subset). Spy PATH stays empty.
- New executed rows: G3 constructor, G8 module rules, section 3 Char
  slice, section 9 borrow slice, section 10 foreign safe-contract
  slice (not `foreign c`), section 12 string escapes (K v0.4, not
  credited to v0.1-v0.3), section 14 contract (K v0.5, same rule),
  section 18 cast slice, section 21 numeric-literal slice, and the
  integration-composition row. Existing rows gained cases (index
  assignment, try shadowing, duplicate-module identity, wider ranges,
  `Array.span()`, implicit-result composition, pick payload shadowing).
- Pattern oracle: its 13 native builds were legacy clang; on the
  product compiler they now build with no backend flag, and the
  summary names the backend. The no-LLVM variant keeps legacy.
- Negative composition: 13 cases x 4 modes -> 13 x 5 on the product
  compiler with a `build-default` mode (exact diagnostic, no
  executable/IR/object artifacts); 13 x 4 on no-LLVM.
- The acceptance matrix gained a default-evidence table mapping every
  row (G1-G8, sections 3-38, closure, integration) to executed /
  rejected-pinned / frontend-only / staged. The frozen ledger above
  it is unchanged.

## Honest gaps that stay gaps

- Section 36 index compound-assignment eval-once was a gap when this
  slice started; the integrated Span-reborrow fixture now executes it
  from `main` on the default.
- Float128 and f-string: staged, with no pinned default rejection yet.
- Casing (G4) and initialization (section 24) rows are frontend
  evidence; G1/G2/G7 are document/inventory evidence.
- Staged rows (collections, `foreign c`, closures, bitwise, `is`,
  overflow profiles, annotations, fixed-pool Arena) gain no default
  execution evidence. Arena stays ambiguous beyond the experimental
  heap plain-payload profile; its 13 forbidden forms are pinned
  rejections on the default.
- The v0.1-v0.3 gate remains incomplete; the v0.4 gate has not passed.
