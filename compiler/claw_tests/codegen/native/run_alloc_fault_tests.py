#!/usr/bin/env python3
"""Execute the Vec/Set/Map/Queue/Arena allocation-failure contracts.

The generated programs are ordinary Cat executables. A test-only
LD_PRELOAD interposer (fault_injection/fail_alloc.c) fails one exact
malloc/realloc request, so these paths run instead of remaining
code-reviewed claims:

- Vec.try_push returns Some(value), leaves the Vec unchanged, and a
  retry stores the element, over plain and owned (String) elements;
  the owned element handed back on failure is dropped exactly once
  (alloc/free report on its 5-byte buffer).
- Arena.try_alloc returns None for both the block-directory realloc
  and the payload-block malloc, drops the owned payload exactly once,
  leaves the arena unchanged, and a retry stores it.
- Queue.try_push mirrors Vec.try_push over owned elements.
- Vec[Empty]/Queue[Empty] try_push at the one-byte dummy stride
  (zero-size elements, ratified design decision 2026-12-25): the failed growth
  returns the element exactly once, and the 8-byte buffer
  allocation/free report balances in both runs.
- Vec.try_reserve returns None, leaves the Vec unchanged, and
  a retry reserves (D5 capacity family).
- Infallible Vec.push, Vec.reserve, Set.insert, Map.insert,
  Queue.push and Arena.alloc abort with their fatal
  diagnostics.

Linux/glibc only: LD_PRELOAD allocator interposition is the mechanism.
Every case runs on the no-flag default backend (llvm-direct-lld).
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
FIXTURES = HERE / "fixtures"
INTERPOSER_SOURCE = HERE / "fault_injection" / "fail_alloc.c"

VEC_TRY = (
    FIXTURES / "revise_vec_try_push_oom.cat",
    "stored\n5\n100\nstored\n6\n50\n",
    "50\n4\n100\nstored\n5\n50\n",
)
ARENA_TRY = (
    FIXTURES / "revise_arena_try_alloc_oom.cat",
    "42\n1\ncat\n2\n",
    "out of memory\n0\ncat\n1\n",
)
VEC_TRY_RESERVE = (
    FIXTURES / "revise_vec_try_reserve_oom.cat",
    "reserved\n4\n8\nreserved\ntrue\n5\n",
    "refused\n4\n4\nreserved\ntrue\n5\n",
)
VEC_OWNED_TRY = (
    FIXTURES / "revise_vec_owned_try_push_oom.cat",
    "stored\n5\n10\nstored\n6\n5\n",
    "5\n4\n10\nstored\n5\n5\n",
)
# String allocation is capacity + 1 (NUL terminator invariant,
# as_c_str 2026-12-26), so the 5-byte "eeeee" buffers report
# at size 6 and the 3-byte "cat" buffers at size 4.
VEC_OWNED_REPORT = "alloc-report size=6 allocations=2 frees=2 overflow=0\n"
ARENA_REPORT = "alloc-report size=4 allocations=2 frees=2 overflow=0\n"
QUEUE_OWNED_TRY = (
    FIXTURES / "revise_queue_try_push_oom.cat",
    "stored\n5\n15\nstored\n6\n20\n",
    "5\n4\n10\nstored\n5\n15\n",
)
QUEUE_OWNED_REPORT = "alloc-report size=6 allocations=2 frees=2 overflow=0\n"
# Zero-size elements (ratified design decision, 2026-12-25): cap 4 -> 8 at the
# one-byte dummy stride is an 8-byte realloc; the report pins
# that buffer allocated and freed exactly once.
VEC_ZERO_TRY = (
    FIXTURES / "revise_zero_size_vec_try_push_oom.cat",
    "stored\n5\nstored\n6\n6\n",
    "true\n4\nstored\n5\n5\n",
)
QUEUE_ZERO_TRY = (
    FIXTURES / "revise_zero_size_queue_try_push_oom.cat",
    "stored\n5\nstored\n6\n5\n1\n",
    "true\n4\nstored\n5\n5\n0\n",
)
ZERO_REPORT = "alloc-report size=8 allocations=1 frees=1 overflow=0\n"
ABORT_CASES = (
    (
        "vec-push",
        FIXTURES / "revise_vec_push_oom_abort.cat",
        "realloc:32",
        "fatal: collection allocation failed.\n",
    ),
    (
        "vec-reserve",
        FIXTURES / "revise_vec_reserve_oom_abort.cat",
        "realloc:32",
        "fatal: collection allocation failed.\n",
    ),
    (
        "vec-push-owned",
        FIXTURES / "revise_vec_owned_push_oom_abort.cat",
        "realloc:192",
        "fatal: collection allocation failed.\n",
    ),
    (
        "set-insert",
        FIXTURES / "revise_set_insert_oom_abort.cat",
        "realloc:256",
        "fatal: collection allocation failed.\n",
    ),
    (
        "map-insert",
        FIXTURES / "revise_map_insert_oom_abort.cat",
        "realloc:256",
        "fatal: collection allocation failed.\n",
    ),
    (
        "queue-push",
        FIXTURES / "revise_queue_push_oom_abort.cat",
        "realloc:32",
        "fatal: collection allocation failed.\n",
    ),
    (
        "vec-push-zero-size",
        FIXTURES / "revise_zero_size_vec_push_oom_abort.cat",
        "realloc:8",
        "fatal: collection allocation failed.\n",
    ),
    (
        "queue-push-zero-size",
        FIXTURES / "revise_zero_size_queue_push_oom_abort.cat",
        "realloc:8",
        "fatal: collection allocation failed.\n",
    ),
    (
        "set-insert-zero-size",
        FIXTURES / "revise_zero_size_set_insert_oom_abort.cat",
        "realloc:128",
        "fatal: collection allocation failed.\n",
    ),
    (
        "map-insert-zero-size",
        FIXTURES / "revise_zero_size_map_insert_oom_abort.cat",
        "realloc:128",
        "fatal: collection allocation failed.\n",
    ),
    (
        "arena-alloc",
        FIXTURES / "revise_arena_alloc_oom_abort.cat",
        "malloc:65552",
        "fatal: Arena memory allocation failed.\n",
    ),
)


class Failure(Exception):
    pass


def run(argv: list[object], *, env: dict[str, str] | None = None,
        cwd: Path) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(arg) for arg in argv],
        cwd=str(cwd),
        env=env,
        shell=False,
        timeout=120,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )


def require(condition: bool, message: str) -> None:
    if not condition:
        raise Failure(message)


def compiler_from_env() -> Path:
    configured = os.environ.get("CLAW_EXE")
    candidates = [Path(configured)] if configured else [
        ROOT / "build-product" / "claw",
        ROOT / "build" / "claw",
        ROOT / "build-ci" / "claw",
    ]
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate.resolve()
    raise Failure("missing compiler executable; pass --compiler or set CLAW_EXE")


def find_cc(explicit: Path | None) -> Path:
    candidates: list[Path] = []
    if explicit is not None:
        candidates.append(explicit)
    if os.environ.get("CC"):
        candidates.append(Path(os.environ["CC"]))
    for name in ("clang", "cc", "gcc"):
        found = shutil.which(name)
        if found:
            candidates.append(Path(found))
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate.resolve()
    raise Failure("no C compiler found to build the fault-injection interposer")


def build(claw: Path, source: Path, output: Path,
          artifacts: Path) -> None:
    result = run([claw, "build", source, output], cwd=artifacts)
    require(
        result.returncode == 0 and output.is_file(),
        f"default build failed for {source.name}: "
        f"rc={result.returncode}\n{result.stdout}{result.stderr}",
    )


def execute(output: Path, artifacts: Path, interposer: Path,
            fail_spec: str | None = None,
            report_size: int | None = None) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ)
    env.pop("CLAW_TEST_FAIL_ALLOC", None)
    env.pop("CLAW_TEST_ALLOC_REPORT_SIZE", None)
    if fail_spec is not None:
        env["LD_PRELOAD"] = str(interposer)
        env["CLAW_TEST_FAIL_ALLOC"] = fail_spec
    if report_size is not None:
        env["LD_PRELOAD"] = str(interposer)
        env["CLAW_TEST_ALLOC_REPORT_SIZE"] = str(report_size)
    return run([output], env=env, cwd=artifacts)


def expect_exact(label: str, result: subprocess.CompletedProcess[str],
                 stdout: str, stderr: str = "") -> None:
    require(
        (result.returncode, result.stdout, result.stderr) == (0, stdout, stderr),
        f"{label} mismatch: rc={result.returncode} "
        f"stdout={result.stdout!r} stderr={result.stderr!r}; "
        f"expected stdout={stdout!r} stderr={stderr!r}",
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", type=Path)
    parser.add_argument("--artifacts", type=Path)
    parser.add_argument("--cc", type=Path)
    args = parser.parse_args()

    if not sys.platform.startswith("linux"):
        print("[alloc-fault/skip] LD_PRELOAD allocator interposition is Linux-only")
        return 0

    claw = args.compiler.resolve() if args.compiler else compiler_from_env()
    artifacts = (args.artifacts or HERE / "artifacts" / "alloc-fault").resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    cc = find_cc(args.cc)

    interposer = artifacts / "fail_alloc.so"
    compiled = run(
        [cc, "-shared", "-fPIC", "-O2", "-Wall", "-Wextra", "-Werror",
         INTERPOSER_SOURCE, "-o", interposer, "-ldl"],
        cwd=artifacts,
    )
    require(
        compiled.returncode == 0 and interposer.is_file(),
        f"fault-injection interposer build failed: "
        f"{compiled.stdout}{compiled.stderr}",
    )

    executions = 0
    vec_source, vec_control, vec_failed = VEC_TRY
    vec_output = artifacts / f"default-vec-try-push-oom.exe"
    build(claw, vec_source, vec_output, artifacts)
    expect_exact(
        f"default vec control",
        execute(vec_output, artifacts, interposer),
        vec_control,
    )
    executions += 1
    expect_exact(
        f"default vec try_push OOM",
        execute(vec_output, artifacts, interposer, "realloc:32"),
        vec_failed,
    )
    executions += 1

    reserve_source, reserve_control, reserve_failed = VEC_TRY_RESERVE
    reserve_output = artifacts / "default-vec-try-reserve-oom.exe"
    build(claw, reserve_source, reserve_output, artifacts)
    expect_exact(
        "default vec try_reserve control",
        execute(reserve_output, artifacts, interposer),
        reserve_control,
    )
    executions += 1
    expect_exact(
        "default vec try_reserve OOM",
        execute(reserve_output, artifacts, interposer, "realloc:32"),
        reserve_failed,
    )
    executions += 1

    owned_source, owned_control, owned_failed = VEC_OWNED_TRY
    owned_output = artifacts / "default-vec-owned-try-push-oom.exe"
    build(claw, owned_source, owned_output, artifacts)
    expect_exact(
        "default vec owned control",
        execute(owned_output, artifacts, interposer, report_size=6),
        owned_control,
        VEC_OWNED_REPORT,
    )
    executions += 1
    expect_exact(
        "default vec owned try_push OOM",
        execute(owned_output, artifacts, interposer, "realloc:192",
                report_size=6),
        owned_failed,
        VEC_OWNED_REPORT,
    )
    executions += 1

    queue_source, queue_control, queue_failed = QUEUE_OWNED_TRY
    queue_output = artifacts / "default-queue-owned-try-push-oom.exe"
    build(claw, queue_source, queue_output, artifacts)
    expect_exact(
        "default queue owned control",
        execute(queue_output, artifacts, interposer, report_size=6),
        queue_control,
        QUEUE_OWNED_REPORT,
    )
    executions += 1
    expect_exact(
        "default queue owned try_push OOM",
        execute(queue_output, artifacts, interposer, "realloc:192",
                report_size=6),
        queue_failed,
        QUEUE_OWNED_REPORT,
    )
    executions += 1

    for label, (source, control, failed) in (
            ("vec zero-size", VEC_ZERO_TRY),
            ("queue zero-size", QUEUE_ZERO_TRY)):
        output = artifacts / f"default-{label.split()[0]}-zero-size-try-push-oom.exe"
        build(claw, source, output, artifacts)
        expect_exact(
            f"default {label} try_push control",
            execute(output, artifacts, interposer, report_size=8),
            control,
            ZERO_REPORT,
        )
        executions += 1
        expect_exact(
            f"default {label} try_push OOM",
            execute(output, artifacts, interposer, "realloc:8",
                    report_size=8),
            failed,
            ZERO_REPORT,
        )
        executions += 1

    arena_source, arena_control, arena_failed = ARENA_TRY
    arena_output = artifacts / f"default-arena-try-alloc-oom.exe"
    build(claw, arena_source, arena_output, artifacts)
    expect_exact(
        f"default arena control",
        execute(arena_output, artifacts, interposer),
        arena_control,
    )
    executions += 1
    for label, spec in (("directory", "realloc:8"),
                        ("block", "malloc:65552")):
        expect_exact(
            f"default arena try_alloc {label} OOM",
            execute(arena_output, artifacts, interposer, spec,
                    report_size=4),
            arena_failed,
            ARENA_REPORT,
        )
        executions += 1

    for label, source, spec, fatal in ABORT_CASES:
        output = artifacts / f"default-{label}-oom-abort.exe"
        build(claw, source, output, artifacts)
        result = execute(output, artifacts, interposer, spec)
        require(
            result.returncode == -signal.SIGABRT
            and result.stdout == ""
            and result.stderr == fatal,
            f"default {label} abort mismatch: rc={result.returncode} "
            f"stdout={result.stdout!r} stderr={result.stderr!r}; "
            f"expected SIGABRT and stderr={fatal!r}",
        )
        executions += 1

    print(
        f"[alloc-fault/pass] {executions} exact executions (default backend): "
        "try_push/try_reserve/try_alloc OOM executed, owned payload dropped once, "
        "push/alloc abort pinned"
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (Failure, OSError, subprocess.SubprocessError) as exc:
        print(f"[alloc-fault/fail] {exc}", file=sys.stderr)
        raise SystemExit(1)
