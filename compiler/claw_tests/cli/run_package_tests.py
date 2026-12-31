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

def main():  # run_package_tests.py fixture+runner in one
    ap = argparse.ArgumentParser(); ap.add_argument("--compiler", required=True)
    claw = Path(ap.parse_args().compiler).resolve()
    with tempfile.TemporaryDirectory(prefix="claw-pkg-") as td:
        base = Path(td)
        # library package: gate re-exports, internal stays private
        write(base, "mylib/claw.toml",
              '[project]\nname = "mylib"\nversion = "0.1.0"\nedition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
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
              '[project]\nname = "app"\nversion = "0.1.0"\nedition = "2026"\nentry = "main.cat"\n\n[dependencies]\nmylib = { path = "../mylib" }\n')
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
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
        write(base, "leaf/lib.cat",
              "share shape Token {\n  share v: Int32\n}\n"
              "share fn token() -> Token { return Token { v: 42 } }\n"
              "share fn read(t: Token) -> Int32 { return t.v }\n")
        for side in ("left", "right"):
            write(base, f"{side}/claw.toml",
                  f'[project]\nname = "{side}"\nversion = "0.1.0"\n'
                  'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n'
                  'leaf = { path = "../leaf" }\n')
            write(base, f"{side}/lib.cat",
                  "share import leaf.{ Token, token }\n"
                  f"share fn get_{side}() -> Token {{ return token() }}\n")
        write(base, "dapp/claw.toml",
              '[project]\nname = "dapp"\nversion = "0.1.0"\n'
              'edition = "2026"\nentry = "main.cat"\n\n[dependencies]\n'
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
              'edition = "2026"\nentry = "main.cat"\n\n[dependencies]\n'
              'left = { path = "../left" }\n'
              'right = { path = "../right" }\n'
              'leaf = { path = "../leaf", version = "0.1.0" }\n')
        write(base, "right/claw.toml",
              '[project]\nname = "right"\nversion = "0.1.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n'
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
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n'
              'leaf = { path = "../leaf", version = "0.1.0" }\n')
        r = run(claw, "run", str(base / "dapp"))
        req(r.returncode == 0 and r.stdout.strip() == "84",
            "diamond matching assertions run exact", r)
        print("[pkg/pass] diamond version assertion both orders")

        # --- claw doc: re-export-only gate renders origin docs;
        # folder entry comes from claw.toml, not file presence ---
        write(base, "gate/claw.toml",
              '[project]\nname = "gate"\nversion = "0.1.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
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
            "# make\n\nMakes one.\n",
            "doc re-export-only gate exact, entry=lib.cat wins over main.cat", r)
        # Application entry: lib.cat beside main.cat is not the entry.
        write(base, "gate/claw.toml",
              '[project]\nname = "gate"\nversion = "0.1.0"\n'
              'edition = "2026"\nentry = "main.cat"\n\n[dependencies]\n')
        r = run(claw, "doc", str(base / "gate"))
        req(r.returncode == 0 and r.stdout == "# other\n\nMain item.\n",
            "doc entry=main.cat wins over lib.cat", r)
        print("[pkg/pass] claw doc re-export gate + manifest entry")

        # --- Paw foundation: paw.lock + cache, offline claw ---
        sha_a = hashlib.sha256(b"mylib").hexdigest()
        sha_b = hashlib.sha256(b"otherlib").hexdigest()
        paw_home = base / "pawhome"
        cache = paw_home / "cache" / "packages"
        # otherlib: leaf library package in the cache.
        other_cache = cache / f"otherlib-0.2.0-{sha_b}"
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
        write(other_cache, "lib.cat",
              "share fn base() -> Int32 { return 40 }\n")
        # mylib 0.1.0 in the cache, depending on otherlib.
        my_cache = cache / f"mylib-0.1.0-{sha_a}"
        write(my_cache, "claw.toml",
              '[project]\nname = "mylib"\nversion = "0.1.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n'
              'otherlib = "0.2.0"\n')
        write(my_cache, "lib.cat",
              "import otherlib.{ base }\n"
              "share fn answer() -> Int32 { return base() + 2 }\n")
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
              'edition = "2026"\nentry = "main.cat"\n\n[dependencies]\n'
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
              'edition = "2026"\nentry = "main.cat"\n\n[dependencies]\n'
              'mylib = "0.3.0"\n')
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "stale" in r.stderr
            and "paw fetch" in r.stderr,
            "stale paw.lock rejected by name", r)
        write(base, "vapp/claw.toml",
              '[project]\nname = "vapp"\nversion = "0.1.0"\n'
              'edition = "2026"\nentry = "main.cat"\n\n[dependencies]\n'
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
        # Transitive identity mismatch, declared but not
        # imported by mylib: presence is not identity.
        write(my_cache, "lib.cat",
              "share fn answer() -> Int32 { return 42 }\n")
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "9.9.9"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "does not match paw.lock" in r.stderr,
            "transitive cache version mismatch rejected unimported", r)
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n'
              'extralib = "0.1.0"\n')
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "does not cover" in r.stderr,
            "transitive cache extra declared dep rejected", r)
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
        (other_cache / "lib.cat").rename(other_cache / "lib.cat.bak")
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "no root lib.cat" in r.stderr,
            "transitive cache missing lib.cat rejected", r)
        (other_cache / "lib.cat.bak").rename(other_cache / "lib.cat")
        # A path dependency inside the cache escapes the locked
        # graph; rejected declared or imported.
        write(base, "evil/claw.toml",
              '[project]\nname = "evil"\nversion = "0.1.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
        write(base, "evil/lib.cat",
              "share fn secret() -> Int32 { return 7 }\n")
        rel_evil = os.path.relpath(base / "evil", my_cache)
        write(my_cache, "claw.toml",
              '[project]\nname = "mylib"\nversion = "0.1.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n'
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
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n'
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
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n'
              'mylib = "0.1.0"\n')
        write(base, "vapp/paw.lock", cyclic)
        r = run(claw, "check", str(base / "vapp"), env=env)
        req(r.returncode != 0 and "cycle" in r.stderr,
            "cyclic paw.lock rejected", r)
        write(other_cache, "claw.toml",
              '[project]\nname = "otherlib"\nversion = "0.2.0"\n'
              'edition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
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

    print("Package tests passed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
