# compiler/claw_scripts/packaging

Source of the alpha binary tarball: the package `README.md`
and `BUILD-INFO.txt` templates, the bundled `examples/`, and
`make_alpha_tarball.py`, which renders both files from one
commit value and refuses to archive if either names a
different (stale) commit, keeps a placeholder, or the working
tree is dirty.

This folder exists because the published `v0.3.0-alpha.2`
tarball was assembled by hand outside the repository: its
`README.md` named the alpha.1 commit
`b84f9c791089461cf5e781238045e33a10247b60` while its
`BUILD-INFO.txt` correctly named the alpha.2 source commit
`0056264627d918d325ca23aebca9a453c0afa7ef`. The published
tarball is left as-is (its SHA-256 stays the published one);
future packages are built from here so the two files cannot
disagree again.

Build a Release product binary from a clean checkout of the
commit being packaged, strip it, then:

```bash
python3 compiler/claw_scripts/packaging/make_alpha_tarball.py \
    --package-version v0.3.0-alpha.3 \
    --claw-binary build-release/claw \
    --out-dir /path/to/release-dir
```

`--self-test` exercises the rendering and the stale-commit
guard around a dummy binary without writing outside a
temporary directory. This is an alpha packaging aid, not a
supported release distribution or installer.

`install_claw.py` is the first-stage `~/.claw` installer: it
installs a build, an extracted tarball folder, or the tarball
itself into `$CLAW_HOME/toolchains/<version>-<triple>/`
(default `~/.claw`), writes the `bin/claw` shim and the
`default-toolchain` config line, and uninstalls only what it
owns. Reinstalling identical content is a no-op; the same
version with different content is refused. See
`docs/getting_started/PACKAGES.md` for the layout contract.
