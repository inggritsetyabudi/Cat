# Paw cache contents re-hash against `paw.lock` at build/check time

Audit finding closed: claw verified a locked cache
package's *identity* (folder named for the locked
name/version/checksum, cached `claw.toml` agreeing, locked
edges exact, no links out) but never its *contents*. A
same-size edit inside the immutable cache — `base()`
returning 97 instead of the locked 40, so the program
prints 99 instead of 42 — built and ran silently, because
content-checksum verification was Paw's fetch-time job
only.

- Before any cached source loads, claw re-hashes every
  locked cache package's whole tree under the canonical
  tree checksum Paw defined at fetch time (byte-sorted
  relative paths, framed path NUL size NUL contents NUL)
  and compares it with the SHA-256 `paw.lock` pins: once
  per package per load, for the whole locked graph
  imported or not, offline. The SHA-256 implementation is
  the one Paw already used, now shared by both binaries so
  the two sides cannot drift.
- Identity checks still run first, so a tampered manifest,
  missing `lib.cat` gate, path-dependency escape, symlink,
  `.git`/`.gitmodules` or prebuilt binary keeps its
  specific tutor. The checksum then catches what identity
  cannot: an edited, added or deleted file, and a lock
  checksum the contents do not hash to (both hashes named).
  An empty folder — invisible to a file checksum — and a
  tree over Paw's fetch bounds (10000 files, 64 MiB per
  file, 256 MiB total, which also caps re-hash work) are
  named tampering. Every rejection tutors `paw fetch`
  (delete that cache folder and fetch again; a wrong lock
  is restored from version control or re-pinned
  explicitly). Claw never repairs the cache, downloads, or
  falls back to the tampered bytes.
- A local path dependency is never re-hashed against
  `paw.lock`: editing one is the user's own source
  changing, and its new value runs, even beside a locked
  graph that stays pinned.
- Measured cost (Release, clang 18, LLVM 23.1.3, median
  `claw check`, basis vs re-hash): 2 packages / 8 files —
  noise (6.9 ms vs 6.2 ms); 25 packages / 1050 files /
  3.91 MiB — 9.1 ms vs 39.0 ms (+30 ms); 50 packages /
  2600 files / 97.66 MiB — 10.6 ms vs 519.7 ms (+509 ms),
  about 190 MiB/s for the shared scalar SHA-256. There is
  deliberately no metadata verification cache: skipping
  the hash on matching size/mtime would re-open exactly
  the same-size edit this check exists to catch, since
  both are restorable by whoever edited the cache. If
  locked graphs reach the tens-of-MiB scale in practice,
  SHA-NI (present on the proven target) or parallel
  per-package hashing is the measured next step; neither
  is speculated into this slice.
- Residual, stated plainly: verification is point-in-time
  before cached sources load; a concurrent writer swapping
  bytes between the re-hash and the source load is not
  fd-pinned (the same window the existing symlink checks
  have). Checking a cache folder directly as the root
  project is a local project check, not a locked
  dependency, and is not lock-hashed.

Evidence: package suite fixtures now name and lock cache
folders by the real canonical checksum (recomputed
independently in the test) instead of a placeholder hash,
with adversarial cases for tamper (check/build/run, no
silent repair, restored exact 42), added/deleted file,
empty folder, symlinked file with identical bytes,
over-bound sparse file, wrong lock checksum naming both
hashes, transitive tamper unimported, read-only cache
exact, and edited path dependency unhashed; the paw-fetch
suite rejects a tampered fetched cache on the claw side
before re-fetch and an empty cache folder by claw too.

Ledger: `G2-PAW-LOCK` scope/evidence/residual updated in
place; no new ID, counts unchanged (521 IDs, 113
accepted). No syntax change; appendix unchanged.
