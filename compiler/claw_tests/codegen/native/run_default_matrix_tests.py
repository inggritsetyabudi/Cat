#!/usr/bin/env python3
"""v0.1-v0.3 acceptance-matrix evidence on the only backend.

Every case is built with plain `claw build` (no backend flag exists), so the
evidence is the real backend (llvm-direct-lld: direct admission, IR
runtime, in-process LLD), the only backend since Fase 4. PATH during those builds contains only spy wrappers for external
compiler/linker tools; any spy invocation fails the gate.

Rows name the PRD-CHANGES sections of
docs/compiler/v0.1-v0.3-acceptance-matrix.md. Expected stdout is imported
from run_llvm_direct_tests.ADMITTED (single source; those expectations
were pinned against the native runner), so
this gate cannot drift into agreeing with itself. Rows without a default
executable case are mapped in the matrix document's
default-evidence table and stay honest gaps in STATUS/changelog, not
silent passes. Staged/boundary forms that must be rejected are
executed as pinned rejections below, not omitted.

Sanitizer subset: program IR from `claw llvm` on demand (builds
write no sibling .ll) is merged with the IR runtime by
`claw-runtime-ir --whole-program-sanitizer` -- the exact release
whole-program transform (internalize except the preserve list,
globaldce + O2) plus `sanitize_address` on the defined functions --
and that single combined module is relinked with clang
ASan/LSan at -O0. The attribute is load-bearing: relinking the
separate program/runtime IR with `-fsanitize=address` instruments
no memory access, because no function carries `sanitize_address`
(measured 25 Dec 2026; negative control in
run_whole_program_sanitizer_tests.py). `-fsanitize=undefined` is
kept for runtime/interceptor parity but creates no checks on IR:
LLVM 23 has no IR-level UBSan pass, Cat's own overflow/bounds/div
panics cover those classes. This is a target sanitizer for the
default path; the LLD link step itself and the prebuilt LLVM
archives are not instrumented (the product-sanitizer CI job covers
Cat's own compiler code separately).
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
ROOT = HERE.parents[3]
FIXTURES = HERE / "fixtures"
INTEGRATION = ROOT / "compiler/claw_tests" / "integration" / "fixtures"
FRONTEND = ROOT / "compiler/claw_tests" / "semantic" / "fixtures"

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
    # Expectations pinned by run_native_tests.sh; the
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
# compiler/claw_tests/semantic/fixtures/arena_final/README.md (backend output table);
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
# Set Show f-string interpolation is staged (rejected in
# `claw check`, CAT0109) and a
# borrow-capture closure that escapes its owner is rejected
# (builtin, `@derive(Show)`, container, and hand-written Show,
# scalar/plain and owned borrow captures that stay local, and
# owned/aggregate move captures execute),
# An unknown Arena associated name is not a constructor
# (Pool[T, N] is its own type with inline native lowering,
# executed in the S11 row).
# Needles are substrings of the real diagnostics; sentinels must stay
# byte-identical, so a silent fallback or partial artifact fails.
EXTRA_REJECTED = {
    "float128-lowering": (FIXTURES / "revise_float128_rejected.cat",
                          "Float128 is planned for v0.4"),
    # Builtin, derived, container, and hand-written Show
    # interpolation execute (S12/S22 rows); a Set stays rejected
    # by name in `claw check` (CAT0109, scan/len tutor), so the
    # build below fails in sema with sentinel intact.
    "fstring-interpolation": (FIXTURES / "revise_fstring_rejected.cat",
                              "`Set[Int32]` does not implement `Show`"),
    "closure-borrow-escape-staged": (
        FIXTURES / "revise_closure_borrow_escape_rejected.cat",
        "error[CAT0202]: This closure escapes its owner: "
        "it holds a view of a source the compiler cannot "
        "prove which parameter it borrows from"),
    "arena-unknown-constructor": (
        ARENA_FINAL / "revise_bad_arena_final_unknown_constructor.cat",
        "has no constructor"),
    # PRD section 22 points 1-3: generic free functions and
    # generic methods monomorphize natively at concrete type
    # arguments/receivers, owned/aggregate included (S22 row,
    # "monomorph-scalar" + "monomorph-method-owned"). Derived
    # Show executes in construction form (S22 row,
    # "derive-show-native" + "container-show-native", container
    # fields and hand-written Show dispatch included); a derived
    # shape over a Map field stays rejected by name in
    # `claw check` (CAT0109 at the derive field). Builtin and
    # `@derive(Default)` shape/container Default executes (S22
    # row); this fixture's Map field is the pinned rejection.
    "derive-show-staged": (
        GENERIC_CONTRACTS / "admission_derive_show.cat",
        "field 'counts' has type 'Map[String, Int32]', "
        "which does not implement 'Show'"),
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
    # Vec growth (ratified 2026-12-19) rides the S4 slice:
    # push/try_push/pop over plain scalar, Id[T] and owned
    # drop elements (vec-owned-elements, span-owned-elements).
    ("S4 fixed-array/tuple/Vec slice",
     ["fixed-array", "fixed-array-uint8", "tuples",
      "fixed-array-index-assignment", "vec-literal",
      "vec-span-param", "span-float64-vec-len-param",
      "vec-span-return", "vec-push-pop", "replace-native",
      "array-plain-scalar", "array-drop-element", "replace-owned",
      "array-len-is-empty", "array-owned-elements",
      "vec-owned-elements", "span-owned-elements", "ref-array-param",
      "ref-array-return",
      "vec-owned-try-push-oom", "vec-owned-push-oom-abort"]),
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
    # PRD `foreign c` scalar slice: signatures in code only,
    # called only inside `raw { }` behind safe wrappers.
    ("S10 foreign scalar slice",
     ["foreign-c-wrappers", "foreign-c-scalar"]),
    # Arena final (ratified design decision 2026-12-19): typed Arena[T]/Id[T], not the
    # retired plain-payload heap profile. Debug-panic stale/foreign Id
    # fixtures are not default runs (release is bounds-only by design).
    ("S11 scope/view/Arena final",
     ["scope-refs", "view-shape", "arena", "arena-heap",
      "arena-final-basic", "arena-final-graph", "arena-final-try-alloc",
      "arena-final-reset-stale", "arena-final-wrong-arena",
      "arena-final-owned-payload", "arena-final-try-get",
      "arena-final-try-get-foreign", "pool-basic", "pool-field-param",
      "pool-native", "vec-pool-element", "pool-static-take"]),
    # Section 12 is a K v0.4 slice executed here for completeness;
    # it is not credited to v0.1-v0.3.
    ("S12 string escapes (v0.4 slice)",
     ["string-escapes", "static-string-escapes", "fstring-native",
      "str-string-conversion", "str-string-workspace"]),
    # Section 14 is K v0.5; same no-credit rule as section 12.
    ("S14 contract (v0.5 slice)",
     ["contract", "e2e-contract-bounds", "e2e-contract-self",
      "e2e-shape-multiple-contracts"]),
    # PRD section 22 point 10 closure slice is K v0.5; same
    # no-credit rule. A borrow-capture closure that escapes
    # its owner stays a pinned rejection above.
    ("S22 closure slice (v0.5 slice)",
     ["closure-basic", "closure-native", "closure-field-native",
      "closure-owned-native", "closure-borrow-owned-native",
      "closure-if-merge-transfer-native",
      "closure-collection-native"]),
    # PRD section 22 point 3 builtin Show/Default plus
    # `@derive(Default)` shape/container Default and
    # `@derive(Show)` construction-form Show slice, container
    # and hand-written Show dispatch and ArenaError included,
    # hand-written Default dispatch included; a
    # derived shape over a Map field stays a pinned rejection
    # above.
    ("S22 builtin Show/Default slice (v0.5 slice)",
     ["builtin-show-default", "derive-default-native",
      "default-dispatch-native", "default-dispatch-workspace",
      "derive-show-native", "derive-show-workspace",
      "container-show-native", "anchor-show-native"]),
    # PRD section 22 points 1-2 monomorphization slices 1-3:
    # generic free functions at concrete scalar type arguments,
    # then generic methods on concrete receivers and
    # owned/aggregate/text type arguments, then closures
    # mentioning a type parameter instantiated per concrete
    # type argument; a `ref T` carrier capture and an owned
    # closure signature stay pinned rejections in the direct
    # suite.
    ("S22 monomorphization scalar slice (v0.5 slice)",
     ["monomorph-scalar", "monomorph-method-owned",
      "monomorph-closure",
      "monomorph-generic-method", "monomorph-generic-implements"]),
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
     ["str-range-views", "builtin-string-span", "maturity-array-span",
      "span-range", "span-range-mutable", "span-owned-elements"]),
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
# Every bounds defect pinned by the direct suite aborts with its
# named fatal message on the default too, not a representative
# pair.
DEFECT_CASES = list(DEFECTS)
# Ownership-heavy subset relinked under target ASan/UBSan/LSan.
SANITIZER_CASES = ["try-owned-result", "string-owner",
                   "str-string-conversion", "arena-heap",
                   "arena-final-owned-payload", "arena-final-try-get",
                   "tuple-owned-destructuring", "composition-owned-result-loops",
                   "vec-push-pop", "array-owned-elements", "replace-owned",
                   "vec-owned-elements", "span-owned-elements",
                   "ref-array-param", "ref-array-return",
                   "fstring-native", "builtin-show-default",
                   "derive-default-native", "default-dispatch-native",
                   "derive-show-native",
                   "derive-show-native",
                   "container-show-native",
                   "anchor-show-native",
                   "monomorph-scalar",
                   "monomorph-method-owned", "monomorph-closure",
                   "pool-native", "pool-static-take", "closure-native",
                   "closure-field-native", "closure-owned-native",
                   "closure-borrow-owned-native",
                   "closure-collection-native"]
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
            # No backend flag exists: this is the only backend.
            result = run([claw, "build", source, output], env=spy_env)
            check_spy(f"default/{key} build")
            if result.returncode != 0:
                raise Failure(f"default/{key} build failed:\n"
                              f"{result.stdout}{result.stderr}")
            if not Path(str(output) + ".cat.o").is_file():
                raise Failure(f"default/{key} omitted the direct object artifact")
            if output.with_suffix(".ll").exists():
                raise Failure(f"default/{key} wrote a sibling .ll artifact")
            proc = run([output], env=spy_env, timeout=30)
            if proc.returncode != 0 or proc.stdout != expected or proc.stderr:
                raise Failure(f"default/{key} run mismatch: rc={proc.returncode} "
                              f"stdout={proc.stdout!r} expected={expected!r} "
                              f"stderr={proc.stderr!r}")
            built[key] = output
            print(f"[default-matrix/pass] {key}: exact stdout", flush=True)

        for key in DEFECT_CASES:
            source, expected_stderr = DEFECTS[key]
            output = artifacts / f"default-matrix-defect-{key}.exe"
            output.unlink(missing_ok=True)
            result = run([claw, "build", source, output], env=spy_env)
            check_spy(f"default-defect/{key} build")
            if result.returncode != 0:
                raise Failure(f"default-defect/{key} build failed:\n"
                              f"{result.stdout}{result.stderr}")
            proc = run([output], env=spy_env, timeout=30)
            # Named bounds defect: SIGABRT, empty stdout, exact
            # fatal stderr pinned by the direct suite.
            if (proc.returncode != -6 or proc.stdout
                    or proc.stderr != expected_stderr):
                raise Failure(
                    f"default-defect/{key} must abort with the named "
                    f"bounds message: rc={proc.returncode} "
                    f"stdout={proc.stdout!r} stderr={proc.stderr!r} "
                    f"expected={expected_stderr!r}")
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
            helper = claw.parent / ("claw-runtime-ir.exe"
                                    if sys.platform.startswith("win")
                                    else "claw-runtime-ir")
            if not helper.is_file():
                raise Failure(
                    f"claw-runtime-ir helper missing beside claw: {helper} "
                    "(product build ships it; the sanitizer subset merges "
                    "program+runtime through it)")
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
                source, expected = CASES[key]
                # Program IR is on demand (`claw llvm`), never a
                # sibling artifact of the build. Merge it with the
                # runtime through the release whole-program
                # transform and mark it sanitize_address; relinking
                # the separate IR files would instrument no memory
                # access at all. -O0 so no second optimization
                # pipeline elides accesses before the ASan pass
                # sees the combined module.
                program_ir = artifacts / f"default-matrix-{key}.ll"
                inspected = run([claw, "llvm", source], env=spy_env)
                check_spy(f"sanitizer/{key} claw llvm")
                if inspected.returncode != 0:
                    raise Failure(f"sanitizer/{key} claw llvm failed:\n"
                                  f"{inspected.stdout}{inspected.stderr}")
                program_ir.write_text(inspected.stdout, encoding="utf-8")
                combined = artifacts / f"default-matrix-{key}.san.ll"
                combined.unlink(missing_ok=True)
                proc = run([helper, "--whole-program-sanitizer",
                            program_ir, combined])
                if proc.returncode != 0 or not combined.is_file():
                    raise Failure(
                        f"whole-program sanitizer IR failed for {key}:\n"
                        f"{proc.stdout}{proc.stderr}")
                variant = artifacts / f"default-matrix-{key}.san.exe"
                variant.unlink(missing_ok=True)
                proc = run([clang, "-Wno-override-module", "-O0", *SAN_FLAGS,
                            combined, "-o", variant])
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
