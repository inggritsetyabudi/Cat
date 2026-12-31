# Integrasi68 residual: bounded StringBuilder reserve, position-preserving File.size — 2026-12-31

Lane residual/audit on integrasi67 (`895cd6c8`),
closing the Koda i66 audit findings against the
Cat-written stdlib. Probing the basis first
confirmed both defects exactly: `StringBuilder`
`with_capacity(USize maximum)` did not return
within 20 s (the push/pop reserve spelling grew
the chunk index toward `extra_bytes / 64` slots),
and `File.size()` after a 4-byte read silently
reset the position to the start, so the next
chunk repeated bytes 0-3 instead of continuing
at byte 4.

## Bounded reserve

`reserve` is a hint, not a contract: there is no
`capacity()` query and appends grow the chunk
list geometrically whenever they need to. One
call now reserves at most 65536 additional chunk
slots (about 4 MiB of coalesced text at the
64-byte coalesce threshold), so an absurd
`extra_bytes` — up to `USize` maximum, through
`reserve` or `with_capacity` — reserves that
bound and returns instead of hanging or running
out of memory. The accumulated text and its
length are unchanged, and appends past the bound
behave exactly as before. No surface changes.

## Position-preserving size

`File.size()` saves the current offset
(`lseek` whence 1), seeks to the end, and
restores the saved offset; it never resets the
position to the start. A failed end seek still
attempts the restore, and a failed restore is
the reported failure, because the position is
then unknown and `size` must not claim success.
The three seeks share one private EINTR-retrying
`seek` helper.

The value is still the `lseek` end offset, the
only metadata reachable today (`stat` needs a
struct buffer form that is not decided yet), so
it is exact for a regular file and only there. A
non-seekable descriptor (pipe, socket) fails
with the exact OS code (ESPIPE, 29) before
anything moves; a seekable non-regular file
(directory, device, proc entry) reports its end
offset, which is not a byte size. Telling those
apart needs the undecided `stat` form and is
recorded in the `size` contract instead of
guessed from magic offsets.

## Fixtures

The existing exact fixtures grow in place, no
new entries: `revise_std_string_builder_native`
adds `USize`-maximum `with_capacity` plus a
trillion-byte `reserve` with exact text after
(`3` / `ok!`), and `revise_std_fs_fileio_native`
adds read-4 / `size` / read-4 position exactness
(bytes `0 3`, size 519, bytes `4 7`) and the
`/dev/null` end offset (`0`). Both pinned in
`run_llvm_direct_tests.py`, exact debug and
`--release`.

## Gate

- Product build rc=0, clang++-18 + LLVM SDK
  23.1.3, `build-i68/claw`.
- Basis probes first: huge `with_capacity`
  timed out at 20 s and `size()` repeated bytes
  0-3; after the fix both probes exact, and the
  two fixtures exact debug and `--release`.
- `run_all_tests.sh` rc=0 full (frontend 2131
  counted cases; native direct including both
  fixtures; allocation/EINTR fault injection).
  The first run stopped in the native suite
  because no sanitizer clang parsing LLVM 23 IR
  was on PATH; rerun with
  `CLAW_SANITIZER_CLANG` pinned to the SDK clang
  and `CLAW_RUNTIME_IR` to the build helper
  passed every suite.
- `ctest` rc=0, 21/21.

## Honest residual

- `size()` on a seekable non-regular file still
  returns the end offset, not a byte size, until
  the author decides the `stat` struct buffer
  form; the contract now says so exactly.
- `reserve` past the 65536-slot bound is a
  partial hint by design; a future `Vec.reserve`
  surface would replace the push/pop spelling
  and could revisit the bound.
