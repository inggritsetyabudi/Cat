# 2026-12-31 — i74: Paw source-form identity + adversarial fetch/lock/cache hardening

Residual from i73, closed first: a registry version
declaration (`mylib = "0.1.0"`) silently matched a
`paw.lock` git pin carrying the same version, at the root,
declared-but-unused, and as a cached package's transitive
edge. One dependency has one source, and the lock must pin
that source. Then a second adversarial pass over
`paw fetch` / `paw.lock` / cache with real probes against
the i73 binaries; every fix below was a proven acceptance
first, then pinned by tests. No new ledger ID: this
hardens `G2-PAW-LOCK` and `G2-PAW-FETCH` (no count
change from this slice; the i76 union ledger is 520 ID,
112 accepted, after `G2-STDLIB-READDIR-METADATA` and the
i75 stdlib-package/compatibility rows).

## Fixed

- **Source-form identity (claw)**: a version declaration
  only matches a `registry` lock source at the exact
  version; a git pin with the same version is a named,
  tutored source mismatch in `ensureLockedDependency`
  (root, unused, and path-importer forms) and for a cached
  package's declared edge in `validateCachePackage`. The
  git-form vs registry-lock direction was already exact.
- **Lock presence is validated**: a `paw.lock` beside the
  manifest is parsed and its whole graph identity-checked
  even when the root declares no locked dependency (a
  malformed lock was silently ignored); a lock path that
  exists but is not a regular file is named corrupt, not
  missing. Lock graph walks are binary-searched and
  iterative: a tampered 30000-entry chain fails by name
  fast instead of quadratic/recursive. Lock sources must
  carry a fetchable URL (no option shape, `::` transport,
  unknown scheme, or `-` authority).
- **Cache identity**: a planted top-level `.git` (unhashed
  by the tree checksum), `.gitmodules`, or prebuilt binary
  inside the cache is rejected by claw and by Paw's
  re-fetch scan, as are an empty folder and a symlinked or
  non-folder cache root on the Paw side.
- **Strict prior lock (Paw)**: `paw fetch` parsed an
  existing `paw.lock` leniently, so deleting its `sha256`
  lines turned a moved tag into a silent re-pin. The prior
  lock is now parsed with claw's strict format rules
  (sorted unique entries, exact keys, closed DAG); a
  malformed lock is a named error tutoring restore or
  delete-whole-to-re-pin.
- **Lock staging never follows a planted symlink**: the
  staged lock file was the fixed name `paw.lock.tmp`, which
  a cloned project could pre-plant as a symlink and have
  Paw truncate the target. Staging is now an exclusively
  created (`O_EXCL|O_NOFOLLOW`) per-process file renamed
  over `paw.lock`. Scratch/staged tree removal likewise
  unlinks a pre-planted symlink instead of walking it.
- **Graph identity across source forms (Paw)**: path-first
  then git with one name, two path packages with one name,
  a dependency named as the root project, a path
  dependency cycle, a wrong path version assertion, and a
  path dependency that is an application package all
  fetched cleanly and only failed (or never failed, when
  unused) at build time. All are named fetch errors now,
  in every walk order.
- **Manifest parity at fetch**: fetched/root/path
  manifests are held to claw's identity rules Paw skipped
  -- `[link] libraries` bare-name fence and duplicate key,
  required 4-digit `edition`, `entry` form, UTF-8 with BOM
  tolerated -- so a package claw would refuse is never
  cached or locked first. An ssh URL authority starting
  with `-` (the `-oProxyCommand` shape) is rejected by
  name in Paw and claw instead of relying on git's refusal.
  `PAW_HOME="~/paw"` expands in Paw exactly as in claw.
- **Exact-blob extraction**: `.gitattributes` transforms
  (ident, text/eol, filter) and a user `core.autocrlf`
  config rewrote fetched source between repository and
  cache, so one pin could checksum differently per
  machine. Checkout now unsets the transforming attributes
  via `$GIT_DIR/info/attributes` (highest precedence) and
  pins `core.autocrlf=false`/`core.eol=lf`; the cache
  holds the exact committed bytes.

## Residual, honest

- Claw still does not re-hash cache contents at build time
  (Paw fetch-time job, i72/i73 boundary); identity and
  extraction-rule shapes are checked, byte contents are
  not.
- An unreachable extra lock entry is identity-validated
  but not rejected; pruning is `paw fetch`'s rewrite.
- A diamond declaring one git dependency by rev and by a
  tag resolving to that same revision is still a named
  conflict (Paw does not resolve the second pin to merge);
  aligning the declarations is the tutor.
- Clone downloads full history before the extraction
  bounds apply; shallow/partial fetch is a later slice.
- Registry, `paw add`/`update`/audit, submodules, rename
  dependencies, version ranges, multi-version graphs, and
  `paw fetch` on Windows remain staged.

## Tests

- ctest `paw-fetch` extended: version-form vs git lock
  (root/unused/transitive), malformed lock with no locked
  deps (claw + Paw), deleted-sha prior lock, planted
  `paw.lock.tmp` symlink victim untouched, graph identity
  cases, fetched `[link]`/edition/ssh-authority
  rejections, exact-blob extraction under ident/eol
  attributes plus autocrlf config, cache `.git`/empty
  folder/symlinked-root tamper, restored exact run.
- ctest `package-path-dependency` extended: root and
  cached-edge source mismatch, malformed lock without
  locked deps, cache `.git`/prebuilt rejection, restored
  exact run.
