#!/usr/bin/env python3
"""Frontend-only (no-LLVM) variant contract.

Registered as ctest only in the explicit no-LLVM build
(-DCLAW_WITHOUT_LLVM=ON), so the contract is executed, not skipped:

- `claw build` and `claw run` are rejected early and honestly:
  the diagnostic names the unavailable backend, says this binary
  is a frontend-only build without LLVM, and prior artifacts stay
  byte-identical.
- There is no backend-selection flag: every value of the retired
  flag is the generic unknown-build-option error tutoring
  `claw build [--release] [input] [output]`, on this variant too.
- `claw llvm` (and `--release`) is rejected honestly (IR
  inspection uses the direct builder); help still works; an
  unknown command is the generic unknown-command error plus usage
  with a did-you-mean for a near typo.
- Frontend commands keep working: check, fmt --check, doc, and
  mir-check all pass on a valid source.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys

SOURCE = (
    "/// The answer.\n"
    "share fn answer() -> int32 {\n"
    "    return 42\n"
    "}\n"
    "\n"
    "fn main() -> int32 {\n"
    "    println(answer())\n"
    "    return 0\n"
    "}\n"
)

FRONTEND_ONLY_HELP = (
    "rebuild Claw with LLVM SDK 23.1.3 (the CMake default, "
    "via CLAW_LLVM_CONFIG) to use the only backend, "
    "'llvm-direct-lld' (no external clang); "
    "check/fmt/doc and ast/hir/mir/lir inspection still work "
    "in this frontend-only build"
)
def run(argv: list[str], cwd: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(argv, cwd=str(cwd), shell=False, timeout=120,
                          text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE)


def sentinels_for(output: Path) -> dict[Path, bytes]:
    sentinels = {
        output: b"sentinel-executable\n",
        output.with_suffix(".ll"): b"sentinel-llvm-ir\n",
        Path(str(output) + ".cat.o"): b"sentinel-object\n",
    }
    for path, content in sentinels.items():
        path.write_bytes(content)
    return sentinels


def assert_sentinels_intact(sentinels: dict[Path, bytes], label: str) -> None:
    for path, content in sentinels.items():
        assert path.read_bytes() == content, (
            f"frontend-only {label} rejection overwrote prior artifact: {path}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", required=True, type=Path)
    parser.add_argument("--artifacts", required=True, type=Path)
    args = parser.parse_args()
    claw = args.compiler.resolve()
    artifacts = args.artifacts.resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    source = artifacts / "hello.cat"
    source.write_text(SOURCE, encoding="utf-8", newline="\n")

    version = run([str(claw), "--version"], artifacts)
    assert "no-LLVM frontend-only variant" in version.stdout, (
        f"this suite must run against the frontend-only build: "
        f"{version.stdout}{version.stderr}")

    # build: rejected honestly (one backend, no selection flag).
    for label in ("default",):
        name = "llvm-direct-lld"
        output = artifacts / f"rejected-{label}.exe"
        sentinels = sentinels_for(output)
        argv = [str(claw), "build", str(source), str(output)]
        result = run(argv, artifacts)
        assert result.returncode == 1 and result.stdout == "", (
            f"frontend-only {label} build must fail on stderr only: "
            f"rc={result.returncode} stdout={result.stdout!r} "
            f"stderr={result.stderr!r}")
        for needle in (
                f"error: native backend '{name}' is unavailable: this claw "
                "binary is a frontend-only build without LLVM and cannot "
                "build or run native executables",
                FRONTEND_ONLY_HELP):
            assert needle in result.stderr, (
                f"frontend-only {label} diagnostic does not pin "
                f"{needle!r}: {result.stderr}")
        assert "Completed" not in result.stderr, (
            f"frontend-only {label} rejection reported success: "
            f"{result.stderr}")
        assert_sentinels_intact(sentinels, label)

    # The retired backend-selection flag: every value, including
    # the one backend's own name, is the generic unknown-option
    # error with the one usage form as tutor, even on this variant.
    for token in ("llvm-direct-lld", "clang", "llvm-direct",
                  "llvm-object", "bogus", ""):
        output = artifacts / f"rejected-{token}.exe"
        sentinels = sentinels_for(output)
        result = run([str(claw), "build", f"--native-backend={token}",
                      str(source), str(output)], artifacts)
        assert result.returncode == 1 and result.stdout == "", (
            f"unknown-backend build must fail on stderr only: {result!r}")
        needle = f"error: unknown build option --native-backend={token}"
        assert needle in result.stderr, (
            f"unknown-backend diagnostic does not pin {needle!r}: "
            f"{result.stderr}")
        assert "use 'claw build [--release] [input] [output]'" in result.stderr, (
            f"unknown-backend diagnostic must tutor the one form: "
            f"{result.stderr}")
        assert_sentinels_intact(sentinels, token)
    # Same on run: no verb accepts the flag.
    result = run([str(claw), "run", "--native-backend=llvm-direct-lld",
                  str(source)], artifacts)
    assert result.returncode == 1 and result.stdout == "", (
        f"run must reject the backend flag: {result!r}")
    assert ("error: unknown build option --native-backend=llvm-direct-lld"
            in result.stderr
            and "use 'claw run [--release] [input] [output]'" in result.stderr), (
        f"run backend-flag diagnostic wrong: {result.stderr}")

    # Help works on this variant too, per command and global.
    for argv in (["--help"], ["help", "build"], ["build", "--help"],
                 ["llvm", "-h"]):
        result = run([str(claw), *argv], artifacts)
        assert result.returncode == 0 and result.stderr == "" \
            and "Usage:" in result.stdout \
            and "--native-backend" not in result.stdout, (
            f"frontend-only help {argv} wrong: {result!r}")

    # claw llvm: frontend-only rejection; an unknown command is the
    # generic unknown-command error plus usage.
    for argv in (["llvm", str(source)], ["llvm", "--release", str(source)]):
        result = run([str(claw), *argv], artifacts)
        assert result.returncode == 1 and result.stdout == "" \
            and "'claw llvm' is unavailable" in result.stderr, (
            f"frontend-only {argv} must be rejected honestly: {result!r}")
    result = run([str(claw), "llvm", str(source)], artifacts)
    assert result.returncode == 1 and result.stdout == "", (
        f"frontend-only claw llvm must fail on stderr only: {result!r}")
    for needle in ("'claw llvm' is unavailable", "frontend-only",
                   "ast/hir/mir/lir"):
        assert needle in result.stderr, (
            f"frontend-only claw llvm diagnostic does not pin "
            f"{needle!r}: {result.stderr}")
    result = run([str(claw), "emit-llvm", str(source)], artifacts)
    assert result.returncode == 1 and result.stdout == "", (
        f"unknown command must fail on stderr only: {result!r}")
    assert "error: unknown command 'emit-llvm'" in result.stderr, (
        f"unknown-command diagnostic wrong: {result.stderr}")
    assert "Usage:" in result.stderr, (
        f"unknown-command rejection must print usage: {result.stderr}")
    result = run([str(claw), "chek", str(source)], artifacts)
    assert result.returncode == 1 and result.stdout == "" \
        and "error: unknown command 'chek'" in result.stderr \
        and "did you mean 'claw check'?" in result.stderr, (
        f"typo command must suggest the near command: {result!r}")

    # run: rejected the same honest way, no program output.
    result = run([str(claw), "run", str(source)], artifacts)
    assert result.returncode == 1 and result.stdout == "", (
        f"frontend-only run must fail on stderr only: {result!r}")
    assert ("native backend 'llvm-direct-lld' is unavailable" in result.stderr
            and "frontend-only build without LLVM" in result.stderr), (
        f"frontend-only run diagnostic not honest: {result.stderr}")

    # Frontend commands keep working.
    check = run([str(claw), "check", str(source)], artifacts)
    assert check.returncode == 0 and "Check passed" in check.stdout, (
        f"frontend-only check failed: {check.stdout}{check.stderr}")
    fmt = run([str(claw), "fmt", str(source), "--check"], artifacts)
    assert fmt.returncode == 0, (
        f"frontend-only fmt --check failed: {fmt.stdout}{fmt.stderr}")
    doc = run([str(claw), "doc", str(source)], artifacts)
    assert doc.returncode == 0 and "# answer" in doc.stdout, (
        f"frontend-only doc failed: {doc.stdout}{doc.stderr}")
    mir = run([str(claw), "mir-check", str(source)], artifacts)
    assert mir.returncode == 0 and "mir-check result=ok" in mir.stdout, (
        f"frontend-only mir-check failed: {mir.stdout}{mir.stderr}")

    # Bare workspace forms (batch 50): no [input] means the
    # current folder on every project verb, this variant too.
    # build/build --release/run/llvm reject honestly naming the
    # folder; check/validate/ast/mir-check work bare in the root.
    project = artifacts / "bare-workspace"
    project.mkdir(exist_ok=True)
    (project / "claw.toml").write_text(
        '[project]\nname = "bare-workspace"\nversion = "0.1.0"\n'
        'edition = "0.3"\nentry = "main.cat"\n\n[dependencies]\n',
        encoding="utf-8")
    (project / "main.cat").write_text(SOURCE, encoding="utf-8", newline="\n")
    for argv in (["build"], ["build", "--release"], ["run"]):
        result = run([str(claw), *argv], project)
        assert result.returncode == 1 and result.stdout == "" \
            and "frontend-only build without LLVM" in result.stderr \
            and "error: build failed for `bare-workspace`" \
            in result.stderr and "<input>" not in result.stderr \
            and "Completed" not in result.stderr, (
                f"frontend-only bare {argv} rejection wrong: "
                f"{result!r}")
    result = run([str(claw), "llvm"], project)
    assert result.returncode == 1 and result.stdout == "" \
        and "'claw llvm' is unavailable" in result.stderr, (
            f"frontend-only bare llvm rejection wrong: {result!r}")
    for argv, needle in ((["check"], "Check passed"),
                         (["validate"], "Workspace graph validated"),
                         (["ast"], 'name="main"'),
                         (["mir-check"], "mir-check result=ok")):
        result = run([str(claw), *argv], project)
        assert result.returncode == 0 and needle in result.stdout, (
            f"frontend-only bare {argv} in a project root failed: "
            f"{result.stdout}{result.stderr}")
    assert not (project / "target").exists(), (
        "frontend-only bare build created target/")

    print("[no-llvm/pass] frontend-only: build/run/default rejected "
          "honest with sentinels intact, unknown backend/command "
          "generic, check/fmt/doc/mir-check pass")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.SubprocessError) as exc:
        print(f"[no-llvm/fail] {exc}", file=sys.stderr)
        raise SystemExit(1)
