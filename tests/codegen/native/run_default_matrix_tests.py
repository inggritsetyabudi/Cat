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
executable case are mapped in the matrix document's
default-evidence table and stay honest gaps in STATUS/changelog, not
silent passes. Staged/boundary forms that must be rejected are
executed as pinned rejections below, not omitted.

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
# Staged/boundary rejections pinned by the direct suite must also hold
# on the no-flag default, with prior artifacts byte-identical
# (sentinels): a silent fallback would rewrite them.
REJECTED = {**_direct.REJECTED, **_direct.REJECTED_PARSE}

# Cases whose pinned stdout lives in run_native_tests.sh /
# run_composition_tests.py rather than ADMITTED.
EXTRA = {
    "maybe": (FRONTEND / "revise_maybe.cat", "42\n0\nC@\nworld\n"),
    "operator-groups-ab": (
        FIXTURES / "revise_operator_groups_ab.cat",
        "-2\n-2\n5\n4\n14\ntrue\n5\ntrue\n99\n99\ntrue\nfalse\ntrue\nfalse\ntrue\n"),
    "composition-workspace": (INTEGRATION / "composition_workspace", "9\n5\n"),
    # Expectations pinned by run_composition_tests.py CASES.
    "composition-implicit-result": (
        INTEGRATION / "composition_implicit_result.cat",
        "42\nmissing\n5\nnone\n9\n"),
    "duplicate-module-names": (
        INTEGRATION / "duplicate_module_names" / "main.cat", "42\n120\n"),
    "duplicate-module-identity": (
        INTEGRATION / "duplicate_module_identity" / "main.cat",
        "42\n120\n3\n12\n-1\n"),
    # Expectations pinned by run_native_tests.sh (legacy path); the
    # direct sweep admits both fixtures, this gate executes them on
    # the default. Contract is the K v0.5 slice, cast/Char.from the
    # section 18/3 slice: default evidence, no label change.
    "contract": (FIXTURES / "revise_contract.cat", "30\n40\n"),
    "nan-cast-char-from": (
        FIXTURES / "revise_float_nan_cast_char_from.cat",
        "false\ntrue\nfalse\ntrue\n255\n127\n0\n-128\n0\n"
        "9223372036854775807\n0\n4294967295\n"
        "1000000000000000019884624838656\n"
        "1000000000000000019884624838656\n65535\n97\nnone\nnone\n"
        "1114111\nnone\n98\n"),
}
# Arena final positives: expectations pinned by
# tests/semantic/fixtures/arena_final/README.md (backend output table);
# this gate executes them on the no-flag default, not only `claw check`.
ARENA_FINAL = FRONTEND / "arena_final"
GENERIC_CONTRACTS = FRONTEND / "generic_contracts"
EXTRA.update({
    "arena-final-basic": (ARENA_FINAL / "revise_arena_final_basic.cat",
                          "2\n100\n200\ndifferent\n"),
    "arena-final-graph": (ARENA_FINAL / "revise_arena_final_graph.cat",
                          "1\n2\n"),
    "arena-final-try-alloc": (ARENA_FINAL / "revise_arena_final_try_alloc.cat",
                              "42\n1\n"),
    "arena-final-reset-stale": (
        ARENA_FINAL / "revise_arena_final_reset_stale.cat",
        "0\n2\ndifferent\n"),
    "arena-final-wrong-arena": (
        ARENA_FINAL / "revise_arena_final_wrong_arena.cat",
        "7\n9\ndifferent\n"),
    "arena-final-owned-payload": (
        ARENA_FINAL / "revise_arena_final_owned_payload.cat", "3\n0\n4\n"),
    "arena-final-try-get": (ARENA_FINAL / "revise_arena_final_try_get.cat",
                            "10\n11\nstale\n0\n"),
    "arena-final-try-get-foreign": (
        ARENA_FINAL / "revise_arena_final_try_get_foreign.cat",
        "foreign\n9\n"),
})
CASES = {**ADMITTED, **EXTRA}

