#!/usr/bin/env python3
"""Paw fetch stage one: git dependencies pinned by tag/rev,
fetched from local file:// repositories (no network) into a
temp PAW_HOME cache, paw.lock written deterministically, and
the consumer then builds/runs offline through lock + cache.
Branch pins, registry versions, non-library packages,
prebuilt binaries, symlinks, tampered cache contents and a
moved tag under a locked version are each rejected by name."""
import argparse, hashlib, os, shutil, stat, subprocess, sys, tempfile
from pathlib import Path

def run(exe, *args, cwd=None, env=None):
    full = dict(os.environ)
    for key in ("CLAW_HOME", "PAW_HOME", "CLAW_STDLIB_DIR",
                "CLAW_TOOLCHAIN", "NO_COLOR"):
        full.pop(key, None)
    if env:
        full.update(env)
    return subprocess.run([str(exe), *args], capture_output=True,
                          text=True, cwd=cwd, timeout=120, env=full)

def req(cond, msg, r=None):
    if not cond:
        extra = (f"\nexit={r.returncode}\nstdout:\n{r.stdout}\n"
                 f"stderr:\n{r.stderr}") if r else ""
        raise SystemExit(f"FAIL: {msg}{extra}")

def write(root, rel, text):
    p = root / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text)
    return p

GIT_ENV = {"GIT_AUTHOR_NAME": "Paw Test",
           "GIT_AUTHOR_EMAIL": "paw@test.invalid",
           "GIT_COMMITTER_NAME": "Paw Test",
           "GIT_COMMITTER_EMAIL": "paw@test.invalid",
           "GIT_CONFIG_NOSYSTEM": "1"}

def git(repo, *args):
    env = dict(os.environ); env.update(GIT_ENV)
    r = subprocess.run(["git", "-C", str(repo), *args],
                       capture_output=True, text=True, timeout=60,
                       env=env)
    req(r.returncode == 0, f"git {' '.join(args)} in {repo}", r)
    return r.stdout.strip()

def make_repo(base, name, files, tag=None):
    repo = base / name
    repo.mkdir(parents=True)
    env = dict(os.environ); env.update(GIT_ENV)
    r = subprocess.run(["git", "init", "-q", "-b", "main", str(repo)],
                       capture_output=True, text=True, timeout=60,
                       env=env)
    req(r.returncode == 0, f"git init {name}", r)
    for rel, text in files.items():
        write(repo, rel, text)
    git(repo, "add", "-A")
    git(repo, "commit", "-qm", f"{name} fixture")
    if tag:
        git(repo, "tag", tag)
    return repo, git(repo, "rev-parse", "HEAD")

def canonical_sha(root):
    """Independent recomputation of the documented tree hash:
    byte-sorted relative paths, each framed path NUL size NUL
    contents NUL."""
    files = []
    for p in root.rglob("*"):
        if p.is_file() and ".git" not in p.relative_to(root).parts:
            files.append(p.relative_to(root).as_posix())
    h = hashlib.sha256()
    for rel in sorted(files):
        data = (root / rel).read_bytes()
        h.update(rel.encode()); h.update(b"\0")
        h.update(str(len(data)).encode()); h.update(b"\0")
        h.update(data); h.update(b"\0")
    return h.hexdigest()

def manifest(name, version, entry, deps=""):
    return (f'[project]\nname = "{name}"\nversion = "{version}"\n'
            f'edition = "2026"\nentry = "{entry}"\n\n'
            f'[dependencies]\n{deps}')

