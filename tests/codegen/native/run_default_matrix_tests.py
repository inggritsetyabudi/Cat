#!/usr/bin/env python3
"""v0.1-v0.3 acceptance-matrix evidence on the product default backend.

Every case is built with `claw build` and NO --native-backend flag, so the
evidence is the real default (llvm-direct-lld: direct admission, IR
runtime, in-process LLD), not the explicit llvm-direct/llvm-object paths
and not the legacy clang path that most matrix fixtures were first proven
on. PATH during those builds contains only spy wrappers for external
compiler/linker tools; any spy invocation fails the gate.

Rows name the PRD-CHANGES sections of
docs/compiler/v0.1-v0.3-acceptance-matrix.md. Expected stdout is imported
from run_llvm_direct_tests.ADMITTED (single source; those expectations
were pinned against the llvm-object reference and the native runner), so
this gate cannot drift into agreeing with itself. Rows without a default
executable case (for example section 36 compound assignment, whose
fixture has no `main`) are not listed here and stay honest gaps in
STATUS/changelog, not silent passes.

Sanitizer subset: the default build's verified program IR (.ll beside the
executable) plus the IR runtime text emitted by the native-object API
test are relinked with clang ASan/UBSan/LSan, so both Cat program code
and the IR runtime are instrumented. This is a target sanitizer for the
default path; the LLD link step itself and the prebuilt LLVM archives
are not instrumented (the product-sanitizer CI job covers Cat's own
compiler code separately).
"""
from __future__ import annotations

import argparse
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
FIXTURES = HERE / "fixtures"
INTEGRATION = ROOT / "tests" / "integration" / "fixtures"
FRONTEND = ROOT / "tests" / "semantic" / "fixtures"

_spec = importlib.util.spec_from_file_location(
    "run_llvm_direct_tests", HERE / "run_llvm_direct_tests.py")
_direct = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_direct)
ADMITTED = _direct.ADMITTED
DEFECTS = _direct.DEFECTS

# Cases whose pinned stdout lives in run_native_tests.sh /
# run_composition_tests.py rather than ADMITTED.
EXTRA = {
    "maybe": (FRONTEND / "revise_maybe.cat", "42\n0\nC@\nworld\n"),
    "operator-groups-ab": (
        FIXTURES / "revise_operator_groups_ab.cat",
        "-2\n-2\n5\n4\n14\ntrue\n5\ntrue\n99\n99\ntrue\nfalse\ntrue\nfalse\ntrue\n"),
    "composition-workspace": (INTEGRATION / "composition_workspace", "9\n5\n"),
}
CASES = {**ADMITTED, **EXTRA}

# Matrix row -> representative cases. A case may serve two rows; it is
# built and run once.
ROWS = [
    ("G5 Maybe", ["maybe", "anchor-choice"]),
    ("G6 entry", ["single-file"]),
    ("S4 fixed-array/tuple", ["fixed-array", "fixed-array-uint8", "tuples"]),
    ("S5 try", ["try-contract", "try-owned-result"]),
    ("S6 module/workspace", ["composition-workspace"]),
    ("S7/S34 if-pick values", ["if-pick-values", "inline-value-composition"]),
    ("S8 shape/choice/Anchor", ["anchor", "anchor-choice"]),
    ("S11 scope/view/Arena-heap(experimental)",
     ["scope-refs", "view-shape", "arena-heap"]),
    ("S15 operator A-B", ["operator-groups-ab"]),
    ("S25 tuple destructuring/pick",
     ["tuple-destructuring", "tuple-nested-destructuring", "tuple-pick",
      "tuple-owned-destructuring"]),
    ("S26 range", ["int32-range", "uint8-range", "char-range", "wide-ranges"]),
    ("S27 scan", ["int32-range-scan", "scan-reentry"]),
    ("S28 try chaining", ["try-contract"]),
    ("S31 Str range views", ["str-range-views", "builtin-string-span"]),
    ("S33 implicit return", ["implicit-return"]),
    # Identifier/field compound only: index compound eval-once has no
    # main-executable fixture yet (Array compound is rejected in sema,
    # Span compound lives in an uncalled share fn), so that slice stays
    # an honest gap instead of being claimed by this row.
    ("S36 compound identifier/field", ["operator-groups-ab"]),
]
# Bounds defects must trap on the default too, not only agree with the
# llvm-object reference in the direct suite.
DEFECT_CASES = ["fixed-array-oob", "str-range-oob"]
# Ownership-heavy subset relinked under target ASan/UBSan/LSan.
SANITIZER_CASES = ["try-owned-result", "string-owner", "arena-heap",
                   "tuple-owned-destructuring", "composition-owned-result-loops"]