# Staged rejections pinned by this gate itself (contract clear in
# SPEC/PRD, no direct-suite entry): Float128 lowering is v0.4 staged,
# closure/f-string lowering is staged (frontend-tracked only),
# Arena.pool(...) is not a constructor (Pool[T, N] is its own type,
# frontend-tracked only).
# Needles are substrings of the real diagnostics; sentinels must stay
# byte-identical, so a silent fallback or partial artifact fails.
EXTRA_REJECTED = {
    "float128-lowering": (FIXTURES / "revise_float128_rejected.cat",
                          "Float128 is planned for v0.4"),
    "fstring-interpolation": (FIXTURES / "revise_fstring_rejected.cat",
                              "f-string lowering is staged"),
    "closure-lowering-staged": (
        FRONTEND / "closure_fstring" / "revise_closure_basic.cat",
        "closure lowering is staged"),
    "arena-pool-not-constructor": (
        ARENA_FINAL / "revise_bad_arena_final_pool.cat",
        "is not a constructor"),
    "pool-lowering-staged": (
        ARENA_FINAL / "revise_pool_basic.cat",
        "Pool[T, N] inline storage lowering is staged"),
    # PRD section 22 points 1-3: generic functions/implements and
    # builtin/derived Show/Default are frontend-complete; native
    # monomorphization and derived lowering are staged and must be
    # rejected by name, never silently shared or dispatched.
    "generic-monomorphization-staged": (
        GENERIC_CONTRACTS / "admission_generic_call.cat",
        "generic monomorphization lowering is staged"),
    "derive-show-default-staged": (
        GENERIC_CONTRACTS / "admission_derive_show.cat",
        "builtin and derived Show/Default lowering is staged"),
    "builtin-default-staged": (
        GENERIC_CONTRACTS / "admission_builtin_default.cat",
        "builtin and derived Show/Default lowering is staged"),
    "span-range-lowering-staged": (
        FIXTURES / "revise_span_range_rejected.cat",
        "bounded span(a, b)/try_span(a, b) and replace lowering is staged"),
    "array-drop-element-lowering-staged": (
        FIXTURES / "revise_array_drop_element_rejected.cat",
        "general Array[T, N] element drop glue is staged"),
}
REJECTED = {**REJECTED, **EXTRA_REJECTED}

