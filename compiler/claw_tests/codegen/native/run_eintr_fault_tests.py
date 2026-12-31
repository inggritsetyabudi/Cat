#!/usr/bin/env python3
"""Execute the std.fs/std.io EINTR retry contract (i67).

The generated program is an ordinary Cat executable using
std.fs. A test-only LD_PRELOAD interposer
(fault_injection/eintr_syscalls.c) fails the first matching
open/read/write/lseek/unlink/close call with -1/EINTR:

- open/read/write/lseek/unlink are retried by std.fs, so the
  output is exactly the uninjected success output;
- close is never retried (on Linux the descriptor is already
  released when close reports EINTR, so a retry could close a
  reused descriptor), so the output reports
  close_failed(4), category interrupted, and the remove still
  succeeds;
- std.io (i67 union) retries an interrupted stdin read and
  marker stdout write the same way, and its closed-descriptor
  tail pins read_failed(9)/write_failed(9) code capture;
- std.io buffered streams (i70) retry the same way: the
  BufferedReader refill read and the BufferedWriter flush
  write (the marker text, flushed explicitly) each survive
  two consecutive interruptions with the exact success
  output.

Both profiles (debug and release) run every case exact.
Linux/glibc only: LD_PRELOAD interposition is the mechanism.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
FIXTURES = HERE / "fixtures"
INTERPOSER_SOURCE = HERE / "fault_injection" / "eintr_syscalls.c"
SOURCE = FIXTURES / "revise_std_fs_eintr_native.cat"
IO_SOURCE = FIXTURES / "revise_std_io_eintr_native.cat"
BUFFERED_SOURCE = FIXTURES / "revise_std_io_buffered_native.cat"
SUCCESS = (
    "create=ok\nwrite=5\nsize=5\nclose=ok\n"
    "open=ok\nread=hello\nclose2=ok\nremove=ok\n"
)
CLOSE_INTERRUPTED = (
    "create=ok\nwrite=5\nsize=5\n"
    "close=close_failed(4) category=interrupted\n"
    "open=ok\nread=hello\nclose2=ok\nremove=ok\n"
)
RETRIED = ("open", "write", "lseek", "read", "unlink")
IO_SUCCESS = (
    "i67-eintr-io\nstdin-len=6\n"
    "stdin-closed=read_failed(9) category=other\n"
)
IO_STDERR = "stdout-closed=write_failed(9) category=other\n"
BUFFERED_SUCCESS = (
    "i67-eintr-io\nline len=5 sum=532 text=hello\n"
)


class Failure(Exception):
    pass


def run(argv: list[object], *, env: dict[str, str] | None = None,
        cwd: Path, input_text: str | None = None,
        ) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(arg) for arg in argv],
        cwd=str(cwd),
        env=env,
        input=input_text,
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
    raise Failure("no C compiler found to build the EINTR interposer")


def build(claw: Path, output: Path, artifacts: Path,
          release: bool, source: Path = SOURCE) -> None:
    argv: list[object] = [claw, "build"]
    if release:
        argv.append("--release")
    argv += [source, output]
    result = run(argv, cwd=artifacts)
    require(
        result.returncode == 0 and output.is_file(),
        f"build failed (release={release}): "
        f"rc={result.returncode}\n{result.stdout}{result.stderr}",
    )


def execute(output: Path, artifacts: Path, interposer: Path,
            spec: str | None, input_text: str | None = None,
            extra_env: dict[str, str] | None = None,
            ) -> subprocess.CompletedProcess[str]:
    env = dict(os.environ)
    if extra_env:
        env.update(extra_env)
    env.pop("CLAW_TEST_EINTR", None)
    env.pop("LD_PRELOAD", None)
    if spec is not None:
        env["LD_PRELOAD"] = str(interposer)
        env["CLAW_TEST_EINTR"] = spec
    return run([output], env=env, cwd=artifacts,
               input_text=input_text)


def expect_exact(label: str, result: subprocess.CompletedProcess[str],
                 stdout: str, stderr: str = "") -> None:
    require(
        (result.returncode, result.stdout, result.stderr)
        == (0, stdout, stderr),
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
        print("[eintr-fault/skip] LD_PRELOAD interposition is Linux-only")
        return 0

    claw = args.compiler.resolve() if args.compiler else compiler_from_env()
    artifacts = (args.artifacts or HERE / "artifacts" / "eintr-fault").resolve()
    artifacts.mkdir(parents=True, exist_ok=True)
    cc = find_cc(args.cc)

    interposer = artifacts / "eintr_syscalls.so"
    compiled = run(
        [cc, "-shared", "-fPIC", "-O2", "-Wall", "-Wextra", "-Werror",
         INTERPOSER_SOURCE, "-o", interposer, "-ldl"],
        cwd=artifacts,
    )
    require(
        compiled.returncode == 0 and interposer.is_file(),
        f"EINTR interposer build failed: "
        f"{compiled.stdout}{compiled.stderr}",
    )

    executions = 0
    for profile, release in (("debug", False), ("release", True)):
        output = artifacts / f"std-fs-eintr-{profile}.exe"
        build(claw, output, artifacts, release)
        expect_exact(f"{profile} control",
                     execute(output, artifacts, interposer, None),
                     SUCCESS)
        executions += 1
        for name in RETRIED:
            # Two consecutive interruptions: the retry loop, not
            # a single retry, is the contract.
            expect_exact(f"{profile} {name} EINTR x2 retried",
                         execute(output, artifacts, interposer,
                                 f"{name}:2"),
                         SUCCESS)
            executions += 1
        expect_exact(f"{profile} close EINTR reported, not retried",
                     execute(output, artifacts, interposer, "close"),
                     CLOSE_INTERRUPTED)
        executions += 1
        io_output = artifacts / f"std-io-eintr-{profile}.exe"
        build(claw, io_output, artifacts, release, IO_SOURCE)
        expect_exact(f"{profile} std.io control",
                     execute(io_output, artifacts, interposer, None,
                             input_text="hello\n"),
                     IO_SUCCESS, IO_STDERR)
        executions += 1
        for name in ("stdin", "stdout"):
            expect_exact(f"{profile} std.io {name} EINTR x2 retried",
                         execute(io_output, artifacts, interposer,
                                 f"{name}:2", input_text="hello\n"),
                         IO_SUCCESS, IO_STDERR)
            executions += 1
        # revise_std_io_buffered_native.cat mode "eintr": the
        # refill read and flush write retry like the
        # unbuffered surface above.
        buffered_output = artifacts / f"std-io-buffered-eintr-{profile}.exe"
        build(claw, buffered_output, artifacts, release, BUFFERED_SOURCE)
        buffered_env = {"CAT_I70_MODE": "eintr"}
        expect_exact(f"{profile} std.io buffered control",
                     execute(buffered_output, artifacts, interposer,
                             None, input_text="hello\n",
                             extra_env=buffered_env),
                     BUFFERED_SUCCESS)
        executions += 1
        for name in ("stdin", "stdout"):
            expect_exact(
                f"{profile} std.io buffered {name} EINTR x2 retried",
                execute(buffered_output, artifacts, interposer,
                        f"{name}:2", input_text="hello\n",
                        extra_env=buffered_env),
                BUFFERED_SUCCESS)
            executions += 1

    print(
        f"[eintr-fault/pass] {executions} exact executions "
        "(debug+release): open/write/lseek/read/unlink and "
        "std.io stdin/stdout (unbuffered and buffered) EINTR "
        "retried, close EINTR "
        "reported as close_failed(4), std.io closed "
        "descriptors as read_failed(9)/write_failed(9)"
    )
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (Failure, OSError, subprocess.SubprocessError) as exc:
        print(f"[eintr-fault/fail] {exc}", file=sys.stderr)
        raise SystemExit(1)
