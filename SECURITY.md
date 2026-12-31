# Security Policy

C@ aims to make memory safety the default: safe Cat code is checked by
the compiler, and the places that step outside those guarantees —
`raw` blocks and `foreign c` calls — are explicit and auditable.
Reports that show those guarantees failing are security reports, and
they are treated with priority.

## Supported versions

C@ is pre-1.0 and still maturing. Only the latest `main` and the
latest published alpha release receive security fixes; older alphas
are not patched. If you hit a problem on an older build, please check
whether it still reproduces on current `main` before reporting.

Only GNU/Linux x86_64 is a proven supported platform today. Reports
from other platforms are still welcome as bugs, but they cannot be
promised the same response until that platform is supported.

## What counts as a security issue

- A safe Cat program (no `raw`, no `foreign c`) that the compiler
  accepts but that reads or writes out of bounds, uses freed memory,
  double-frees, or otherwise breaks the memory-safety guarantees
  described in
  [`docs/design/memory-safety-invariants.md`](./docs/design/memory-safety-invariants.md).
- A compiler crash, hang, or miscompilation triggered by untrusted
  source input, where the input is small and the failure is
  reproducible.
- The compiler or build writing outside the directories it is
  supposed to write to, following symlinks it should refuse, or
  executing something it should not execute while checking, building,
  or formatting a project.
- A way to smuggle an unsafe capability past the explicit `raw` /
  `foreign c` boundary without writing either.

Misuse inside an explicit `raw` block or through a `foreign c`
signature you declared yourself is outside the safety guarantee by
design; that is documented behavior, not a vulnerability. If the
documentation made that boundary unclear, that is still worth a
regular bug report.

## Reporting a vulnerability

Please report security issues **privately**, not in a public issue,
so a fix can land before the details are widely known:

1. Use GitHub's private vulnerability reporting on this repository
   (the **Security** tab → **Report a vulnerability**) if it is
   available.
2. If that is not available, contact the maintainer,
   **Inggrit Setya Budi**, privately through GitHub. There is no
   dedicated security email address yet; this file will be updated
   when there is.

A useful report contains:

- the exact commit or release version,
- a small complete `.cat` program or project that reproduces it,
- the exact command you ran and the full output,
- what you expected the compiler to guarantee, and what happened
  instead.

## What to expect

The maintainer will acknowledge the report, try to reproduce it, and
keep you informed while a fix is prepared. Because this is a small
project, response times are best-effort rather than contractual.
Please give a reasonable window for a fix before disclosing details
publicly; coordinated disclosure after the fix is welcome, and
reporters are credited unless they ask not to be.

Security fixes go through the same evidence bar as everything else
here: a regression test that fails before the fix and passes after,
the full test suites, and CI. A claim of "fixed" is made only where
code and tests prove it.
