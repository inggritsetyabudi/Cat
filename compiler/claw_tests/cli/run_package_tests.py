#!/usr/bin/env python3
"""Path/version dependency, lib.cat gate, paw.lock, stdlib
resolution (.claw layout) and claw doc empty-result tests."""
import argparse, hashlib, os, shutil, subprocess, sys, tempfile
from pathlib import Path

def run(claw, *args, cwd=None, env=None):
    full = dict(os.environ)
    # Isolate from the developer's real ~/.claw and ~/.paw:
    # every case below sets the homes it means to test.
    for key in ("CLAW_HOME", "PAW_HOME", "CLAW_STDLIB_DIR",
                "CLAW_TOOLCHAIN"):
        full.pop(key, None)
    if env:
        full.update(env)
    return subprocess.run([str(claw), *args], capture_output=True, text=True,
                          cwd=cwd, timeout=60, env=full)

def req(cond, msg, r=None):
    if not cond:
        extra = f"\nexit={r.returncode}\nstdout:\n{r.stdout}\nstderr:\n{r.stderr}" if r else ""
        raise SystemExit(f"FAIL: {msg}{extra}")

def write(root, rel, text):
    p = root / rel; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(text)

def canonical_sha(files):
    """Independent recomputation of the documented Paw tree
    checksum: byte-sorted relative paths, each framed
    path NUL size NUL contents NUL. The cache fixtures below
    are named and locked by this real checksum, so claw's
    build-time re-hash verifies them exactly as it verifies
    a cache `paw fetch` installed."""
    h = hashlib.sha256()
    for rel in sorted(files):
        data = files[rel].encode()
        h.update(rel.encode()); h.update(b"\0")
        h.update(str(len(data)).encode()); h.update(b"\0")
        h.update(data); h.update(b"\0")
    return h.hexdigest()

