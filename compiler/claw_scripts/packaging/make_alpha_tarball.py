#!/usr/bin/env python3
"""Assemble an alpha `claw` tarball from one source commit.

The package README and BUILD-INFO.txt are rendered from the
templates beside this script with the *same* commit value, and
the staged copies are verified before anything is archived:
each must name that commit, neither may keep a template
placeholder, and no other 40-hex commit may appear in either
file. That guard exists because the published v0.3.0-alpha.2
tarball shipped a README naming the alpha.1 commit
(b84f9c79...) while its BUILD-INFO.txt correctly named the
alpha.2 source commit (00562646...): the two files had been
written by hand from different sources. The published tarball
is not edited; this script is the source future packages are
built from, so the mismatch cannot recur silently.

Usage (from a clean checkout of the commit being packaged,
with a Release product `claw` binary already built and
stripped from that commit):

    python3 compiler/claw_scripts/packaging/make_alpha_tarball.py \
        --package-version v0.3.0-alpha.3 \
        --claw-binary build-release/claw \
        --out-dir /path/to/release-dir

`--commit` defaults to `git rev-parse HEAD` of the repository
containing this script; an explicit commit must resolve in
that repository. A dirty working tree is refused unless
`--allow-dirty` is passed (the binary may then not match the
named commit, which is exactly what the guard is for).

`--self-test` renders a package around a dummy binary in a
temporary directory and checks the commit-consistency guard,
including that a stale foreign commit in a template is
rejected. It writes nothing outside the temporary directory.
"""

import argparse
import hashlib
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parents[2]
TARGET = "x86_64-unknown-linux-gnu"
COMMIT_RE = re.compile(r"\b[0-9a-f]{40}\b")
PLACEHOLDERS = ("@CLAW_PACKAGE_VERSION@", "@CLAW_SOURCE_COMMIT@")


def fail(message):
    raise SystemExit(f"make_alpha_tarball: {message}")


def git(*args):
    result = subprocess.run(
        ["git", "-C", str(REPO), *args],
        capture_output=True, text=True)
    if result.returncode != 0:
        fail(f"git {' '.join(args)} failed: "
             f"{result.stderr.strip()}")
    return result.stdout.strip()


def resolve_commit(explicit):
    commit = explicit or git("rev-parse", "HEAD")
    resolved = git("rev-parse", "--verify",
                   f"{commit}^{{commit}}")
    if not COMMIT_RE.fullmatch(resolved):
        fail(f"commit did not resolve to a full hash: {commit}")
    return resolved


def render(template_name, package_version, commit):
    text = (HERE / template_name).read_text()
    text = text.replace("@CLAW_PACKAGE_VERSION@",
                        package_version)
    text = text.replace("@CLAW_SOURCE_COMMIT@", commit)
    return text


def verify_rendered(name, text, commit):
    for placeholder in PLACEHOLDERS:
        if placeholder in text:
            fail(f"{name} still contains {placeholder}")
    named = set(COMMIT_RE.findall(text))
    if named != {commit}:
        fail(f"{name} names commit(s) {sorted(named)}, "
             f"expected exactly {commit}; refusing to "
             f"package a stale or mismatched commit")


