#!/usr/bin/env python3
"""Execute the overshift defect contract end to end.

A shift count that is negative or at least the integer width is a
runtime defect in every mode (Setya, 2026-12-19): the process stops
with the fatal diagnostic instead of reaching an LLVM shift. Valid
shifts, arithmetic `>>` on signed types, and logical `>>` on
unsigned types run normally. Cases run on the explicit legacy
backend and, when the compiler has the product default, on the
no-flag default too.
"""
from __future__ import annotations

import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[3]
FATAL = (
    "fatal: shift count is negative or at least the integer width; "
    "the shift count must be smaller than the width.\n"
)
COUNTS = {"success": 0, "traps": 0}


def fail(message, result=None):
    if result is not None:
        message += f"\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}"
    raise SystemExit("shift defect tests: " + message)


def run(command):
    try:
        return subprocess.run(
            [str(x) for x in command],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=120,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        fail(f"cannot execute {command}: {error}")


def compiler():
    configured = os.environ.get("CLAW_EXE")
    candidates = [pathlib.Path(configured)] if configured else [
        ROOT / "build" / "claw",
        ROOT / "build-ucrt64-clang" / "claw.exe",
        ROOT / "build-ucrt64-clang" / "claw-codex.exe",
    ]
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    fail("set CLAW_EXE to a built compiler")


def build_and_run(claw, work, stem, source, backend_args):
    source_path = work / f"{stem}.cat"
    source_path.write_text(source, encoding="utf-8")
    output = work / f"{stem}.exe"
    result = run([claw, "build", *backend_args, source_path, output])
    if result.returncode:
        return None, result
    return run([output]), result


def expect_success(claw, work, stem, source, backend_args, expected):
    result, build = build_and_run(claw, work, stem, source, backend_args)
    if result is None:
        fail(f"{stem} build rejected", build)
    if result.returncode or result.stderr or result.stdout.replace("\r\n", "\n") != expected:
        fail(f"{stem} unexpected run", result)
    COUNTS["success"] += 1


def expect_trap(claw, work, stem, source, backend_args):
    result, build = build_and_run(claw, work, stem, source, backend_args)
    if result is None:
        fail(f"{stem} build rejected", build)
    if result.returncode == 0 or result.stderr.replace("\r\n", "\n") != FATAL:
        fail(f"{stem}: expected nonzero termination and exact fatal diagnostic", result)
    if "continued-after-invalid-operation" in result.stdout:
        fail(f"{stem}: continued after defect", result)
    COUNTS["traps"] += 1


VALID = """fn main() -> Int32 {
    val a: Int32 = 1
    println(a << 30)
    val negative: Int32 = -16
    println(negative >> 2)
    val unsigned: UInt32 = 2147483648
    println(unsigned >> 4)
    val small: Int8 = 1
    println(small << 6)
    var flags: Int32 = 1
    flags <<= 3
    println(flags)
    return 0
}
"""
VALID_STDOUT = "1073741824\n-4\n134217728\n64\n8\n"


def trap_source(body):
    return (
        "fn main() -> Int32 {\n"
        + body
        + '    println("continued-after-invalid-operation")\n'
        + "    return 0\n}\n"
    )


TRAPS = {
    "overshift_equal_width": trap_source(
        "    val a: Int32 = 1\n    val n: Int32 = 32\n    println(a << n)\n"
    ),
    "overshift_beyond_width": trap_source(
        "    val a: Int32 = 1\n    println(a >> 33)\n"
    ),
    "overshift_negative": trap_source(
        "    val a: Int32 = 1\n    val n: Int32 = 0 - 1\n    println(a << n)\n"
    ),
    "overshift_small_width": trap_source(
        "    val a: Int8 = 1\n    println(a << 8)\n"
    ),
    "overshift_unsigned": trap_source(
        "    val a: UInt64 = 1\n    val n: UInt64 = 64\n    println(a << n)\n"
    ),
    "overshift_compound": trap_source(
        "    var a: Int32 = 1\n    a <<= 32\n    println(a)\n"
    ),
}


def main():
    claw = compiler()
    with tempfile.TemporaryDirectory(prefix="claw-shift-defect-") as tmp:
        work = pathlib.Path(tmp)
        # The explicit legacy backend is always available.
        expect_success(
            claw, work, "valid_legacy", VALID,
            ["--native-backend=clang"], VALID_STDOUT,
        )
        for stem, source in TRAPS.items():
            expect_trap(claw, work, f"{stem}_legacy", source,
                        ["--native-backend=clang"])
        # The no-flag default exists only on the product build; the
        # no-LLVM variant rejects it by name, which is not a failure
        # of this contract.
        probe_source = work / "probe.cat"
        probe_source.write_text(VALID, encoding="utf-8")
        probe = run([claw, "build", probe_source, work / "probe.exe"])
        if probe.returncode == 0:
            expect_success(claw, work, "valid_default", VALID, [], VALID_STDOUT)
            for stem, source in TRAPS.items():
                expect_trap(claw, work, f"{stem}_default", source, [])
        elif "without LLVM" not in probe.stderr and "no-LLVM" not in probe.stderr:
            fail("default build probe failed unexpectedly", probe)
    print(
        f"[shift-defect/pass] {COUNTS['success']} success runs, "
        f"{COUNTS['traps']} defect traps"
    )


if __name__ == "__main__":
    main()
