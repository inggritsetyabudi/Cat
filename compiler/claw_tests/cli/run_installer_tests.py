#!/usr/bin/env python3
"""`.claw` installer tests: install from a build and from a
tarball into a temp CLAW_HOME, run hello through the shim
using the toolchain stdlib, idempotent reinstall, refusal to
overwrite a version with different content, side-by-side
versions with default switching, and uninstall that removes
only installer-owned files. No empty decoration folders."""
import argparse, hashlib, os, shutil, subprocess, sys, tarfile, tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
INSTALLER = REPO / "compiler/claw_scripts/packaging/install_claw.py"
TRIPLE = "x86_64-unknown-linux-gnu"

def run(argv, env=None, cwd=None):
    full = dict(os.environ)
    for key in ("CLAW_HOME", "PAW_HOME", "CLAW_STDLIB_DIR",
                "CLAW_TOOLCHAIN"):
        full.pop(key, None)
    if env:
        full.update(env)
    return subprocess.run([str(a) for a in argv],
                          capture_output=True, text=True,
                          cwd=cwd, timeout=120, env=full)

def req(cond, msg, r=None):
    if not cond:
        extra = (f"\nexit={r.returncode}\nstdout:\n{r.stdout}"
                 f"\nstderr:\n{r.stderr}") if r else ""
        raise SystemExit(f"FAIL: {msg}{extra}")

