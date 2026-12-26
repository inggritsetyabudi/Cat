# Safe conversion `x.to[T]()` and Unit collection elements (2026-12-21)

Two staged boundaries from PRD section 22 points 5, 12 and 13 are
implemented end to end on the default `llvm-direct-lld` backend.

## `x.to[T]()`: safe integer conversion

The decided semantics were already written: PRD section 20 point 2
and section 22 point 13 define `x.to[Int8]()` as the safe
conversion for outside values returning `Maybe`, next to the
integer-to-integer `as` narrowing rule. Implemented exactly that
surface:

- Integer receiver to integer target over the 11 integer types
  (`Int8`..`Int128`, `UInt8`..`UInt128`, `USize`), returning
  must-use `Maybe[T]`: `Some(value)` when the value fits, `None`
  when it does not, in debug and `--release`. Narrowing uses the
  same roundtrip range test as the checked `as` guard; a sign
  change at equal or wider width tests the sign bit; provably
  fitting widening always yields `Some`.
- `to[Char]()` is rejected by name pointing at `Char.from(n)`
  (PRD: `Char` is reached only through `Char.from`). Float
  receivers/targets are rejected by name: float conversion keeps
  its decided `as` behaviour (saturation to integer, IEEE between
  floats), and no `to[T]` float semantics were invented. Other
  targets and argument counts get tutor diagnostics; discarding
  the `Maybe` is a must-use error naming the range.
- Tracked through HIR/MIR/LIR as the builtin tag
  `<Source>.to[<Target>]`, proven-safe in LIR, admitted and
  lowered in the direct backend. A borrowed (`ref T`) integer
  receiver and an integer-literal receiver work.

Evidence: `compiler/claw_tests/codegen/native/fixtures/revise_to_conversion.cat`
exact stdout in debug and `--release` (direct suite and
`run_overflow_tests.py`, now 4 success runs and 46 defect traps),
frontend fixtures `revise_to_conversion.cat`,
`revise_bad_to_char.cat`, `revise_bad_to_float.cat`,
`revise_bad_to_discard.cat`.

## Unit collection elements and stored Unit

`Unit` is a storable value (point 12) and collection elements are
unrestricted (point 5); the missing piece was representation. The
frontend layout model already gives a zero-size element a stride
of `max(size, 1)`, so storage slots are a one-byte dummy and every
element has a distinct address, while a stored Unit value itself
is the zero-size `[0 x i8]` (a Unit function return stays `void`
at the signature).

- `Array[Unit, N]`, `Vec[Unit]`, `Span[Unit]` check and lower
  natively: literal (annotated and inferred), index borrow, index
  store, `replace`, `push`/`try_push`/`pop`, `span()`/`span(a, b)`/
  `try_span(a, b)`, `scan`, `len`/`is_empty`, nested
  `Array[Array[Unit, N], M]`, `Vec[Maybe[Unit]]`, shape fields,
  parameters (including `ref mut Vec[Unit]` growth), and return by
  value.
- `Arena[Unit]` and `Pool[Unit, N]` payloads lower with the same
  dummy slot: `alloc`/`try_alloc` (pool-full is `None`),
  `get`/`get_mut`/`try_get`/`try_get_mut` (stale ids discriminated
  after `reset`), `reset`, `len`, and a `static Pool[Unit, N]`
  through `take()`.
- Stored Unit lowers natively everywhere the frontend already
  tracked it: binding, parameter, shape field, choice payload,
  tuple element, `Maybe[Unit]`/`Result[Unit, E]` payload
  (including `pick` bindings and `try`), `ref Unit`, and `static`.
  `scalar_final/revise_unit_value.cat` now executes exact on the
  default backend.
- Honest remainder: `Set[Unit]`/`Map[Unit, V]`/`Queue[Unit]`
  elements stay staged by name in `check` with their storage; a
  non-Unit zero-size element (a shape of only Unit fields) is
  rejected by name at admission, since only Unit itself has the
  proven dummy-slot lowering.

Evidence: `compiler/claw_tests/codegen/native/fixtures/revise_unit_collections.cat`
and `revise_pool_unit_payload.cat` exact in debug and `--release`,
frontend `revise_unit_collections.cat` and
`revise_fixed_array_unit_element.cat`; the direct sweep no longer
pins `Pool[Unit, N]` as a build failure.

Gate (product build, LLVM SDK 23.1.3, SDK clang): frontend runner
791 counted cases; overflow suite 4 success runs, 46 defect traps;
full product ctest recorded in the slice report.
