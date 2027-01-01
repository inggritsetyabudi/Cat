# i75 compatibility edition and `@since`/`@deprecated` — 2027-01-01

Ratified decision (author, 1 January 2027): a project declares the
language **edition** it targets in `claw.toml`; breaking changes land
only in a major release (while Cat is `0.x`, the minor number is the
breaking number); an API is deprecated for exactly one release before
removal; there is no ABI promise across releases. The user-facing
contract is [`docs/language/compatibility.md`](../language/compatibility.md);
the accepted ledger slice is `G2-COMPAT-EDITION`.

## What landed

- **Editions.** Known editions are `"0.3"` (language version 0.3.x)
  and `"0.4"` (0.4.x, current): while Cat is 0.x an edition is
  named by the language version it targets, and annual edition
  names start at 1.0 (author decision, 1 January 2027). An absent `edition` defaults to the
  current edition so older projects keep working; an unknown edition
  is a tutor error naming the known editions, never a guess.
  `claw init` writes the current edition. Each package in a
  dependency graph gates against its own manifest edition; bundled
  `std`/`core` units and standalone `.cat` files target the current
  edition. The manifest `version` is the package's own exact
  Semantic Version (`MAJOR.MINOR.PATCH`), validated as such and kept
  separate from the language target: a young package at
  `version = "0.1.0"` can use a 0.4.0 language API by declaring
  `edition = "0.4"`. One policy header
  (`compiler/claw_frontend/compat/compat.h`) owns the edition table,
  SemVer parsing, and the next-breaking-release rule so the parser,
  sema, the workspace loader, and `claw doc` cannot disagree.
- **Annotations.** `@since(version = "0.4.0", edition = "0.4",
  description = "...")` joins the closed builtin list, and
  `@deprecated` gains the dated form
  `@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement =
  "...", description = "...")`; the bare `@deprecated` stays valid.
  Fields are a closed list of named string literals, each at most
  once: unknown, duplicate, or non-string fields are declaration
  errors, versions must be exact SemVer, an `@since` edition must be
  known and agree with its version, `description` alone does not
  date an API, an empty `replacement` is rejected, and when both
  deprecation dates are present `removed_in` must be exactly the
  next breaking release after `since`. Targets are `fn`, method,
  `shape`, `choice`, `contract`, and `static`; `implements`,
  `foreign c`, and `main` are rejected by name. A generated
  `@constructor` `new` carries its shape's dating.
- **Use-site gating (sema).** Metadata travels through signatures
  and `share` exports/re-exports. Calls (including generic and
  imported), method calls, type references, shape literals, choice
  construction, contract bounds/implementations, and static reads
  gate against the using package's edition: a too-new `@since` is
  `error[CAT0120]` tutoring raising the edition; a deprecated use is
  `warning[CAT0118]` naming the replacement and removal version when
  declared; a use at or after `removed_in` is `error[CAT0121]`.
  Reports dedupe per line/API/code, a declaration naming itself is
  not a use, and the generic-call path no longer skips the
  deprecation check.
- **Release profile.** `CAT0118` stays a warning in `--release`: a
  release build whose only warnings are deprecations succeeds and
  produces its artifact with no `CAT0008` summary. Every other
  warning keeps the existing release promotion (dead code `CAT0301`
  included, owned by its separate lane); in mixed cases `CAT0118`
  keeps its diagnostic-order place as a warning while the blocking
  warnings promote around it.
- **Docs surface.** `claw doc` renders `**Since** …` /
  `**Deprecated** …` lines under documented share items, renders a
  dated item even without a `///` comment (still counted
  undocumented for the empty-result explanation), and keeps origin
  dating through `share import` re-exports. `claw ast` dumps the
  annotation named fields.

## Tests

- New `compiler/claw_tests/cli/run_compat_tests.py`, registered in
  ctest (`compat-edition`, both build variants; the `--release`
  artifact check skips loudly on the no-LLVM variant) and in
  `run_all_tests.sh`: edition 0.3/2026/absent/unknown, `@since`
  ok/future, removal, release warning-only artifact, doc rendering,
  twelve annotation negatives, bare `@deprecated`, and
  shape/method/generic/imported gating.
- Frontend counted fixtures `revise_compat_*.cat` /
  `revise_bad_compat_*.cat` in `run_frontend_tests.sh`.
- Build-UX release partition updated: `CAT0118` alone succeeds in
  release; mixed `CAT0106`/`CAT0301` still promote with `CAT0008`.
- Doc-command golden for dating lines, undocumented-but-dated items,
  and re-export dating.
- Syntax appendix 202 → 203 entries (132N/7C/62R/2?); G2 ledger
  517 → 518 IDs (110 `[diterima compiler]`) on this lane; the i75
  union with `G2-STDLIB-PACKAGE` is 519 IDs (111 accepted).

## Gate

Product build with Clang 18.1.3 and LLVM SDK 23.1.3
(`llvm-direct-lld`): build rc 0, `[126/126] Linking CXX executable
claw` on the resumed parallel build. Compatibility suite: 27 checks
passed. Frontend counted suite: 2205 counted cases passed.
Build-UX, CLI-status, doc-command, and AST suites passed. CTest
subset (mir-analysis, driver-fs, syntax-form-inventory,
frontend-inventory-audit, diagnostic-quality, compat-edition,
fingerprint-cache, package-path-dependency): 8/8 passed. Syntax
appendix guard: 203 entries (132N/7C/62R/2?); diagnostic-codes
guard and `FEATURE-STATUS: PASS` validator passed. Full ctest:
24/25 passed under the ctest harness, with
`native-direct-integration` hitting its 600s timeout twice under
multi-lane CPU contention; the same suite run directly passed
(`[default-backend/pass]`, rc 0). `run_all_tests.sh` (with
`CLAW_SANITIZER_CLANG` pinned to the LLVM SDK clang): all suites
passed, including the compatibility suite (27 checks) and the
frontend counted suite (2205 cases).

## Residuals

- Paw's separate manifest reader is not yet aligned on edition
  validation; claw's loader is authoritative for builds and the paw
  lane owns that alignment (not touched here).
- `claw doc` does not render methods, so a dated method gates at
  call sites but has no doc block.
- Operator dispatch through a dated contract method and
  method-as-value forms do not gate the method metadata itself;
  naming the contract in a bound or implementation does.
- No ABI compatibility mechanism is implemented or promised; future
  editions require a ratified table and docs update.
- The edition naming (`"0.3"`/`"0.4"` while Cat is 0.x, annual
  names from 1.0) and the package-version/language-target
  separation were ratified by the author on 1 January 2027.
