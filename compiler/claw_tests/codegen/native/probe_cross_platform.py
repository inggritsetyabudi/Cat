#!/usr/bin/env python3
"""Cross-platform object/link probe (manual, evidence only).

Measures, from the current host with an explicit LLVM SDK, how far
freestanding object emission and bare LLD linking reach for the
platform-expansion targets, and records the exact full-link blocker
(missing target CRT/sysroot) for each. This is toolchain reach only:
it never claims Windows, macOS, or Linux AArch64 support, which
requires build + run + CI on a real runner of that OS (see
docs/design/platform-expansion.md). Not registered in ctest: it
needs an explicit LLVM SDK bin directory and its full-link step is
expected to fail on a host without the target sysroot.

Usage:
    python3 probe_cross_platform.py --llvm-bin /path/to/llvm/bin
"""
from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

PROBE_C = "int claw_probe_answer(void) { return 42; }\n"
MAIN_C = "int main(void) { return 42; }\n"


def run(argv: list[str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(argv, text=True, capture_output=True,
                          encoding="utf-8", errors="replace", timeout=120)


def check_object(path: Path, kind: str) -> str:
    data = path.read_bytes()
    if kind == "elf-aarch64":
        if data[:4] != b"\x7fELF" or data[4] != 2:
            raise AssertionError(f"{path}: not ELF64")
        machine = int.from_bytes(data[18:20], "little")
        if machine != 183:  # EM_AARCH64
            raise AssertionError(f"{path}: ELF e_machine {machine}, want 183")
        return "ELF64 AArch64"
    if kind in ("coff-x86_64", "coff-arm64"):
        machine = int.from_bytes(data[0:2], "little")
        want = 0x8664 if kind == "coff-x86_64" else 0xAA64
        # IMAGE_FILE_MACHINE_AMD64 / IMAGE_FILE_MACHINE_ARM64
        if machine != want:
            raise AssertionError(
                f"{path}: COFF machine {machine:#x}, want {want:#x}")
        return "COFF x86-64" if kind == "coff-x86_64" else "COFF arm64"
    if kind in ("macho-arm64", "macho-x86_64"):
        if data[:4] != b"\xcf\xfa\xed\xfe":  # MH_MAGIC_64, little-endian
            raise AssertionError(f"{path}: not Mach-O 64")
        cputype = int.from_bytes(data[4:8], "little", signed=True)
        want = 0x0100000C if kind == "macho-arm64" else 0x01000007
        # CPU_TYPE_ARM64 / CPU_TYPE_X86_64
        if cputype != want:
            raise AssertionError(
                f"{path}: Mach-O cputype {cputype:#x}, want {want:#x}")
        return "Mach-O arm64" if kind == "macho-arm64" else "Mach-O x86-64"
    raise AssertionError(f"unknown object kind {kind}")


def bare_link_argv(llvm_bin: Path, target: str, obj: Path, out: Path) -> list[str]:
    if target == "aarch64-unknown-linux-gnu":
        return [str(llvm_bin / "ld.lld"), "-m", "aarch64linux",
                "--entry", "claw_probe_answer", str(obj), "-o", str(out)]
    if target in ("x86_64-w64-windows-gnu", "x86_64-pc-windows-msvc",
                  "aarch64-w64-windows-gnu", "aarch64-pc-windows-msvc"):
        argv = [str(llvm_bin / "lld-link"), "/entry:claw_probe_answer",
                "/subsystem:console"]
        if target.startswith("aarch64"):
            argv.append("/machine:arm64")
        return argv + [str(obj), f"/out:{out}"]
    if target in ("aarch64-apple-darwin", "x86_64-apple-darwin"):
        arch = "arm64" if target.startswith("aarch64") else "x86_64"
        return [str(llvm_bin / "ld64.lld"), "-arch", arch,
                "-e", "_claw_probe_answer",
                "-platform_version", "macos", "14.0", "14.0",
                str(obj), "-o", str(out)]
    raise AssertionError(f"unknown target {target}")


TARGETS = [
    ("aarch64-unknown-linux-gnu", "elf-aarch64"),
    ("x86_64-w64-windows-gnu", "coff-x86_64"),
    ("aarch64-w64-windows-gnu", "coff-arm64"),
    ("x86_64-pc-windows-msvc", "coff-x86_64"),
    ("aarch64-pc-windows-msvc", "coff-arm64"),
    ("aarch64-apple-darwin", "macho-arm64"),
    ("x86_64-apple-darwin", "macho-x86_64"),
]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--llvm-bin", required=True,
                        help="LLVM SDK bin directory (clang, ld.lld, "
                             "lld-link, ld64.lld)")
    parser.add_argument("--work", default=None,
                        help="scratch directory (default: temporary)")
    args = parser.parse_args()
    llvm_bin = Path(args.llvm_bin)
    clang = llvm_bin / "clang"
    if not clang.exists():
        print(f"probe: no clang at {clang}", file=sys.stderr)
        return 2
    version = run([str(clang), "--version"]).stdout.splitlines()[0]
    print(f"host clang: {version}")
    print("evidence only: object + bare-link reach, not platform support")

    failures = 0
    with tempfile.TemporaryDirectory(dir=args.work) as tmp:
        work = Path(tmp)
        (work / "probe.c").write_text(PROBE_C)
        (work / "main.c").write_text(MAIN_C)
        for target, kind in TARGETS:
            obj = work / f"probe-{target}.o"
            result = run([str(clang), f"--target={target}", "-c",
                          str(work / "probe.c"), "-o", str(obj)])
            if result.returncode != 0:
                print(f"{target}: OBJECT FAIL\n{result.stderr}")
                failures += 1
                continue
            try:
                obj_desc = check_object(obj, kind)
            except AssertionError as error:
                print(f"{target}: OBJECT FAIL {error}")
                failures += 1
                continue
            bare = work / f"bare-{target}.out"
            result = run(bare_link_argv(llvm_bin, target, obj, bare))
            if result.returncode != 0 or not bare.exists():
                print(f"{target}: object {obj_desc} OK, BARE LINK FAIL\n"
                      f"{result.stderr}")
                failures += 1
                continue
            full = run([str(clang), f"--target={target}", "-fuse-ld=lld",
                        str(work / "main.c"), "-o",
                        str(work / f"full-{target}.out")])
            if full.returncode == 0:
                blocker = "full link succeeded on this host (sysroot present)"
            else:
                lines = [line for line in full.stderr.splitlines() if line]
                blocker = lines[0] if lines else "full link failed, no stderr"
            print(f"{target}: object {obj_desc} OK, bare link OK "
                  f"({bare.stat().st_size} B), full-link blocker: {blocker}")
    if failures:
        print(f"probe: {failures} target(s) failed object/bare-link reach")
        return 1
    print("probe: object + bare-link reach proven for all targets; "
          "full link still needs each target CRT/sysroot")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
