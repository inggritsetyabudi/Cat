# README logo, badges, and status refresh — 19 December 2026

`README.md` refreshed at maintainer request while the overflow slice runs:

- C@ circuit-cat logo header and Claw claw-slash logo, each with
  `prefers-color-scheme` dark/light variants under `docs/assets/`
  (`cat-logo.png`, `cat-logo-dark.png`, `claw-logo.png`,
  `claw-logo-dark.png`). The PNG files themselves are uploaded through
  the GitHub web UI; this change carries the README text only, and the
  README must not merge before the assets exist on the branch.
- Badges: CI workflow status, Apache-2.0 license, C++20 compiler,
  Linux-first platform, in-development status.
- Fast / Safe / Simple slogan with one-line meanings.
- Stale claims fixed: default `llvm-direct-lld` build with no external
  `clang`, legacy `--native-backend=clang` deprecated (`CAT0302`),
  Arena final implemented, `Pool[T, N]` frontend-tracked with native
  lowering rejected by name, Windows CI disabled by decision,
  frontend-first focus, and the honest verdict that the frontend is
  not yet declared ready for perfect production lowering. No
  production-readiness claim.
- Repository layout tree and documentation links, including the
  frontend syntax inventory.

Boundary: documentation only; no compiler, test, or design-status
change, and no G2 label movement.

Validation actually run: every relative link target in the new README
checked to exist in the tree; the first-program example compiled and
ran with the product `claw` built from main `115fc36`, printing
exactly `Hello, Cat!` and `42`.
