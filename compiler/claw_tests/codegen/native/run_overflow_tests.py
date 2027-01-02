#!/usr/bin/env python3
"""Execute the overflow contract end to end (PRD section 22 point 13).

Ordinary integer operators (+ - * / %), negation, compound
assignment, shift-left (`<<`/`<<=`: discarding a nonzero bit or
crossing the sign boundary), and out-of-range `as` casts
(including Char sources) are checked in every mode including
--release: out of range is a defect, never a wrap. An exact
boundary shift such as -1 << 31 == MIN stays valid. MIN / -1 is
overflow; MIN % -1 is 0 and
checked_rem(MIN, -1) is Some(0) (ratified, 2026-12-19).
checked_* returns Maybe, wrapping_* wraps, saturating_* clamps.
The safe conversion x.to[T]() returns Maybe[T] (None out of range).
Unit equality and String byte iteration (point 12) ride along in
the success program. Cases run on the no-flag default backend
(llvm-direct-lld), in debug and under --release.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[4]
FATAL = (
    "fatal: integer overflow; the result does not fit the integer type. "
    "Use checked_*, wrapping_* or saturating_* to choose another behaviour.\n"
)
COUNTS = {"success": 0, "traps": 0}


def fail(message, result=None):
    if result is not None:
        message += f"\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}"
    raise SystemExit("overflow tests: " + message)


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


def compiler(configured=None):
    configured = configured or os.environ.get("CLAW_EXE")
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


VALID = """fn show(value: Maybe[Int32]) {
    pick value {
        Some(item) { println(item) }
        None { println("none") }
    }
}

