# i72: std.path, std.fs scalar path operations, std.process current_dir/exit (2026-12-31)

The next real Cat-written stdlib slice on the i71 base
(`6c875b86`). Public names remain provisional until the author
ratifies the 0.4 stdlib surface; the semantics recorded here and
in each module header are the contract this slice is tested
against. No new syntax: the syntax appendix extends its
bundled-stdlib entry with no new entry/status (202 entries
132N/6C/62R/2?), and the G2 ledger gains one accepted label,
`G2-STDLIB-PATH-FS` (515 IDs: 107 `[diterima compiler]` /
284 `[diputuskan]` / 124 `[diusulkan]`).

## std.path (new module, `stdlib/std/path.cat`)

Pure lexical operations on path text, written in Cat itself: no
filesystem access, no normalization, `.`/`..` segments preserved
except where a rule names them, `/` the only separator (a
backslash is an ordinary byte), owned `String` results so no
borrowed view escapes.

- `is_absolute(path)`: starts with `/`.
- `join(base, part)`: an absolute `part` replaces `base`; an
  empty side yields the other unchanged; one `/` is inserted
  only when `base` does not already end with one.
- `parent(path) -> Maybe[String]`: trailing separators trimmed;
  empty and root-only paths have no parent (`None`); a single
  relative segment (including `.` and `..`) has the empty parent
  `Some("")`; `/a` has parent `/`; otherwise the trimmed prefix
  before the last separator.
- `file_name(path) -> Maybe[String]`: final segment after
  trimming trailing separators and skipping trailing `.`
  segments (`a/.` names `a`); `None` for empty, root-only, `.`
  alone, and any `..` ending; `.gitignore` is an ordinary name.
- `extension(path) -> Maybe[String]`: after the file name's last
  dot; `None` with no file name, no dot, or only a leading dot
  (`.gitignore`); a trailing dot yields `Some("")`; only the
  last dot counts (`a.tar.gz` -> `gz`); a parent segment's dot
  never counts.

Slices are copied byte-exact through the `std.string`
`decode_utf8` boundary at ASCII separator/dot boundaries, so
multibyte segments pass through unchanged.

## std.fs scalar path operations

On the existing confined boundary (`raw CStr` paths from
`as_c_str()`, errno captured in the same `raw { }` block, EINTR
retried):

- `exists` / `is_file` / `is_dir` -> `Result[Bool, IoError]`
  from one `stat` call. The result buffer is a Cat-owned
  144-byte vector crossing as the confined `raw MutBytes` pair;
  only the `st_mode` word (little-endian, byte offset 24, the
  Linux x86_64 `struct stat` layout) is read back as a scalar.
  The layout dependence is stated in the module, not hidden,
  and is the residual to revisit when a portable `stat` form is
  decided. Missing (ENOENT 2 / ENOTDIR 20) is `Ok(false)`;
  every other OS failure is `stat_failed(code)` — "not there"
  is never confused with "could not tell". Symbolic links are
  followed (`stat`, not `lstat`; a dangling link answers like a
  missing path).
- `create_dir(path)`: `mkdir` mode 0777 before umask,
  non-recursive; existing path is `create_dir_failed(17)`,
  category `already_exists`.
- `remove_dir(path)`: empty directories only; non-empty is
  `remove_dir_failed(39)` (ENOTEMPTY), a file is ENOTDIR —
  neither removal spelling silently does the other's job.
- `rename(from, to)`: both paths confined borrows held for the
  one call; an interior NUL in either is `bad_path` before any
  syscall; destination replacement follows `rename` semantics.
  The foreign call is spelled `renameat` with AT_FDCWD (-100)
  for both descriptors — exactly `rename` on the two paths —
  because Cat has one name per function in a module and the
  wrapper owns the name `rename` (a foreign `rename` beside it
  is a duplicate-declaration error, measured).

`IoError` gains `stat_failed` / `create_dir_failed` /
`remove_dir_failed` / `rename_failed`, each carrying its OS code
through `code()`/`category()` like the existing variants. The
`File.size` comment no longer claims `stat` is unreachable; it
stays the `lseek` end offset (an `fstat` form for a bare
descriptor is still undecided).

## std.process current_dir and exit

- `current_dir() -> Result[String, ProcessError]`: copied out
  of the runtime boundary exactly like args/env. The new
  runtime helper `cat_process_current_dir_copy` keeps `getcwd`
  and its libc allocation inside the runtime (freed there),
  returns only the scalar length under the same grow-and-retry
  copy contract, and encodes failure as `-1 - errno` captured
  through `__errno_location` immediately after the failing
  call, so `current_dir_failed(code)` carries the exact OS
  code and no C pointer crosses into Cat. Non-UTF-8 directory
  names are `invalid_utf8`.
- `exit(code)`: the libc `exit` through the runtime helper
  `cat_process_exit` (the foreign name cannot be `exit` itself;
  the wrapper owns that name in its module), never returns. C stdio is
  flushed and `atexit` handlers run, but no Cat cleanup does —
  owned values are not dropped, so a buffered writer must be
  flushed first and an open `File` is closed only by the OS.
  Documented in the module; returning from `main` stays the
  cleanup-respecting path.

## Evidence

`revise_std_path_fs_process_native.cat` exact in debug and
release on the product default: the lexical table (join /
parent / file_name / extension / is_absolute incl. root, empty,
`.`/`..`, trailing separators, dotfiles, a multibyte segment),
directory create / again-EEXIST / non-empty-remove-ENOTEMPTY /
remove / again-ENOENT, rename / missing-ENOENT / bad-path,
exists/is_file/is_dir on directory, file, missing,
through-a-file, and bad-path, `current_dir` absolute with the
parent(join(cwd, "probe")) round-trip, and the dedicated
`CAT_I72_MODE=exit` form terminating with status 7 while the
line after `exit` never prints. Frontend and MIR-check suites
gain the fixture check; the docs ledger tests pin the new
counts.

Gate numbers are recorded in the lane report; this file is
written only after the corresponding code and tests verify.
