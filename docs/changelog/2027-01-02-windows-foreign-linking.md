# Windows foreign + linking: `foreign c`, `[link] libraries`, fs residuals

2 Jan 2027. Windows stage 3 closes the foreign/linking
surface on the laptop-proven MSVC/UCRT backend and the
three named `std.fs` residuals from the stdlib slice.
Windows CI stays parked disabled; this is real-laptop
evidence (VS 2022 Community, MSVC 14.44, Windows SDK
10.0.26100, LLVM 23.1.3 `x86_64-pc-windows-msvc`), not a
CI claim, and GNU/Linux x86_64 remains the fully proven
target.

## One foreign program, both targets

`revise_windows_foreign` is one source plus one
`claw.toml` (`[link] libraries = ["m"]`) whose output is
byte-identical on GNU/Linux and Windows, debug and
release: `abs`/`labs`/`llabs`/`fabs`/`isalpha`/`toupper`
scalar calls, `strlen`/`puts` through the borrowed
`as_c_str()` payload, and `errno()` reading ENOENT (2)
after a failing foreign `remove` -- the UCRT `_errno`
underneath, the same code Linux reports. `puts` prints
its non-negative success contract, not the raw return,
which glibc and UCRT number differently. `labs` is C
`long` (64-bit Linux, 32-bit Windows), so the fixture
keeps its argument in 32-bit range and `llabs` carries
the 64-bit case; declaring a C type's width is the
foreign signature author's ABI responsibility, as with
any `foreign c` declaration.

## `[link] libraries` bare names on Windows

A bare name resolves to `<name>.lib` in the MSVC/SDK
search directories (vcvars `LIB` first, then the standard
VS 2022 / Windows Kits roots), so system libraries become
DLL imports with no path or flag spelling: on the laptop
`libraries = ["kernel32", "winmm", "ws2_32"]` with
`lstrlenA` / `midiOutGetNumDevs` / `htonl` links and runs
(8 / true / 16777216), and the PE import table names
KERNEL32.dll, WINMM.dll and WS2_32.dll. A genuinely
missing library still fails by name in LLD
(`could not open '<name>.lib'`).

The one mapping exception is `"m"`: Windows has no
`m.lib` because the libm functions live in the UCRT,
which the COFF link already includes (`libucrt.lib`), so
the entry maps onto it and adds nothing. That is what
lets one `claw.toml` with `libraries = ["m"]` build on
both targets instead of forking the manifest per OS.

## The three std.fs residuals close

- `rename` replaces an existing empty destination
  directory on Windows, like Linux. `MoveFileExW` never
  replaces a directory, so a directory-onto-directory
  failure removes the destination with `RemoveDirectoryW`
  and retries the move once; `RemoveDirectoryW` itself
  refuses a non-empty directory, so the empty check
  cannot race a file appearing inside, and a
  cross-volume rename (fails 17, not access-denied)
  never removes the destination. Non-empty stays
  `rename_failed(39)`.
- `modified_nanoseconds()` is the FILETIME last-write
  sub-second part on Windows (100 ns ticks, a multiple
  of 100; measured 447408800 on the laptop), from
  `GetFileTime` -- by path through a no-access,
  full-sharing, backup-semantics open so a symlink
  reports its target exactly like `_wstat64` (verified:
  link and target metadata identical), by descriptor
  through `_get_osfhandle`. A failed time query answers
  0, the previous stated resolution, never an error.
- Paths beyond `MAX_PATH` work: when a path's absolute
  form reaches 240 wide chars (CreateDirectory stops at
  248, most calls at 260; a 256-char absolute `_wmkdir`
  measured failing ENOENT), the runtime rewrites it to
  the extended-length `\\?\` form -- absolutized and
  dot-resolved by `GetFullPathNameW`, backslash-only,
  UNC as `\\?\UNC\...`. Shorter paths keep their exact
  spelling and Windows naming semantics; in the long
  form those rules no longer apply, so a long path names
  exactly what it spells. `revise_std_fs_windows_parity_native`
  pins all three: rename onto empty/non-empty, nanos in
  range, and a 391-char relative path created, written,
  listed, statted and removed, byte-identical output on
  both targets in debug and release. The std parity
  fixture also still produces its exact idle output on
  the laptop after the runtime change.

## Honest limits

- Foreign names follow Cat naming, so PascalCase Win32
  names (`GetTickCount`, `Sleep`, `WSAStartup`) and
  underscore UCRT names (`_close`, `_read`) cannot be
  spelled yet (`CAT0111`); there is no linkage-alias form.
  Lowercase-first exports (`lstrlenA`, `htonl`,
  `midiOutGetNumDevs`) link today. A linkage alias is a
  design decision for the author, not a hack here.
- `fabsf` has no symbol in the static UCRT (MSVC keeps
  it inline-only), so a foreign `fabsf` declaration does
  not link on Windows; `fabs` does. No runtime shim is
  invented for it.
- `fopen`-style pointer returns still cannot cross the
  foreign boundary (no raw pointer return), so the errno
  evidence uses scalar-returning `remove`; Win32
  `GetLastError` is likewise unspellable (PascalCase), so
  a failing kernel32 call has no error-code surface yet.
- Windows CI is not enabled by this slice. Enabling it
  remains a runner-portability slice of its own (the
  runners still assume Linux in places: sanitizer merge,
  EINTR `LD_PRELOAD` fault injection, descriptor-limit
  proof, byte-environment scenarios, and the two
  Linux-shaped fixtures named in the stdlib slice).
