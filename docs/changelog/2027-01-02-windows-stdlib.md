# Windows stdlib: std.fs/std.io/std.process parity (MSVC/UCRT)

2 Jan 2027. The Windows product backend's named limits
close: `std.fs` and `std.io` build and run on Windows
x86_64, and `std.process` arguments are UTF-8. Windows CI
stays parked disabled; this is real-laptop evidence (VS
2022 Community, MSVC 14.44, Windows SDK 10.0.26100, LLVM
23.1.3 `x86_64-pc-windows-msvc`), not a CI claim, and
GNU/Linux x86_64 remains the fully proven target.

## One Cat stdlib, two runtime forms

The Cat modules no longer declare POSIX libc directly.
`std.fs`/`std.io` declare `cat_fs_*` runtime helpers, the
same boundary form as `std.process`: paths cross as
confined `raw CStr` UTF-8 borrows, buffers as the confined
pointer+length pair, only scalars return. The runtime IR
is where the operating systems differ:

- GNU/Linux: `open`/`read`/`write`/`close`, `unlink`,
  `mkdir`, `rmdir`, `rename`, `stat`/`fstat`,
  `getdents64`, with the Linux flag values and errno
  numbering the contract already stated.
- Windows: UTF-8 path text converts to UTF-16 strictly;
  files open through `CreateFileW` + `_open_osfhandle`
  (binary mode, share read/write/delete, append seeks to
  the end per write), data moves through
  `_read`/`_write`/`_close`, metadata through
  `_wstat64`/`_fstat64` (mode/size/mtime; nanoseconds are
  0, the `_stat64` resolution, stated in `std.fs`),
  listing through `FindFirstFileW`/`FindNextFileW`, and
  the scalar path calls through `_wunlink`, `_wmkdir`,
  `_wrmdir`, and `MoveFileExW` with replace-existing (no
  copy-allowed, so a cross-volume rename is `EXDEV` like
  Linux).
- `read_dir` serializes one snapshot (kind byte, name
  length, name bytes) into a Cat-owned buffer under the
  copy-out contract on both targets; a snapshot that does
  not fit grows the buffer and retries fresh, never
  truncates. `.`/`..` are skipped, kinds are the entry
  itself (a Windows reparse point is `symlink`), names
  are strict UTF-8 (an unpaired surrogate in a Windows
  name is `invalid_utf8`, never a lossy name).

## IoError codes are one numbering

Every failure carries the Linux errno numbering on both
targets. The Windows runtime maps Win32 and UCRT codes
onto it, including the context cases where Windows
reports a different failure than Linux for the same
operation: unlinking a directory is 21 (not access
denied), `rmdir` of a file is 20, truncating a directory
is 21, reading a directory is 21, a path through a
regular file is 20 (classified through the nearest
existing ancestor), directory-not-empty is 39, and
rename kind mismatches are 21/20/39. A character Windows
forbids in a name is `invalid_input` (22) instead of a
misleading not-found. Capture installs a no-op UCRT
invalid-parameter handler, so reading or writing a closed
descriptor reports `read_failed(9)`/`write_failed(9)`
instead of the UCRT default fast-fail (0xC0000409).

## std.process is UTF-8 on Windows

Capture parses the wide command line
(`GetCommandLineW` + `CommandLineToArgvW`, hence
`shell32.lib` joins the default COFF link libraries) and
switches descriptors 0/1/2 to `_O_BINARY`, so standard
streams are exact bytes in both directions. Environment
lookup and the current directory use `_wgetenv` and
`_wgetcwd`; arguments, values, and directory names
convert to UTF-8 strictly on copy-out. An unpaired
surrogate is `invalid_utf8` in the strict forms and one
U+FFFD in the lossy forms. `exit(code)` is the UCRT
`exit`, as documented. Non-ASCII arguments, environment
values, file names, and directory entries are exact text,
never ANSI-codepage bytes.

## Evidence

`revise_std_parity_native.cat` is one program pinning the
shared contract: non-ASCII file name, binary data with
NUL/0xFF/CR/LF, append, metadata, `read_dir` kinds,
rename-replace, the shared `IoError` codes, buffered and
unbuffered standard streams, UTF-8 argument/environment,
and exit status 7. On the Windows laptop its controlled
form (non-ASCII argument and environment value, CRLF
stdin) produces stdout and stderr byte-identical to the
Linux run, in debug and release, and the exit form
returns 7. The existing `std.fs` errno, close-on-drop,
`read_dir`/metadata (including 300 entries), and
`std.path`/`std.fs`/`std.process` fixtures also produce
their exact Linux output on the laptop; the buffered
`std.io` lines/writer/closed-descriptor scenarios are
exact with the fixture's foreign `close` spelled through
the runtime helper (see limits).

## Honest limits

- Windows naming rules are the OS's: case-insensitive
  filesystem, trailing dots/spaces and reserved device
  names follow Windows, paths are subject to `MAX_PATH`,
  and environment names match case-insensitively.
- `rename` cannot replace an existing destination
  directory on Windows, even an empty one
  (`rename_failed(39)`; Linux replaces an empty one), and
  replacing or removing a read-only file fails
  permission-denied where Linux succeeds on directory
  permission alone.
- `modified_nanoseconds()` is 0 on Windows
  (second-resolution `_stat64`).
- A user `foreign c` declaration cannot spell the UCRT
  underscore names (`_close`, `_read`): Cat function names
  start with a lowercase letter and there is no linkage
  alias form yet, so the buffered-io fixture's foreign
  `close` does not link on Windows and the fileio
  fixture's `/dev/null` is Linux-specific. Both are
  fixture/foreign-surface limits, not stdlib limits.
- Windows CI is not enabled by this slice. The test
  runners still assume Linux in places (sanitizer merge,
  EINTR `LD_PRELOAD` fault injection, descriptor-limit
  proof, byte-environment scenarios, the two fixtures
  above); enabling CI is a runner-portability slice of
  its own, after this laptop evidence.