def snapshot(root):
    return {str(p.relative_to(root)):
            hashlib.sha256(p.read_bytes()).hexdigest()
            for p in sorted(root.rglob("*")) if p.is_file()}

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--compiler", required=True)
    claw = Path(ap.parse_args().compiler).resolve()
    repo_stdlib = claw.parent.parent / "stdlib"
    req((repo_stdlib / "std" / "string.cat").is_file(),
        "repo stdlib beside build dir for test fixture")
    with tempfile.TemporaryDirectory(prefix="claw-install-") as td:
        base = Path(td)
        home = base / "clawhome"
        hello = base / "hello.cat"
        hello.write_text(
            "import std.string.{ StringBuilder }\n"
            "fn main() {\n  var b = StringBuilder.new()\n"
            "  b.append_str(\"hello from toolchain\")\n"
            "  println(b.finish())\n}\n")
        install = [sys.executable, INSTALLER, "install",
                   "--claw-binary", claw,
                   "--stdlib-dir", repo_stdlib,
                   "--claw-home", home]
        # Install v1: layout, shim, default, no decoration.
        r = run([*install, "--version", "0.4.0",
                 "--triple", TRIPLE])
        req(r.returncode == 0, "install v1", r)
        tc1 = home / "toolchains" / f"0.4.0-{TRIPLE}"
        req((tc1 / "bin" / "claw").is_file(), "toolchain binary")
        req((tc1 / "stdlib" / "std" / "string.cat").is_file(),
            "toolchain stdlib")
        req((tc1 / "stdlib" / "claw.toml").is_file()
            and (tc1 / "stdlib" / "lib.cat").is_file(),
            "toolchain stdlib package gate files installed")
        req((home / "bin" / "claw").is_file(), "shim installed")
        req(not (home / "bin" / "claw").is_symlink(),
            "shim is a script, not a symlink")
        req(f'default-toolchain = "0.4.0-{TRIPLE}"'
            in (home / "config.toml").read_text(),
            "default-toolchain written")
        for empty in ("cache", "logs", "tmp"):
            req(not (home / empty).exists(),
                f"no decoration folder {empty}")
        req(not (tc1 / "lib").exists(),
            "no lib/ when the source ships none")
        print("[install/pass] layout, shim, default, lazy folders")
        # Hello through the shim, stdlib from the toolchain:
        # CLAW_HOME set, no CLAW_STDLIB_DIR, cwd elsewhere.
        r = run([home / "bin" / "claw", "run", hello],
                env={"CLAW_HOME": str(home)}, cwd=str(base))
        req(r.returncode == 0
            and r.stdout.strip() == "hello from toolchain",
            "shim builds+runs hello exact via toolchain stdlib", r)
        # The real toolchain binary also resolves ../stdlib
        # with no CLAW_HOME at all (installed form).
        r = run([tc1 / "bin" / "claw", "run", hello], cwd=str(base))
        req(r.returncode == 0
            and r.stdout.strip() == "hello from toolchain",
            "toolchain binary resolves ../stdlib", r)
        print("[install/pass] shim + toolchain hello exact")
        # Idempotent reinstall: identical content, no change.
        before = snapshot(home)
        r = run([*install, "--version", "0.4.0",
                 "--triple", TRIPLE])
        req(r.returncode == 0 and "already installed" in r.stdout,
            "reinstall idempotent", r)
        req(snapshot(home) == before,
            "idempotent reinstall changes no bytes")
        # Same version, different content: refused by name.
        tampered = base / "tampered-stdlib"
        shutil.copytree(repo_stdlib, tampered)
        (tampered / "std" / "string.cat").write_text(
            (tampered / "std" / "string.cat").read_text()
            + "\n// tampered\n")
        r = run([sys.executable, INSTALLER, "install",
                 "--claw-binary", claw, "--stdlib-dir", tampered,
                 "--claw-home", home, "--version", "0.4.0",
                 "--triple", TRIPLE])
        req(r.returncode != 0 and "different content" in r.stderr
            and "stdlib/std/string.cat" in r.stderr,
            "same version different content refused", r)
        req(snapshot(home) == before,
            "refused overwrite changes no bytes")
        print("[install/pass] idempotent + overwrite refused")
        # Second version side by side from a tarball whose
        # stdlib carries a marker module v1 does not have.
        marker_stdlib = base / "marker-stdlib"
        shutil.copytree(repo_stdlib, marker_stdlib)
        (marker_stdlib / "std" / "marker.cat").write_text(
            "share fn marker() -> Int32 { return 73 }\n")
        # A new public stdlib module also re-exports through
        # the package gate, like any library author.
        with open(marker_stdlib / "lib.cat", "a") as gate:
            gate.write("share import std.marker\n")
        stage = base / f"claw-v0.5.0-{TRIPLE}"
        stage.mkdir()
        shutil.copy2(claw, stage / "claw")
        shutil.copytree(marker_stdlib, stage / "stdlib")
        (stage / "README.md").write_text("portable\n")
        tarball = base / f"claw-v0.5.0-{TRIPLE}.tar.gz"
        with tarfile.open(tarball, "w:gz") as archive:
            archive.add(stage, arcname=stage.name)
        r = run([sys.executable, INSTALLER, "install",
                 "--tarball", tarball, "--claw-home", home,
                 "--no-default"])
        req(r.returncode == 0, "install v2 from tarball", r)
        tc2 = home / "toolchains" / f"0.5.0-{TRIPLE}"
        req((tc2 / "bin" / "claw").is_file()
            and (tc2 / "stdlib" / "std" / "marker.cat").is_file(),
            "v2 side by side with its own stdlib")
        req(f'default-toolchain = "0.4.0-{TRIPLE}"'
            in (home / "config.toml").read_text(),
            "--no-default keeps v1 default")
        uses_marker = base / "uses_marker.cat"
        uses_marker.write_text(
            "import std.marker.{ marker }\n"
            "fn main() { println(marker()) }\n")
        r = run([home / "bin" / "claw", "check", uses_marker],
                env={"CLAW_HOME": str(home)}, cwd=str(base))
        req(r.returncode != 0 and "std.marker" in r.stderr,
            "default v1 stdlib has no marker module", r)
        # Switch default: shim now execs v2, marker resolves.
        r = run([sys.executable, INSTALLER, "set-default",
                 "--toolchain", f"0.5.0-{TRIPLE}",
                 "--claw-home", home])
        req(r.returncode == 0, "set-default v2", r)
        r = run([home / "bin" / "claw", "run", uses_marker],
                env={"CLAW_HOME": str(home)}, cwd=str(base))
        req(r.returncode == 0 and r.stdout.strip() == "73",
            "shim follows default to v2 stdlib", r)
        # CLAW_TOOLCHAIN overrides the default back to v1.
        r = run([home / "bin" / "claw", "check", uses_marker],
                env={"CLAW_HOME": str(home),
                     "CLAW_TOOLCHAIN": f"0.4.0-{TRIPLE}"},
                cwd=str(base))
        req(r.returncode != 0, "CLAW_TOOLCHAIN overrides default", r)
        r = run([sys.executable, INSTALLER, "list",
                 "--claw-home", home])
        req(r.returncode == 0
            and f"0.5.0-{TRIPLE} (default)" in r.stdout
            and f"0.4.0-{TRIPLE}" in r.stdout, "list toolchains", r)
        print("[install/pass] side-by-side versions + default switch")
        # A tarball escaping its folder is refused.
        evil = base / "evil.tar.gz"
        payload = base / "payload.txt"; payload.write_text("x\n")
        with tarfile.open(evil, "w:gz") as archive:
            archive.add(payload, arcname="pkg/../escape.txt")
            archive.add(payload, arcname="pkg/claw")
        r = run([sys.executable, INSTALLER, "install",
                 "--tarball", evil, "--claw-home", base / "other",
                 "--version", "0.6.0", "--triple", TRIPLE])
        req(r.returncode != 0 and "escapes" in r.stderr,
            "tarball path traversal refused", r)
        req(not (base / "escape.txt").exists(),
            "nothing written outside the toolchain")
        # Uninstall default v2: default falls back to v1.
        foreign = home / "my-notes.txt"
        foreign.write_text("mine\n")
        r = run([sys.executable, INSTALLER, "uninstall",
                 "--toolchain", f"0.5.0-{TRIPLE}",
                 "--claw-home", home])
        req(r.returncode == 0 and not tc2.exists(),
            "uninstall v2", r)
        req(f'default-toolchain = "0.4.0-{TRIPLE}"'
            in (home / "config.toml").read_text(),
            "default falls back to remaining toolchain")
        r = run([home / "bin" / "claw", "run", hello],
                env={"CLAW_HOME": str(home)}, cwd=str(base))
        req(r.returncode == 0
            and r.stdout.strip() == "hello from toolchain",
            "shim still runs v1 after v2 uninstall", r)
        # Uninstall the last toolchain: shim/config/toolchains
        # go, the foreign file stays.
        r = run([sys.executable, INSTALLER, "uninstall",
                 "--claw-home", home])
        req(r.returncode == 0 and not tc1.exists(),
            "uninstall last toolchain", r)
        req(not (home / "bin").exists()
            and not (home / "toolchains").exists()
            and not (home / "config.toml").exists(),
            "uninstall removes shim, toolchains, config")
        req(foreign.read_text() == "mine\n",
            "foreign file in CLAW_HOME untouched")
        print("[install/pass] uninstall removes only its own")
        # Windows form: a windows triple installs
        # bin/claw.exe and the claw.cmd shim (CRLF, same
        # selection rule), even when produced on this host;
        # uninstall removes that shim form too. The binary
        # bytes are the host claw's -- only the layout and
        # shim form are under test here, execution of the
        # .cmd is laptop evidence.
        win_home = base / "clawhome-windows"
        win_triple = "x86_64-pc-windows-msvc"
        r = run([sys.executable, INSTALLER, "install",
                 "--claw-binary", claw,
                 "--stdlib-dir", repo_stdlib,
                 "--claw-home", win_home,
                 "--version", "0.4.0",
                 "--triple", win_triple])
        req(r.returncode == 0, "install windows form", r)
        win_tc = win_home / "toolchains" / f"0.4.0-{win_triple}"
        req((win_tc / "bin" / "claw.exe").is_file(),
            "windows toolchain binary is bin/claw.exe")
        shim = win_home / "bin" / "claw.cmd"
        req(shim.is_file(), "windows shim is bin/claw.cmd")
        shim_bytes = shim.read_bytes()
        req(b"\r\n" in shim_bytes
            and b"claw shim -- written by install_claw.py"
            in shim_bytes
            and b"toolchains" in shim_bytes
            and b"claw.exe" in shim_bytes
            and b"EnableDelayedExpansion" in shim_bytes,
            "claw.cmd shim form exact")
        req(not (win_home / "bin" / "claw").exists(),
            "no POSIX shim in windows home")
        req("set \"PATH=" in r.stdout,
            "windows PATH line printed", r)
        r = run([sys.executable, INSTALLER, "uninstall",
                 "--claw-home", win_home])
        req(r.returncode == 0 and not win_tc.exists()
            and not shim.exists(),
            "uninstall removes windows toolchain and shim", r)
        print("[install/pass] windows form layout + claw.cmd")

    print("Installer tests passed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
