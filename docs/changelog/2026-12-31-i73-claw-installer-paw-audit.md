# 2026-12-31 — i73: `.claw` installer + adversarial paw.lock/cache audit

Author-ratified 2026-12-31 layout, stage one: `~/.claw` is
compiler-owned (`toolchains/<version>-<triple>/` with the
stdlib inside, `config.toml`, lazy `cache/`/`logs/`/`tmp/`),
`~/.paw` is Paw-owned, `CLAW_HOME`/`PAW_HOME` override, one
rule on every OS, versions side by side without symlinks,
the portable tarball stays valid. i72 shipped stdlib
resolution and claw's read-only `paw.lock`/cache side; this
slice ships the installer and audits that read side
adversarially with real probes.

## Implemented

- **Installer** (`compiler/claw_scripts/packaging/
  install_claw.py`, following the `make_alpha_tarball.py`
  pattern): `install` from a build (`--claw-binary`, stdlib
  found beside it or `--stdlib-dir`), an extracted tarball
  folder (`--from-dir`), or the tarball itself (`--tarball`,
  entries confined to one top folder, links/traversal
  refused). The toolchain lands in
  `$CLAW_HOME/toolchains/<version>-<triple>/` (`bin/claw`,
  `stdlib/`, `lib/` only when the source ships it) staged
  beside the target and renamed into place, with
  `.claw-toolchain.toml` recording every file's SHA-256.
  `bin/claw` is a shim script (no symlink) execing the
  selected toolchain: `CLAW_TOOLCHAIN`, else
  `default-toolchain` in `config.toml`, else the only
  installed toolchain; several with no selection is an
  error, never a guess. Reinstalling identical content is
  a no-op; the same version with different content is
  refused naming the differing file. No `cache/`, `logs/`,
  `tmp/` or empty `lib/` decoration is created. The
  installer never edits shell startup files; it prints the
  one `PATH` line. `list`, `set-default`, and `uninstall`
  (removes only installer-owned files, default falls back
  to a remaining toolchain, foreign files in the home are
  untouched, empty installer folders are pruned) complete
  the stage. GNU/Linux x86_64 proven; the Windows shim form
  is staged, the layout rule is already the same.
- **Audit fixes** (each proven by a probe against the i72
  binary first, then pinned by tests):
  - Whole-graph identity: a transitive locked package that
    was declared but not imported was only checked for
    presence — a version-mismatched manifest, a missing
    `lib.cat`, or extra declared dependencies passed. Every
    lock entry now validates identity (manifest
    name/version/entry, root `lib.cat`, declared edges
    exactly the locked edges), imported or not.
  - Cache escape by path dependency: a cached package
    declaring `evil = { path = "../../../../evil" }` loaded
    and ran code outside the locked graph. A cache package
    may now declare only locked version dependencies.
  - Cache escape by symlink: a symlinked cache root,
    `lib.cat`, or submodule was followed out of the
    checksum-named folder. The package tree is walked once
    per load; any link or non-regular entry is named.
    `PAW_HOME` itself may still be a symlink (the user's
    home, not a package escaping its checksum).
  - A cyclic locked graph (`a` ↔ `b`) was accepted; the
    lock must now be a DAG even when no import walks it.
  - `default-toolchain-foo = "..."` in `config.toml` was
    read as the toolchain selection (prefix match); the key
    must now end at the selection key.
  - `PAW_HOME="~/paw"` (quoted, unexpanded by the shell)
    named a literal `~` folder; a leading `~/` now expands.
- **Already exact, recorded**: stale lock (manifest version
  moved), checksum-folder mismatch (locked folder absent,
  tutored by name), duplicate package name at two versions,
  traversal spellings in lock name/SHA-256, read-only cache
  runs exact, relative `PAW_HOME` resolves against the cwd
  with the absolute searched path named, undeclared
  transitive import rejected, root name colliding with a
  dependency name rejected, `[link]` library names are bare
  names only (traversal refused in config parsing).

## Residual

- Content-checksum verification of cached bytes stays Paw's
  fetch-time job (no canonical tree hash yet); claw verifies
  identity, not byte contents.
- An unreachable extra lock entry is identity-validated but
  not rejected: reachability can also arrive through a path
  dependency's version dependencies, so pruning stale
  entries is Paw's `paw fetch` job.
- Windows installer/shim, Paw itself, registry/git fetching
  and audit remain staged.

## Tests

- New ctest `claw-installer` (`run_installer_tests.py`):
  install from a build into a temp `CLAW_HOME`, layout/shim/
  default with no decoration folders, hello exact through
  the shim using the toolchain stdlib and through the real
  toolchain binary (`../stdlib`), idempotent reinstall
  byte-identical, same-version-different-content refused,
  second version side by side from a tarball with a marker
  stdlib module, default switching + `CLAW_TOOLCHAIN`
  override, tarball traversal refused, uninstall fallback
  and last-toolchain cleanup leaving a foreign file intact.
- ctest `package-path-dependency` extended with the audit
  cases above (transitive identity unimported, path-dep and
  symlink escapes, cyclic/duplicate/traversal locks,
  checksum-folder mismatch, read-only cache, relative and
  tilde `PAW_HOME`, `default-toolchain-foo` prefix key).
- Gate (this slice, GNU/Linux x86_64): product build rc=0,
  0 compiler warnings (system clang++ 18.1.3, LLVM SDK
  23.1.3 `llvm-config`); frontend counted suite 2197 cases
  passed (not down); ctest 23 tests — 21 passed in the full
  run, `native-object-api` not run (its test target had not
  been built) and `native-direct-integration` timed out at
  600 s under shared-CPU lane load, both then passed on
  rerun (`native-object-api` 0.04 s,
  `native-direct-integration` 163.44 s), so 23/23 with the
  rerun stated.
