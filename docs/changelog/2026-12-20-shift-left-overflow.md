# Shift-left overflow defect (20 Dec 2026)

The overflow slice of 19 Dec (PRD section 22 point 13) left one honest
limit: shift-left was not checked. A probe on main `cc1769f` confirmed
the gap in both modes: `200_UInt8 << 1` printed `144`, `1 << 31`
(Int32) printed `-2147483648`, `-3 << 30` printed `1073741824`, and
`2147483648_UInt32 <<= 1` printed `0`, all silently, debug and
`--release` alike.

- `<<`/`<<=` whose mathematical result does not fit the type now stop
  with the integer-overflow defect in every mode: discarding a nonzero
  bit on unsigned types, crossing the sign boundary on signed types.
  The check shifts back by the same count and requires exact recovery
  of the operand, so exact boundary results stay valid (`1 << 30`,
  `1073741823 << 1`, `-1 << 31 == MIN`, any shift by 0). Overshift
  (negative count or count at least the width) keeps its own earlier
  defect and message. Compound `<<=` lowers through the same binary
  path.
- MIR/LIR now tag `shift_left` with `[overflow-check]`
  (`overflowCheckForBinary`), tracked by the new frontend fixture
  `revise_shift_left_overflow.cat` (check + MIR/LIR assertions).
- Explicit shift variants (`checked_shl`/`wrapping_shl`/
  `saturating_shl`) remain undecided and rejected by name; no new API
  was created. The ratified explicit family stays
  add/sub/mul/div/rem/neg.

Gate (local, SDK clang 23.1.3; apt clang 18 and `libzstd.a` missing
after VM reset, `libzstd.a`/`libxml2.so` symlinked to the installed
shared libraries for the local link only — a clean CI runner is the
proof for the real archives): product build 0 warnings, no-LLVM build
0 warnings; frontend suite 734 counted cases; product ctest 12/12
(includes native-default-matrix, native-direct-sweep,
native-overflow); no-LLVM ctest 4/4; `run_overflow_tests.py` 2 success
runs + 46 defect traps (7 new shift-left traps, debug and `--release`);
`run_shift_defect_tests.py` 1 success + 6 overshift traps;
`compiler/claw_tests/run_all_tests.sh` all suites passed with
`CLAW_SANITIZER_CLANG` pinned to the SDK clang (the unpinned run stops
at the sanitizer probe because apt clang 18 is missing — environment
drift, not this slice). No G2 label rises.
