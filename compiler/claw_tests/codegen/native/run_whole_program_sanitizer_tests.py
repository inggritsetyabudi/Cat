#!/usr/bin/env python3
"""Whole-program sanitizer evidence (25 Dec 2026).

Release builds merge program+runtime into one LLVM module
(internalize except the audited preserve list, globaldce + O2).
The historical sanitizer relink fed the separate program `.ll` and
runtime-ir.ll to `clang -fsanitize=address,undefined,leak`, which
instruments nothing: clang's ASan pass only instruments functions
carrying `sanitize_address`, and Cat program/runtime IR carries no
such attribute, so the flag linked the sanitizer runtime and its
interceptors (LSan, allocator checks) while every memory access
stayed unchecked -- a deliberate heap overflow through an escaping
pointer exited 0 unreported (negative control below).

This gate instead takes the program IR from `claw llvm`
(builds write no sibling `.ll`), runs it
through `claw-runtime-ir --whole-program-sanitizer` (the exact
release transform, shared code with the product finish path, plus
`sanitize_address` on every defined function except the stack-guard
signal handler), and relinks that single combined module at -O0 so
no second optimization pipeline can elide accesses before the ASan
pass sees them. It proves, per case: the combined IR's defined
globals stay within the preserve list, unreachable runtime is
globaldce'd away, every defined function but the handler carries
the attribute, the sanitized object references __asan_report_*
(and no __ubsan_handle_*: LLVM 23 has no IR-level UBSan pass, the
sealed limit pinned by the signed-overflow fixture), and the
sanitized executable runs exact with leak detection on. Deliberate
heap-overflow and leak IR fixtures must be reported; the stack
guard must still produce its named fatal under ASan.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
FIXTURES = HERE / "fixtures"
sys.path.insert(0, str(HERE.parent.parent))
from claw_runtime_ir import RelinkFailure, sanitizer_clang  # noqa: E402

# Expected stdout pinned by run_llvm_direct_lld_tests.CASES; copied
# here so this gate's cases stay release-profile builds.
CASES = {
    "single-file": (FIXTURES / "revise_single_file.cat", "3\n"),
    "string-owner": (
        FIXTURES / "revise_string_owner.cat",
        "static literal\nstatic literal\nstatic literal\nstatic literal\n"
        "static literal\nowned return\nowned return\nowned return\n\u00e9\n"),
    "vec-push-pop": (
        FIXTURES / "revise_vec_push_pop.cat",
        "0\ntrue\n10\ntrue\n1\n10\n55\n10\n9\n8\n99\nstored\n10\n100\n"
        "7\nempty\n0\n8\n2\n250\n4\n4\n10000000005\n5\n3.75\n2.25\n"
        "3\n1000\n2\n2\n2\n3\n6\n3\n2\n2\n20\n20\n1\n10\n"),
    "arena-heap": (
        FIXTURES / "revise_arena_heap.cat",
        "100\n101\n111\nreset-done\n333\n444\n555\n666\n777\n7\n42\n7\n"
        "10\n20\n30\n123\ntrue\n65\n3.5\n1\n"
        "170141183460469231731687303715884105727\n"
        "1000\n199990000\narena-heap-ok\n"),
}
# Builtin `Drop` (i68): the exact stdout is pinned once in
# run_llvm_direct_tests.ADMITTED; this gate relinks the same
# fixtures whole-program under ASan/UBSan/LSan so a double
# drop, a missed field/container drop, or a leaked descriptor
# buffer fails with leak detection on.
from run_llvm_direct_tests import ADMITTED as _DIRECT_ADMITTED  # noqa: E402
for _name in ("drop-native", "drop-container-native",
              "drop-generic-native", "drop-workspace",
              "std-fs-close-on-drop-native",
              # D5 capacity family: clear/truncate/reserve/
              # shrink drop and reallocation paths under ASan.
              "collection-capacity"):
    CASES[_name] = _DIRECT_ADMITTED[_name]
del _name
# Branching recursion from run_stack_guard_tests.py: cannot be
# rewritten into a loop by the release optimizer.
STACK_OVERFLOW_SOURCE = """fn dive(n: Int64) -> Int64 {
    return dive(n + 1) + dive(n + 2)
}