def stage_and_archive(package_version, commit, claw_binary,
                      out_dir):
    if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+"
                        r"(-[0-9A-Za-z.-]+)?", package_version):
        fail(f"package version must look like "
             f"v0.3.0-alpha.3, got {package_version!r}")
    claw_binary = pathlib.Path(claw_binary)
    if not claw_binary.is_file():
        fail(f"claw binary not found: {claw_binary}")
    readme = render("README.md.in", package_version, commit)
    build_info = render("BUILD-INFO.txt.in",
                        package_version, commit)
    verify_rendered("README.md", readme, commit)
    verify_rendered("BUILD-INFO.txt", build_info, commit)

    package = f"claw-{package_version}-{TARGET}"
    out_dir = pathlib.Path(out_dir)
    stage = out_dir / "stage" / package
    if stage.exists():
        shutil.rmtree(stage)
    (stage / "examples").mkdir(parents=True)
    shutil.copy2(claw_binary, stage / "claw")
    (stage / "claw").chmod(0o755)
    shutil.copy2(REPO / "LICENSE", stage / "LICENSE")
    for example in ("hello.cat", "collections.cat"):
        shutil.copy2(HERE / "examples" / example,
                     stage / "examples" / example)
    # The bundled standard library is the official `std`
    # library package (claw.toml + root lib.cat gate
    # re-exporting the public modules) the compiler loads
    # at import time (`import std.string...`) from beside
    # the executable; a tarball without the package files
    # would ship a compiler whose stdlib imports cannot
    # resolve through the gate.
    for name in ("claw.toml", "lib.cat"):
        if not (REPO / "stdlib" / name).is_file():
            fail(f"stdlib/{name} missing: the stdlib package "
                 f"gate must ship in the tarball")
    shutil.copytree(REPO / "stdlib", stage / "stdlib")
    for name in ("claw.toml", "lib.cat"):
        if not (stage / "stdlib" / name).is_file():
            fail(f"staged stdlib/{name} missing after copy")
    (stage / "README.md").write_text(readme)
    (stage / "BUILD-INFO.txt").write_text(build_info)
    # Re-read what was staged: the archive must carry the
    # verified bytes, not a second rendering.
    verify_rendered("staged README.md",
                    (stage / "README.md").read_text(), commit)
    verify_rendered(
        "staged BUILD-INFO.txt",
        (stage / "BUILD-INFO.txt").read_text(), commit)

    tarball = out_dir / f"{package}.tar.gz"
    with tarfile.open(tarball, "w:gz") as archive:
        archive.add(stage, arcname=package)
    digest = hashlib.sha256(tarball.read_bytes()).hexdigest()
    (out_dir / f"{package}.tar.gz.sha256").write_text(
        f"{digest}  {package}.tar.gz\n")
    return tarball, digest


def self_test():
    commit = resolve_commit(None)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        dummy = tmp / "claw"
        dummy.write_bytes(b"dummy claw binary for self-test\n")
        tarball, digest = stage_and_archive(
            "v0.3.0-alpha.0-selftest", commit, dummy, tmp)
        with tarfile.open(tarball) as archive:
            names = archive.getnames()
            readme = archive.extractfile(
                [n for n in names
                 if n.endswith("/README.md")][0]
            ).read().decode()
            build_info = archive.extractfile(
                [n for n in names
                 if n.endswith("/BUILD-INFO.txt")][0]
            ).read().decode()
        for name in ("stdlib/claw.toml", "stdlib/lib.cat"):
            if not any(n.endswith("/" + name) for n in names):
                fail(f"self-test: tarball missing {name}")
        verify_rendered("tarball README.md", readme, commit)
        verify_rendered("tarball BUILD-INFO.txt",
                        build_info, commit)
        if hashlib.sha256(
                tarball.read_bytes()).hexdigest() != digest:
            fail("self-test sha256 mismatch")
        # The alpha.2 failure shape: a README naming a
        # foreign commit must be rejected, not packaged.
        stale = readme.replace(commit, "b" * 40)
        try:
            verify_rendered("stale README.md", stale, commit)
        except SystemExit:
            pass
        else:
            fail("self-test: stale commit was not rejected")
    print(f"self-test ok: README.md and BUILD-INFO.txt "
          f"both name {commit}; stale commit rejected")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package-version")
    parser.add_argument("--claw-binary")
    parser.add_argument("--commit")
    parser.add_argument("--out-dir")
    parser.add_argument("--allow-dirty", action="store_true")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args(argv)
    if args.self_test:
        self_test()
        return 0
    if not (args.package_version and args.claw_binary
            and args.out_dir):
        parser.error("--package-version, --claw-binary and "
                     "--out-dir are required (or --self-test)")
    commit = resolve_commit(args.commit)
    if not args.allow_dirty and git("status", "--porcelain"):
        fail("working tree is dirty; package from a clean "
             "checkout of the named commit, or pass "
             "--allow-dirty knowing the binary may not "
             "match it")
    tarball, digest = stage_and_archive(
        args.package_version, commit, args.claw_binary,
        args.out_dir)
    print(f"packaged {tarball} from {commit}")
    print(f"sha256 {digest}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
