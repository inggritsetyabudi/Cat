#!/usr/bin/env python3
"""Sweep every top-level native fixture: default vs llvm-object.

The candidate is the product default backend (llvm-direct-lld), built
with no --native-backend flag; the reference is llvm-object.

MATCH    both build and runs agree exactly (stdout/stderr/exit)
REJECTED reference builds, default admission rejects (none allowed)
REF-FAIL reference build fails (no main, frontend reject, text-path gap)
MISMATCH both build but runs disagree -- must stay 0

Scope is exactly the top-level ``*.cat`` fixtures; workspace fixtures
(foreign contracts) are covered by run_llvm_direct_tests.py. The
reference is the llvm-object text path;
hardcoded stdout expectations live in run_llvm_direct_tests.py.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import resource
import subprocess
import sys

ALLOWED_REJECTED = set()


def no_core() -> None:
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def run(argv: list[str], cwd: Path, timeout: int) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        argv, cwd=str(cwd), shell=False, timeout=timeout, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, preexec_fn=no_core)


def sweep_one(claw: Path, source: Path, artifacts: Path) -> tuple[str, str, str]:
    work = artifacts / source.stem
    work.mkdir(parents=True, exist_ok=True)
    try:
        reference = work / "reference.exe"
        result = run([str(claw), "build", "--native-backend=llvm-object",
                      str(source), str(reference)], work, 120)
        if result.returncode != 0:
            tail = (result.stdout + result.stderr).strip().splitlines()
            return source.name, "REF-FAIL", tail[-1] if tail else ""
        reference_run = run([str(reference)], work, 15)
        candidate = work / "default.exe"
        result = run([str(claw), "build",
                      str(source), str(candidate)], work, 120)
        if result.returncode != 0:
            tail = (result.stdout + result.stderr).strip().splitlines()
            detail = next((line for line in reversed(tail) if "admission" in line),
                          tail[-1] if tail else "")
            return source.name, "REJECTED", detail
        candidate_run = run([str(candidate)], work, 15)
        ref = (reference_run.returncode, reference_run.stdout, reference_run.stderr)
        got = (candidate_run.returncode, candidate_run.stdout, candidate_run.stderr)
        if ref == got:
            return source.name, "MATCH", f"exit={ref[0]}"
        return source.name, "MISMATCH", f"reference={ref!r} default={got!r}"
    except subprocess.TimeoutExpired:
        return source.name, "MISMATCH", "timeout"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", required=True, type=Path)
    parser.add_argument("--fixtures", type=Path,
                        default=Path(__file__).resolve().parent / "fixtures")
    parser.add_argument("--artifacts", required=True, type=Path)
    args = parser.parse_args()
    claw = args.compiler.resolve()
    sources = sorted(args.fixtures.glob("*.cat"))
    args.artifacts.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(max_workers=4) as pool:
        results = list(pool.map(
            lambda source: sweep_one(claw, source, args.artifacts), sources))
    counts: dict[str, int] = {}
    unexpected_rejected = []
    for name, verdict, detail in results:
        counts[verdict] = counts.get(verdict, 0) + 1
        if verdict == "REJECTED" and name not in ALLOWED_REJECTED:
            unexpected_rejected.append(name)
        print(f"{verdict:9s} {name}  {detail}")
    print("SUMMARY " + " ".join(
        f"{key}={counts.get(key, 0)}"
        for key in ("MATCH", "REJECTED", "REF-FAIL", "MISMATCH"))
        + f" total={len(results)}")
    if unexpected_rejected:
        print(f"unexpected REJECTED (none allowed): {unexpected_rejected}",
              file=sys.stderr)
    return 1 if counts.get("MISMATCH", 0) or unexpected_rejected else 0


if __name__ == "__main__":
    raise SystemExit(main())