fn main() -> Int32 {
    println(dive(0))
    return 0
}
"""
STACK_OVERFLOW_FATAL = (
    "fatal: stack overflow; the call stack exhausted its space. "
    "Reduce the recursion depth or rewrite the recursion as a loop.\n")
HANDLER = "claw.runtime.internal.stack_guard_handler"
PRESERVE = {"main", "claw.runtime.stack_guard.install"}
SAN_FLAGS = ["-fsanitize=address,undefined,leak", "-fno-omit-frame-pointer",
             "-fno-sanitize-recover=all", "-g"]
SAN_ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:halt_on_error=1",
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")


class Failure(Exception):
    pass


def run(argv, env=None, timeout=120):
    return subprocess.run([str(a) for a in argv], env=env, text=True,
                          capture_output=True, timeout=timeout)


def check_combined_ir(name: str, text: str) -> None:
    """Preserve list, DCE and sanitize_address coverage on the IR."""
    groups = {}
    for match in re.finditer(r"^attributes #(\d+) = \{([^}]*)\}", text, re.M):
        groups[match.group(1)] = "sanitize_address" in match.group(2)
    defined = []
    external_globals = set()
    for line in text.splitlines():
        global_match = re.match(
            r'@(?:"([^"]+)"|([\w.$-]+)) = (.*)', line)
        if global_match is not None:
            global_name = global_match.group(1) or global_match.group(2)
            rest = global_match.group(3)
            # `external global` is a declaration, not a definition;
            # llvm.* roots (llvm.used and friends) are compiler-owned.
            if (not rest.startswith("external ")
                    and " internal " not in f" {rest} "
                    and not rest.startswith(("internal ", "private "))
                    and not global_name.startswith("llvm.")):
                external_globals.add(global_name)
            continue
        if not line.startswith("define "):
            continue
        name_match = re.search(r'@(?:"([^"]+)"|([\w.$-]+))\(', line)
        if name_match is None:
            raise Failure(f"{name}: unparseable define line: {line}")
        group_match = re.search(r"#(\d+)(?:\s|!|$)", line.split(")", 1)[-1])
        instrumented = bool(group_match and groups.get(group_match.group(1)))
        internal = " internal " in line or " private " in line
        defined.append((name_match.group(1) or name_match.group(2),
                        internal, instrumented))
    if not defined:
        raise Failure(f"{name}: combined IR defines no functions")
    external = {fn for fn, internal, _ in defined if not internal}
    external |= external_globals
    if not external <= PRESERVE or "main" not in external:
        raise Failure(
            f"{name}: combined IR defined globals {sorted(external)} "
            f"exceed preserve list {sorted(PRESERVE)}")
    for fn, _internal, instrumented in defined:
        if fn == HANDLER:
            if instrumented:
                raise Failure(
                    f"{name}: stack-guard handler must stay uninstrumented "
                    "(async-signal context on the alternate stack)")
        elif not instrumented:
            raise Failure(
                f"{name}: defined function {fn} lacks sanitize_address; "
                "the ASan pass would skip it")


def check_object_symbols(name: str, nm: str, obj: Path) -> None:
    proc = run([nm, obj], timeout=30)
    if proc.returncode != 0:
        raise Failure(f"{name}: nm failed for {obj}: {proc.stderr}")
    symbols = {line.split()[-1] for line in proc.stdout.splitlines()
               if line.split()}
    if not any(s.startswith("__asan_report_") for s in symbols):
        raise Failure(
            f"{name}: sanitized object has no __asan_report_* reference; "
            f"instrumentation did not happen (symbols: {sorted(symbols)})")
    ubsan = sorted(s for s in symbols if s.startswith("__ubsan_handle_"))
    if ubsan:
        raise Failure(
            f"{name}: unexpected __ubsan_handle_* symbols {ubsan}; the "
            "documented no-IR-level-UBSan limit changed, update "
            "compiler/claw_backend/optimization/README.md")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", required=True, type=Path)
    parser.add_argument("--artifacts", required=True, type=Path)
    parser.add_argument("--sanitizer-clang", type=Path,
                        help="clang from the LLVM SDK for the relink")
    args = parser.parse_args()
    claw = args.compiler.resolve()
    artifacts = args.artifacts.resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    helper = claw.parent / ("claw-runtime-ir.exe" if os.name == "nt"
                            else "claw-runtime-ir")
    if not helper.is_file():
        raise Failure(f"claw-runtime-ir helper missing beside claw: {helper}")
    if args.sanitizer_clang is not None:
        os.environ["CLAW_SANITIZER_CLANG"] = str(args.sanitizer_clang)
    try:
        clang = sanitizer_clang()
    except RelinkFailure as exc:
        raise Failure(str(exc)) from exc
    if clang is None:
        raise Failure("no clang with working ASan/UBSan/LSan found; "
                      "this gate is mandatory on Linux")
    nm = shutil.which("nm")
    if nm is None:
        raise Failure("nm is required for the sanitizer symbol proof")

    def program_ir(name: str, source: Path) -> Path:
        # Build/run write no sibling `.ll`; program IR is
        # inspected on demand through `claw llvm`.
        path = artifacts / f"whole-program-sanitizer-{name}.ll"
        proc = run([claw, "llvm", source])
        if proc.returncode != 0:
            raise Failure(f"{name}: claw llvm failed:\n"
                          f"{proc.stdout}{proc.stderr}")
        path.write_text(proc.stdout, encoding="utf-8")
        return path

    def combined_ir(name: str, program_ir: Path) -> Path:
        combined = artifacts / f"{name}.whole-program-sanitizer.ll"
        proc = run([helper, "--whole-program-sanitizer", program_ir, combined])
        if proc.returncode != 0 or not combined.is_file():
            raise Failure(f"{name}: whole-program sanitizer IR failed:\n"
                          f"{proc.stdout}{proc.stderr}")
        check_combined_ir(name, combined.read_text())
        return combined

    def sanitized_exe(name: str, combined: Path) -> Path:
        obj = artifacts / f"{name}.san.o"
        proc = run([clang, "-Wno-override-module", "-O0", *SAN_FLAGS,
                    "-c", combined, "-o", obj])
        if proc.returncode != 0:
            raise Failure(f"{name}: sanitizer object compile failed:\n"
                          f"{proc.stdout}{proc.stderr}")
        check_object_symbols(name, nm, obj)
        exe = artifacts / f"{name}.san.exe"
        proc = run([clang, "-Wno-override-module", "-O0", *SAN_FLAGS,
                    combined, "-o", exe])
        if proc.returncode != 0 or not exe.is_file():
            raise Failure(f"{name}: sanitizer relink failed:\n"
                          f"{proc.stdout}{proc.stderr}")
        return exe

    try:
        for name, (source, expected) in CASES.items():
            output = artifacts / f"whole-program-sanitizer-{name}.exe"
            proc = run([claw, "build", "--release", source, output])
            if proc.returncode != 0:
                raise Failure(f"{name}: release build failed:\n"
                              f"{proc.stdout}{proc.stderr}")
            proc = run([output], timeout=30)
            if proc.returncode != 0 or proc.stdout != expected or proc.stderr:
                raise Failure(f"{name}: release run mismatch: "
                              f"rc={proc.returncode} stdout={proc.stdout!r} "
                              f"stderr={proc.stderr!r}")
            combined = combined_ir(name, program_ir(name, source))
            if name == "single-file":
                text = combined.read_text()
                for dropped in ("claw.runtime.arena.new",
                                "claw.runtime.string.alloc",
                                "claw.runtime.closure.alloc"):
                    if dropped in text:
                        raise Failure(
                            f"single-file: combined IR kept unreachable "
                            f"{dropped}; globaldce did not run")
            exe = sanitized_exe(name, combined)
            proc = run([exe], env=SAN_ENV, timeout=60)
            if proc.returncode != 0 or proc.stdout != expected or proc.stderr:
                raise Failure(f"{name}: sanitized run mismatch: "
                              f"rc={proc.returncode} stdout={proc.stdout!r} "
                              f"expected={expected!r} stderr={proc.stderr!r}")
            print(f"[whole-program-sanitizer/pass] {name}: combined IR "
                  "preserve-list + sanitize_address, __asan_report_* in "
                  "object, exact stdout, no leak", flush=True)

        # Already-merged input (integration batch 30): `claw llvm
        # --release` output is the exact merged whole-program
        # module. Feeding it to the sanitizer helper must mark
        # it as-is -- not merge the runtime a second time into
        # LLVM's raw multiply-defined error.
        release_source = CASES["single-file"][0]
        release_ir = artifacts / "release-ir.ll"
        proc = run([claw, "llvm", "--release", release_source])
        if proc.returncode != 0:
            raise Failure(f"release-ir: claw llvm --release failed:\n"
                          f"{proc.stdout}{proc.stderr}")
        release_ir.write_text(proc.stdout, encoding="utf-8")
        combined = combined_ir("release-ir", release_ir)
        exe = sanitized_exe("release-ir", combined)
        proc = run([exe], env=SAN_ENV, timeout=60)
        if proc.returncode != 0 or proc.stdout != CASES["single-file"][1] \
                or proc.stderr:
            raise Failure(
                f"release-ir: sanitized run mismatch: "
                f"rc={proc.returncode} stdout={proc.stdout!r} "
                f"stderr={proc.stderr!r}")
        library_combined = artifacts / "release-ir.library-sanitizer.ll"
        proc = run([helper, "--sanitizer-library", release_ir,
                    library_combined])
        if proc.returncode != 0 or "multiply defined" in proc.stderr \
                or "sanitize_address" not in library_combined.read_text():
            raise Failure(
                "release-ir: library sanitizer over already-merged "
                f"IR failed:\n{proc.stdout}{proc.stderr}")
        print("[whole-program-sanitizer/pass] release-ir: "
              "already-merged IR re-merged with the real runtime, "
              "exact stdout, no multiply-defined error", flush=True)

        # Forged runtime definitions are never trusted
        # (integration batch 31): an unknown runtime name, defined or
        # merely declared, is rejected by name instead of
        # relinking undefined; a real runtime name with a
        # wrong body is stripped and replaced by the real
        # runtime, so the sanitized program runs exact.
        forged = artifacts / "forged-runtime.ll"
        forged.write_text(
            'target triple = "x86_64-unknown-linux-gnu"\n'
            "define void @claw.runtime.fake() { ret void }\n"
            "declare void @claw.runtime.println.i32(i32)\n"
            "define i32 @main() { call void @claw.runtime.fake() "
            "call void @claw.runtime.println.i32(i32 1) "
            "ret i32 0 }\n", encoding="utf-8")
        proc = run([helper, "--whole-program-sanitizer", forged,
                    artifacts / "forged-runtime.san.ll"])
        if proc.returncode == 0 \
                or "claw.runtime.fake" not in proc.stderr \
                or "does not define" not in proc.stderr:
            raise Failure(
                "forged claw.runtime.fake definition must be "
                f"rejected by name:\n{proc.stdout}{proc.stderr}")
        forged_decl = artifacts / "forged-runtime-decl.ll"
        forged_decl.write_text(
            'target triple = "x86_64-unknown-linux-gnu"\n'
            "declare void @claw.runtime.fake()\n"
            "define i32 @main() { call void @claw.runtime.fake() "
            "ret i32 0 }\n", encoding="utf-8")
        proc = run([helper, "--sanitizer-library", forged_decl,
                    artifacts / "forged-runtime-decl.san.ll"])
        if proc.returncode == 0 \
                or "claw.runtime.fake" not in proc.stderr:
            raise Failure(
                "unknown runtime declaration must be rejected "
                f"by name:\n{proc.stdout}{proc.stderr}")
        wrong_body = artifacts / "wrong-body-runtime.ll"
        wrong_body.write_text(
            'target triple = "x86_64-unknown-linux-gnu"\n'
            "define void @claw.runtime.println.i32(i32 %0) "
            "{ ret void }\n"
            "define i32 @main() { "
            "call void @claw.runtime.println.i32(i32 42) "
            "ret i32 0 }\n", encoding="utf-8")
        wrong_combined = combined_ir("wrong-body", wrong_body)
        exe = sanitized_exe("wrong-body", wrong_combined)
        proc = run([exe], env=SAN_ENV, timeout=60)
        if proc.returncode != 0 or proc.stdout != "42\n" \
                or proc.stderr:
            raise Failure(
                "wrong-body runtime definition must be replaced "
                f"by the real runtime: rc={proc.returncode} "
                f"stdout={proc.stdout!r} stderr={proc.stderr!r}")
        # Idempotent: sanitizer output fed back through the
        # helper strips and re-merges the same real runtime.
        again = combined_ir("release-ir-again", combined)
        exe = sanitized_exe("release-ir-again", again)
        proc = run([exe], env=SAN_ENV, timeout=60)
        if proc.returncode != 0 \
                or proc.stdout != CASES["single-file"][1] \
                or proc.stderr:
            raise Failure(
                f"sanitizer re-feed mismatch: rc={proc.returncode} "
                f"stdout={proc.stdout!r} stderr={proc.stderr!r}")
        print("[whole-program-sanitizer/pass] forged-runtime: "
              "unknown runtime names rejected by name, wrong-body "
              "definition replaced by the real runtime, re-feed "
              "idempotent exact", flush=True)

        # Stack guard under ASan: handler uninstrumented by design,
        # foreign faults chain to ASan's handler; exhaustion must
        # still end in the named fatal with exit 101, not an ASan
        # report or a bare SIGSEGV.
        source = artifacts / "stack_overflow.cat"
        source.write_text(STACK_OVERFLOW_SOURCE)
        output = artifacts / "whole-program-sanitizer-stack-overflow.exe"
        proc = run([claw, "build", "--release", source, output])
        if proc.returncode != 0:
            raise Failure(f"stack-overflow: release build failed:\n"
                          f"{proc.stdout}{proc.stderr}")
        exe = sanitized_exe(
            "stack-overflow",
            combined_ir("stack-overflow", program_ir("stack-overflow", source)))
        proc = run([exe], env=SAN_ENV, timeout=60)
        if (proc.returncode != 101 or proc.stdout
                or proc.stderr != STACK_OVERFLOW_FATAL):
            raise Failure(
                f"stack-overflow: sanitized run must exit 101 with the "
                f"named fatal: rc={proc.returncode} stdout={proc.stdout!r} "
                f"stderr={proc.stderr!r}")
        print("[whole-program-sanitizer/pass] stack-overflow: named "
              "fatal exit 101 under ASan", flush=True)

        # Deliberate findings through the same combined path.
        overflow = FIXTURES / "sanitizer_heap_overflow.ll"
        exe = sanitized_exe("heap-overflow",
                            combined_ir("heap-overflow", overflow))
        proc = run([exe], env=SAN_ENV, timeout=60)
        if (proc.returncode == 0
                or "AddressSanitizer: heap-buffer-overflow" not in proc.stderr):
            raise Failure(
                f"heap-overflow: ASan did not report the deliberate "
                f"overflow: rc={proc.returncode} stdout={proc.stdout!r} "
                f"stderr={proc.stderr!r}")
        print("[whole-program-sanitizer/pass] heap-overflow: ASan "
              "heap-buffer-overflow reported", flush=True)

        # Negative control: the historical separate-module relink of
        # the same fixture (program IR + runtime-ir.ll, no
        # sanitize_address anywhere) must NOT report it. If a future
        # clang instruments unattributed IR, this fails and the
        # documented rationale must be revisited.
        runtime_ir = artifacts / "runtime-ir.ll"
        proc = run([helper, runtime_ir])
        if proc.returncode != 0:
            raise Failure(f"runtime-ir generation failed:\n"
                          f"{proc.stdout}{proc.stderr}")
        legacy = artifacts / "heap-overflow.legacy-san.exe"
        proc = run([clang, "-Wno-override-module", "-O0", *SAN_FLAGS,
                    overflow, runtime_ir, "-o", legacy])
        if proc.returncode != 0:
            raise Failure(f"heap-overflow: legacy relink failed:\n"
                          f"{proc.stdout}{proc.stderr}")
        proc = run([legacy], env=SAN_ENV, timeout=60)
        if proc.returncode != 0 or "AddressSanitizer" in proc.stderr:
            raise Failure(
                "heap-overflow: separate-module relink unexpectedly "
                f"reported the overflow (rc={proc.returncode}, "
                f"stderr={proc.stderr!r}); unattributed IR is now "
                "instrumented, revisit the documented rationale")
        print("[whole-program-sanitizer/pass] heap-overflow negative "
              "control: separate-module relink reports nothing",
              flush=True)

        leak = FIXTURES / "sanitizer_leak.ll"
        exe = sanitized_exe("leak", combined_ir("leak", leak))
        proc = run([exe], env=SAN_ENV, timeout=60)
        if (proc.returncode == 0
                or "LeakSanitizer: detected memory leaks" not in proc.stderr):
            raise Failure(
                f"leak: LSan did not report the deliberate leak: "
                f"rc={proc.returncode} stdout={proc.stdout!r} "
                f"stderr={proc.stderr!r}")
        print("[whole-program-sanitizer/pass] leak: LSan direct leak "
              "reported", flush=True)

        # UBSan seal: signed-overflow IR wraps unreported and the
        # object carries no __ubsan_handle_* (checked in
        # sanitized_exe). Cat arithmetic panics on overflow instead;
        # this fixture is IR-only evidence of the limit.
        signed = FIXTURES / "sanitizer_signed_overflow.ll"
        exe = sanitized_exe("signed-overflow",
                            combined_ir("signed-overflow", signed))
        proc = run([exe, "extra"], env=SAN_ENV, timeout=60)
        if proc.returncode != 0 or proc.stdout != "-2\n" or proc.stderr:
            raise Failure(
                f"signed-overflow: expected wrapped -2 with no UBSan "
                f"report: rc={proc.returncode} stdout={proc.stdout!r} "
                f"stderr={proc.stderr!r}")
        print("[whole-program-sanitizer/pass] signed-overflow: no "
              "IR-level UBSan check (sealed limit), wrapped -2 exact",
              flush=True)
    except Failure as exc:
        print(f"[whole-program-sanitizer/fail] {exc}", file=sys.stderr)
        return 1
    print(f"[whole-program-sanitizer/pass] {len(CASES)} exact cases + "
          "stack guard + heap-overflow/leak findings + negative "
          "control + UBSan seal")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