def main():  # run_paw_fetch_tests.py fixture+runner in one
    ap = argparse.ArgumentParser()
    ap.add_argument("--compiler", required=True)
    ap.add_argument("--paw", required=True)
    claw = Path(ap.parse_args().compiler).resolve()
    paw = Path(ap.parse_args().paw).resolve()
    with tempfile.TemporaryDirectory(prefix="paw-fetch-") as td:
        base = Path(td)
        paw_home = base / "pawhome"
        env = {"PAW_HOME": str(paw_home),
               "CLAW_HOME": str(base / "clawhome-empty")}

        # --- CLI surface ---
        r = run(paw, "--version")
        req(r.returncode == 0 and r.stdout.startswith("paw "),
            "paw --version", r)
        r = run(paw, "--help")
        req(r.returncode == 0 and "paw fetch" in r.stdout
            and "\x1b" not in r.stdout,
            "paw --help plain through a pipe", r)
        r = run(paw, "add", "mylib")
        req(r.returncode != 0 and "staged" in r.stderr,
            "paw add rejected as staged by name", r)
        print("[paw/pass] CLI surface")

        # --- Fixture repositories (local, file://) ---
        other_repo, other_rev = make_repo(base, "otherlib-repo", {
            "claw.toml": manifest("otherlib", "0.2.0", "lib.cat"),
            "lib.cat": "share fn base() -> Int32 { return 40 }\n",
        }, tag="v0.2.0")
        other_url = f"file://{other_repo}"
        my_repo, my_rev = make_repo(base, "mylib-repo", {
            "claw.toml": manifest(
                "mylib", "0.1.0", "lib.cat",
                f'otherlib = {{ git = "{other_url}", '
                f'tag = "v0.2.0" }}\n'),
            "lib.cat": ("import otherlib.{ base }\n"
                        "share fn answer() -> Int32 "
                        "{ return base() + 2 }\n"),
        }, tag="v0.1.0")
        my_url = f"file://{my_repo}"

        write(base, "app/claw.toml", manifest(
            "app", "0.1.0", "main.cat",
            f'mylib = {{ git = "{my_url}", tag = "v0.1.0" }}\n'))
        write(base, "app/main.cat",
              "import mylib.{ answer }\n"
              "fn main() { println(answer()) }\n")

        # Before fetch: claw is offline and tutors paw fetch.
        r = run(claw, "check", str(base / "app"), env=env)
        req(r.returncode != 0 and "paw fetch" in r.stderr
            and "offline" in r.stderr,
            "git dep without lock tutors paw fetch", r)
        req(not paw_home.exists(),
            "claw creates nothing under PAW_HOME")

        # --- Fetch: transitive git graph into the cache ---
        r = run(paw, "fetch", str(base / "app"), env=env)
        req(r.returncode == 0 and "\x1b" not in r.stdout
            and "2 fetched" in r.stdout,
            "paw fetch transitive git graph", r)
        lock = (base / "app" / "paw.lock").read_text()
        cache = paw_home / "cache" / "packages"
        cached = sorted(p.name for p in cache.iterdir())
        req(len(cached) == 2, f"two cache packages: {cached}")
        my_cache = next(p for p in cache.iterdir()
                        if p.name.startswith("mylib-0.1.0-"))
        other_cache = next(p for p in cache.iterdir()
                           if p.name.startswith("otherlib-0.2.0-"))
        my_sha = my_cache.name.rsplit("-", 1)[1]
        other_sha = other_cache.name.rsplit("-", 1)[1]
        # Checksum is the documented canonical tree hash,
        # recomputed independently here.
        req(canonical_sha(my_cache) == my_sha,
            "mylib cache checksum is canonical tree hash")
        req(canonical_sha(other_cache) == other_sha,
            "otherlib cache checksum is canonical tree hash")
        # Cache is read-only and carries no .git.
        mode = stat.S_IMODE((my_cache / "lib.cat").stat().st_mode)
        req(mode & 0o222 == 0, "cache files are read-only")
        req(not (my_cache / ".git").exists(), "cache has no .git")
        # Lockfile: deterministic, sorted, exact source pins.
        expected_lock = (
            "# paw.lock -- generated by Paw; do not edit.\n"
            "version = 1\n\n"
            "[[package]]\n"
            'name = "mylib"\nversion = "0.1.0"\n'
            f'source = "git+{my_url}#{my_rev}"\n'
            f'sha256 = "{my_sha}"\n'
            'dependencies = ["otherlib 0.2.0"]\n\n'
            "[[package]]\n"
            'name = "otherlib"\nversion = "0.2.0"\n'
            f'source = "git+{other_url}#{other_rev}"\n'
            f'sha256 = "{other_sha}"\n'
            "dependencies = []\n")
        req(lock == expected_lock,
            f"paw.lock exact deterministic form:\n{lock}")
        print("[paw/pass] fetch transitive git, lock exact, "
              "checksum canonical, cache read-only")

        # --- Consumer runs offline: sources gone, lock+cache only
        moved = base / "repos-away"
        moved.mkdir()
        shutil.move(str(my_repo), str(moved / "mylib-repo"))
        shutil.move(str(other_repo), str(moved / "otherlib-repo"))
        r = run(claw, "run", str(base / "app"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "consumer runs exact offline after fetch", r)
        # Second run republishes build-info over the first:
        # the git form must not write an empty dependency-info
        # token the next build refuses as not its own.
        r = run(claw, "run", str(base / "app"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "second offline run republishes build-info exact", r)
        shutil.move(str(moved / "mylib-repo"), str(my_repo))
        shutil.move(str(moved / "otherlib-repo"), str(other_repo))
        print("[paw/pass] offline consumer run exact (42)")

        # --- Idempotent re-fetch: same lock bytes, no refetch ---
        r = run(paw, "fetch", str(base / "app"), env=env)
        req(r.returncode == 0 and "0 fetched" in r.stdout
            and "2 already cached" in r.stdout,
            "re-fetch idempotent", r)
        req((base / "app" / "paw.lock").read_text() == lock,
            "re-fetch lock bytes identical")
        print("[paw/pass] idempotent re-fetch")

        # --- Rev pin form ---
        write(base, "app2/claw.toml", manifest(
            "app2", "0.1.0", "main.cat",
            f'mylib = {{ git = "{my_url}", rev = "{my_rev}" }}\n'))
        write(base, "app2/main.cat",
              "import mylib.{ answer }\n"
              "fn main() { println(answer()) }\n")
        r = run(paw, "fetch", str(base / "app2"), env=env)
        req(r.returncode == 0, "rev pin fetch", r)
        r = run(claw, "run", str(base / "app2"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "rev pin consumer runs exact", r)
        # A rev pin that disagrees with the lock is stale.
        write(base, "app2/claw.toml", manifest(
            "app2", "0.1.0", "main.cat",
            f'mylib = {{ git = "{my_url}", '
            f'rev = "{"0" * 40}" }}\n'))
        r = run(claw, "check", str(base / "app2"), env=env)
        req(r.returncode != 0 and "stale" in r.stderr
            and "paw fetch" in r.stderr,
            "rev pin vs lock mismatch is stale by name", r)
        print("[paw/pass] rev pin fetch/run + stale lock tutor")

        # --- Rejections by name ---
        def consumer(dirname, deps):
            write(base, f"{dirname}/claw.toml",
                  manifest(dirname, "0.1.0", "main.cat", deps))
            write(base, f"{dirname}/main.cat",
                  "fn main() { println(1) }\n")
            return base / dirname

        app = consumer("branchapp",
                       f'mylib = {{ git = "{my_url}", '
                       f'branch = "main" }}\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "branch" in r.stderr
            and "tag" in r.stderr,
            "branch pin rejected tutoring tag/rev (paw)", r)
        r = run(claw, "check", str(app), env=env)
        req(r.returncode != 0 and "branch" in r.stderr,
            "branch pin rejected (claw)", r)
        req(not (app / "paw.lock").exists(),
            "failed fetch writes no paw.lock")

        app = consumer("regapp", 'mylib = "0.1.0"\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "registry" in r.stderr
            and "staged" in r.stderr,
            "registry version rejected staged by name", r)

        app = consumer("unpinned",
                       f'mylib = {{ git = "{my_url}" }}\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "pinned by exactly one" in r.stderr,
            "unpinned git rejected", r)

        app = consumer("shortrev",
                       f'mylib = {{ git = "{my_url}", '
                       f'rev = "abc123" }}\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "40-hex" in r.stderr,
            "short rev rejected", r)
        # Unknown compatibility edition: Paw rejects it with
        # claw's known list instead of fetching a package
        # claw would refuse to load; no lock is written.
        write(base, "edapp/claw.toml",
              manifest("edapp", "0.1.0", "main.cat",
                       f'mylib = {{ git = "{my_url}", '
                       f'tag = "v0.1.0" }}\n').replace(
                           'edition = "2026"', 'edition = "2099"'))
        write(base, "edapp/main.cat", "fn main() { println(1) }\n")
        r = run(paw, "fetch", str(base / "edapp"), env=env)
        req(r.returncode != 0 and "unknown project edition '2099'"
            in r.stderr and "2026" in r.stderr,
            "unknown edition rejected by paw naming known editions", r)
        req(not (base / "edapp/paw.lock").exists(),
            "unknown-edition fetch writes no paw.lock")
        print("[paw/pass] branch/registry/unpinned/short-rev "
              "rejected by name")

        # Not a library package; name mismatch.
        app_repo, _ = make_repo(base, "tool-repo", {
            "claw.toml": manifest("tool", "0.1.0", "main.cat"),
            "main.cat": "fn main() { println(1) }\n",
        }, tag="v0.1.0")
        app = consumer("toolapp",
                       f'tool = {{ git = "file://{app_repo}", '
                       f'tag = "v0.1.0" }}\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "not a library package" in r.stderr,
            "application package rejected as dependency", r)
        app = consumer("wrongname",
                       f'other = {{ git = "{my_url}", '
                       f'tag = "v0.1.0" }}\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "must match project.name" in r.stderr,
            "name mismatch rejected", r)

        # Prebuilt binary and symlink in a package.
        bin_repo, _ = make_repo(base, "binlib-repo", {
            "claw.toml": manifest("binlib", "0.1.0", "lib.cat"),
            "lib.cat": "share fn f() -> Int32 { return 1 }\n",
            "native.o": "not really an object",
        }, tag="v0.1.0")
        app = consumer("binapp",
                       f'binlib = {{ git = "file://{bin_repo}", '
                       f'tag = "v0.1.0" }}\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "prebuilt binary" in r.stderr,
            "prebuilt binary rejected", r)

        link_repo = base / "linklib-repo"
        link_repo.mkdir()
        env_git = dict(os.environ); env_git.update(GIT_ENV)
        subprocess.run(["git", "init", "-q", "-b", "main",
                        str(link_repo)], check=True, env=env_git)
        write(link_repo, "claw.toml",
              manifest("linklib", "0.1.0", "lib.cat"))
        write(link_repo, "lib.cat",
              "share fn f() -> Int32 { return 1 }\n")
        os.symlink("/etc/hostname", link_repo / "escape.txt")
        git(link_repo, "add", "-A")
        git(link_repo, "commit", "-qm", "linklib fixture")
        git(link_repo, "tag", "v0.1.0")
        app = consumer("linkapp",
                       f'linklib = {{ git = "file://{link_repo}", '
                       f'tag = "v0.1.0" }}\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "symlink" in r.stderr,
            "symlink rejected", r)
        print("[paw/pass] non-library/name/prebuilt/symlink "
              "rejected by name")

        # --- Tampered cache: checksum conflict on re-fetch ---
        # (run_paw_fetch_tests.py)
        victim = my_cache / "lib.cat"
        victim.chmod(0o644)
        victim.write_text("share fn answer() -> Int32 "
                          "{ return 7 }\n")
        r = run(paw, "fetch", str(base / "app"), env=env)
        req(r.returncode != 0 and "immutable cache" in r.stderr,
            "tampered cache rejected on re-fetch", r)
        # Restore: delete the cache folder, fetch again.
        for p in sorted(my_cache.rglob("*"), reverse=True):
            p.chmod(0o755)
        my_cache.chmod(0o755)
        shutil.rmtree(my_cache)
        r = run(paw, "fetch", str(base / "app"), env=env)
        req(r.returncode == 0 and "1 fetched" in r.stdout,
            "cache restored after delete + fetch", r)
        r = run(claw, "run", str(base / "app"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "restored cache runs exact", r)
        print("[paw/pass] tampered cache rejected, restore exact")

        # --- Moved tag under a locked version: never silent ---
        write(my_repo, "lib.cat",
              "import otherlib.{ base }\n"
              "share fn answer() -> Int32 { return base() + 3 }\n")
        git(my_repo, "commit", "-qam", "sneaky same-version change")
        git(my_repo, "tag", "-f", "v0.1.0")
        r = run(paw, "fetch", str(base / "app"), env=env)
        req(r.returncode != 0 and "already locked" in r.stderr
            and "never" in r.stderr,
            "moved tag same version rejected", r)
        git(my_repo, "tag", "-f", "v0.1.0", my_rev)
        git(my_repo, "reset", "-q", "--hard", my_rev)
        print("[paw/pass] moved tag under locked version rejected")

        # --- Path dependency walked for its git dependencies ---
        write(base, "midlib/claw.toml", manifest(
            "midlib", "0.1.0", "lib.cat",
            f'otherlib = {{ git = "{other_url}", '
            f'tag = "v0.2.0" }}\n'))
        write(base, "midlib/lib.cat",
              "import otherlib.{ base }\n"
              "share fn mid() -> Int32 { return base() + 2 }\n")
        write(base, "pathapp/claw.toml", manifest(
            "pathapp", "0.1.0", "main.cat",
            'midlib = { path = "../midlib" }\n'))
        write(base, "pathapp/main.cat",
              "import midlib.{ mid }\n"
              "fn main() { println(mid()) }\n")
        r = run(paw, "fetch", str(base / "pathapp"), env=env)
        req(r.returncode == 0 and "path dependency midlib" in r.stdout,
            "path dependency walked, git dep locked", r)
        lock = (base / "pathapp" / "paw.lock").read_text()
        req('name = "otherlib"' in lock and 'name = "midlib"' not in lock,
            "lock holds fetched packages only")
        r = run(claw, "run", str(base / "pathapp"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "path+git graph runs exact offline", r)
        print("[paw/pass] path dependency walked for git deps")

        # --- Package identity is project.name, not the folder
        # name (ratified 2027-01-01), in the declared graph
        # Paw walks: same folder basename with distinct
        # project.name values fetches fine; one project.name
        # at two roots, the root name claimed by a dependency,
        # one root under two names, a self-dependency and a
        # path cycle are errors naming both paths, and a
        # failed fetch writes no paw.lock. ---
        def path_lib(rel, name, deps=""):
            write(base, f"{rel}/claw.toml",
                  manifest(name, "0.1.0", "lib.cat", deps))
            write(base, f"{rel}/lib.cat",
                  "share fn v() -> Int32 { return 1 }\n")
        path_lib("dup/x/lib", "alpha")
        path_lib("dup/y/lib", "beta")
        app = consumer("dupapp",
                       'alpha = { path = "../dup/x/lib" }\n'
                       'beta = { path = "../dup/y/lib" }\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode == 0 and "path dependency alpha" in r.stdout
            and "path dependency beta" in r.stdout,
            "same folder basename, distinct project.name", r)
        path_lib("dup2/x/shared", "shared")
        path_lib("dup2/y/shared", "shared")
        path_lib("dup2/left", "left",
                 'shared = { path = "../x/shared" }\n')
        path_lib("dup2/right", "right",
                 'shared = { path = "../y/shared" }\n')
        app = consumer("dup2app",
                       'left = { path = "../dup2/left" }\n'
                       'right = { path = "../dup2/right" }\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0
            and str(base / "dup2/x/shared") in r.stderr
            and str(base / "dup2/y/shared") in r.stderr
            and "project.name" in r.stderr,
            "duplicate project.name diamond both paths", r)
        req(not (app / "paw.lock").exists(),
            "duplicate-name fetch writes no paw.lock")
        path_lib("dup3/other", "dup3app")
        app = consumer("dup3app",
                       'dup3app = { path = "../dup3/other" }\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0
            and str(base / "dup3/other") in r.stderr
            and "dup3app" in r.stderr,
            "root project.name claimed by dependency", r)
        path_lib("dup4/real", "real")
        app = consumer("dup4app",
                       'real = { path = "../dup4/real" }\n'
                       'zzz = { path = "../dup4/real" }\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "one name" in r.stderr
            and str(base / "dup4/real") in r.stderr,
            "same root under two names rejected", r)
        path_lib("dup5/selflib", "selflib",
                 'selflib = { path = "." }\n')
        app = consumer("dup5app",
                       'selflib = { path = "../dup5/selflib" }\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "cycle" in r.stderr
            and str(base / "dup5/selflib") in r.stderr,
            "self-dependency rejected as cycle", r)
        path_lib("dup6/aa", "aa", 'bb = { path = "../bb" }\n')
        path_lib("dup6/bb", "bb", 'aa = { path = "../aa" }\n')
        app = consumer("dup6app",
                       'aa = { path = "../dup6/aa" }\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0 and "cycle" in r.stderr
            and str(base / "dup6/aa") in r.stderr
            and str(base / "dup6/bb") in r.stderr,
            "path cycle rejected naming chain", r)
        # Git dependency claiming a path package's name,
        # walked after the path declaration (sorted order:
        # midlib path first, otherlib git second is distinct;
        # here the git name equals the path name).
        path_lib("dup7/otherlib", "otherlib")
        app = consumer("dup7app",
                       'aaa = { path = "../dup7/otherlib" }\n'
                       f'otherlib = {{ git = "{other_url}", '
                       f'tag = "v0.2.0" }}\n')
        # aaa points at package otherlib: name mismatch fires
        # first, still naming the path; the pure git-vs-path
        # claim is the root-name form below.
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0
            and str(base / "dup7/otherlib") in r.stderr,
            "path name mismatch names the folder", r)
        app = consumer("otherlib",
                       f'otherlib = {{ git = "{other_url}", '
                       f'tag = "v0.2.0" }}\n')
        r = run(paw, "fetch", str(app), env=env)
        req(r.returncode != 0
            and str(base / "otherlib") in r.stderr
            and "project.name" in r.stderr,
            "git dep claiming root project.name rejected", r)
        print("[paw/pass] duplicate project.name graph "
              "rejected naming both paths")

    print("Paw fetch tests passed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