def main():  # run_package_tests.py fixture+runner in one
    ap = argparse.ArgumentParser(); ap.add_argument("--compiler", required=True)
    claw = Path(ap.parse_args().compiler).resolve()
    with tempfile.TemporaryDirectory(prefix="claw-pkg-") as td:
        base = Path(td)
        # library package: gate re-exports, internal stays private
        write(base, "mylib/claw.toml",
              '[project]\nname = "mylib"\nversion = "0.1.0"\nedition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n')
        write(base, "mylib/src/api.cat",
              "share shape Point {\n  share x: Int32\n}\n"
              "share fn make(x: Int32) -> Point { return Point { x: x } }\n"
              "share fn hidden() -> Int32 { return 9 }\n")
        write(base, "mylib/lib.cat",
              "/// Adds one.\nshare fn inc(x: Int32) -> Int32 { return x + 1 }\n"
              "share import src.api.{ Point, make }\n"
              "share import src.api as api\n")
        # consumer app
        write(base, "app/claw.toml",
              '[project]\nname = "app"\nversion = "0.1.0"\nedition = "0.4"\nentry = "main.cat"\n\n[dependencies]\nmylib = { path = "../mylib" }\n')
        write(base, "app/main.cat",
              "import mylib.{ inc, Point, make, api }\n"
              "fn main() {\n  val p = make(41)\n"
              "  println(inc(p.x))\n  println(api.make(1).x)\n}\n")
        r = run(claw, "run", str(base / "app"))
        req(r.returncode == 0 and "42" in r.stdout and "\n1" in r.stdout,
            "path dependency run exact", r)
        print("[pkg/pass] path dep root items + re-exported module run native")

        # internal submodule not reachable, non-reexported item rejected
        write(base, "app/main.cat", "import mylib.src.api.{ hidden }\nfn main() { println(hidden()) }\n")
        r = run(claw, "check", str(base / "app"))
        req(r.returncode != 0 and "lib.cat" in r.stderr,
            "internal submodule rejected naming gate", r)
        write(base, "app/main.cat", "import mylib.{ hidden }\nfn main() { println(hidden()) }\n")
        r = run(claw, "check", str(base / "app"))
        req(r.returncode != 0 and "lib.cat" in r.stderr,
            "non-reexported item rejected naming gate", r)
        print("[pkg/pass] gate rejects internal/non-reexported")

        # share import outside lib root rejected
        write(base, "app/main.cat", "share import mylib.{ inc }\nfn main() { println(inc(1)) }\n")
        r = run(claw, "check", str(base / "app"))
        req(r.returncode != 0 and "lib.cat" in r.stderr,
            "share import in app rejected", r)
        # library root: check ok, build rejected, doc renders gate
        r = run(claw, "check", str(base / "mylib"))
        req(r.returncode == 0, "library check", r)
        r = run(claw, "build", str(base / "mylib"))
        req(r.returncode != 0 and "library package" in r.stderr,
            "library build rejected", r)
        r = run(claw, "doc", str(base / "mylib"))
        req(r.returncode == 0 and "# inc" in r.stdout and "Adds one." in r.stdout,
            "doc library folder renders lib.cat", r)
        print("[pkg/pass] library root check/build/doc")

        # claw doc never silent (run_package_tests.py)
        write(base, "plain.cat", "fn main() { println(1) }\n")
        r = run(claw, "doc", str(base / "plain.cat"))  # run_package_tests.py
        req(r.returncode == 0 and r.stdout == "" and "no documented share items" in r.stderr,
            "doc empty result explained", r)
        write(base, "plain.cat", "share fn f() -> Int32 { return 1 }\n")
        r = run(claw, "doc", str(base / "plain.cat"))
        req(r.returncode == 0 and "1 without a ///" in r.stderr,
            "doc undocumented share counted", r)
        r = run(claw, "doc", cwd=str(base / "mylib"))
        req(r.returncode == 0 and "# inc" in r.stdout, "bare doc in workspace", r)
        print("[pkg/pass] claw doc empty/bare never silent")
        # --- Diamond version assertion: load order must not
        # decide whether a wrong path-dep version passes ---
        write(base, "leaf/claw.toml",
              '[project]\nname = "leaf"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n')
        write(base, "leaf/lib.cat",
              "share shape Token {\n  share v: Int32\n}\n"
              "share fn token() -> Token { return Token { v: 42 } }\n"
              "share fn read(t: Token) -> Int32 { return t.v }\n")
        for side in ("left", "right"):
            write(base, f"{side}/claw.toml",
                  f'[project]\nname = "{side}"\nversion = "0.1.0"\n'
                  'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n'
                  'leaf = { path = "../leaf" }\n')
            write(base, f"{side}/lib.cat",
                  "share import leaf.{ Token, token }\n"
                  f"share fn get_{side}() -> Token {{ return token() }}\n")
        write(base, "dapp/claw.toml",
              '[project]\nname = "dapp"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n[dependencies]\n'
              'left = { path = "../left" }\n'
              'right = { path = "../right" }\n'
              'leaf = { path = "../leaf", version = "9.9.9" }\n')
        # leaf loads through left/right before dapp's own wrong
        # assertion is seen; both import orders must reject.
        for first, second in (("left", "right"), ("right", "left")):
            write(base, "dapp/main.cat",
                  f"import {first}.{{ get_{first} }}\n"
                  f"import {second}.{{ get_{second} }}\n"
                  "import leaf.{ read }\n"
                  f"fn main() {{ println(read(get_{first}()) + read(get_{second}())) }}\n")
            r = run(claw, "check", str(base / "dapp"))
            req(r.returncode != 0 and "declares version 9.9.9" in r.stderr
                and "is version 0.1.0" in r.stderr,
                f"diamond wrong assertion rejected ({first} first)", r)
        # Wrong assertion in a transitive importer (right),
        # leaf already loaded through left first.
        write(base, "dapp/claw.toml",
              '[project]\nname = "dapp"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n[dependencies]\n'
              'left = { path = "../left" }\n'
              'right = { path = "../right" }\n'
              'leaf = { path = "../leaf", version = "0.1.0" }\n')
        write(base, "right/claw.toml",
              '[project]\nname = "right"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n'
              'leaf = { path = "../leaf", version = "9.9.9" }\n')
        write(base, "dapp/main.cat",
              "import left.{ get_left }\nimport right.{ get_right }\n"
              "import leaf.{ read }\n"
              "fn main() { println(read(get_left()) + read(get_right())) }\n")
        r = run(claw, "check", str(base / "dapp"))
        req(r.returncode != 0 and "declares version 9.9.9" in r.stderr,
            "diamond transitive wrong assertion rejected", r)
        # Matching assertions everywhere: exact native run.
        write(base, "right/claw.toml",
              '[project]\nname = "right"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n'
              'leaf = { path = "../leaf", version = "0.1.0" }\n')
        r = run(claw, "run", str(base / "dapp"))
        req(r.returncode == 0 and r.stdout.strip() == "84",
            "diamond matching assertions run exact", r)
        print("[pkg/pass] diamond version assertion both orders")

        # --- claw doc: re-export-only gate renders origin docs;
        # folder entry comes from claw.toml, not file presence ---
        write(base, "gate/claw.toml",
              '[project]\nname = "gate"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n')
        write(base, "gate/src/api.cat",
              "/// A point.\nshare shape Point {\n  share x: Int32\n}\n"
              "/// Makes one.\n"
              "share fn make(x: Int32) -> Point { return Point { x: x } }\n")
        write(base, "gate/lib.cat",
              "/// Re-exported point.\nshare import src.api.{ Point, make }\n")
        write(base, "gate/main.cat",
              "/// Main item.\nshare fn other() -> Int32 { return 2 }\n"
              "fn main() { println(other()) }\n")
        r = run(claw, "doc", str(base / "gate"))
        req(r.returncode == 0 and r.stderr == "" and r.stdout ==
            "Re-exported point.\n\n# Point\n\nA point.\n\n"
            "## Point.x\n\n```cat\nshare shape Point\n"
            "share x: Int32\n```\n\n"
            "# make\n\nMakes one.\n",
            "doc re-export-only gate exact, entry=lib.cat wins over main.cat", r)
        # Application entry: lib.cat beside main.cat is not the entry.
        write(base, "gate/claw.toml",
              '[project]\nname = "gate"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n[dependencies]\n')
        r = run(claw, "doc", str(base / "gate"))
        req(r.returncode == 0 and r.stdout == "# other\n\nMain item.\n",
            "doc entry=main.cat wins over lib.cat", r)
        print("[pkg/pass] claw doc re-export gate + manifest entry")

        # --- Paw foundation: paw.lock + cache, offline claw ---
        # The cache folders are named and locked by the real
        # canonical tree checksum of their contents, exactly
        # as `paw fetch` installs them; claw re-hashes the
        # contents against paw.lock at build/check time.
        other_files = {
            "claw.toml":
                '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
                'edition = "0.4"\nentry = "lib.cat"\n\n'
                '[dependencies]\n',
            "lib.cat": "share fn base() -> Int32 { return 40 }\n",
        }
        my_files = {
            "claw.toml":
                '[project]\nname = "mylib"\nversion = "0.1.0"\n'
                'edition = "0.4"\nentry = "lib.cat"\n\n'
                '[dependencies]\n'
                'otherlib = "0.2.0"\n',
            "lib.cat":
                "import otherlib.{ base }\n"
                "share fn answer() -> Int32 { return base() + 2 }\n",
            "notes.txt": "locked package notes\n",
        }
        sha_a = canonical_sha(my_files)
        sha_b = canonical_sha(other_files)
        paw_home = base / "pawhome"
        cache = paw_home / "cache" / "packages"
        # otherlib: leaf library package in the cache.
        other_cache = cache / f"otherlib-0.2.0-{sha_b}"
        for rel, text in other_files.items():
            write(other_cache, rel, text)
        # mylib 0.1.0 in the cache, depending on otherlib.
        my_cache = cache / f"mylib-0.1.0-{sha_a}"
        for rel, text in my_files.items():
            write(my_cache, rel, text)
        lock_text = (
            "# paw.lock -- generated by Paw; do not edit.\n"
            "version = 1\n\n"
            "[[package]]\n"
            'name = "mylib"\nversion = "0.1.0"\nsource = "registry"\n'
            f'sha256 = "{sha_a}"\n'
            'dependencies = ["otherlib 0.2.0"]\n\n'
            "[[package]]\n"
            'name = "otherlib"\nversion = "0.2.0"\nsource = "registry"\n'
            f'sha256 = "{sha_b}"\n'
            "dependencies = []\n")
        write(base, "vapp/claw.toml",
              '[project]\nname = "vapp"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n[dependencies]\n'
              'mylib = "0.1.0"\n')
        write(base, "vapp/main.cat",
              "import mylib.{ answer }\n"
              "fn main() { println(answer()) }\n")
        env = {"PAW_HOME": str(paw_home),
               "CLAW_HOME": str(base / "clawhome-empty")}
        # No paw.lock: offline tutor, never opaque, never download.
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "paw fetch" in r.stderr
            and "offline" in r.stderr and "no paw.lock" in r.stderr,
            "version dep without paw.lock tutors paw fetch", r)
        # Valid lock + cache: exact native run through the
        # transitive locked graph, and no folder is created.
        write(base, "vapp/paw.lock", lock_text)
        before = sorted(str(p) for p in paw_home.rglob("*"))
        r = run(claw, "run", str(base / "vapp"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "version dep via paw.lock + cache runs exact", r)
        after = sorted(str(p) for p in paw_home.rglob("*"))
        req(before == after, "claw creates nothing under PAW_HOME", r)
        req(not (base / "clawhome-empty").exists(),
            "claw creates nothing under CLAW_HOME", r)
        print("[pkg/pass] paw.lock + cache version dep exact, offline")
        # Lock valid, cache absent: same honest tutor.
        r = run(claw, "check", str(base / "vapp"),
                env={"PAW_HOME": str(base / "pawhome-absent")})
        req(r.returncode != 0 and "paw fetch" in r.stderr
            and "not in the Paw cache" in r.stderr,
            "locked package missing from cache tutors paw fetch", r)
        req(not (base / "pawhome-absent").exists(),
            "missing cache is not created lazily by claw", r)
        # Stale lock (manifest version moved): named, tutored.
        write(base, "vapp/claw.toml",
              '[project]\nname = "vapp"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n[dependencies]\n'
              'mylib = "0.3.0"\n')
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "stale" in r.stderr
            and "paw fetch" in r.stderr,
            "stale paw.lock rejected by name", r)
        write(base, "vapp/claw.toml",
              '[project]\nname = "vapp"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n[dependencies]\n'
              'mylib = "0.1.0"\n')
        # Invalid locks: each rejected naming paw.lock.
        bad_locks = {
            "bad sha": lock_text.replace(sha_a, "xyz"),
            "unsorted": lock_text.replace(
                'name = "mylib"', 'name = "zlib"'),
            "unknown key": lock_text.replace(
                'source = "registry"', 'origin = "registry"', 1),
            "future format": lock_text.replace(
                "version = 1", "version = 2", 1),
            "open graph": lock_text.replace(
                'dependencies = ["otherlib 0.2.0"]',
                'dependencies = ["otherlib 0.9.0"]'),
            "duplicate key": lock_text.replace(
                'version = "0.1.0"', 'version = "0.1.0"\nversion = "0.1.0"', 1),
        }
        for label, text in bad_locks.items():
            write(base, "vapp/paw.lock", text)
            r = run(claw, "check", str(base / "vapp"), env=env)
            req(r.returncode != 0 and "paw.lock" in r.stderr,
                f"invalid paw.lock rejected: {label}", r)
        write(base, "vapp/paw.lock", lock_text)
        print("[pkg/pass] paw.lock invalid/stale/missing-cache tutors")
        # Declared-but-unused version dep is still validated.
        write(base, "vapp/main.cat", "fn main() { println(1) }\n")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode == 0, "unused version dep with lock ok", r)
        (base / "vapp" / "paw.lock").unlink()
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "paw fetch" in r.stderr,
            "unused version dep without lock rejected", r)
        print("[pkg/pass] declared version dep validated unused too")

        # --- Adversarial paw.lock/cache audit (i73): identity
        # is validated for the whole locked graph, the cache
        # cannot link or path-depend out of itself, and a
        # cyclic lock is invalid even unimported. ---
        write(base, "vapp/paw.lock", lock_text)
        write(base, "vapp/main.cat",
              "import mylib.{ answer }\n"
              "fn main() { println(answer()) }\n")
        # Transitive identity mismatch: presence is not
        # identity. (The unimported-graph proof is the
        # re-hash section below; here mylib stays byte-exact
        # so otherlib's own identity tutor is what fires,
        # before its content hash.)
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "9.9.9"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n')
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "does not match paw.lock" in r.stderr
            and "declares name" in r.stderr,
            "transitive cache version mismatch rejected", r)
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n'
              'extralib = "0.1.0"\n')
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "does not cover" in r.stderr,
            "transitive cache extra declared dep rejected", r)
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n')
        (other_cache / "lib.cat").rename(other_cache / "lib.cat.bak")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "no root lib.cat" in r.stderr,
            "transitive cache missing lib.cat rejected", r)
        (other_cache / "lib.cat.bak").rename(other_cache / "lib.cat")
        # A path dependency inside the cache escapes the locked
        # graph; rejected declared or imported.
        write(base, "evil/claw.toml",
              '[project]\nname = "evil"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n')
        write(base, "evil/lib.cat",
              "share fn secret() -> Int32 { return 7 }\n")
        rel_evil = os.path.relpath(base / "evil", my_cache)
        write(my_cache, "claw.toml",
              '[project]\nname = "mylib"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n'
              'otherlib = "0.2.0"\n'
              f'evil = {{ path = "{rel_evil}" }}\n')
        write(my_cache, "lib.cat",
              "import evil.{ secret }\n"
              "share fn answer() -> Int32 { return secret() }\n")
        r = run(claw, "run", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "path dependency" in r.stderr,
            "cache path-dep escape rejected", r)
        write(my_cache, "claw.toml",
              '[project]\nname = "mylib"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n'
              'otherlib = "0.2.0"\n')
        write(my_cache, "lib.cat",
              "import otherlib.{ base }\n"
              "share fn answer() -> Int32 { return base() + 2 }\n")
        # Symlinks: cache root, lib.cat and a submodule may not
        # link out of the checksum-named folder.
        real_other = base / "real-other"
        shutil.copytree(other_cache, real_other)
        shutil.rmtree(other_cache)
        other_cache.symlink_to(real_other, target_is_directory=True)
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "not in the Paw cache" in r.stderr,
            "symlinked cache root rejected", r)
        other_cache.unlink()
        shutil.copytree(real_other, other_cache)
        (other_cache / "lib.cat").unlink()
        (other_cache / "lib.cat").symlink_to(real_other / "lib.cat")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "not a regular file" in r.stderr,
            "symlinked lib.cat in cache rejected", r)
        (other_cache / "lib.cat").unlink()
        write(other_cache, "lib.cat",
              "share fn base() -> Int32 { return 40 }\n")
        write(base, "outside.cat",
              "share fn answer() -> Int32 { return 42 }\n")
        (my_cache / "src").mkdir()
        (my_cache / "src" / "api.cat").symlink_to(
            base / "outside.cat")
        write(my_cache, "lib.cat", "share import src.api.{ answer }\n")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "not a regular file" in r.stderr,
            "symlinked submodule in cache rejected", r)
        shutil.rmtree(my_cache / "src")
        write(my_cache, "lib.cat",
              "import otherlib.{ base }\n"
              "share fn answer() -> Int32 { return base() + 2 }\n")
        # Cyclic locked graph, duplicate name at two versions,
        # and traversal spellings are invalid locks.
        cyclic = lock_text.replace(
            'name = "otherlib"\nversion = "0.2.0"\n'
            'source = "registry"\n'
            f'sha256 = "{sha_b}"\ndependencies = []',
            'name = "otherlib"\nversion = "0.2.0"\n'
            'source = "registry"\n'
            f'sha256 = "{sha_b}"\n'
            'dependencies = ["mylib 0.1.0"]')
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n'
              'mylib = "0.1.0"\n')
        write(base, "vapp/paw.lock", cyclic)
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "cycle" in r.stderr,
            "cyclic paw.lock rejected", r)
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n')
        for label, text in {
            "duplicate name versions": lock_text.replace(
                'name = "otherlib"', 'name = "mylib"'),
            "traversal name": lock_text.replace(
                'name = "mylib"', 'name = "../mylib"'),
            "traversal sha": lock_text.replace(
                sha_a, "../" + sha_a[3:]),
        }.items():
            write(base, "vapp/paw.lock", text)
            r = run(claw, "check", str(base / "vapp"), env=env)
            req(r.returncode != 0 and "paw.lock" in r.stderr,
                f"invalid paw.lock rejected: {label}", r)
        write(base, "vapp/paw.lock", lock_text)
        # Cache folder under a different checksum: the locked
        # folder is simply absent, tutored by name.
        wrong = cache / f"otherlib-0.2.0-{'0' * 64}"
        other_cache.rename(wrong)
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "not in the Paw cache" in r.stderr
            and sha_b in r.stderr,
            "checksum folder mismatch tutors locked folder", r)
        wrong.rename(other_cache)
        # Read-only cache: claw only reads it.
        for p in sorted(paw_home.rglob("*"), reverse=True):
            p.chmod(0o555 if p.is_dir() else 0o444)
        try:
            r = run(claw, "run", str(base / "vapp"), env=env)
            req(r.returncode == 0 and r.stdout.strip() == "42",
                "read-only cache runs exact", r)
        finally:
            for p in sorted(paw_home.rglob("*")):
                p.chmod(0o755 if p.is_dir() else 0o644)
        # Relative and tilde PAW_HOME resolve deterministically.
        r = run(claw, "check", str(base / "vapp"),
                env={"PAW_HOME": "pawhome"}, cwd=str(base))
        req(r.returncode == 0, "relative PAW_HOME resolves from cwd", r)
        r = run(claw, "check", str(base / "vapp"),
                env={"PAW_HOME": "~/pawhome", "HOME": str(base)},
                cwd=str(base / "evil"))
        req(r.returncode == 0, "tilde PAW_HOME expands to HOME", r)
        print("[pkg/pass] paw.lock/cache adversarial audit")

        # --- Package identity is project.name, not the folder
        # name (ratified 2027-01-01): same folder basename at
        # different paths is fine when project.name differs;
        # one project.name at two roots in the declared graph
        # is an error naming both paths, imported or not. ---
        def lib_pkg(rel, name, deps="", body=None):
            write(base, f"{rel}/claw.toml",
                  f'[project]\nname = "{name}"\nversion = "0.1.0"\n'
                  f'edition = "0.4"\nentry = "lib.cat"\n\n'
                  f'[dependencies]\n{deps}')
            write(base, f"{rel}/lib.cat",
                  body or f"share fn v_{name}() -> Int32 "
                          f"{{ return 1 }}\n")
        def app_pkg(rel, name="app", deps="",
                    main="fn main() { println(1) }\n"):
            write(base, f"{rel}/claw.toml",
                  f'[project]\nname = "{name}"\nversion = "0.1.0"\n'
                  f'edition = "0.4"\nentry = "main.cat"\n\n'
                  f'[dependencies]\n{deps}')
            write(base, f"{rel}/main.cat", main)
        # Positive: x/lib (alpha) + y/lib (beta), native run.
        lib_pkg("dup/x/lib", "alpha",
                body="share fn av() -> Int32 { return 20 }\n")
        lib_pkg("dup/y/lib", "beta",
                body="share fn bv() -> Int32 { return 22 }\n")
        app_pkg("dup/app",
                deps='alpha = { path = "../x/lib" }\n'
                     'beta = { path = "../y/lib" }\n',
                main="import alpha.{ av }\nimport beta.{ bv }\n"
                     "fn main() { println(av() + bv()) }\n")
        r = run(claw, "run", str(base / "dup/app"))
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "same folder name, different project.name runs", r)
        r = run(claw, "check", str(base / "dup/app"))
        req(r.returncode == 0,
            "same folder name, different project.name checks", r)
        print("[pkg/pass] same folder basename, distinct "
              "project.name exact")
        # Negative: diamond, same project.name at two roots,
        # one side declared but never imported.
        lib_pkg("dup2/x/shared", "shared",
                body="share fn sv() -> Int32 { return 1 }\n")
        lib_pkg("dup2/y/shared", "shared",
                body="share fn sv() -> Int32 { return 2 }\n")
        lib_pkg("dup2/left", "left",
                deps='shared = { path = "../x/shared" }\n',
                body="import shared.{ sv }\n"
                     "share fn lv() -> Int32 { return sv() }\n")
        lib_pkg("dup2/right", "right",
                deps='shared = { path = "../y/shared" }\n',
                body="import shared.{ sv }\n"
                     "share fn rv() -> Int32 { return sv() }\n")
        for main in ("import left.{ lv }\n"
                     "fn main() { println(lv()) }\n",
                     "fn main() { println(1) }\n"):
            app_pkg("dup2/app",
                    deps='left = { path = "../left" }\n'
                         'right = { path = "../right" }\n',
                    main=main)
            r = run(claw, "check", str(base / "dup2/app"))
            req(r.returncode != 0
                and str(base / "dup2/x/shared") in r.stderr
                and str(base / "dup2/y/shared") in r.stderr
                and "project.name" in r.stderr,
                "duplicate project.name diamond rejected "
                "naming both paths, unimported too", r)
        print("[pkg/pass] duplicate project.name diamond "
              "both paths")
        # Root name claimed by a dependency, unimported; the
        # same root under two names; a self-dependency; a
        # declared path cycle.
        lib_pkg("dup3/other", "app",
                body="share fn ov() -> Int32 { return 5 }\n")
        app_pkg("dup3/app", deps='app = { path = "../other" }\n')
        r = run(claw, "check", str(base / "dup3/app"))
        req(r.returncode != 0
            and str(base / "dup3/app") in r.stderr
            and str(base / "dup3/other") in r.stderr,
            "root project.name claimed by dependency rejected", r)
        lib_pkg("dup4/real", "real",
                body="share fn rv() -> Int32 { return 3 }\n")
        app_pkg("dup4/app",
                deps='real = { path = "../real" }\n'
                     'zzz = { path = "../real" }\n',
                main="import real.{ rv }\n"
                     "fn main() { println(rv()) }\n")
        r = run(claw, "check", str(base / "dup4/app"))
        req(r.returncode != 0 and "one name" in r.stderr
            and str(base / "dup4/real") in r.stderr,
            "same root under two names rejected", r)
        lib_pkg("dup5/selflib", "selflib",
                deps='selflib = { path = "." }\n',
                body="share fn ov() -> Int32 { return 5 }\n")
        app_pkg("dup5/app",
                deps='selflib = { path = "../selflib" }\n',
                main="import selflib.{ ov }\n"
                     "fn main() { println(ov()) }\n")
        r = run(claw, "check", str(base / "dup5/app"))
        req(r.returncode != 0 and "cycle" in r.stderr
            and str(base / "dup5/selflib") in r.stderr,
            "self-dependency rejected as cycle", r)
        lib_pkg("dup6/aa", "aa", deps='bb = { path = "../bb" }\n',
                body="share fn av() -> Int32 { return 1 }\n")
        lib_pkg("dup6/bb", "bb", deps='aa = { path = "../aa" }\n',
                body="share fn bv() -> Int32 { return 2 }\n")
        app_pkg("dup6/app", deps='aa = { path = "../aa" }\n',
                main="import aa.{ av }\n"
                     "fn main() { println(av()) }\n")
        r = run(claw, "check", str(base / "dup6/app"))
        req(r.returncode != 0 and "cycle" in r.stderr
            and str(base / "dup6/aa") in r.stderr
            and str(base / "dup6/bb") in r.stderr,
            "declared path cycle rejected naming chain", r)
        print("[pkg/pass] root-name claim, two-names, self "
              "and cycle rejected")
        # Transitive locked name colliding with a root path
        # package: left declares locked shared (never imports
        # it), root declares path shared.
        lib_pkg("dup7/shared", "shared",
                body="share fn sv() -> Int32 { return 1 }\n")
        lib_pkg("dup7/left", "left", deps='shared = "0.1.0"\n',
                body="share fn lv() -> Int32 { return 1 }\n")
        app_pkg("dup7/app",
                deps='left = { path = "../left" }\n'
                     'shared = { path = "../shared" }\n',
                main="import left.{ lv }\nimport shared.{ sv }\n"
                     "fn main() { println(lv() + sv()) }\n")
        r = run(claw, "check", str(base / "dup7/app"), env=env)
        req(r.returncode != 0 and "paw.lock" in r.stderr,
            "transitive locked dep without lock tutors", r)
        print("[pkg/pass] transitive locked graph validated")
        # --- Module path collisions in one package ---
        # File + folder claiming one module path, either side
        # loaded.
        app_pkg("mod1/app",
                main="import math.sub.{ sv }\n"
                     "fn main() { println(sv()) }\n")
        write(base, "mod1/app/math.cat",
              "share fn mv() -> Int32 { return 1 }\n")
        write(base, "mod1/app/math/sub.cat",
              "share fn sv() -> Int32 { return 2 }\n")
        r = run(claw, "check", str(base / "mod1/app"))
        req(r.returncode != 0
            and str(base / "mod1/app/math.cat") in r.stderr
            and str(base / "mod1/app/math") in r.stderr
            and "one module path" in r.stderr,
            "math.cat + math/ folder collision both paths", r)
        app_pkg("mod1/app",
                main="import math.{ mv }\n"
                     "fn main() { println(mv()) }\n")
        r = run(claw, "check", str(base / "mod1/app"))
        req(r.returncode != 0 and "one module path" in r.stderr,
            "math.cat loaded with math/ modules rejected", r)
        # A folder of plain assets claims no module path.
        (base / "mod1/app/math/sub.cat").unlink()
        write(base, "mod1/app/math/logo.txt", "x")
        r = run(claw, "check", str(base / "mod1/app"))
        req(r.returncode == 0,
            "math.cat + math/logo.txt asset folder ok", r)
        # Dotted file name claiming a.b beside a/b.cat.
        app_pkg("mod2/app",
                main="import a.b.{ bv }\n"
                     "fn main() { println(bv()) }\n")
        write(base, "mod2/app/a/b.cat",
              "share fn bv() -> Int32 { return 1 }\n")
        write(base, "mod2/app/a.b.cat",
              "import a.b.{ bv }\n"
              "share fn cv() -> Int32 { return bv() }\n")
        r = run(claw, "check", str(base / "mod2/app/a.b.cat"))
        req(r.returncode != 0
            and "plain lowercase identifier" in r.stderr
            and "a/b.cat" in r.stderr,
            "a.b.cat segment rejected tutoring a/b.cat", r)
        # Library gate is module <project.name>: a same-named
        # internal module collides with it.
        lib_pkg("mod3/foo", "foo",
                body="share import foo.{ fv }\n")
        write(base, "mod3/foo/foo.cat",
              "share fn fv() -> Int32 { return 7 }\n")
        r = run(claw, "check", str(base / "mod3/foo"))
        req(r.returncode != 0
            and str(base / "mod3/foo/lib.cat") in r.stderr
            and str(base / "mod3/foo/foo.cat") in r.stderr,
            "lib.cat gate + foo.cat collision both paths", r)
        # Local std/string.cat beside the bundled std.string.
        app_pkg("mod4/app",
                main="import std.string.{ StringBuilder }\n"
                     "import work.std.string.{ localv }\n"
                     "fn main() { println(localv()) }\n")
        write(base, "mod4/app/std/string.cat",
              "share fn localv() -> Int32 { return 1 }\n")
        r = run(claw, "check", str(base / "mod4/app"))
        req(r.returncode != 0
            and str(base / "mod4/app/std/string.cat") in r.stderr
            and "std.string" in r.stderr,
            "local std.string + bundled collision", r)
        # One file under two module paths through a link.
        app_pkg("mod5/app",
                main="import src.math.{ make, P }\n"
                     "import other.{ make as make2 }\n"
                     "fn main() { val p: P = make2()\n"
                     " println(p.x) }\n")
        write(base, "mod5/app/src/math.cat",
              "share shape P { share x: Int32 }\n"
              "share fn make() -> P { return P { x: 1 } }\n")
        try:
            os.symlink(base / "mod5/app/src/math.cat",
                       base / "mod5/app/other.cat")
            linked = True
        except OSError:
            linked = False
        if linked:
            r = run(claw, "check", str(base / "mod5/app"))
            req(r.returncode != 0
                and "two modules" in r.stderr
                and str(base / "mod5/app/src/math.cat") in r.stderr
                and str(base / "mod5/app/other.cat") in r.stderr,
                "symlinked module alias rejected both paths", r)
        print("[pkg/pass] module path collisions rejected "
              "naming both paths")
        # --- i74: source-form identity. A registry version
        # declaration never matches a git lock pin carrying
        # the same version, at the root or as a cached edge;
        # a malformed lock is never ignored; cache extraction
        # rules (.git, prebuilt) are identity. ---
        git_lock = lock_text.replace(
            'name = "mylib"\nversion = "0.1.0"\n'
            'source = "registry"',
            'name = "mylib"\nversion = "0.1.0"\n'
            'source = "git+https://example.invalid/mylib.git#'
            + "a" * 40 + '"')
        write(base, "vapp/paw.lock", git_lock)
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "different sources" in r.stderr,
            "root version-form vs git lock rejected", r)
        git_edge_lock = lock_text.replace(
            'name = "otherlib"\nversion = "0.2.0"\n'
            'source = "registry"',
            'name = "otherlib"\nversion = "0.2.0"\n'
            'source = "git+https://example.invalid/other.git#'
            + "b" * 40 + '"')
        write(base, "vapp/paw.lock", git_edge_lock)
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "git pin" in r.stderr,
            "cached version edge vs git lock rejected", r)
        write(base, "vapp/paw.lock", lock_text)
        write(base, "plain/claw.toml",
              '[project]\nname = "plain"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n'
              '[dependencies]\n')
        write(base, "plain/main.cat", "fn main() { println(1) }\n")
        write(base, "plain/paw.lock", "garbage not a lock\n")
        r = run(claw, "check", str(base / "plain"), env=env)
        req(r.returncode != 0 and "paw.lock" in r.stderr,
            "malformed lock without locked deps rejected", r)
        write(my_cache, ".git/config", "[core]\n")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and ".git" in r.stderr,
            "cache .git rejected", r)
        shutil.rmtree(my_cache / ".git")
        write(my_cache, "native.o", "not an object")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "prebuilt" in r.stderr,
            "cache prebuilt binary rejected", r)
        (my_cache / "native.o").unlink()
        r = run(claw, "run", str(base / "vapp"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "restored registry graph runs exact", r)
        print("[pkg/pass] source-form identity + lock/cache "
              "tamper shapes")

        # --- Cache content re-hash: identity alone proved
        # the folder was named for a checksum, not that its
        # bytes still were that checksum. A same-size edit
        # inside the immutable cache (base 40 -> 97, so the
        # locked answer 42 would print 99) must be rejected
        # by check, build and run alike, offline, tutoring
        # `paw fetch`, with no silent repair of the cache. ---
        write(other_cache, "lib.cat",
              "share fn base() -> Int32 { return 97 }\n")
        for cmd in ("check", "build", "run"):
            r = run(claw, cmd, str(base / "vapp"), env=env)
            req(r.returncode != 0
                and "does not match paw.lock" in r.stderr
                and "contents hash to" in r.stderr
                and "paw fetch" in r.stderr
                and "offline" in r.stderr
                and "99" not in r.stdout,
                f"tampered cache content rejected by {cmd} "
                f"(42 -> 99 never built)", r)
        req((other_cache / "lib.cat").read_text() ==
            "share fn base() -> Int32 { return 97 }\n",
            "claw does not silently repair the tampered cache")
        write(other_cache, "lib.cat", other_files["lib.cat"])
        r = run(claw, "run", str(base / "vapp"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "restored cache content runs exact 42", r)
        # Added file, deleted file, empty folder: each
        # changes (or rides beside) the hashed tree.
        write(my_cache, "extra.cat",
              "share fn extra() -> Int32 { return 1 }\n")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0
            and "does not match paw.lock" in r.stderr
            and "paw fetch" in r.stderr,
            "added cache file rejected by re-hash", r)
        (my_cache / "extra.cat").unlink()
        (my_cache / "notes.txt").unlink()
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0
            and "does not match paw.lock" in r.stderr,
            "deleted cache file rejected by re-hash", r)
        write(my_cache, "notes.txt", my_files["notes.txt"])
        (my_cache / "emptydir").mkdir()
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "empty folder" in r.stderr
            and "paw fetch" in r.stderr,
            "empty cache folder rejected (unhashed tamper)", r)
        (my_cache / "emptydir").rmdir()
        # Symlink in place of a file, even pointing at
        # identical bytes outside the cache.
        write(base, "notes-outside.txt", my_files["notes.txt"])
        (my_cache / "notes.txt").unlink()
        (my_cache / "notes.txt").symlink_to(
            base / "notes-outside.txt")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0
            and "not a regular file" in r.stderr,
            "symlinked cache file rejected, identical bytes "
            "or not", r)
        (my_cache / "notes.txt").unlink()
        write(my_cache, "notes.txt", my_files["notes.txt"])
        # A file over Paw's per-file fetch bound is named
        # before it is hashed (sparse: no real bytes read).
        with open(my_cache / "huge.bin", "wb") as huge:
            huge.truncate(65 * 1024 * 1024)
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "64 MiB" in r.stderr
            and "paw fetch" in r.stderr,
            "over-bound cache file rejected by name", r)
        (my_cache / "huge.bin").unlink()
        # Unreadable cache file: verification fails closed.
        # (Root reads through mode 000, so only where the
        # mode actually bites.)
        if getattr(os, "geteuid", lambda: 0)() != 0:
            (my_cache / "notes.txt").chmod(0o000)
            try:
                r = run(claw, "check", str(base / "vapp"),
                        env=env)
                req(r.returncode != 0
                    and "checksum verification" in r.stderr
                    and "paw fetch" in r.stderr,
                    "unreadable cache file fails closed", r)
            finally:
                (my_cache / "notes.txt").chmod(0o644)
        # Wrong lock checksum with the folder renamed to
        # match it: contents hash to the real checksum, the
        # lock pins zeros, rejected naming both.
        zero_sha = "0" * 64
        wrong_cache = cache / f"otherlib-0.2.0-{zero_sha}"
        other_cache.rename(wrong_cache)
        write(base, "vapp/paw.lock",
              lock_text.replace(sha_b, zero_sha))
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0
            and "does not match paw.lock" in r.stderr
            and sha_b[:12] in r.stderr
            and zero_sha[:12] in r.stderr
            and "paw fetch" in r.stderr,
            "wrong lock checksum rejected naming both hashes",
            r)
        wrong_cache.rename(other_cache)
        write(base, "vapp/paw.lock", lock_text)
        # Transitive tamper with the locked graph declared
        # but never imported: the whole graph is re-hashed,
        # not only what the entry reaches.
        write(base, "vapp/main.cat", "fn main() { println(1) }\n")
        write(other_cache, "lib.cat",
              "share fn base() -> Int32 { return 97 }\n")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0
            and "does not match paw.lock" in r.stderr,
            "transitive cache tamper rejected unimported", r)
        write(other_cache, "lib.cat", other_files["lib.cat"])
        write(base, "vapp/main.cat",
              "import mylib.{ answer }\n"
              "fn main() { println(answer()) }\n")
        r = run(claw, "run", str(base / "vapp"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "42",
            "whole locked graph restored runs exact", r)
        # A local path dependency is never re-hashed
        # against paw.lock: editing it is the user's own
        # source changing, and the new value runs -- even
        # beside a locked graph that stays pinned at 42.
        write(base, "localib/claw.toml",
              '[project]\nname = "localib"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "lib.cat"\n\n'
              '[dependencies]\n')
        write(base, "localib/lib.cat",
              "share fn local() -> Int32 { return 1 }\n")
        write(base, "papp/claw.toml",
              '[project]\nname = "papp"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n'
              '[dependencies]\n'
              'mylib = "0.1.0"\n'
              'localib = { path = "../localib" }\n')
        write(base, "papp/main.cat",
              "import mylib.{ answer }\n"
              "import localib.{ local }\n"
              "fn main() { println(answer() + local()) }\n")
        write(base, "papp/paw.lock", lock_text)
        r = run(claw, "run", str(base / "papp"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "43",
            "locked + path graph runs exact", r)
        write(base, "localib/lib.cat",
              "share fn local() -> Int32 { return 57 }\n")
        r = run(claw, "run", str(base / "papp"), env=env)
        req(r.returncode == 0 and r.stdout.strip() == "99",
            "edited path dependency runs new value, never "
            "lock-hashed", r)
        print("[pkg/pass] cache re-hash tamper/add/delete/"
              "symlink/lock-checksum/transitive rejected, "
              "path dep unhashed")

        # --- Stdlib resolution: env override, portable, .claw
        # (run_package_tests.py) ---
        repo_stdlib = claw.parent.parent / "stdlib"
        req((repo_stdlib / "std" / "string.cat").is_file(),
            "repo stdlib beside build dir for test fixture")
        write(base, "uses_std.cat",
              "import std.string.{ StringBuilder }\n"
              "fn main() {\n  var b = StringBuilder.new()\n"
              "  b.append_str(\"claw\")\n  println(b.finish())\n}\n")
        copied_stdlib = base / "copied-stdlib"
        shutil.copytree(repo_stdlib, copied_stdlib)
        r = run(claw, "run", str(base / "uses_std.cat"),
                env={"CLAW_STDLIB_DIR": str(copied_stdlib)})
        req(r.returncode == 0 and r.stdout.strip() == "claw",
            "CLAW_STDLIB_DIR override resolves stdlib", r)
        empty_stdlib = base / "empty-stdlib"; empty_stdlib.mkdir()
        r = run(claw, "check", str(base / "uses_std.cat"),
                env={"CLAW_STDLIB_DIR": str(empty_stdlib)})
        req(r.returncode != 0 and str(empty_stdlib) in r.stderr,
            "wrong CLAW_STDLIB_DIR fails naming searched root", r)
        # Isolated binary (no stdlib beside it) + CLAW_HOME
        # toolchain layout: the installed .claw form.
        isolated = base / "isolated"; isolated.mkdir()
        iso_claw = isolated / "claw"
        shutil.copy2(claw, iso_claw)
        claw_home = base / "clawhome"
        toolchain = claw_home / "toolchains" / "0.4.0-test-triple"
        shutil.copytree(repo_stdlib, toolchain / "stdlib")
        r = run(iso_claw, "run", str(base / "uses_std.cat"),
                env={"CLAW_HOME": str(claw_home)})
        req(r.returncode == 0 and r.stdout.strip() == "claw",
            "CLAW_HOME single toolchain stdlib resolves", r)
        # A second toolchain with no selection: no guessing.
        shutil.copytree(repo_stdlib,
                        claw_home / "toolchains" / "0.5.0-test" / "stdlib")
        r = run(iso_claw, "check", str(base / "uses_std.cat"),
                env={"CLAW_HOME": str(claw_home)})
        req(r.returncode != 0 and "std.string" in r.stderr,
            "two toolchains unselected resolves to none", r)
        r = run(iso_claw, "run", str(base / "uses_std.cat"),
                env={"CLAW_HOME": str(claw_home),
                     "CLAW_TOOLCHAIN": "0.4.0-test-triple"})
        req(r.returncode == 0 and r.stdout.strip() == "claw",
            "CLAW_TOOLCHAIN selects toolchain stdlib", r)
        write(claw_home, "config.toml",
              'default-toolchain = "0.5.0-test"\n')
        r = run(iso_claw, "run", str(base / "uses_std.cat"),
                env={"CLAW_HOME": str(claw_home)})
        req(r.returncode == 0 and r.stdout.strip() == "claw",
            "config.toml default-toolchain selects stdlib", r)
        # A key merely starting with default-toolchain is not
        # the selection; with two toolchains that means none.
        write(claw_home, "config.toml",
              'default-toolchain-foo = "0.5.0-test"\n')
        r = run(iso_claw, "check", str(base / "uses_std.cat"),
                env={"CLAW_HOME": str(claw_home)})
        req(r.returncode != 0 and "std.string" in r.stderr,
            "default-toolchain-foo prefix key is not a selection", r)
        print("[pkg/pass] stdlib env/portable/CLAW_HOME resolution")

        # --- Stdlib is the official `std` package: gate ---
        # A module file the gate does not re-export is
        # internal, even though its items are `share`d for
        # use inside the package.
        gate_stdlib = base / "gate-stdlib"
        shutil.copytree(repo_stdlib, gate_stdlib)
        write(gate_stdlib, "std/internal.cat",
              "share fn secret() -> Int32 { return 7 }\n")
        write(base, "uses_internal.cat",
              "import std.internal.{ secret }\n"
              "fn main() { println(secret()) }\n")
        r = run(claw, "check", str(base / "uses_internal.cat"),
                env={"CLAW_STDLIB_DIR": str(gate_stdlib)})
        req(r.returncode != 0
            and "re-exports no such module" in r.stderr,
            "non-re-exported stdlib module stays internal", r)
        # The contributor contract: one share import in
        # lib.cat makes it public, nothing else changes.
        with open(gate_stdlib / "lib.cat", "a") as gate:
            gate.write("share import std.internal\n")
        r = run(claw, "run", str(base / "uses_internal.cat"),
                env={"CLAW_STDLIB_DIR": str(gate_stdlib)})
        req(r.returncode == 0 and r.stdout.strip() == "7",
            "gate re-export opens stdlib module exact", r)
        print("[pkg/pass] stdlib package gate exact "
              "(internal hidden, re-export opens)")
        # `import std` alone binds the gate, like a library.
        write(base, "uses_std_root.cat",
              "import std.{ path }\n"
              "fn main() { println(path.join(\"a\", \"b\")) }\n")
        r = run(claw, "run", str(base / "uses_std_root.cat"))
        req(r.returncode == 0 and r.stdout.strip() == "a/b",
            "import std group form exact", r)
        write(base, "uses_std_alone.cat",
              "import std\nfn main() { println(1) }\n")
        r = run(claw, "check", str(base / "uses_std_alone.cat"))
        req(r.returncode == 0, "import std alone binds gate", r)
        # Non-shared items stay private behind the module.
        write(base, "uses_private.cat",
              "import std.fs.{ stat_mode }\n"
              "fn main() { println(1) }\n")
        r = run(claw, "check", str(base / "uses_private.cat"))
        req(r.returncode != 0 and "does not share" in r.stderr,
            "non-shared stdlib item rejected", r)
        # The reserved name: no dependency may be `std`.
        write(base, "shadow/claw.toml",
              '[project]\nname = "shadow"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n'
              '[dependencies]\nstd = { path = "../gate-stdlib" }\n')
        write(base, "shadow/main.cat", "fn main() { println(1) }\n")
        r = run(claw, "check", str(base / "shadow"))
        req(r.returncode != 0 and "reserved root" in r.stderr,
            "dependency named std rejected reserved", r)
        # Declaring the std package under another name is the
        # same reserved claim by project.name; the tutor must
        # say rename, never declare it as `std`.
        write(base, "shadow2/claw.toml",
              '[project]\nname = "shadow2"\nversion = "0.1.0"\n'
              'edition = "0.4"\nentry = "main.cat"\n\n'
              '[dependencies]\nfoo = { path = "../gate-stdlib" }\n')
        write(base, "shadow2/main.cat",
              "import foo.{ path }\nfn main() { println(1) }\n")
        r = run(claw, "check", str(base / "shadow2"))
        req(r.returncode != 0 and "reserved import root" in r.stderr
            and "declare it as std" not in r.stderr,
            "std package under another name rejected, rename tutor", r)
        # `core` stays reserved with no shipped modules.
        write(base, "uses_core.cat",
              "import core.marker.{ marker }\n"
              "fn main() { println(1) }\n")
        r = run(claw, "check", str(base / "uses_core.cat"))
        req(r.returncode != 0 and "ships no modules" in r.stderr,
            "core root reserved, no modules shipped", r)
        # Contributor form: the stdlib tree checks and docs
        # as the library package it is.
        r = run(claw, "check", str(gate_stdlib))
        req(r.returncode == 0, "claw check stdlib package", r)
        r = run(claw, "doc", str(gate_stdlib))
        req(r.returncode == 0 and "StringBuilder" in r.stdout,
            "claw doc stdlib gate", r)
        # A stdlib tree without its gate is a broken
        # package, diagnosed by name, never a fallback.
        broken_stdlib = base / "broken-stdlib"
        shutil.copytree(repo_stdlib, broken_stdlib)
        (broken_stdlib / "lib.cat").unlink()
        r = run(claw, "check", str(base / "uses_std.cat"),
                env={"CLAW_STDLIB_DIR": str(broken_stdlib)})
        req(r.returncode != 0 and "no root lib.cat" in r.stderr,
            "stdlib without gate diagnosed by name", r)
        # (run_package_tests.py)
        print("[pkg/pass] stdlib reserved name, core, "
              "contributor check/doc, broken gate")

    print("Package tests passed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
