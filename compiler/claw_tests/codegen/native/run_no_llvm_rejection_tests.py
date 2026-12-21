#!/usr/bin/env python3
"""Frontend-only (no-LLVM) variant contract.

Registered as ctest only in the explicit no-LLVM build
(-DCLAW_WITHOUT_LLVM=ON), so the contract is executed, not skipped:

- `claw build` (default and explicit llvm-direct-lld) and
  `claw run` are rejected early and honestly: the diagnostic names
  the unavailable backend, says this binary is a frontend-only
  build without LLVM, and prior artifacts stay byte-identical.
- The retired --native-backend=clang/llvm-direct/llvm-object tokens
  are rejected with error[CAT0302] and the frontend-only help line
  (it must not tell the user to simply drop the flag here).
- `claw llvm` is rejected honestly (Fase 4: IR inspection uses the
  direct builder); emit-llvm is rejected by name with a hint.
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
    "share fn answer() -> Int32 {\n"
    "    return 42\n"
    "}\n"
    "\n"
    "fn main() -> Int32 {\n"
    "    println(answer())\n"
    "    return 0\n"
    "}\n"
)

FRONTEND_ONLY_HELP = (
    "rebuild Claw with LLVM SDK 23.1.3 (the CMake default, "
    "via CLAW_LLVM_CONFIG) to use the product default "
    "'llvm-direct-lld' backend (no external clang); "
    "check/fmt/doc and hir/mir/lir inspection still work "
    "in this frontend-only build"
)
def retired_header(token: str) -> str:
    return (f"error[CAT0302]: the legacy '--native-backend={token}' "
            "backend has been retired")
RETIRED_HELP = (
    " = help: the replacement is the product default "
    "'llvm-direct-lld' backend (no external clang), which this "
    "frontend-only build does not include; rebuild Claw with LLVM "
    "SDK 23.1.3"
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
    source.write_text(SOURCE, encoding="utf-8")

    version = run([str(claw), "--version"], artifacts)
    assert "no-LLVM frontend-only variant" in version.stdout, (
        f"this suite must run against the frontend-only build: "
        f"{version.stdout}{version.stderr}")

    # build: default + explicit llvm-direct-lld rejected honestly.
    for backend in (None, "llvm-direct-lld"):
        label = backend or "default"
        name = "llvm-direct-lld"
        output = artifacts / f"rejected-{label}.exe"
        sentinels = sentinels_for(output)
        argv = [str(claw), "build"]
        if backend is not None:
            argv.append(f"--native-backend={backend}")
        argv.extend([str(source), str(output)])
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
        assert "CAT0302" not in result.stderr, (
            f"frontend-only {label} rejection must not print CAT0302: "
            f"{result.stderr}")
        assert "Completed" not in result.stderr, (
            f"frontend-only {label} rejection reported success: "
            f"{result.stderr}")
        assert_sentinels_intact(sentinels, label)

    # Retired legacy tokens: CAT0302 with frontend-only help.
    for token in ("clang", "llvm-direct", "llvm-object"):
        output = artifacts / f"rejected-{token}.exe"
        sentinels = sentinels_for(output)
        result = run([str(claw), "build", f"--native-backend={token}",
                      str(source), str(output)], artifacts)
        assert result.returncode == 1 and result.stdout == "", (
            f"retired-flag build must fail on stderr only: {result!r}")
        assert result.stderr.count("CAT0302") == 1, (
            f"retired-flag build must print CAT0302 exactly once: "
            f"{result.stderr}")
        for needle in (retired_header(token), RETIRED_HELP):
            assert needle in result.stderr, (
                f"retired-flag diagnostic does not pin {needle!r}: "
                f"{result.stderr}")
        assert_sentinels_intact(sentinels, token)

    # claw llvm: frontend-only rejection; emit-llvm: named alias
    # rejection wins over the variant limit.
    result = run([str(claw), "llvm", str(source)], artifacts)
    assert result.returncode == 1 and result.stdout == "", (
        f"frontend-only claw llvm must fail on stderr only: {result!r}")
    for needle in ("'claw llvm' is unavailable", "frontend-only",
                   "hir/mir/lir"):
        assert needle in result.stderr, (
            f"frontend-only claw llvm diagnostic does not pin "
            f"{needle!r}: {result.stderr}")
    result = run([str(claw), "emit-llvm", str(source)], artifacts)
    assert result.returncode == 1 and result.stdout == "", (
        f"emit-llvm must fail on stderr only: {result!r}")
    assert "the 'emit-llvm' alias has been retired" in result.stderr, (
        f"emit-llvm rejection must name the alias: {result.stderr}")
    assert "use 'claw llvm'" in result.stderr, (
        f"emit-llvm rejection must hint claw llvm: {result.stderr}")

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

    print("[no-llvm/pass] frontend-only: build/run/default+llvm-* "
          "rejected honest with sentinels intact, retired clang "
          "CAT0302, check/fmt/doc/mir-check pass")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.SubprocessError) as exc:
        print(f"[no-llvm/fail] {exc}", file=sys.stderr)
        raise SystemExit(1)