# Matrix row -> representative cases. A case may serve two rows; it is
# built and run once.
ROWS = [
    # G3: Type.new(...) from main, Type { ... } inside implements.
    ("G3 constructor", ["contract", "anchor"]),
    ("G5 Maybe", ["maybe", "anchor-choice"]),
    ("G6 entry", ["single-file"]),
    ("G8 module rules", ["composition-workspace", "duplicate-module-names",
                         "duplicate-module-identity"]),
    # Section 3: Char scalar slice only; Float128 stays staged.
    ("S3 Char slice", ["char-range", "nan-cast-char-from"]),
    # Vec growth (ratified 2026-12-19) rides the S4 plain slice:
    # push/try_push/pop over plain scalar and Id[T] elements.
    ("S4 fixed-array/tuple/Vec plain slice",
     ["fixed-array", "fixed-array-uint8", "tuples",
      "fixed-array-index-assignment", "vec-literal",
      "vec-span-param", "span-float64-vec-len-param",
      "vec-span-return", "vec-push-pop"]),
    ("S5 try", ["try-contract", "try-owned-result", "try-result-shadowing"]),
    ("S6 module/workspace", ["composition-workspace", "duplicate-module-names",
                             "duplicate-module-identity"]),
    ("S7/S34 if-pick values", ["if-pick-values", "inline-value-composition"]),
    ("S8 shape/choice/Anchor", ["anchor", "anchor-choice"]),
    # Section 9 slice only: lexical/path borrow execution, not the
    # v0.7 CFG/liveness dataflow checker (staged, see matrix).
    ("S9 borrow slice", ["scope-refs", "view-shape",
                         "ref-mut-scalar-write-through",
                         "maturity-ref-mut-local",
                         "nested-scoped-generic",
                         "scoped-type-propagation",
                         "borrowed-nested-field"]),
    # Safe dependency-contract slice only (claw.toml, abi = "c");
    # PRD `foreign c` syntax stays staged and is a pinned rejection.
    ("S10 foreign safe-contract slice", ["foreign-safe-contract"]),
    # Arena final (Setya 2026-12-19): typed Arena[T]/Id[T], not the
    # retired plain-payload heap profile. Debug-panic stale/foreign Id
    # fixtures are not default runs (release is bounds-only by design).
    ("S11 scope/view/Arena final",
     ["scope-refs", "view-shape", "arena", "arena-heap",
      "arena-final-basic", "arena-final-graph", "arena-final-try-alloc",
      "arena-final-reset-stale", "arena-final-wrong-arena",
      "arena-final-owned-payload", "arena-final-try-get",
      "arena-final-try-get-foreign"]),
    # Section 12 is a K v0.4 slice executed here for completeness;
    # it is not credited to v0.1-v0.3.
    ("S12 string escapes (v0.4 slice)",
     ["string-escapes", "static-string-escapes"]),
    # Section 14 is K v0.5; same no-credit rule as section 12.
    ("S14 contract (v0.5 slice)", ["contract"]),
    ("S15 operator A-B", ["operator-groups-ab"]),
    ("S18 cast as slice", ["nan-cast-char-from", "cast-literal"]),
    ("S21 numeric literal slice",
     ["float-target-direct", "float-zero-exponent", "maturity-static-widths"]),
    ("S25 tuple destructuring/pick",
     ["tuple-destructuring", "tuple-nested-destructuring", "tuple-pick",
      "tuple-owned-destructuring", "pick-payload-shadowing",
      "pick-nested-patterns"]),
    ("S26 range", ["int32-range", "uint8-range", "char-range", "wide-ranges",
                   "int8-range", "int16-range", "int128-ranges"]),
    ("S27 scan", ["int32-range-scan", "scan-reentry"]),
    ("S28 try chaining", ["try-contract"]),
    ("S31 Str range views/Span",
     ["str-range-views", "builtin-string-span", "maturity-array-span"]),
    ("S33 implicit return", ["implicit-return", "composition-implicit-result"]),
    # Index compound eval-once is proven by the Span reborrow fixture:
    # span() from ref mut is the unique mutable view, so the compound
    # target is main-executable and idx() prints exactly once.
    ("S36 compound identifier/field/index",
     ["operator-groups-ab", "span-index-compound-eval-once"]),
    ("integration composition",
     ["composition-core", "composition-ownership-ranges",
      "composition-implicit-result", "composition-workspace"]),
]
# Bounds defects must trap on the default too, not only agree with the
# llvm-object reference in the direct suite.
# Every bounds defect pinned by the direct suite traps on the
# default too, not a representative pair.
DEFECT_CASES = list(DEFECTS)
# Ownership-heavy subset relinked under target ASan/UBSan/LSan.
SANITIZER_CASES = ["try-owned-result", "string-owner", "arena-heap",
                   "arena-final-owned-payload", "arena-final-try-get",
                   "tuple-owned-destructuring", "composition-owned-result-loops",
                   "vec-push-pop"]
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

        rejected = 0
        for key, (source, needle) in REJECTED.items():
            output = artifacts / f"default-matrix-rejected-{key}.exe"
            sentinels = {
                output: b"sentinel-executable\n",
                output.with_suffix(".ll"): b"sentinel-llvm-ir\n",
                Path(str(output) + ".cat.o"): b"sentinel-object\n",
            }
            for path, content in sentinels.items():
                path.write_bytes(content)
            result = run([claw, "build", source, output], env=spy_env)
            check_spy(f"default-rejected/{key} build")
            diagnostics = result.stdout + result.stderr
            if result.returncode == 0:
                raise Failure(f"default-rejected/{key} unexpectedly succeeded")
            if needle not in diagnostics:
                raise Failure(f"default-rejected/{key} diagnostic does not pin "
                              f"{needle!r}:\n{diagnostics}")
            for path, content in sentinels.items():
                if path.read_bytes() != content:
                    raise Failure(f"default-rejected/{key} overwrote prior "
                                  f"artifact: {path}")
            rejected += 1
            print(f"[default-matrix/rejected-pass] {key}: pinned diagnostic, "
                  f"sentinels intact", flush=True)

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
          f"{rejected} pinned rejections, "
          f"{sanitized} target-sanitizer runs, spy log empty")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
