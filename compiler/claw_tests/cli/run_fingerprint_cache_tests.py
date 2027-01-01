#!/usr/bin/env python3
"""Black-box tests for the target/ fingerprint + no-op cache
(integrasi62 stages 1-2), the whole-program object
cache (integrasi63 stage 3), and its bounded multi-version
index + eviction (integrasi64 stage 4).

A structured build writes exactly the directories it fills
(no display folders), records a content fingerprint at
target/build/fingerprints/<package>-<profile>.json, and a
later build with identical inputs and intact artifacts is
a cache hit: backend+link are skipped and the executable,
object, record and build-info are not rewritten (mtime and
hash pinned), with the same `Completed` wording. Every
invalidation -- source/toml/link/profile change, added or
removed module, deleted/tampered/symlinked artifact,
corrupt record -- is a miss that rebuilds, and implicit
paths planted with user files or symlinks refuse with the
sentinel byte-identical, exactly as before the cache.
Stage 3 caches the whole-program object at
target/build/objects/<object-fingerprint>.cat.o: a build
that only changes link inputs or the output name reuses
the proven cached object and runs only the link, a
corrupt/symlinked/user-file cache entry is repaired or
bypassed intact, default clean keeps the cache, and
`clean --cache` removes objects+fingerprints+legacy cache
while keeping the executable. Stage 4 indexes up to 16
proven object versions at target/build/objects/index.json
(most recent first): reverting to an earlier source reuses
its indexed object link-only, entries past the cap and
unreferenced proven orphans are evicted, an entry a
fingerprint record still references survives eviction, and
a user-file/symlink index or cache entry is bypassed
byte-identical. No per-module incremental claim.
Standalone single-file builds write no fingerprint
and keep no cache.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def compiler() -> Path:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", default=os.environ.get("CLAW_EXE"))
    parser.add_argument("--artifacts", default=None)
    args = parser.parse_args()
    candidates = [Path(args.compiler)] if args.compiler else [
        ROOT / "build" / "claw",
        ROOT / "build-product" / "claw",
    ]
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate.resolve()
    raise AssertionError("missing compiler executable; set CLAW_EXE")


CLAW = compiler()
HELLO = (
    "fn add(left: Int32, right: Int32) -> Int32 {\n"
    "    left + right\n"
    "}\n"
    "fn main() -> Int32 {\n"
    '    println("Hello, Cat!")\n'
    "    println(add(20, 22))\n"
    "    return 0\n"
    "}\n"
)
HELLO_OUT = "Hello, Cat!\n42\n"


def fail(message: str, result: subprocess.CompletedProcess[str] | None = None) -> None:
    if result is not None:
        message += f"\nstdout={result.stdout!r}\nstderr={result.stderr!r}"
    raise AssertionError(message)


def run_claw(*args: str | Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(CLAW)] + [str(a) for a in args],
        text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        check=False, timeout=120)


def build(project: Path, release: bool = False,
          output: Path | None = None) -> subprocess.CompletedProcess[str]:
    args: list[str | Path] = ["build"]
    if release:
        args.append("--release")
    args.append(project)
    if output is not None:
        args.append(output)
    result = run_claw(*args)
    if result.returncode != 0:
        fail(f"build failed for {project} release={release}", result)
    if "Completed `" not in result.stderr:
        fail("build summary lost the Completed wording", result)
    return result


def make_project(root: Path, name: str, main: str = HELLO,
                 extra_toml: str = "") -> Path:
    project = root / name
    project.mkdir(parents=True)
    (project / "claw.toml").write_text(
        f'[project]\nname = "{name}"\nversion = "0.1.0"\n'
        'edition = "0.3"\nentry = "main.cat"\n\n'
        f"[dependencies]\n{extra_toml}", encoding="utf-8")
    (project / "main.cat").write_text(main, encoding="utf-8")
    return project


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stamp(path: Path) -> tuple[int, int, str]:
    # Inode included: a rewrite published by rename is a new
    # inode even when the filesystem timestamp granularity
    # makes the mtime indistinguishable, and a cache hit
    # must keep the exact same file.
    info = path.stat()
    return (info.st_mtime_ns, info.st_ino, sha256(path))


def record_path(project: Path, name: str, profile: str) -> Path:
    return (project / "target" / "build" / "fingerprints"
            / f"{name}-{profile}.json")


def read_record(project: Path, name: str, profile: str) -> dict:
    return json.loads(record_path(project, name, profile)
                      .read_text(encoding="utf-8"))


def assert_no_empty_dirs(project: Path) -> None:
    target = project / "target"
    empty = [str(p.relative_to(project)) for p in target.rglob("*")
             if p.is_dir() and not any(p.iterdir())]
    if empty:
        raise AssertionError(f"empty display directories remain: {empty}")
    for display in ("target/build/cache", "target/build/intermediate",
                    "target/build/diagnostics",
                    "target/build/incremental", "target/debug/deps",
                    "target/debug/examples", "target/debug/symbols",
                    "target/release/deps", "target/release/examples",
                    "target/release/symbols"):
        if (project / display).exists():
            raise AssertionError(f"display directory created: {display}")


def assert_run_exact(exe: Path, expected: str) -> None:
    result = subprocess.run([str(exe)], text=True,
                            stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, timeout=30)
    if result.returncode != 0 or result.stdout != expected:
        fail(f"run of {exe} not exact", result)


def assert_hit(project: Path, exe: Path, name: str, profile: str,
               release: bool = False,
               output: Path | None = None) -> None:
    watched = [exe, Path(str(exe) + ".cat.o"),
               record_path(project, name, profile)]
    info = exe.parent / "build-info"
    if info.is_dir():
        watched += sorted(info.iterdir())
    before = {p: stamp(p) for p in watched}
    build(project, release=release, output=output)
    after = {p: stamp(p) for p in watched}
    if before != after:
        changed = [str(p) for p in watched if before[p] != after[p]]
        raise AssertionError(f"cache hit rewrote artifacts: {changed}")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="claw-fingerprint-") as tmp:
        root = Path(tmp)

        # --- Stage 1: fresh build, filled dirs only, record ---
        project = make_project(root, "hello")
        build(project)
        exe = project / "target" / "debug" / "hello"
        assert_run_exact(exe, HELLO_OUT)
        assert_no_empty_dirs(project)
        record = read_record(project, "hello", "debug")
        if record["generator"] != "claw-fingerprint-v1":
            raise AssertionError("record generator marker wrong")
        if record["package"] != "hello" or record["profile"] != "debug":
            raise AssertionError("record package/profile wrong")
        if len(record["fingerprint"]) != 64:
            raise AssertionError("fingerprint is not a SHA-256 hex")
        if record["output_sha256"] != sha256(exe):
            raise AssertionError("record output hash != hashlib(exe)")
        if record["object_sha256"] != sha256(Path(str(exe) + ".cat.o")):
            raise AssertionError("record object hash != hashlib(.cat.o)")
        inputs = {entry["path"]: entry["sha256"]
                  for entry in record["inputs"]}
        if inputs.get("main.cat") != sha256(project / "main.cat"):
            raise AssertionError("input hash for main.cat wrong")
        if inputs.get("claw.toml") != sha256(project / "claw.toml"):
            raise AssertionError("input hash for claw.toml wrong")
        if not record["compiler_version"] or not record["target_triple"]:
            raise AssertionError("record lacks compiler version/triple")

        # --- Stage 2: no-op hit, touch does not invalidate ---
        assert_hit(project, exe, "hello", "debug")
        os.utime(project / "main.cat",
                 (time.time() + 10, time.time() + 10))
        assert_hit(project, exe, "hello", "debug")

        # --- Source content change invalidates ---
        first_fingerprint = record["fingerprint"]
        (project / "main.cat").write_text(
            HELLO.replace("Hello, Cat!", "Hello, cache!"),
            encoding="utf-8")
        build(project)
        assert_run_exact(exe, "Hello, cache!\n42\n")
        if read_record(project, "hello", "debug")["fingerprint"] \
                == first_fingerprint:
            raise AssertionError("source change kept the fingerprint")
        assert_hit(project, exe, "hello", "debug")
        (project / "main.cat").write_text(HELLO, encoding="utf-8")
        build(project)
        assert_run_exact(exe, HELLO_OUT)

        # --- claw.toml change invalidates (version, then link) ---
        toml = (project / "claw.toml").read_text(encoding="utf-8")
        (project / "claw.toml").write_text(
            toml.replace('version = "0.1.0"', 'version = "0.1.1"'),
            encoding="utf-8")
        before = stamp(exe)
        before_fingerprint = read_record(
            project, "hello", "debug")["fingerprint"]
        build(project)
        # Exact invalidation proof, not mtime alone: the
        # record must carry a new fingerprint over the new
        # claw.toml bytes, and the executable must be the
        # newly published file (new inode from the staging
        # rename), whatever the timestamp granularity.
        record = read_record(project, "hello", "debug")
        inputs = {entry["path"]: entry["sha256"]
                  for entry in record["inputs"]}
        if record["fingerprint"] == before_fingerprint or \
                inputs.get("claw.toml") != \
                sha256(project / "claw.toml") or \
                stamp(exe)[1] == before[1]:
            raise AssertionError("claw.toml change was a cache hit")
        (project / "claw.toml").write_text(
            toml + '\n[link]\nlibraries = ["m"]\n', encoding="utf-8")
        linked = read_record(project, "hello", "debug")
        build(project)
        record = read_record(project, "hello", "debug")
        if record["link_libraries"] != ["m"] or \
                record["fingerprint"] == linked["fingerprint"]:
            raise AssertionError("[link] change did not invalidate")
        assert_run_exact(exe, HELLO_OUT)
        (project / "claw.toml").write_text(toml, encoding="utf-8")
        build(project)
        assert_hit(project, exe, "hello", "debug")

        # --- Profile separation: release record + hit ---
        build(project, release=True)
        release_exe = project / "target" / "release" / "hello"
        assert_run_exact(release_exe, HELLO_OUT)
        assert_no_empty_dirs(project)
        if read_record(project, "hello", "release")["fingerprint"] \
                == read_record(project, "hello", "debug")["fingerprint"]:
            raise AssertionError("debug/release share a fingerprint")
        assert_hit(project, release_exe, "hello", "release",
                   release=True)
        assert_hit(project, exe, "hello", "debug")

        # --- Deleted / tampered artifacts rebuild ---
        good_hash = sha256(exe)
        exe.unlink()
        build(project)
        if sha256(exe) != good_hash:
            raise AssertionError("deleted output not restored identical")
        with exe.open("ab") as handle:
            handle.write(b"tamper")
        build(project)
        if sha256(exe) != good_hash:
            raise AssertionError("tampered output not rebuilt")
        obj = Path(str(exe) + ".cat.o")
        good_obj = sha256(obj)
        with obj.open("ab") as handle:
            handle.write(b"tamper")
        build(project)
        if sha256(obj) != good_obj or sha256(exe) != good_hash:
            raise AssertionError("tampered object not rebuilt")
        obj.unlink()
        build(project)
        if sha256(obj) != good_obj:
            raise AssertionError("deleted object not restored")
        assert_hit(project, exe, "hello", "debug")

        # --- Corrupt record rebuilds; user file / symlink refuse ---
        rec = record_path(project, "hello", "debug")
        original_record = rec.read_bytes()
        rec.write_bytes(original_record[:40])  # truncated, prefix kept
        build(project)
        if json.loads(rec.read_text(encoding="utf-8"))["fingerprint"] \
                != json.loads(original_record)["fingerprint"]:
            raise AssertionError("truncated record not restored")
        flipped = bytearray(rec.read_bytes())
        at = flipped.index(b'"fingerprint":"') + len(b'"fingerprint":"')
        flipped[at] = ord("0") if flipped[at] != ord("0") else ord("1")
        rec.write_bytes(bytes(flipped))
        build(project)
        assert_hit(project, exe, "hello", "debug")
        # Recorded compiler identity mismatch is a miss.
        edited = read_record(project, "hello", "debug")
        edited["compiler_version"] = "9.9.9"
        rec.write_text(json.dumps(edited, separators=(",", ":")),
                       encoding="utf-8")
        before = stamp(exe)
        build(project)
        if stamp(exe)[1] == before[1] or \
                read_record(project, "hello", "debug")[
                    "compiler_version"] == "9.9.9":
            raise AssertionError("compiler-version mismatch was a hit")
        rec.write_text("my own notes\n", encoding="utf-8")
        refused = run_claw("build", project)
        if refused.returncode == 0 or \
                "implicit build fingerprint path" not in refused.stderr:
            fail("user file at fingerprint path must refuse", refused)
        if rec.read_text(encoding="utf-8") != "my own notes\n":
            raise AssertionError("fingerprint refusal modified sentinel")
        rec.unlink()
        sentinel = root / "sentinel.txt"
        sentinel.write_text("sentinel\n", encoding="utf-8")
        rec.symlink_to(sentinel)
        refused = run_claw("build", project)
        if refused.returncode == 0 or \
                sentinel.read_text(encoding="utf-8") != "sentinel\n" \
                or not rec.is_symlink():
            fail("symlink at fingerprint path must refuse intact",
                 refused)
        rec.unlink()
        build(project)
        assert_hit(project, exe, "hello", "debug")

        # --- Symlinked implicit output refuses, sentinel intact ---
        exe.unlink()
        exe.symlink_to(sentinel)
        refused = run_claw("build", project)
        if refused.returncode == 0 or \
                sentinel.read_text(encoding="utf-8") != "sentinel\n" \
                or not exe.is_symlink():
            fail("symlinked default output must refuse intact", refused)
        exe.unlink()
        build(project)
        assert_run_exact(exe, HELLO_OUT)

        # --- Symlinked fingerprints directory refuses ---
        fingerprints = project / "target" / "build" / "fingerprints"
        saved = root / "saved-fingerprints"
        fingerprints.rename(saved)
        elsewhere = root / "elsewhere"
        elsewhere.mkdir()
        fingerprints.symlink_to(elsewhere, target_is_directory=True)
        refused = run_claw("build", project)
        if refused.returncode == 0 or any(elsewhere.iterdir()):
            fail("symlinked fingerprints dir must refuse", refused)
        fingerprints.unlink()
        saved.rename(fingerprints)
        assert_hit(project, exe, "hello", "debug")

        # --- Module added / removed invalidates ---
        multi = make_project(
            root, "multi",
            "import src.lib.{ add }\n"
            "fn main() -> Int32 {\n"
            "    println(add(20, 22))\n"
            "    return 0\n"
            "}\n")
        (multi / "src").mkdir()
        (multi / "src" / "lib.cat").write_text(
            "share fn add(a: Int32, b: Int32) -> Int32 {\n"
            "    return a + b\n"
            "}\n", encoding="utf-8")
        build(multi)
        multi_exe = multi / "target" / "debug" / "multi"
        assert_run_exact(multi_exe, "42\n")
        assert_hit(multi, multi_exe, "multi", "debug")
        (multi / "src" / "extra.cat").write_text(
            "share fn twice(a: Int32) -> Int32 {\n"
            "    return a + a\n"
            "}\n", encoding="utf-8")
        (multi / "main.cat").write_text(
            "import src.lib.{ add }\n"
            "import src.extra.{ twice }\n"
            "fn main() -> Int32 {\n"
            "    println(twice(add(20, 22)))\n"
            "    return 0\n"
            "}\n", encoding="utf-8")
        build(multi)
        assert_run_exact(multi_exe, "84\n")
        paths = [e["path"] for e in
                 read_record(multi, "multi", "debug")["inputs"]]
        if "src/extra.cat" not in paths:
            raise AssertionError("added module missing from inputs")
        (multi / "main.cat").write_text(
            "import src.lib.{ add }\n"
            "fn main() -> Int32 {\n"
            "    println(add(20, 22))\n"
            "    return 0\n"
            "}\n", encoding="utf-8")
        (multi / "src" / "extra.cat").unlink()
        build(multi)
        assert_run_exact(multi_exe, "42\n")
        assert_hit(multi, multi_exe, "multi", "debug")

        # --- Explicit output: recorded, hit, default rebuilds ---
        explicit = root / "explicit-hello"
        build(project, output=explicit)
        assert_run_exact(explicit, HELLO_OUT)
        if read_record(project, "hello", "debug")["output_path"] \
                != str(explicit):
            raise AssertionError("explicit output not recorded")
        assert_hit(project, explicit, "hello", "debug",
                   output=explicit)
        build(project)  # default path differs: miss, record moves
        assert_hit(project, exe, "hello", "debug")

        # --- clean then build (default scope and --all) ---
        cleaned = run_claw("clean", project)
        if cleaned.returncode != 0 or exe.exists():
            fail("claw clean must remove target/debug", cleaned)
        build(project)
        assert_run_exact(exe, HELLO_OUT)
        cleaned = run_claw("clean", "--all", project)
        if cleaned.returncode != 0 or (project / "target").exists():
            fail("claw clean --all must remove target/", cleaned)
        build(project)
        assert_no_empty_dirs(project)
        assert_hit(project, exe, "hello", "debug")

        # --- Concurrent builds: serialized, both succeed ---
        # The project build lock serializes the pair: one
        # rebuilds, the other then sees its record and
        # artifacts and is a cache hit. Before the lock both
        # judged the same prior identities and their
        # publishes could refuse BOTH (measured 3 of 90
        # pairs), leaving staging litter; pin both-succeed
        # and no litter, not merely a named loser.
        (project / "main.cat").write_text(
            HELLO.replace("Hello, Cat!", "Hello, race!"),
            encoding="utf-8")
        procs = [subprocess.Popen(
            [str(CLAW), "build", str(project)], text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            for _ in range(2)]
        results = [p.communicate(timeout=120) for p in procs]
        codes = [p.returncode for p in procs]
        if codes != [0, 0]:
            raise AssertionError(
                f"concurrent builds must both succeed: "
                f"codes={codes} results={results}")
        for _, stderr in results:
            if "Completed `" not in stderr:
                raise AssertionError(
                    f"concurrent build lost Completed: {stderr!r}")
        litter = [str(p.relative_to(project))
                  for p in (project / "target").rglob("*")
                  if ".claw-staging" in p.name
                  or ".claw-link-staging" in p.name
                  or ".claw-runtime-staging" in p.name]
        if litter:
            raise AssertionError(
                f"concurrent builds left staging litter: {litter}")
        build(project)
        assert_run_exact(exe, "Hello, race!\n42\n")
        assert_hit(project, exe, "hello", "debug")
        (project / "main.cat").write_text(HELLO, encoding="utf-8")
        build(project)

        # --- Warnings repeat on a hit, debug and release alike ---
        warny = make_project(
            root, "warny",
            "fn unused() -> Int32 { return 9 }\n"
            "fn main() -> Int32 {\n"
            '    println("warny")\n'
            "    return 0\n"
            "}\n")
        first = build(warny)
        second = build(warny)
        for result in (first, second):
            if "warning[CAT0301]" not in result.stderr:
                fail("dead-code warning lost on cache hit", result)
        # Release dead code is the same warning (2027-01-01):
        # the build succeeds, the warning repeats on the
        # release cache hit, and the binary runs.
        warny_release = build(warny, release=True)
        if "warning[CAT0301]" not in warny_release.stderr \
                or "error[" in warny_release.stderr:
            fail("release dead code must warn and build",
                 warny_release)
        warny_exe = warny / "target" / "release" / "warny"
        assert_run_exact(warny_exe, "warny\n")
        assert_hit(warny, warny_exe, "warny", "release",
                   release=True)
        warny_hit = build(warny, release=True)
        if "warning[CAT0301]" not in warny_hit.stderr:
            fail("release dead-code warning lost on cache hit",
                 warny_hit)

        # --- Collections example exact, debug + release + hit ---
        collections = make_project(
            root, "collections",
            (ROOT / "src" / "examples" / "collections" / "main.cat")
            .read_text(encoding="utf-8"))
        expected = ("0\ntrue\n5\n15\n5\nstored\n99\n3\n60\n"
                    "out of range\na\nz\nbb\n2\n101\n200\n101\n"
                    "full\n0\nstale\n")
        build(collections)
        coll_exe = collections / "target" / "debug" / "collections"
        assert_run_exact(coll_exe, expected)
        assert_hit(collections, coll_exe, "collections", "debug")
        build(collections, release=True)
        assert_run_exact(
            collections / "target" / "release" / "collections",
            expected)
        assert_no_empty_dirs(collections)

        # --- Stage 3: whole-program object cache, link-only ---
        # A fresh structured build caches the emitted object at
        # target/build/objects/<object-fingerprint>.cat.o, and
        # the record carries the object fingerprint that names
        # it. Link-only reuse is proven black-box by forging a
        # consistent cache+record pair with appended marker
        # bytes: a link-input or output-name change must copy
        # those exact bytes to the new .cat.o (full codegen
        # would emit the clean object instead), while the
        # cache entry itself stays untouched. A corrupt,
        # symlinked, or user-file cache entry is never trusted
        # or overwritten: codegen redoes the object and the
        # entry is repaired or bypassed byte-identical.
        cacheproj = make_project(root, "cacheproj")
        build(cacheproj)
        cexe = cacheproj / "target" / "debug" / "cacheproj"
        cobj = Path(str(cexe) + ".cat.o")
        crec = read_record(cacheproj, "cacheproj", "debug")
        if len(crec.get("object_fingerprint", "")) != 64:
            raise AssertionError("record lacks object_fingerprint")
        cache_entry = (cacheproj / "target" / "build" / "objects"
                       / (crec["object_fingerprint"] + ".cat.o"))
        if not cache_entry.is_file() or \
                sha256(cache_entry) != sha256(cobj) or \
                sha256(cache_entry) != crec["object_sha256"]:
            raise AssertionError("cached object missing or unproven")
        assert_no_empty_dirs(cacheproj)
        toml_text = (cacheproj / "claw.toml").read_text(
            encoding="utf-8")
        with cache_entry.open("ab") as handle:
            handle.write(b"cache-probe-marker")
        forged = read_record(cacheproj, "cacheproj", "debug")
        forged["object_sha256"] = sha256(cache_entry)
        record_path(cacheproj, "cacheproj", "debug").write_text(
            json.dumps(forged, separators=(",", ":")) + "\n",
            encoding="utf-8")
        cache_stamp = stamp(cache_entry)
        exe_stamp = stamp(cexe)
        (cacheproj / "claw.toml").write_text(
            toml_text + '\n[link]\nlibraries = ["m"]\n',
            encoding="utf-8")
        build(cacheproj)
        if not cobj.read_bytes().endswith(b"cache-probe-marker"):
            raise AssertionError(
                "link change did not reuse cached object")
        if stamp(cache_entry) != cache_stamp or \
                stamp(cexe)[0] == exe_stamp[0]:
            raise AssertionError(
                "link-only build touched cache or kept exe")
        assert_run_exact(cexe, HELLO_OUT)
        after = read_record(cacheproj, "cacheproj", "debug")
        if after["link_libraries"] != ["m"] or \
                after["object_fingerprint"] != \
                crec["object_fingerprint"]:
            raise AssertionError(
                "link change moved the object fingerprint")
        alt = root / "alt-cacheproj"
        build(cacheproj, output=alt)
        if not Path(str(alt) + ".cat.o").read_bytes().endswith(
                b"cache-probe-marker"):
            raise AssertionError(
                "output-name change did not reuse cached object")
        assert_run_exact(alt, HELLO_OUT)
        build(cacheproj)
        # Corrupt cache (record proof no longer matches):
        # full codegen, entry repaired to the clean object.
        with cache_entry.open("ab") as handle:
            handle.write(b"corrupt")
        build(cacheproj, output=alt)
        if Path(str(alt) + ".cat.o").read_bytes().endswith(
                b"corrupt") or \
                sha256(cache_entry) != \
                sha256(Path(str(alt) + ".cat.o")):
            raise AssertionError("corrupt cache not rebuilt/repaired")
        assert_run_exact(alt, HELLO_OUT)
        build(cacheproj)
        # Symlink cache entry: bypassed, sentinel and link
        # intact, build succeeds from full codegen.
        saved_entry = root / "saved-cache-entry.cat.o"
        cache_entry.rename(saved_entry)
        cache_entry.symlink_to(sentinel)
        result = run_claw("build", cacheproj, alt)
        if result.returncode != 0 or \
                sentinel.read_text(encoding="utf-8") != \
                "sentinel\n" or not cache_entry.is_symlink():
            fail("symlink cache entry must bypass intact", result)
        assert_run_exact(alt, HELLO_OUT)
        cache_entry.unlink()
        saved_entry.rename(cache_entry)
        build(cacheproj)
        # User file at the cache path: bypassed byte-identical.
        cache_entry.rename(saved_entry)
        cache_entry.write_text("my notes\n", encoding="utf-8")
        result = run_claw("build", cacheproj, alt)
        if result.returncode != 0 or \
                cache_entry.read_text(encoding="utf-8") != \
                "my notes\n":
            fail("user-file cache entry must bypass intact", result)
        cache_entry.unlink()
        saved_entry.rename(cache_entry)
        build(cacheproj)
        # Symlinked objects/ folder: bypassed, elsewhere
        # untouched, build succeeds; no folder is followed.
        objects_dir = cacheproj / "target" / "build" / "objects"
        saved_objects = root / "saved-objects"
        objects_dir.rename(saved_objects)
        objects_dir.symlink_to(elsewhere, target_is_directory=True)
        result = run_claw("build", cacheproj, alt)
        if result.returncode != 0 or any(elsewhere.iterdir()) or \
                not objects_dir.is_symlink():
            fail("symlinked objects dir must bypass intact", result)
        objects_dir.unlink()
        saved_objects.rename(objects_dir)
        build(cacheproj)
        assert_hit(cacheproj, cexe, "cacheproj", "debug")
        # Default clean keeps cache+record; rebuild restores
        # the identical executable (link-only).
        cexe_hash = sha256(cexe)
        cleaned = run_claw("clean", cacheproj)
        if cleaned.returncode != 0 or cexe.exists() or \
                not cache_entry.is_file() or \
                not record_path(cacheproj, "cacheproj",
                                "debug").is_file():
            fail("default clean must keep the object cache",
                 cleaned)
        build(cacheproj)
        if sha256(cexe) != cexe_hash:
            raise AssertionError(
                "rebuild after default clean not identical")
        assert_run_exact(cexe, HELLO_OUT)
        # clean --cache is real: objects, fingerprints, and
        # the legacy cache folder go; the executable stays.
        legacy = cacheproj / "target" / "build" / "cache"
        legacy.mkdir(parents=True, exist_ok=True)
        (legacy / "old").write_text("x", encoding="utf-8")
        cleaned = run_claw("clean", "--cache", cacheproj)
        if cleaned.returncode != 0 or objects_dir.exists() or \
                (cacheproj / "target" / "build"
                 / "fingerprints").exists() or \
                legacy.exists() or not cexe.is_file():
            fail("clean --cache must remove the real cache only",
                 cleaned)
        build(cacheproj)
        if not cache_entry.is_file():
            raise AssertionError(
                "build after clean --cache did not repopulate")
        assert_run_exact(cexe, HELLO_OUT)
        # Source change: a new object-fingerprint entry, the
        # old one remains, and no per-module claim is made.
        (cacheproj / "main.cat").write_text(
            HELLO.replace("Hello, Cat!", "Hello, cache!"),
            encoding="utf-8")
        build(cacheproj)
        moved = read_record(cacheproj, "cacheproj", "debug")
        new_entry = (objects_dir
                     / (moved["object_fingerprint"] + ".cat.o"))
        if not new_entry.is_file() or new_entry == cache_entry or \
                not cache_entry.is_file():
            raise AssertionError(
                "source change did not move the cache entry")
        assert_run_exact(cexe, "Hello, cache!\n42\n")
        (cacheproj / "main.cat").write_text(HELLO, encoding="utf-8")
        build(cacheproj)
        # Release has its own cache entry (whole-program
        # merged object), distinct from debug.
        build(cacheproj, release=True)
        release_record = read_record(cacheproj, "cacheproj",
                                     "release")
        release_entry = (objects_dir / (
            release_record["object_fingerprint"] + ".cat.o"))
        release_exe = (cacheproj / "target" / "release"
                       / "cacheproj")
        if not release_entry.is_file() or \
                release_entry == cache_entry or \
                sha256(release_entry) != \
                sha256(Path(str(release_exe) + ".cat.o")):
            raise AssertionError("release cache entry wrong")
        assert_run_exact(release_exe, HELLO_OUT)
        assert_no_empty_dirs(cacheproj)

        # --- Stage 4: bounded multi-version index + eviction ---
        # The index at objects/index.json proves up to 16
        # object versions by exact hash, most recent first,
        # so A -> B -> A reuses A's cached object link-only
        # (proven by the forged-consistent marker, as in
        # stage 3: the record alone names only B at revert
        # time, so only the index can prove A). Past the
        # cap the oldest indexed entries are evicted, an
        # unreferenced proven orphan is evicted, a
        # record-referenced entry survives, and user files
        # / symlinks planted in objects/ are never deleted.
        def variant(text: str) -> str:
            return ("fn main() -> Int32 {\n"
                    f'    println("{text}")\n'
                    "    return 0\n"
                    "}\n")

        def index_entries(project: Path) -> list:
            index = (project / "target" / "build" / "objects"
                     / "index.json")
            data = json.loads(index.read_text(encoding="utf-8"))
            if data["generator"] != "claw-object-cache-index-v1":
                raise AssertionError("index generator marker wrong")
            return data["entries"]

        stage4 = make_project(root, "stage4", variant("A"))
        s4exe = stage4 / "target" / "debug" / "stage4"
        s4obj = Path(str(s4exe) + ".cat.o")
        s4objects = stage4 / "target" / "build" / "objects"
        s4index = s4objects / "index.json"
        build(stage4)
        assert_run_exact(s4exe, "A\n")
        s4rec = read_record(stage4, "stage4", "debug")
        entry_a = s4objects / (s4rec["object_fingerprint"]
                               + ".cat.o")
        entries = index_entries(stage4)
        if len(entries) != 1 or \
                entries[0]["object_fingerprint"] != \
                s4rec["object_fingerprint"] or \
                entries[0]["object_sha256"] != sha256(entry_a):
            raise AssertionError("index does not prove first entry")
        assert_no_empty_dirs(stage4)
        # Forge A consistently in entry + index + record,
        # build B, revert to A: marker reuse proves the
        # index (not the B record) proved A link-only.
        with entry_a.open("ab") as handle:
            handle.write(b"stage4-index-marker")
        forged_index = json.loads(s4index.read_text(
            encoding="utf-8"))
        forged_index["entries"][0]["object_sha256"] = \
            sha256(entry_a)
        s4index.write_text(
            json.dumps(forged_index, separators=(",", ":"))
            + "\n", encoding="utf-8")
        forged_record = read_record(stage4, "stage4", "debug")
        forged_record["object_sha256"] = sha256(entry_a)
        record_path(stage4, "stage4", "debug").write_text(
            json.dumps(forged_record, separators=(",", ":"))
            + "\n", encoding="utf-8")
        (stage4 / "main.cat").write_text(variant("B"),
                                         encoding="utf-8")
        build(stage4)
        assert_run_exact(s4exe, "B\n")
        entries = index_entries(stage4)
        if len(entries) != 2 or \
                entries[1]["object_fingerprint"] != \
                s4rec["object_fingerprint"]:
            raise AssertionError("index lost the A version")
        (stage4 / "main.cat").write_text(variant("A"),
                                         encoding="utf-8")
        build(stage4)
        if not s4obj.read_bytes().endswith(
                b"stage4-index-marker"):
            raise AssertionError(
                "revert to A did not reuse indexed object")
        assert_run_exact(s4exe, "A\n")
        if index_entries(stage4)[0]["object_fingerprint"] != \
                s4rec["object_fingerprint"]:
            raise AssertionError(
                "index hit did not refresh recency")
        # Corrupt the indexed proof for A (entry bytes no
        # longer hash to the index): B, then revert A must
        # redo codegen clean and repair entry + index.
        with entry_a.open("ab") as handle:
            handle.write(b"corrupt")
        (stage4 / "main.cat").write_text(variant("B"),
                                         encoding="utf-8")
        build(stage4)
        (stage4 / "main.cat").write_text(variant("A"),
                                         encoding="utf-8")
        build(stage4)
        if s4obj.read_bytes().endswith(b"corrupt") or \
                sha256(entry_a) != sha256(s4obj) or \
                index_entries(stage4)[0]["object_sha256"] != \
                sha256(entry_a):
            raise AssertionError(
                "corrupt indexed entry not rebuilt/repaired")
        assert_run_exact(s4exe, "A\n")
        # User file at the index path: bypassed intact, the
        # build still succeeds from codegen/record proof.
        saved_index = root / "saved-index.json"
        s4index.rename(saved_index)
        s4index.write_text("my index notes\n", encoding="utf-8")
        (stage4 / "main.cat").write_text(variant("C"),
                                         encoding="utf-8")
        result = run_claw("build", stage4)
        if result.returncode != 0 or \
                s4index.read_text(encoding="utf-8") != \
                "my index notes\n":
            fail("user-file index must bypass intact", result)
        assert_run_exact(s4exe, "C\n")
        # Symlink index: bypassed, sentinel and link intact.
        s4index.unlink()
        s4index.symlink_to(sentinel)
        (stage4 / "main.cat").write_text(variant("D"),
                                         encoding="utf-8")
        result = run_claw("build", stage4)
        if result.returncode != 0 or \
                sentinel.read_text(encoding="utf-8") != \
                "sentinel\n" or not s4index.is_symlink():
            fail("symlink index must bypass intact", result)
        assert_run_exact(s4exe, "D\n")
        s4index.unlink()
        saved_index.rename(s4index)
        build(stage4)
        # Eviction: plant a user file and a symlink with
        # cache-entry names plus a non-entry file (all must
        # survive), and a proven-artifact orphan copy (must
        # be evicted as unreferenced). Then build past the
        # 16-entry cap: indexed entries and proven entry
        # files stay bounded, the current entry survives,
        # and the oldest variant is gone.
        planted_user = s4objects / ("f" * 64 + ".cat.o")
        planted_user.write_text("my object notes\n",
                                encoding="utf-8")
        planted_link = s4objects / ("e" * 64 + ".cat.o")
        planted_link.symlink_to(sentinel)
        planted_other = s4objects / "keep.txt"
        planted_other.write_text("keep\n", encoding="utf-8")
        orphan = s4objects / ("d" * 64 + ".cat.o")
        orphan.write_bytes(entry_a.read_bytes())
        # A release entry a record references must survive
        # debug eviction pressure and stay link-only
        # reusable through its record proof.
        build(stage4, release=True)
        s4release = stage4 / "target" / "release" / "stage4"
        release_rec = read_record(stage4, "stage4", "release")
        release_entry = s4objects / (
            release_rec["object_fingerprint"] + ".cat.o")
        if not release_entry.is_file():
            raise AssertionError("stage4 release entry missing")
        with release_entry.open("ab") as handle:
            handle.write(b"stage4-release-marker")
        forged_release = read_record(stage4, "stage4",
                                     "release")
        forged_release["object_sha256"] = sha256(release_entry)
        record_path(stage4, "stage4", "release").write_text(
            json.dumps(forged_release, separators=(",", ":"))
            + "\n", encoding="utf-8")
        first_variant_entry = None
        for i in range(20):
            (stage4 / "main.cat").write_text(
                variant(f"V{i}"), encoding="utf-8")
            build(stage4)
            if i == 0:
                first_variant_entry = s4objects / (
                    read_record(stage4, "stage4", "debug")
                    ["object_fingerprint"] + ".cat.o")
        assert_run_exact(s4exe, "V19\n")
        entries = index_entries(stage4)
        if len(entries) > 16:
            raise AssertionError(
                f"index past cap: {len(entries)} entries")
        current_rec = read_record(stage4, "stage4", "debug")
        current_entry = s4objects / (
            current_rec["object_fingerprint"] + ".cat.o")
        if not current_entry.is_file() or \
                entries[0]["object_fingerprint"] != \
                current_rec["object_fingerprint"]:
            raise AssertionError("current entry evicted")
        if first_variant_entry is None or \
                first_variant_entry.exists():
            raise AssertionError("oldest variant not evicted")
        if orphan.exists():
            raise AssertionError(
                "unreferenced proven orphan not evicted")
        if planted_user.read_text(encoding="utf-8") != \
                "my object notes\n" or \
                not planted_link.is_symlink() or \
                sentinel.read_text(encoding="utf-8") != \
                "sentinel\n" or \
                planted_other.read_text(encoding="utf-8") != \
                "keep\n":
            raise AssertionError(
                "eviction deleted a planted user file/link")
        proven_files = [
            p for p in s4objects.glob("*.cat.o")
            if p not in (planted_user, planted_link)]
        # 16 indexed at most, plus the record-referenced
        # release entry when it fell out of the index.
        if len(proven_files) > 17:
            raise AssertionError(
                f"object cache unbounded: "
                f"{len(proven_files)} proven entries")
        if not release_entry.is_file():
            raise AssertionError(
                "record-referenced release entry evicted")
        (stage4 / "main.cat").write_text(variant("D"),
                                         encoding="utf-8")
        s4release.unlink()
        build(stage4, release=True)
        if not Path(str(s4release) + ".cat.o").read_bytes(
                ).endswith(b"stage4-release-marker"):
            raise AssertionError(
                "release entry not reused after eviction "
                "pressure")
        assert_run_exact(s4release, "D\n")
        # Concurrent builds under the index: serialized by
        # the project flock, both succeed, index stays
        # valid, no staging litter.
        (stage4 / "main.cat").write_text(variant("race"),
                                         encoding="utf-8")
        procs = [subprocess.Popen(
            [str(CLAW), "build", str(stage4)], text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            for _ in range(2)]
        results = [p.communicate(timeout=120) for p in procs]
        if [p.returncode for p in procs] != [0, 0]:
            raise AssertionError(
                f"concurrent stage4 builds failed: {results}")
        index_entries(stage4)
        litter = [str(p.relative_to(stage4))
                  for p in (stage4 / "target").rglob("*")
                  if ".claw-staging" in p.name]
        if litter:
            raise AssertionError(
                f"concurrent stage4 builds left litter: "
                f"{litter}")
        build(stage4)
        assert_run_exact(s4exe, "race\n")
        assert_no_empty_dirs(stage4)

        # --- Standalone single file: unchanged, no fingerprint ---
        solo_dir = root / "solo"
        solo_dir.mkdir()
        solo = solo_dir / "solo.cat"
        solo.write_text(HELLO, encoding="utf-8")
        result = run_claw("build", solo)
        if result.returncode != 0:
            fail("standalone build failed", result)
        solo_exe = solo_dir / "build" / "solo"
        assert_run_exact(solo_exe, HELLO_OUT)
        result = run_claw("build", solo)
        if result.returncode != 0:
            fail("standalone rebuild failed", result)
        if (solo_dir / "target").exists() or \
                list(solo_dir.rglob("*.json")):
            raise AssertionError("standalone wrote fingerprint/target")

    print("fingerprint-cache: all cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
