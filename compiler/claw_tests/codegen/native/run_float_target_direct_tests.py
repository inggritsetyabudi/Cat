#!/usr/bin/env python3
"""Check target-directed float literals through semantics, LLVM and native execution."""
from __future__ import annotations

import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[4]
TESTS = ROOT / "compiler/claw_tests"
FIXTURE = TESTS / "codegen" / "native" / "fixtures" / "revise_float_target_direct.cat"
ARTIFACTS = TESTS / "codegen" / "native" / "artifacts"
SUCCESS = "float-target-direct-ok\n"


def compiler() -> str:
    explicit = os.environ.get("CLAW_EXE")
    candidates = [explicit] if explicit else [
        str(ROOT / "build" / "claw"),
        str(ROOT / "build-ucrt64-clang" / "claw.exe"),
    ]
    for candidate in candidates:
        if candidate and Path(candidate).is_file() and os.access(candidate, os.X_OK):
            return candidate
    raise AssertionError("missing compiler executable; set CLAW_EXE")


def run(cmd: list[str], **kwargs: object) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **kwargs)


def run_ir(cmd: list[str]) -> subprocess.CompletedProcess[str]:
    # IR goes to stdout, warnings to stderr: keep them separate so
    # a warning can never land inside the captured .ll.
    return subprocess.run(cmd, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE)


def require_success(result: subprocess.CompletedProcess[str], description: str) -> None:
    if result.returncode:
        raise AssertionError(f"{description} failed ({result.returncode}):\n{result.stdout}")


def constant_bits(token: str, width: int) -> int:
    """Exact bits of an LLVM IR float/double constant token.

    The `claw llvm` IR uses the LLVM printer spelling: decimal
    scientific for exactly-representable values, f0x<hex> otherwise.
    """
    if token.lower().startswith("f0x"):
        return int(token[3:], 16)
    value = float(token)
    if width == 32:
        return struct.unpack(">I", struct.pack(">f", value))[0]
    return struct.unpack(">Q", struct.pack(">d", value))[0]


def stored_bits(ir: str, kind: str, binding: str, width: int) -> int:
    match = re.search(
        rf"store {kind} (\S+), ptr %{binding}\.addr\b", ir)
    assert match, f"no store for {binding} in default IR"
    return constant_bits(match.group(1), width)


