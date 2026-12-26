#!/usr/bin/env python3
"""Durable v0.1-v0.3 check/LLVM/build/run composition gate.

The only backend (llvm-direct-lld, no selection flag) emits an
executable entry wrapper; program IR from `claw llvm` (builds write
no sibling .ll) is also independently relinked at -O0 and -O2
against runtime-ir.ll (the IR runtime text from
the claw-runtime-ir helper beside claw) as an optimizer check, plus
one combined whole-program sanitizer relink per fixture (merged
program+runtime module, `sanitize_address`-marked by the helper,
relinked at -O0; a bare -fsanitize over the separate modules would
instrument no memory access). The cleanup oracle renames @free calls in a copy of
runtime-ir.ll to @claw.observe.free (observe_cleanup.c) so the exact
free timeline stays observable without the retired C runtime.
Instrumented compiler coverage is a separate full-suite CI job.
"""
from __future__ import annotations
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]
HERE = Path(__file__).resolve().parent
FIX = HERE / "fixtures"
ART = HERE / "artifacts"
fallback = ROOT / "build" / "claw"
if not fallback.is_file():
    fallback = ROOT / "build-ucrt64-clang" / "claw.exe"
CLAW = Path(os.environ.get("CLAW_EXE", str(fallback))).resolve()
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from claw_runtime_ir import (RelinkFailure, runtime_ir, sanitizer_clang,
                              whole_program_sanitizer_ir)
CASES = [
    ("composition_core", FIX / "composition_core.cat", "9\n11\n15\n12\n15\n8\nA\n2\n"),
    ("composition_workspace", FIX / "composition_workspace", "9\n5\n"),
    # Same-named functions in two modules are distinct identities:
    # left_math.add adds (42), right_math.add multiplies (120). The
    # identity fixture adds direct-item aliases, same-named private
    # helpers inside each module, and a same-named local `add` in main.
    ("duplicate_module_names", FIX / "duplicate_module_names" / "main.cat", "42\n120\n"),
    ("duplicate_module_identity", FIX / "duplicate_module_identity" / "main.cat",
     "42\n120\n3\n12\n-1\n"),
    ("composition_implicit_result", FIX / "composition_implicit_result.cat", "42\nmissing\n5\nnone\n9\n"),
    ("composition_ownership_ranges", FIX / "composition_ownership_ranges.cat",
     "left\n10\nright\n20\nmissing\né\nboundary\nAéB\n0\n1\n1\n2\n254\n0\n255\n1\n1\n3\n"),
    ("try_cleanup_minimal", FIX / "try_cleanup_minimal.cat", "failure\nafter\n"),
    ("try_cleanup_manual_else", FIX / "try_cleanup_manual_else.cat", "failure\nafter\n"),
    ("composition_owned_result_loops", FIX / "composition_owned_result_loops.cat",
     "scan-success\nnext\nscan-guard\nbypass\nnext\nscan-guard\nhalt\nscan-after\n2\nreport-after\n"
     "scan-failure\nnext\nscan-guard\nbypass\nfailure\nreport-after\n"
     "loop-success\nnext\nloop-guard\nbypass\nnext\nloop-guard\nhalt\n4\nreport-after\n"
     "loop-failure\nnext\nloop-guard\nbypass\nloop-error\nfailure\nreport-after\nall-after\n"),
    ("try_cleanup_paths", FIX / "try_cleanup_paths.cat",
     "param-success\nowned-local\n10\nparam-failure\nowned-failure-local\nowned-param-failure\n"
     "anchor-success\nanchor-failure\nanchor-success\nbundle-label\nanchor-failure\nchoice-text\n99\n"
     "prior-owner\nanchor-success\n21\nanchor-failure\nchanged-success\nnumber-failure\n"
     "anchor-success\nouter-owner\nbranch-owner\n32\nanchor-failure\nanchor-failure\n"
     "7\nnumber-failure\nborrowed-view\n41\nnumber-failure\n"
     "loop-guard\n0\nloop-guard\n1\n2\nloop-guard\nnumber-failure\nnumber-failure\n"),
]
SAN_FLAGS = ["-fsanitize=address,undefined,leak", "-fno-omit-frame-pointer", "-g"]
SAN_ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:halt_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")

def run(cmd: list[str], *, env=None, input=None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, text=True, encoding="utf-8", capture_output=True,
                          check=False, timeout=60, env=env, input=input)

def fail(msg: str, proc: subprocess.CompletedProcess[str] | None = None) -> None:
    if proc is not None:
        msg += f"\nexit={proc.returncode}\nstdout={proc.stdout}\nstderr={proc.stderr}"
    raise RuntimeError(msg)

def execute(exe: Path, expected: str, *, sanitized=False) -> None:
    p = run([str(exe)], env=SAN_ENV if sanitized else None)
    if p.returncode != 0 or p.stdout != expected or (sanitized and p.stderr):
        fail(f"execution/output mismatch for {exe.name}; expected {expected!r}", p)

