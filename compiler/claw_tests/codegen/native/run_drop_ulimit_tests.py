#!/usr/bin/env python3
"""Execute the std.fs close-on-drop leak proof (i68).

The fixture opens and drops a `std.fs` `File` 5000 times
without an explicit `close`. Before the builtin `Drop`
contract this leaked one descriptor per iteration and every
open failed once the process limit was reached (measured
4093 opens under `ulimit -n 4096` at i67). Here both
profiles (debug and release) run under a hard descriptor
limit of 64 (`RLIMIT_NOFILE`, the `ulimit -n 64` equivalent)
and must print the exact success output: the drop closes
each descriptor, so the limit is never approached.

Linux only: `RLIMIT_NOFILE` via `resource.setrlimit` in the
child is the mechanism.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import resource
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
FIXTURES = HERE / "fixtures"
SOURCE = FIXTURES / "revise_std_fs_close_on_drop_ulimit_native.cat"
EXPECTED = "opened=5000 failed=0\nremoved\n"
DESCRIPTOR_LIMIT = 64


class Failure(Exception):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise Failure(message)


def compiler_from_env() -> Path:
    configured = os.environ.get("CLAW_EXE")
    candidates = [Path(configured)] if configured else [
        ROOT / "build-product" / "claw",
        ROOT / "build" / "claw",
        ROOT / "build-ci" / "claw",
    ]
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate.resolve()
    raise Failure("missing compiler executable; pass --compiler or set CLAW_EXE")


def limit_descriptors() -> None:
    resource.setrlimit(
        resource.RLIMIT_NOFILE, (DESCRIPTOR_LIMIT, DESCRIPTOR_LIMIT))
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", type=Path)
    parser.add_argument("--artifacts", type=Path)
    args = parser.parse_args()

    if not sys.platform.startswith("linux"):
        print("[drop-ulimit/skip] RLIMIT_NOFILE proof is Linux-only")
        return 0

    claw = args.compiler.resolve() if args.compiler else compiler_from_env()
    artifacts = (args.artifacts or HERE / "artifacts" / "drop-ulimit").resolve()
    artifacts.mkdir(parents=True, exist_ok=True)

    executions = 0
    for profile, release in (("debug", False), ("release", True)):
        output = artifacts / f"std-fs-close-on-drop-ulimit-{profile}.exe"
        argv: list[object] = [claw, "build"]
        if release:
            argv.append("--release")
        argv += [SOURCE, output]
        built = subprocess.run(
            [str(arg) for arg in argv], cwd=str(artifacts),
            shell=False, timeout=120, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        require(
            built.returncode == 0 and output.is_file(),
            f"build failed ({profile}): rc={built.returncode}\n"
            f"{built.stdout}{built.stderr}")
        result = subprocess.run(
            [str(output)], cwd=str(artifacts), shell=False,
            timeout=120, text=True, stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            preexec_fn=limit_descriptors)
        require(
            (result.returncode, result.stdout, result.stderr)
            == (0, EXPECTED, ""),
            f"{profile} under ulimit -n {DESCRIPTOR_LIMIT} mismatch: "
            f"rc={result.returncode} stdout={result.stdout!r} "
            f"stderr={result.stderr!r}; expected stdout={EXPECTED!r}")
        executions += 1

    print(
        f"[drop-ulimit/pass] {executions} exact executions "
        f"(debug+release): 5000 open/drop without explicit close "
        f"under ulimit -n {DESCRIPTOR_LIMIT}, no descriptor leak")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Failure as error:
        print(f"[drop-ulimit/fail] {error}", file=sys.stderr)
        raise SystemExit(1)
