#!/usr/bin/env python3
"""No-LLVM variant contract: the product default and every llvm-*
backend are rejected with a pinned diagnostic and prior artifacts stay
byte-identical; only the explicit legacy clang backend builds.

Registered as ctest only in the explicit no-LLVM build
(-DCLAW_WITHOUT_LLVM=ON), so the rejection is executed, not skipped.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import shutil
import subprocess
import sys

SOURCE = 'fn main() -> Int32 {\n    println("no-llvm-legacy-ok")\n    return 0\n}\n'


def run(argv: list[str], cwd: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(argv, cwd=str(cwd), shell=False, timeout=120,
                          text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE)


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

    for backend in (None, "llvm-object", "llvm-direct", "llvm-direct-lld"):
        label = backend or "default"
        output = artifacts / f"rejected-{label}.exe"
        sentinels = {
            output: b"sentinel-executable\n",
            output.with_suffix(".ll"): b"sentinel-llvm-ir\n",
            Path(str(output) + ".cat.o"): b"sentinel-object\n",
        }
        for path, content in sentinels.items():
            path.write_bytes(content)
        argv = [str(claw), "build"]
        if backend is not None:
            argv.append(f"--native-backend={backend}")
        argv.extend([str(source), str(output)])
        result = run(argv, artifacts)
        diagnostics = result.stdout + result.stderr
        assert result.returncode != 0, (
            f"no-LLVM {label} build unexpectedly succeeded: {diagnostics}")
        needle = ("is unavailable: this claw binary was built without LLVM"
                  if backend is not None else
                  "is unavailable: this claw binary was built without LLVM")
        assert needle in diagnostics, (
            f"no-LLVM {label} diagnostic does not pin {needle!r}: {diagnostics}")
        assert "No fallback was attempted" in diagnostics, (
            f"no-LLVM {label} diagnostic lacks no-fallback statement: {diagnostics}")
        for path, content in sentinels.items():
            assert path.read_bytes() == content, (
                f"no-LLVM {label} rejection overwrote prior artifact: {path}")

    if shutil.which("clang") is None:
        print("[no-llvm/pass] rejections pinned; clang absent, legacy "
              "build not exercised")
        return 0
    output = artifacts / "legacy-clang.exe"
    result = run([str(claw), "build", "--native-backend=clang",
                  str(source), str(output)], artifacts)
    assert result.returncode == 0, (
        f"explicit legacy clang build failed: {result.stdout}{result.stderr}")
    executed = run([str(output)], artifacts)
    assert (executed.returncode, executed.stdout) == (0, "no-llvm-legacy-ok\n"), (
        f"legacy clang executable mismatch: {executed!r}")
    print("[no-llvm/pass] default/llvm-* rejected with sentinels intact; "
          "explicit clang builds and runs")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.SubprocessError) as exc:
        print(f"[no-llvm/fail] {exc}", file=sys.stderr)
        raise SystemExit(1)