def main() -> None:
    claw = compiler()
    ARTIFACTS.mkdir(parents=True, exist_ok=True)
    output = ARTIFACTS / "revise_float_target_direct.exe"
    ll = output.with_suffix(".ll")
    for path in (output, ll):
        path.unlink(missing_ok=True)
    require_success(run([claw, "check", str(FIXTURE)]), "positive semantic check")
    require_success(run([claw, "build", str(FIXTURE), str(output)]), "positive native build")
    assert output.is_file() and not ll.exists(), "native build must write no sibling .ll"
    inspected = run_ir([claw, "llvm", str(FIXTURE)])
    require_success(inspected, "claw llvm inspection")
    ll.write_text(inspected.stdout)
    native = run([str(output)])
    require_success(native, "positive native execution")
    assert native.stdout.replace("\r", "") == SUCCESS, repr(native.stdout)
    ir = ll.read_text()
    expected32 = {
        "one32": 0x3F800000, "tie32": 0x3F800000,
        "above_tie32": 0x3F800001, "max32": 0x7F7FFFFF,
        "max32_boundary_below": 0x7F7FFFFF,
        "min_normal32": 0x00800000, "subnormal32": 0x00000001,
    }
    for binding, bits in expected32.items():
        actual = stored_bits(ir, "float", binding, 32)
        assert actual == bits, f"wrong Float32 bits for {binding}: {actual:#010x} != {bits:#010x}"
    for binding, bits in {"max64": 0x7FEFFFFFFFFFFFFF, "min_normal64": 0x0010000000000000,
                          "subnormal64": 0x0000000000000001, "rounded64": 0x3FF0000000000001}.items():
        actual = stored_bits(ir, "double", binding, 64)
        assert actual == bits, f"wrong Float64 bits for {binding}: {actual:#018x} != {bits:#018x}"
    # Unary minus must retain fneg on positive zero, not lose the sign while parsing.
    assert re.search(r"fneg float 0\.0+e\+00", ir), "missing Float32 signed zero"
    assert re.search(r"fneg double 0\.0+e\+00", ir), "missing Float64 signed zero"
    assert "fcmp" in ir
    print("[float/pass] check, native, target bits, direct rounding and signed-zero IR")

    paths_fixture = FIXTURE.with_name("revise_float_literal_paths.cat")
    paths_output = ARTIFACTS / "revise_float_literal_paths.exe"
    paths_ll = paths_output.with_suffix(".ll")
    for path in (paths_output, paths_ll):
        path.unlink(missing_ok=True)
    require_success(run([claw, "check", str(paths_fixture)]), "literal paths semantic check")
    require_success(run([claw, "build", str(paths_fixture), str(paths_output)]), "literal paths build")
    assert not paths_ll.exists(), "native build must write no sibling .ll"
    paths_inspected = run_ir([claw, "llvm", str(paths_fixture)])
    require_success(paths_inspected, "claw llvm literal paths inspection")
    paths_ll.write_text(paths_inspected.stdout)
    paths_native = run([str(paths_output)])
    require_success(paths_native, "static/tuple/carrier/assignment native execution")
    assert paths_native.stdout == "", paths_native.stdout
    paths_ir = paths_ll.read_text()
    static32 = re.search(r"::ratio\" = internal constant float (\S+)", paths_ir)
    assert static32 and constant_bits(static32.group(1), 32) == 0x3FA00000, "incorrect static Float32"
    static64 = re.search(r"::tiny\" = internal constant double (\S+)", paths_ir)
    assert static64 and constant_bits(static64.group(1), 64) == 0x0000000000000001, "incorrect static subnormal"
    print("[float/pass] static, tuple, unary, carrier, assignment, contextual if/pick")

    # Each case is a separate compilation: an earlier diagnostic cannot mask a bug.
    cases: dict[str, tuple[str, str]] = {}
    for width in (32, 64):
        for label, value in (("overflow", "1e9999"), ("underflow", "1e-9999")):
            cases[f"typed_{width}_{label}"] = (f"val value: Float{width} = {value}", f"does not fit target type Float{width}")
            cases[f"static_{width}_{label}"] = (f"static value: Float{width} = {value}", f"does not fit target type Float{width}")
            cases[f"suffix_{width}_{label}"] = (f"val value = {value}_Float{width}", f"does not fit target type Float{width}")
    for label, magnitude in (("overflow", "1e9999"), ("underflow", "1e-9999")):
        for sign in ("", "-"):
            value = sign + magnitude
            for context, body in {
                "inferred": f"val value = {value}",
                "discarded": value,
                "tuple": f"val values = ({value}, 1)",
                "if": f"val value = if true {{ {value} }} else {{ 1.0 }}",
                "pick": f"val route: Maybe[Bool] = Some(true)\nval value = pick route {{ Some(flag) {{ {value} }} None {{ 1.0 }} }}",
                "anchor": f"val value = Anchor.new({value})",
                "maybe": f"val value: Maybe[Float64] = Some({value})",
            }.items():
                cases[f"{context}_{'negative_' if sign else ''}{label}"] = (body, "does not fit target type Float64")
    cases.update({
        "overflow_boundary32": ("val value = 340282356779733661637539395458142568448.0_Float32", "does not fit target type Float32"),
        "separator": ("val value = 1.2__3_Float64", "Malformed float literal"),
        "suffix_mismatch": ("val value: Float64 = 1.0_Float32", "Initializer type mismatch"),
        "unsupported128": ("val value = 1.0_Float128", "suffix must be Float32 or Float64"),
        "float32_integer_precision": ("val value: Float32 = 16777217", "does not fit exactly"),
        # No new cross-branch inference or implicit Float32->Float64 conversion is introduced.
        "mixed_width": ("val value: Float64 = 1.0_Float32 + 1.0", "Incompatible arithmetic operands"),
        "mixed_branch": ("val value = if true { 1.0_Float32 } else { 2.0 }", "Incompatible branch types"),
    })
    with tempfile.TemporaryDirectory(prefix="claw-float-negative-") as temp:
        for name, (body, diagnostic) in cases.items():
            # Literal range/form failures are CAT0107; the cases whose
            # literal is fine but whose type disagrees are CAT0101.
            expected_code = ("CAT0101" if name in
                             ("suffix_mismatch", "mixed_width", "mixed_branch")
                             else "CAT0107")
            source = Path(temp) / (name + ".cat")
            target = source.with_suffix(".exe")
            source.write_text((body + "\nfn main() -> Int32 { return 0 }\n") if body.startswith("static ") else
                              ("fn main() -> Int32 {\n" + body + "\nreturn 0\n}\n"))
            for command in ("check", "build"):
                result = run([claw, command, str(source)] + ([str(target)] if command == "build" else []))
                assert result.returncode != 0, f"{name} unexpectedly passed {command}"
                headers = re.findall(r"^error(?:\[[^\]]+\])?: .*\S.*$",
                                     result.stdout, re.MULTILINE)
                if command == "build":
                    source_headers = [header for header in headers
                                      if header.startswith(f"error[{expected_code}]: ")]
                    assert (len(source_headers) == 1 and diagnostic in source_headers[0]
                            and headers.count(f"error: build failed for `{name}`") == 1
                            and len(headers) == 2), f"{name}/{command}:\n{result.stdout}"
                else:
                    assert (len(headers) == 1 and headers[0].startswith(f"error[{expected_code}]: ")
                            and diagnostic in headers[0]), f"{name}/{command}:\n{result.stdout}"
                assert not target.exists() and not target.with_suffix(".ll").exists(), name
    print(f"[float/pass] {len(cases)} independent rejection cases through check and build")

    # Sanitizer relink: combined whole-program module (merged
    # program+runtime, sanitize_address-marked by the claw-runtime-ir
    # helper beside claw) relinked at -O0; a bare -fsanitize over the
    # separate program/runtime IR would instrument nothing. Clang
    # probed for LLVM 23 IR + ASan/UBSan/LSan. Mandatory on Linux.
    sys.path.insert(0, str(TESTS))
    from claw_runtime_ir import (RelinkFailure, sanitizer_clang,
                                 whole_program_sanitizer_ir)
    try:
        clang = sanitizer_clang()
    except RelinkFailure as exc:
        raise AssertionError(str(exc)) from exc
    flags = ["-fsanitize=address,undefined,leak", "-fno-omit-frame-pointer"]
    if clang is None:
        if sys.platform.startswith("linux"):
            raise AssertionError(
                "Linux ASan/UBSan/LSan target runtime is mandatory: "
                "set CLAW_SANITIZER_CLANG to the LLVM SDK clang")
        print("[float/sanitizer/skip] toolchain cannot link ASan/UBSan/LSan probe")
    else:
        with tempfile.TemporaryDirectory(prefix="claw-float-sanitizer-") as temp:
            tempdir = Path(temp)
            for index, (input_ll, expected) in enumerate(((ll, SUCCESS), (paths_ll, ""))):
                sanitized = tempdir / f"float-sanitized-{index}.exe"
                try:
                    combined = whole_program_sanitizer_ir(
                        Path(claw), input_ll,
                        tempdir / f"float-combined-{index}.ll")
                except RelinkFailure as exc:
                    raise AssertionError(str(exc)) from exc
                require_success(run([clang, "-Wno-override-module", *flags, "-O0", "-g", str(combined), "-o", str(sanitized)]), "sanitizer link")
                checked = run([str(sanitized)], env={**os.environ, "ASAN_OPTIONS": "detect_leaks=1:halt_on_error=1",
                                                    "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1"})
                require_success(checked, "sanitized native execution")
                assert checked.stdout.replace("\r", "") == expected, checked.stdout
        print("[float/sanitizer/pass] combined whole-program module under ASan/LSan (-fsanitize=undefined creates no IR checks)")

if __name__ == "__main__":
    try:
        main()
    except AssertionError as error:
        print(error, file=sys.stderr)
        sys.exit(1)