def main() -> int:
    if not CLAW.is_file() or not os.access(CLAW, os.X_OK):
        print(f"missing compiler executable: {CLAW}", file=sys.stderr)
        return 2
    ART.mkdir(parents=True, exist_ok=True)
    # Relink clang must parse LLVM 23 IR and link ASan/UBSan/LSan;
    # probe candidates with current-dialect IR (claw_runtime_ir).
    try:
        clang = sanitizer_clang()
        runtime = runtime_ir(CLAW, ART)
    except RelinkFailure as exc:
        fail(str(exc))
    sanitized = clang is not None
    if not sanitized:
        if sys.platform.startswith("linux"):
            fail("Linux ASan/UBSan/LSan target runtime is mandatory: "
                 "no clang parses LLVM 23 IR with sanitizers "
                 "(set CLAW_SANITIZER_CLANG to the LLVM SDK clang)")
        print(f"[composition/sanitizer/skip] target runtime unavailable on {sys.platform}")
        # Non-sanitizer O0/O2 relinks still need an LLVM 23 IR clang.
        from claw_runtime_ir import ir_clang
        try:
            clang = ir_clang()
        except RelinkFailure as exc:
            fail(str(exc))
    # Cleanup oracle runtime: rename @free in a runtime-ir copy so
    # observe_cleanup.c sees every runtime free (and calls real free).
    observe_runtime = ART / "runtime-ir-observe.ll"
    runtime_text = runtime.read_text(encoding="utf-8")
    if "@free(" not in runtime_text:
        fail("runtime-ir.ll has no @free calls for the cleanup oracle")
    observe_runtime.write_text(
        runtime_text.replace("@free(", "@claw.observe.free("),
        encoding="utf-8")
    runs = 0
    for name, source, expected in CASES:
        print(f"[composition/check] {name}", flush=True)
        p = run([str(CLAW), "check", str(source)])
        if p.returncode:
            fail(f"check failed for {name}", p)
        ll = ART / f"{name}.ll"
        exe = ART / f"{name}.exe"
        ll.unlink(missing_ok=True)
        exe.unlink(missing_ok=True)
        p = run([str(CLAW), "llvm", str(source)])
        if p.returncode or not p.stdout or "::main" not in p.stdout:
            fail(f"LLVM emission failed for {name}", p)
        (ART / f"{name}.module.ll").write_text(p.stdout, encoding="utf-8")
        # Program IR for the relinks comes from `claw llvm` above;
        # the build itself must write no sibling .ll over it.
        ll.write_text(p.stdout, encoding="utf-8")
        p = run([str(CLAW), "build", str(source), str(exe)])
        if p.returncode or not exe.is_file() \
                or ll.read_text(encoding="utf-8") != (ART / f"{name}.module.ll").read_text(encoding="utf-8"):
            fail(f"native build failed or touched the .ll for {name}", p)
        if "define i32 @main()" not in ll.read_text(encoding="utf-8"):
            fail(f"native LLVM entry wrapper missing for {name}")
        execute(exe, expected)
        runs += 1
        for optimization in ("O0", "O2"):
            variant = ART / f"{name}.{optimization}.exe"
            variant.unlink(missing_ok=True)
            p = run([clang, "-Wno-override-module", f"-{optimization}",
                     str(ll), str(runtime), "-o", str(variant)])
            if p.returncode or not variant.is_file():
                fail(f"LLVM verification/relink failed for {variant.name}", p)
            execute(variant, expected)
            runs += 1
            print(f"[composition/target/pass] {variant.name}: exact stdout", flush=True)
            if name in ("try_cleanup_minimal", "try_cleanup_manual_else"):
                # Observe the real frees as well as LSan: this oracle is mandatory
                # even on targets without sanitizer runtimes. Guard cleanup must
                # precede caller output; transferred error cleanup follows its use.
                observed = ART / f"{name}.{optimization}.cleanup.exe"
                observed.unlink(missing_ok=True)
                p = run([clang, "-Wno-override-module", f"-{optimization}", str(ll),
                         str(observe_runtime),
                         str(HERE / "observe_cleanup.c"), "-o", str(observed)])
                if p.returncode or not observed.is_file():
                    fail(f"cleanup oracle relink failed for {observed.name}", p)
                execute(observed, "cleanup\nfailure\ncleanup\nafter\n")
                runs += 1
                print(f"[composition/cleanup/pass] {observed.name}: exact free timeline", flush=True)
        if sanitized:
            # One combined whole-program sanitizer run per fixture
            # (merged+marked module at -O0) replaces the old separate
            # sanitizer O0/O2 relinks, which instrumented nothing.
            try:
                combined = whole_program_sanitizer_ir(
                    CLAW, ll, ART / f"{name}.combined.ll")
            except RelinkFailure as exc:
                fail(str(exc))
            variant = ART / f"{name}.san.exe"
            variant.unlink(missing_ok=True)
            p = run([clang, "-Wno-override-module", "-O0", *SAN_FLAGS,
                     str(combined), "-o", str(variant)])
            if p.returncode or not variant.is_file():
                fail(f"combined sanitizer relink failed for {variant.name}", p)
            execute(variant, expected, sanitized=True)
            runs += 1
            print(f"[composition/target/pass] {variant.name}: exact stdout", flush=True)
        print(f"[composition/pass] {name}: check/LLVM/native + O0/O2 targets"
              + (" + combined sanitizer" if sanitized else ""), flush=True)
    for companion in (HERE / "run_negative_composition_tests.py", HERE / "run_pattern_oracle.py"):
        if not companion.is_file():
            fail(f"required companion runner missing: {companion}")
        print(f"[composition/companion] {companion.name}", flush=True)
        p = subprocess.run([sys.executable, str(companion), str(CLAW)], check=False)
        if p.returncode:
            return p.returncode
    print(f"Composition gate passed: {len(CASES)} positive fixtures, {runs} exact-output target executions; target sanitizers={'PASS' if sanitized else 'SKIP'}")
    return 0

if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (RuntimeError, subprocess.TimeoutExpired) as exc:
        print(f"error: {exc}", file=sys.stderr)
        raise SystemExit(1)
