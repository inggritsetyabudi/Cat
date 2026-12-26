#!/usr/bin/env python3
"""Execute the stack-overflow guard contract end to end.

Decision (ratified design decision, 2026-12-24): a SIGSEGV handler on an alternate
signal stack, installed by the native entry wrapper before user
code runs, turns main-thread stack exhaustion into the named fatal
below plus exit code 101, with zero per-call overhead. Only faults
that look like stack exhaustion (SEGV_MAPERR/SEGV_ACCERR at an
address just below the main stack, near the faulting stack pointer)
are reported that way. Any other SIGSEGV keeps its original
behaviour: a handler installed before the program starts is chained
to, SIG_IGN is preserved, and otherwise the default action is
restored and the signal re-raised, so the process still dies by
SIGSEGV with no stack-overflow message. GNU/Linux x86_64 only, the
one proven target; threading does not exist yet, so the alternate
stack covers the main thread only.

Cases run on the no-flag default backend (llvm-direct-lld), debug
and --release, plus a clang relink of program IR + runtime IR with
a C harness for a true wild dereference and handler chaining.
"""
from __future__ import annotations

import argparse
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[4]
HERE = pathlib.Path(__file__).resolve().parent
FATAL = (
    "fatal: stack overflow; the call stack exhausted its space. "
    "Reduce the recursion depth or rewrite the recursion as a loop.\n"
)
EXIT_CODE = 101
COUNTS = {"overflow": 0, "success": 0, "foreign_segv": 0, "relink": 0}

# Branching recursion: the first arm descends without bound, and the
# shape cannot be rewritten into a loop by the release optimizer
# (a plain `dive(n + 1) + 1` can be, and then never overflows).
INFINITE = """fn dive(n: Int64) -> Int64 {
    return dive(n + 1) + dive(n + 2)
}

fn main() -> Int32 {
    println(dive(0))
    return 0
}
"""

DEEP = """fn sum_to(n: Int64) -> Int64 {
    if n == 0 {
        return 0
    }
    return sum_to(n - 1) + n
}

fn main() -> Int32 {
    println(sum_to(50000))
    return 0
}
"""

NORMAL = """fn main() -> Int32 {
    println("Hello, Cat!")
    println(42)
    return 0
}
"""

# raise(11) delivers SIGSEGV with si_code SI_TKILL, not a hardware
# fault: it must not be misreported as stack overflow and must not
# be swallowed; the process dies by SIGSEGV as it did before.
RAISE_SEGV = """foreign c {
    fn raise(sig: Int32) -> Int32
}

fn main() -> Int32 {
    println("before")
    raw {
        val ignored = raise(11)
        println(ignored)
    }
    println("continued-after-signal")
    return 0
}
"""

# The C harness supplies segv_now(): a genuine wild dereference
# (SEGV_MAPERR at address 0, far from the stack pointer).
WILD_DEREF = """foreign c {
    fn segv_now()
}

fn main() -> Int32 {
    println("before")
    raw {
        segv_now()
    }
    println("continued-after-fault")
    return 0
}
"""

HARNESS_PLAIN = """void segv_now(void) {
    volatile char *p = (volatile char *)0;
    *p = 1;
}
"""

# A handler installed before main (here: a constructor, standing in
# for a foreign library or a sanitizer runtime) must be chained to
# for a non-overflow fault, not silently replaced.
HARNESS_CHAINED = """#include <signal.h>
#include <string.h>
#include <unistd.h>

static void prev_handler(int sig, siginfo_t *info, void *ctx) {
    (void)sig; (void)info; (void)ctx;
    const char msg[] = "prev-handler\\n";
    (void)!write(2, msg, sizeof msg - 1);
    _exit(42);
}

__attribute__((constructor)) static void install_prev(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = prev_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, (void *)0);
}

void segv_now(void) {
    volatile char *p = (volatile char *)0;
    *p = 1;
}
"""


def fail(message, result=None):
    if result is not None:
        message += f"\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}"
    raise SystemExit("stack guard tests: " + message)


