# Windows x86_64 product backend (MSVC/UCRT, COFF)

2 Jan 2027. Windows expands from frontend-only stage-a to a
product backend, proven on a real Windows laptop (VS 2022
Community, MSVC 14.44, Windows SDK 10.0.26100, LLVM 23.1.3
`x86_64-pc-windows-msvc`). Windows CI stays parked disabled;
this is laptop evidence, not a CI claim, and GNU/Linux x86_64
remains the fully proven target.

## What works on Windows now

- `claw.exe` product build: CMake accepts Windows x86_64 with
  the MSVC ABI (clang-cl or cl, MSVC STL + Windows SDK),
  links LLVM/LLD COFF in-process (`lld::coff::link`), static
  CRT (`/MT`, matching the official LLVM archives).
- `claw build`/`run` emit COFF objects for
  `x86_64-pc-windows-msvc` and link PE console executables
  (`.exe`) against the static MSVC/UCRT CRT discovered from
  the vcvars environment or the standard VS/SDK roots.
  Release uses `/OPT:REF` (never `/OPT:ICF`).
- Runtime COFF form: `stdout`/`stderr` via
  `__acrt_iob_func`, errno via `_errno`, `_getcwd`, binary
  mode on fds 1/2 (exact output bytes, no LF->CRLF), stack
  overflow via a vectored exception handler
  (`EXCEPTION_STACK_OVERFLOW`, named fatal, exit 101), fatal
  traps exit 134 exactly like Linux.
- Prior-artifact proof has a PE/COFF form (marker magic
  inside a section's raw data); rebuilds replace proven
  artifacts and refuse user files.
- Laptop smoke, exact: hello debug + release + rebuild,
  Vec/string debug + release (`4999950000`, `cat windows`,
  `11`), `claw run`, stack-overflow fatal exit 101,
  integer-overflow fatal exit 134.

## Honest limits

- `std.fs`/`std.io` are refused by name at native build time
  on Windows: their foreign surface is POSIX-shaped (Linux
  flags, `struct stat`, `getdents64`). The Windows stdlib
  slice (`FindFirstFileW`, `_stat64`, UCRT flags) is staged.
  `std.string`/`std.path`/`std.process` and the core
  language build and run.
- The official LLVM Windows package names zlib/zstd/libxml2
  archives it does not ship. The build locates COFF
  `libz.a`/`libzstd.a`/`libgcc.a` (MSYS2 UCRT64) or explicit
  `CLAW_WINDOWS_*_LIB` paths, and shims
  `__stack_chk_guard`/`__stack_chk_fail` plus the LLVM
  manifest merger (`isAvailable() == false`; Cat links
  without a manifest) instead of dragging in msvcrt.dll
  imports that duplicate UCRT symbols.
- argv is the narrow CRT form (ANSI codepage), not UTF-8;
  non-ASCII arguments through `std.process` are a named
  limit until a `GetCommandLineW` capture lands.
- A numeric-literal fit bug found by the Windows build is
  fixed for all targets: `numeric_limits<__int128>` is not
  specialized by the MSVC STL and reported max 0, rejecting
  every nonzero literal.