fn main() -> Int32 {
    val max32: Int32 = 2147483647
    val min32: Int32 = 0 - 2147483647 - 1
    println(max32 - 1 + 1)
    println(min32 % (0 - 1))
    println(-128_Int8)
    val small: Int8 = 100
    println(small + 27_Int8)
    val byte: UInt8 = 200
    println(byte - 200_UInt8)
    println(max32.wrapping_add(1))
    println(min32.wrapping_sub(1))
    println(min32.wrapping_div(0 - 1))
    println(max32.saturating_add(1))
    println(min32.saturating_sub(1))
    println(min32.saturating_div(0 - 1))
    println(min32.saturating_neg())
    val zero_u: UInt32 = 0
    println(zero_u.wrapping_sub(1))
    println(zero_u.saturating_sub(1))
    show(max32.checked_add(0))
    show(max32.checked_add(1))
    show(min32.checked_div(0 - 1))
    show(min32.checked_rem(0 - 1))
    show(max32.checked_div(0))
    show(min32.checked_neg())
    val fits: Int64 = 1000
    println(fits as Int32)
    val neg: Int32 = 0 - 5
    println(neg as Int64)
    var acc: Int32 = 40
    acc += 2
    println(acc)
    show(max32.checked_sub(0))
    show(min32.checked_sub(1))
    show(max32.checked_mul(2))
    show(max32.checked_rem(0))
    println(min32.wrapping_rem(0 - 1))
    println(min32.wrapping_neg())
    println(min32.saturating_rem(0 - 1))
    println(200_UInt8.saturating_add(100))
    println(max32.saturating_mul(2))
    println(min32.saturating_mul(2))
    val neg3: Int32 = 0 - 3
    println(neg3.saturating_mul(max32))
    println(200_UInt8.saturating_mul(2))
    val narrow: Int32 = 44
    println(narrow as UInt8)
    println(narrow as Int8)
    val wide: Int64 = 5000000000
    println(wide as UInt64)
    val scalar: Char = 'é'
    println(scalar as UInt32)
    if () == () { println("unit-eq") } else { println("unit-ne") }
    val text: String = "a\\u{1F600}b".to_string()
    scan byte over text.as_str() {
        println(byte)
    }
    println(text.len())
    val shift_u: UInt8 = 127
    println(shift_u << 1_UInt8)
    val shift_s: Int32 = 1
    println(shift_s << 30)
    val shift_neg: Int32 = 0 - 1
    println(shift_neg << 31)
    println(shift_neg << 0)
    val shift_max: Int32 = 1073741823
    println(shift_max << 1)
    var shift_c: UInt32 = 1073741824
    shift_c <<= 1
    println(shift_c)
    return 0
}
"""
VALID_STDOUT = (
    "2147483647\n0\n-128\n127\n0\n"
    "-2147483648\n2147483647\n-2147483648\n"
    "2147483647\n-2147483648\n2147483647\n2147483647\n"
    "4294967295\n0\n"
    "2147483647\nnone\nnone\n0\nnone\nnone\n"
    "1000\n-5\n42\n"
    "2147483647\nnone\nnone\nnone\n"
    "0\n-2147483648\n0\n255\n"
    "2147483647\n-2147483648\n-2147483648\n255\n"
    "44\n44\n5000000000\n233\nunit-eq\n"
    "97\n240\n159\n152\n128\n98\n6\n"
    "254\n1073741824\n-2147483648\n-1\n2147483646\n2147483648\n"
)


def trap_source(body):
    return (
        "fn main() -> Int32 {\n"
        + body
        + '    println("continued-after-invalid-operation")\n'
        + "    return 0\n}\n"
    )


TRAPS = {
    "add_max": trap_source(
        "    val a: Int32 = 2147483647\n    println(a + 1)\n"
    ),
    "sub_min": trap_source(
        "    val a: Int32 = 0 - 2147483647 - 1\n    println(a - 1)\n"
    ),
    "mul_overflow": trap_source(
        "    val a: Int32 = 100000\n    println(a * a)\n"
    ),
    "div_min_neg_one": trap_source(
        "    val a: Int32 = 0 - 2147483647 - 1\n    println(a / (0 - 1))\n"
    ),
    "neg_min": trap_source(
        "    val a: Int32 = 0 - 2147483647 - 1\n    println(-a)\n"
    ),
    "neg_unsigned": trap_source(
        "    val a: UInt32 = 5\n    println(-a)\n"
    ),
    "add_small_width": trap_source(
        "    val a: Int8 = 127\n    println(a + 1_Int8)\n"
    ),
    "add_unsigned": trap_source(
        "    val a: UInt8 = 255\n    println(a + 1_UInt8)\n"
    ),
    "sub_unsigned": trap_source(
        "    val a: UInt64 = 0\n    println(a - 1)\n"
    ),
    "mul_128": trap_source(
        "    val a: Int128 = 170141183460469231731687303715884105727\n"
        "    println(a + 1)\n"
    ),
    "cast_narrow": trap_source(
        "    val a: Int64 = 1000\n    println(a as Int8)\n"
    ),
    "cast_negative_unsigned": trap_source(
        "    val a: Int32 = 0 - 1\n    println(a as UInt64)\n"
    ),
    "cast_same_width_sign": trap_source(
        "    val a: UInt32 = 4294967295\n    println(a as Int32)\n"
    ),
    "cast_narrow_unsigned": trap_source(
        "    val a: Int32 = 300\n    println(a as UInt8)\n"
    ),
    "cast_char_narrow": trap_source(
        "    val a: Char = 'Ā'\n    println(a as UInt8)\n"
    ),
    "compound_add": trap_source(
        "    var a: Int32 = 2147483647\n    a += 1\n    println(a)\n"
    ),
    "shift_left_unsigned": trap_source(
        "    val a: UInt8 = 200\n    println(a << 1_UInt8)\n"
    ),
    "shift_left_signed_sign": trap_source(
        "    val a: Int32 = 1\n    println(a << 31)\n"
    ),
    "shift_left_signed_negative": trap_source(
        "    val a: Int32 = 0 - 3\n    println(a << 30)\n"
    ),
    "shift_left_signed_min": trap_source(
        "    val a: Int32 = 0 - 2147483647 - 1\n    println(a << 1)\n"
    ),
    "shift_left_small_width": trap_source(
        "    val a: Int8 = 64\n    println(a << 1)\n"
    ),
    "shift_left_128": trap_source(
        "    val a: Int128 = 1\n    println(a << 127)\n"
    ),
    "shift_left_compound": trap_source(
        "    var a: UInt32 = 2147483648\n    a <<= 1\n    println(a)\n"
    ),
    "array_compound_add": trap_source(
        "    var a: Array[UInt8, 1] = [255_UInt8]\n"
        "    a[0] += 1_UInt8\n    println(a[0])\n"
    ),
    "vec_compound_shift_left": trap_source(
        "    var v = vec[1073741824]\n    v[0] <<= 1\n"
        "    println(v[0])\n"
    ),
    # Static overflow analysis must never drop the guard on a
    # scan accumulation whose mathematical bound leaves the
    # type, however the bound is disguised: a literal increment
    # over a long literal range, a neighbouring multiply that
    # only overflows near the true bound, a second increment
    # store in the body, and a reassignment before the scan.
    "scan_accum_literal_overflow": trap_source(
        "    var total: Int32 = 0\n"
        "    scan _ over 0..100000 {\n"
        "        total = total + 100000\n"
        "    }\n"
        "    println(total)\n"
    ),
    "scan_accum_neighbour_mul_overflow": trap_source(
        "    var total: Int32 = 0\n"
        "    var seen: Int32 = 0\n"
        "    scan _ over 0..10000 {\n"
        "        total = total + 100000\n"
        "        seen = total * 3\n"
        "    }\n"
        "    println(seen)\n"
    ),
    "scan_accum_double_store_overflow": trap_source(
        "    var total: Int32 = 0\n"
        "    scan _ over 0..20000 {\n"
        "        total = total + 100000\n"
        "        total = total + 100000\n"
        "    }\n"
        "    println(total)\n"
    ),
    "scan_accum_reassign_before_overflow": trap_source(
        "    var total: Int32 = 0\n"
        "    total = 2000000000\n"
        "    scan _ over 0..10000 {\n"
        "        total = total + 100000\n"
        "    }\n"
        "    println(total)\n"
    ),
    "scan_accum_reentered_overflow": trap_source(
        "    var total: Int32 = 0\n"
        "    scan _ over 0..2 {\n"
        "        scan _ over 0..20000 {\n"
        "            total = total + 100000\n"
        "        }\n"
        "    }\n"
        "    println(total)\n"
    ),
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", default=None)
    parser.add_argument("--artifacts", default=None)
    args = parser.parse_args()
    claw = compiler(args.compiler)
    if args.artifacts:
        work = pathlib.Path(args.artifacts)
        work.mkdir(parents=True, exist_ok=True)
        run_cases(claw, work)
        return
    with tempfile.TemporaryDirectory(prefix="claw-overflow-") as tmp:
        run_cases(claw, pathlib.Path(tmp))


def run_cases(claw, work):
    expect_success(
        claw, work, "valid_default", VALID, [], VALID_STDOUT,
    )
    expect_success(
        claw, work, "valid_default_release", VALID,
        ["--release"], VALID_STDOUT,
    )
    to_source = (
        ROOT / "compiler/claw_tests" / "codegen" / "native" / "fixtures"
        / "revise_to_conversion.cat"
    ).read_text(encoding="utf-8")
    to_stdout = (
        "100\nnone\n-5\n127\nnone\nnone\n100\nnone\n100\n100\n"
        "none\n100\n-2147483648\nnone\n9223372036854775807\nnone\n"
        "170141183460469231731687303715884105727\nnone\n100\nnone\n42\n"
    )
    expect_success(claw, work, "to_conversion_default", to_source, [], to_stdout)
    expect_success(
        claw, work, "to_conversion_default_release", to_source,
        ["--release"], to_stdout,
    )
    # A scan accumulation whose bound provably fits still runs
    # to the exact mathematical result in both modes.
    accum_ok = (
        "fn main() -> Int32 {\n"
        "    var total: Int32 = 0\n"
        "    scan _ over 0..10000 {\n"
        "        total = total + 100000\n"
        "    }\n"
        "    println(total)\n"
        "    var ranged: Int64 = 0\n"
        "    scan i over 0..100000 {\n"
        "        ranged = ranged + i as Int64\n"
        "    }\n"
        "    println(ranged)\n"
        "    return 0\n"
        "}\n"
    )
    expect_success(claw, work, "scan_accum_fits", accum_ok, [],
                   "1000000000\n4999950000\n")
    expect_success(claw, work, "scan_accum_fits_release", accum_ok,
                   ["--release"], "1000000000\n4999950000\n")
    for stem, source in TRAPS.items():
        expect_trap(claw, work, f"{stem}_default", source, [])
        expect_trap(claw, work, f"{stem}_default_release", source,
                    ["--release"])
    print(
        f"[overflow/pass] {COUNTS['success']} success runs, "
        f"{COUNTS['traps']} defect traps"
    )

if __name__ == "__main__":
    main()