def run(command, stack_bytes=None):
    preexec = None
    if stack_bytes is not None:
        def preexec():  # runs in the child before exec
            import resource
            soft, hard = resource.getrlimit(resource.RLIMIT_STACK)
            wanted = stack_bytes if hard == resource.RLIM_INFINITY \
                else min(stack_bytes, hard)
            if wanted != soft:
                resource.setrlimit(resource.RLIMIT_STACK, (wanted, hard))
    try:
        return subprocess.run(
            [str(x) for x in command],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=60,
            preexec_fn=preexec,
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


def build(claw, work, stem, source, release):
    source_path = work / f"{stem}.cat"
    source_path.write_text(source, encoding="utf-8")
    output = work / f"{stem}.exe"
    args = [claw, "build"] + (["--release"] if release else []) \
        + [source_path, output]
    result = run(args)
    if result.returncode or not output.is_file():
        fail(f"{stem} build rejected", result)
    return output


def expect_overflow(executable, label):
    # A small stack makes exhaustion fast and independent of the
    # host default; the guard's alternate stack is separate.
    result = run([executable], stack_bytes=2 * 1024 * 1024)
    if result.returncode != EXIT_CODE or result.stdout \
            or result.stderr.replace("\r\n", "\n") != FATAL:
        fail(f"{label}: expected exit {EXIT_CODE} and the exact "
             "stack-overflow fatal", result)
    COUNTS["overflow"] += 1


def expect_success(executable, label, expected, stack_bytes=None):
    result = run([executable], stack_bytes=stack_bytes)
    if result.returncode or result.stderr \
            or result.stdout.replace("\r\n", "\n") != expected:
        fail(f"{label}: expected exact success output", result)
    COUNTS["success"] += 1


def expect_dies_by_segv(executable, label, stdout="before\n"):
    result = run([executable])
    if result.returncode != -11 \
            or result.stdout.replace("\r\n", "\n") != stdout \
            or result.stderr:
        fail(f"{label}: expected death by SIGSEGV with no "
             "stack-overflow message", result)
    COUNTS["foreign_segv"] += 1


def check_ir_wiring(claw, work):
    source_path = work / "wiring.cat"
    source_path.write_text(NORMAL, encoding="utf-8")
    result = run([claw, "llvm", source_path])
    if result.returncode:
        fail("claw llvm rejected the wiring program", result)
    install = "call void @claw.runtime.stack_guard.install()"
    if install not in result.stdout \
            or "declare void @claw.runtime.stack_guard.install()" \
            not in result.stdout:
        fail("program IR does not declare and call the stack-guard "
             "install from the entry wrapper")
    main_body = result.stdout.split("define i32 @main()", 1)[1]
    if main_body.index(install) > main_body.index("call"):
        fail("stack-guard install is not the first call in main")


def relink_cases(claw, work):
    sys.path.insert(0, str(HERE.parent.parent))
    from claw_runtime_ir import RelinkFailure, ir_clang, runtime_ir
    try:
        runtime = runtime_ir(claw, work)
        clang = ir_clang()
    except RelinkFailure as error:
        fail(str(error))
    runtime_text = runtime.read_text(encoding="utf-8")
    for needle in ("define void @claw.runtime.stack_guard.install()",
                   "declare i32 @sigaction(",
                   "declare i32 @sigaltstack("):
        if needle not in runtime_text:
            fail(f"runtime IR is missing {needle}")
    source_path = work / "wild_deref.cat"
    source_path.write_text(WILD_DEREF, encoding="utf-8")
    result = run([claw, "llvm", source_path])
    if result.returncode:
        fail("claw llvm rejected the wild-deref program", result)
    program_ir = work / "wild_deref.ll"
    program_ir.write_text(result.stdout, encoding="utf-8")
    for stem, harness in (("wild_deref_plain", HARNESS_PLAIN),
                          ("wild_deref_chained", HARNESS_CHAINED)):
        harness_path = work / f"{stem}.c"
        harness_path.write_text(harness, encoding="utf-8")
        executable = work / f"{stem}.exe"
        link = run([clang, "-Wno-override-module", "-O2", program_ir,
                    harness_path, runtime, "-o", executable])
        if link.returncode:
            fail(f"clang relink failed: {stem}", link)
        if stem.endswith("plain"):
            expect_dies_by_segv(executable, stem)
        else:
            chained = run([executable])
            if chained.returncode != 42 \
                    or chained.stdout.replace("\r\n", "\n") != "before\n" \
                    or chained.stderr.replace("\r\n", "\n") \
                    != "prev-handler\n":
                fail("pre-existing SIGSEGV handler was not chained to",
                     chained)
        COUNTS["relink"] += 1


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler")
    parser.add_argument("--artifacts")
    args = parser.parse_args()
    # Intentional crash cases should not litter core dumps.
    try:
        import resource
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    except (ImportError, ValueError, OSError):
        pass
    claw = compiler(args.compiler)
    work = pathlib.Path(args.artifacts) if args.artifacts \
        else HERE / "artifacts" / "stack_guard"
    work.mkdir(parents=True, exist_ok=True)
    check_ir_wiring(claw, work)
    for release in (False, True):
        mode = "release" if release else "debug"
        expect_overflow(
            build(claw, work, f"infinite_{mode}", INFINITE, release),
            f"infinite recursion {mode}")
        expect_success(
            build(claw, work, f"deep_{mode}", DEEP, release),
            f"deep legal recursion {mode}", "1250025000\n",
            stack_bytes=16 * 1024 * 1024)
        expect_success(
            build(claw, work, f"normal_{mode}", NORMAL, release),
            f"normal program {mode}", "Hello, Cat!\n42\n")
        expect_dies_by_segv(
            build(claw, work, f"raise_segv_{mode}", RAISE_SEGV, release),
            f"foreign raise(SIGSEGV) {mode}")
    relink_cases(claw, work)
    print("stack guard tests passed: "
          f"{COUNTS['overflow']} exact overflow fatals (exit "
          f"{EXIT_CODE}), {COUNTS['success']} exact successes "
          "(deep legal recursion + normal, debug and release), "
          f"{COUNTS['foreign_segv']} non-overflow SIGSEGV deaths "
          "without the overflow message, "
          f"{COUNTS['relink']} relink cases (wild deref, chained "
          f"previous handler); artifacts: {work}")


if __name__ == "__main__":
    main()
