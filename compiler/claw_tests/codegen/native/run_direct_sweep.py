#!/usr/bin/env python3
"""Sweep every top-level native fixture on the product default.

Fase 4 retired the llvm-object text reference, so there is no second
backend to compare against. The sweep now pins, per fixture, that
the no-flag default (llvm-direct-lld) either builds and runs, or
fails to build for a recorded reason class:

PASS        default builds and the program runs to completion/trap
BUILD-FAIL  default build fails (no main, frontend reject, or a
            form outside the admitted subset) -- the exact set is
            pinned in EXPECTED_BUILD_FAIL below
TIMEOUT     build or run timed out -- must stay 0

A fixture moving between PASS and BUILD-FAIL fails the sweep, so
admission changes are reviewed, never silent. Hardcoded stdout
expectations live in run_llvm_direct_tests.py.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import resource
import subprocess
import sys

# Pinned at Fase 4 (20 Dec 2026) from the default-only sweep over
# the top-level fixtures; update only with the admission change
# that moves a fixture.
EXPECTED_BUILD_FAIL = {
    # Negative Str range endpoint is unrepresentable in
    # Range[USize] (0.4 ratification): compile error, not defect.
    "revise_str_range_negative_defect.cat",
    "revise_builtin_rejected_has_capacity.cat",
    "revise_builtin_rejected_span_unknown_method.cat",
    "revise_float128_rejected.cat",
    "revise_foreign_c_cstr_rejected.cat",
    "revise_float_overflow_rejected.cat",
    "revise_fstring_rejected.cat",
    "revise_fstring_derived_rejected.cat",
    "revise_builtin_show_default_rejected.cat",
    "revise_integer_division_paths.cat",
    "revise_normal_borrowed_field_rejected.cat",
    "revise_operator_index_compound.cat",
    "revise_ref_mut_scope_rejected.cat",
    "revise_span_construction_rejected.cat",
    "revise_pool_static_rejected.cat",
    "revise_closure_borrow_escape_rejected.cat",
    "revise_closure_borrow_outer_assign_rejected.cat",
    "revise_closure_borrow_collection_rejected.cat",
    "revise_closure_borrow_param_store_rejected.cat",
    # Bound-contract dispatch instantiated at the storing
    # implementation: CAT0202 at check/build from the
    # instantiation-sensitive closure-escape summary.
    "revise_closure_bound_escape_rejected.cat",
    "revise_closure_return_binding_rejected.cat",
    # Integration batch 29: capturing a `ref T` carrier and an owned
    # closure signature at an owned type argument build and
    # run (revise_monomorph_ref_carrier_native.cat and
    # revise_monomorph_closure_owned_signature_native.cat),
    # so no monomorph closure form is pinned BUILD-FAIL.
    # Move capture of borrowed storage and borrowed/nested
    # fn signatures also build (the revise_closure_*_native
    # fixtures), so they are not pinned either.
    # Zero-size types stay out of `foreign c` signatures
    # (CAT0115 at the declaration) and mutating a container
    # under a live scan borrow over zero-size elements stays
    # CAT0202 (ratified design decision, 2026-12-25: zero-size elements are legal
    # in every container, with no borrow or FFI exception).
    "revise_foreign_zero_size_rejected.cat",
    "revise_zero_size_borrow_mutate_rejected.cat",
}


def no_core() -> None:
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def run(argv: list[str], cwd: Path, timeout: int) -> subprocess.CompletedProcess[str]:
    # stdin is DEVNULL: a fixture that reads stdin (std.io)
    # must see end of input, never inherit the terminal and
    # block until the timeout.
    return subprocess.run(
        argv, cwd=str(cwd), shell=False, timeout=timeout, text=True,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, preexec_fn=no_core)


def sweep_one(claw: Path, source: Path, artifacts: Path) -> tuple[str, str, str]:
    work = artifacts / source.stem
    work.mkdir(parents=True, exist_ok=True)
    try:
        candidate = work / "default.exe"
        result = run([str(claw), "build",
                      str(source), str(candidate)], work, 120)
        if result.returncode != 0:
            tail = (result.stdout + result.stderr).strip().splitlines()
            detail = next((line for line in reversed(tail)
                           if "unsupported for native compilation" in line
                           or "error" in line),
                          tail[-1] if tail else "")
            return source.name, "BUILD-FAIL", detail
        candidate_run = run([str(candidate)], work, 15)
        return source.name, "PASS", f"exit={candidate_run.returncode}"
    except subprocess.TimeoutExpired:
        return source.name, "TIMEOUT", "timeout"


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
    build_fail = set()
    for name, verdict, detail in results:
        counts[verdict] = counts.get(verdict, 0) + 1
        if verdict == "BUILD-FAIL":
            build_fail.add(name)
        print(f"{verdict:10s} {name}  {detail}")
    print("SUMMARY " + " ".join(
        f"{key}={counts.get(key, 0)}"
        for key in ("PASS", "BUILD-FAIL", "TIMEOUT"))
        + f" total={len(results)}")
    unexpected = build_fail - EXPECTED_BUILD_FAIL
    missing = EXPECTED_BUILD_FAIL - build_fail
    if unexpected:
        print(f"unexpected BUILD-FAIL: {sorted(unexpected)}", file=sys.stderr)
    if missing:
        print(f"pinned BUILD-FAIL now builds: {sorted(missing)}",
              file=sys.stderr)
    return 1 if counts.get("TIMEOUT", 0) or unexpected or missing else 0


if __name__ == "__main__":
    raise SystemExit(main())