SPY_TOOLS = ("clang", "clang++", "gcc", "g++", "cc", "c++", "ld", "ld.lld",
             "lld", "as", "ar", "ranlib", "objcopy")
SAN_FLAGS = ["-fsanitize=address,undefined,leak", "-fno-omit-frame-pointer", "-g"]
SAN_ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:halt_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")


class Failure(Exception):
    pass


def run(argv, *, env=None, timeout=120):
    return subprocess.run([str(a) for a in argv], env=env, text=True,
                          capture_output=True, timeout=timeout)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", required=True, type=Path)
    parser.add_argument("--artifacts", required=True, type=Path)
    parser.add_argument("--sanitizer-clang", type=Path,
                        help="clang from the LLVM SDK, probed first for "
                             "the target sanitizer relink")
    parser.add_argument("--runtime-ir", type=Path,
                        help="runtime IR text from the native-object API test; "
                             "required for the sanitizer subset on Linux")
    args = parser.parse_args()
    claw = args.compiler.resolve()
    artifacts = args.artifacts.resolve()
    artifacts.mkdir(parents=True, exist_ok=True)

    spy_dir = artifacts / "spy-bin"
    spy_dir.mkdir(exist_ok=True)
    spy_log = artifacts / "spy-invocations.log"
    spy_log.write_text("")
    for tool in SPY_TOOLS:
        spy = spy_dir / tool
        spy.write_text("#!/bin/sh\n"
                       f"echo \"{tool} $*\" >> \"{spy_log}\"\n"
                       "echo 'spy: external tool invocation is forbidden' >&2\n"
                       "exit 99\n")
        spy.chmod(0o755)
    spy_env = dict(os.environ, PATH=str(spy_dir))

    def check_spy(where: str) -> None:
        invoked = spy_log.read_text()
        if invoked:
            raise Failure(f"external tool invoked during {where}:\n{invoked}")

    wanted = []
    for _row, keys in ROWS:
        for key in keys:
            if key not in CASES:
                raise Failure(f"matrix case {key!r} missing from ADMITTED/EXTRA")
            if key not in wanted:
                wanted.append(key)
    for key in SANITIZER_CASES:
        if key not in wanted:
            wanted.append(key)

    built = {}
    try:
        for key in wanted:
            source, expected = CASES[key]
            output = artifacts / f"default-matrix-{key}.exe"
            for stale in (output, output.with_suffix(".ll"),
                          Path(str(output) + ".cat.o")):
                stale.unlink(missing_ok=True)
            # No --native-backend flag: this is the product default.
            result = run([claw, "build", source, output], env=spy_env)
            check_spy(f"default/{key} build")
            if result.returncode != 0:
                raise Failure(f"default/{key} build failed:\n"
                              f"{result.stdout}{result.stderr}")
            if not Path(str(output) + ".cat.o").is_file():
                raise Failure(f"default/{key} omitted the direct object artifact")
            if not output.with_suffix(".ll").is_file():
                raise Failure(f"default/{key} omitted the verified program IR")
            proc = run([output], env=spy_env, timeout=30)
            if proc.returncode != 0 or proc.stdout != expected or proc.stderr:
                raise Failure(f"default/{key} run mismatch: rc={proc.returncode} "
                              f"stdout={proc.stdout!r} expected={expected!r} "
                              f"stderr={proc.stderr!r}")
            built[key] = output
            print(f"[default-matrix/pass] {key}: exact stdout", flush=True)

        for key in DEFECT_CASES:
            output = artifacts / f"default-matrix-defect-{key}.exe"
            output.unlink(missing_ok=True)
            result = run([claw, "build", DEFECTS[key], output], env=spy_env)
            check_spy(f"default-defect/{key} build")
            if result.returncode != 0:
                raise Failure(f"default-defect/{key} build failed:\n"
                              f"{result.stdout}{result.stderr}")
            proc = run([output], env=spy_env, timeout=30)
            if proc.returncode == 0 or proc.stdout:
                raise Failure(f"default-defect/{key} must trap with empty stdout: "
                              f"rc={proc.returncode} stdout={proc.stdout!r}")
            print(f"[default-matrix/defect-pass] {key}: rc={proc.returncode}",
                  flush=True)

        sanitized = 0
        if sys.platform.startswith("linux"):
            # Probe clang candidates: the first on PATH may lack a
            # working sanitizer runtime while a versioned clang works.
            candidates = []
            override = os.environ.get("CLAW_SANITIZER_CLANG")
            names = [override] if override else \
                ["clang"] + [f"clang-{n}" for n in range(23, 13, -1)]
            if args.sanitizer_clang is not None:
                names.insert(0, str(args.sanitizer_clang))
            for name in names:
                found = shutil.which(name) if name else None
                if found and found not in candidates:
                    candidates.append(found)
            if not candidates:
                raise Failure("clang is required for the default target sanitizer")
            clang = None
            if args.runtime_ir is None or not args.runtime_ir.is_file():
                raise Failure("runtime IR text missing: pass --runtime-ir from "
                              "the native-object API test artifacts")
            probe = artifacts / "sanitizer_probe.exe"
            proc = None
            for candidate in candidates:
                probe.unlink(missing_ok=True)
                # Probe with current-dialect IR (nuw GEP): an older
                # clang links the C probe but cannot parse the
                # program/runtime IR this gate relinks.
                proc = subprocess.run(
                    [candidate, *SAN_FLAGS, "-x", "ir", "-", "-o", str(probe)],
                    input=("define i32 @main() {\n"
                           "  %p = alloca i32\n"
                           "  %q = getelementptr inbounds nuw i32, ptr %p, i32 0\n"
                           "  store i32 0, ptr %q\n"
                           "  ret i32 0\n}\n"),
                    text=True, capture_output=True, timeout=60)
                if proc.returncode == 0:
                    run_proc = subprocess.run(
                        [str(probe)], env=SAN_ENV, text=True,
                        capture_output=True, timeout=60)
                    if run_proc.returncode == 0 and not run_proc.stderr:
                        clang = candidate
                        break
                    proc = run_proc
            if clang is None:
                raise Failure(f"Linux ASan/UBSan/LSan target runtime is "
                              f"mandatory:\n{proc.stderr if proc else ''}")
            for key in SANITIZER_CASES:
                _source, expected = CASES[key]
                program_ir = built[key].with_suffix(".ll")
                variant = artifacts / f"default-matrix-{key}.san.exe"
                variant.unlink(missing_ok=True)
                proc = run([clang, "-Wno-override-module", "-O1", *SAN_FLAGS,
                            program_ir, args.runtime_ir.resolve(), "-o", variant])
                if proc.returncode != 0 or not variant.is_file():
                    raise Failure(f"sanitizer relink failed for {key}:\n"
                                  f"{proc.stdout}{proc.stderr}")
                proc = run([variant], env=SAN_ENV, timeout=60)
                if proc.returncode != 0 or proc.stdout != expected or proc.stderr:
                    raise Failure(f"sanitizer/{key} mismatch: rc={proc.returncode} "
                                  f"stdout={proc.stdout!r} expected={expected!r} "
                                  f"stderr={proc.stderr!r}")
                sanitized += 1
                print(f"[default-matrix/sanitizer-pass] {key}: exact stdout, "
                      f"stderr empty", flush=True)
        else:
            print(f"[default-matrix/sanitizer/skip] Linux-only gate on "
                  f"{sys.platform}", flush=True)
    except Failure as exc:
        print(f"[default-matrix/fail] {exc}", file=sys.stderr)
        return 1
    print(f"[default-matrix/pass] {len(ROWS)} matrix rows, {len(wanted)} "
          f"no-flag exact runs, {len(DEFECT_CASES)} defect traps, "
          f"{sanitized} target-sanitizer runs, spy log empty")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
