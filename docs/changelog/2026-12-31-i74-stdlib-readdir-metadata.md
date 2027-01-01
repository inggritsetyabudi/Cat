# i74: std.fs directory listing + metadata (2026-12-31)

The next real Cat-written stdlib slice on the i73 base
(`1828c33d`): `std.fs` gains `read_dir` and `metadata`, the
two gaps the i72 scalar path operations recorded as residual
(no directory listing, no metadata beyond file-type). Public
names remain provisional until the author ratifies the 0.4
stdlib surface; the semantics recorded here and in the module
header are the contract this slice is tested against. No new
syntax: the syntax appendix extends its bundled-stdlib entry
with no new entry/status (203 entries 132N/7C/62R/2? on the
i76 union basis `7307671b`), and the G2 ledger gains one
accepted label, `G2-STDLIB-READDIR-METADATA` (union recount
520 IDs: 112 `[diterima compiler]` / 284 `[diputuskan]` /
124 `[diusulkan]`).

Probe first: the alternative slice, compiler `Vec`
clear/reserve/truncate, is staged by name in sema with no
ratified contract and would need drop-element semantics,
capacity/overflow policy, and lowering through every IR
layer; `read_dir`/`metadata` needed no compiler change at
all, because the confined `raw MutBytes` boundary already
carries a Cat-owned buffer to a foreign call. The placeholder
hacks `Vec` clear/reserve/truncate would remove (push/pop
placeholder bytes in `std.string` reserve, `std.process`,
`std.fs`/`std.io` buffers) stay recorded as that slice's
motivation, not worked around further here.

## read_dir

`read_dir(path) -> Result[Vec[DirEntry], IoError]`, written
in Cat on the confined boundary:

- The path crosses as a confined `raw CStr` borrow and opens
  with O_DIRECTORY (65536, the Linux value): a regular file
  fails `read_dir_failed(20)` (ENOTDIR), a missing path
  `read_dir_failed(2)`, an interior NUL is `bad_path` before
  any syscall. New `IoError` variant `read_dir_failed(int32)`
  carries the code/category like the rest.
- Records are read with `getdents64` into an 8192-byte
  Cat-owned buffer crossing as `raw MutBytes`, so no `DIR*`
  or `dirent*` pointer ever reaches the surface. Each record
  is the Linux `linux_dirent64` layout — record length the
  little-endian 16-bit word at byte offset 16, type byte at
  18, NUL-terminated name at 19 — stated in the module like
  the i72 `stat` layout: a fact of the one proven GNU/Linux
  x86_64 target, to revisit with the portable form.
- Every record is bounds-checked before any byte is trusted
  (at least 20 bytes remain, record length inside the
  returned count, a NUL inside the record, a non-empty name);
  a malformed record is `read_dir_failed(0)`, the
  impossible-count convention, never a guessed entry.
- `.` and `..` are skipped; every other entry returns in OS
  order, which is unspecified and must not be relied on.
  `DirEntryKind` (`file`/`directory`/`symlink`/`other`/
  `unknown`) comes from the record's type byte alone: a
  symlink is reported as a symlink and never followed, and a
  filesystem that reports no type yields `unknown` rather
  than a stat the caller did not ask for.
- Names are strict UTF-8 through the shared `std.string`
  decoder; a name that is not valid UTF-8 fails the whole
  listing with `invalid_utf8` instead of inventing a lossy
  name that would not open the entry it came from.
- The directory descriptor closes on every path, success or
  failure; EINTR is retried on open and on `getdents64`.
  One level only — recursing is the caller's walk.
- `DirEntry` fields are private; `name()` borrows the stored
  text, `kind()` copies the kind out.

## metadata

`metadata(path) -> Result[Metadata, IoError]`: one `stat`
call sharing the i72 buffer path (the scalar queries and
`metadata` now read from one `stat_buffer` helper), reading
size (signed 64-bit, byte offset 48), mode (24), and
modification seconds/nanoseconds (88/96) as scalars out of
the 144-byte Linux x86_64 `struct stat`, offsets stated in
the module. Symbolic links are followed, so a dangling link
fails `stat_failed(2)` exactly like a missing path — unlike
`exists`, there is no `Ok` answer to give. Only
`size()`/`is_file()`/`is_dir()`/`modified_seconds()`/
`modified_nanoseconds()` are exposed; no owner, permissions,
or inode surface is promised yet. `Metadata` fields are
private and there is no constructor but asking the OS.

## Evidence

- `revise_std_fs_readdir_metadata_native.cat` exact in debug
  and release (`std-fs-readdir-metadata-native`): listing
  membership/kind (file, directory, dotfile, space and
  multibyte names, `.`/`..` absent, trailing slash, empty
  directory), missing/ENOTDIR/bad-path named failures, 300
  entries across directory buffers with nothing lost, and
  metadata size/kind/mtime on file and directory plus
  missing/bad-path failures. The probe trees remove
  themselves.
- Runner-created controlled trees, exact debug and release:
  a file, a directory, a symlink, and a dangling symlink
  (both links listed as `symlink`; `metadata` follows the
  live link with exact size and fails `stat_failed(2)` on
  the dangling one), and a directory holding a non-UTF-8
  entry name, whose listing fails `invalid_utf8`.
- Frontend: the native fixture checks; `DirEntry` and
  `Metadata` private-field negatives rejected by name.

## Residual

No recursive listing, `lstat`, symlink creation, or
owner/permissions/inode metadata yet; the record and `stat`
layouts are the stated Linux x86_64 ones pending the portable
stat-form decision; listing order is the OS's, unspecified;
public names provisional. Compiler `Vec`
clear/reserve/truncate remain staged by name — the stdlib
placeholder-byte hacks they would remove are unchanged.
