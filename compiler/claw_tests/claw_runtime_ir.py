#!/usr/bin/env python3
"""Shared Fase 3 relink helpers: IR runtime text + LLVM 23 clang probe.

The C runtime is retired. Suites that relink a program ``.ll`` (sanitizer
or O0/O2 verification) link it against ``runtime-ir.ll`` instead: the IR
runtime text written by the ``claw-runtime-ir`` helper executable that
ships beside ``claw`` in a product build (``claw-runtime-ir <path>``).

``CLAW_RUNTIME_IR`` overrides generation: a value ending in ``.ll`` is a
pre-generated runtime-ir file used as-is; any other value is the helper
executable to run. Without the override, a missing helper is a hard
failure -- relink coverage must not silently drop.

Relink clang must parse LLVM 23 IR, so candidates are probed with
current-dialect IR (``nuw`` GEP), not just a C hello-world: an older
clang links the C probe but cannot parse the program/runtime IR.
``CLAW_SANITIZER_CLANG`` pins one candidate (e.g. the LLVM SDK clang in
CI); a pinned candidate that fails the probe is a hard failure, never a
silent fallthrough to a different clang.
"""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

# Current-dialect IR: `nuw` on GEP is LLVM 23 spelling; older clang
# rejects it, which is exactly the discrimination the probe needs.
PROBE_IR = (
    "define i32 @main() {\n"
    "  %p = alloca i32\n"
    "  %q = getelementptr inbounds nuw i32, ptr %p, i32 0\n"
    "  store i32 0, ptr %q\n"
    "  ret i32 0\n"
    "}\n"
)
SAN_FLAGS = ["-fsanitize=address,undefined,leak", "-fno-omit-frame-pointer"]


class RelinkFailure(RuntimeError):
    pass


def runtime_ir(claw: Path, dest_dir: Path) -> Path:
    """Return a runtime-ir.ll for relinking against `claw`'s program IR."""
    override = os.environ.get("CLAW_RUNTIME_IR")
    if override:
        path = Path(override)
        if override.endswith(".ll"):
            if not path.is_file():
                raise RelinkFailure(
                    f"CLAW_RUNTIME_IR={override} is not a file")
            return path.resolve()
        helper = path
    else:
        helper = claw.resolve().parent / (
            "claw-runtime-ir.exe" if os.name == "nt" else "claw-runtime-ir")
        if not helper.is_file():
            raise RelinkFailure(
                f"claw-runtime-ir helper missing beside claw: {helper} "
                "(product build ships it; set CLAW_RUNTIME_IR to a "
                "pre-generated runtime-ir.ll or helper path)")
    dest_dir.mkdir(parents=True, exist_ok=True)
    output = dest_dir / "runtime-ir.ll"
    result = subprocess.run([str(helper), str(output)], text=True,
                            capture_output=True, timeout=120, check=False)
    if result.returncode != 0 or not output.is_file() or not output.stat().st_size:
        raise RelinkFailure(
            f"claw-runtime-ir failed to write {output}: "
            f"rc={result.returncode}\n{result.stdout}{result.stderr}")
    return output


def _candidates() -> tuple[list[str], bool]:
    override = os.environ.get("CLAW_SANITIZER_CLANG")
    if override:
        return [override], True
    names = [f"clang-{n}" for n in range(23, 13, -1)] + ["clang"]
    found: list[str] = []
    for name in names:
        path = shutil.which(name)
        if path and path not in found:
            found.append(path)
    return found, False


def _probe(clang: str, flags: list[str]) -> tuple[bool, str]:
    with tempfile.TemporaryDirectory(prefix="claw-clang-probe-") as tmp:
        probe = Path(tmp) / "probe.exe"
        result = subprocess.run(
            [clang, *flags, "-x", "ir", "-", "-o", str(probe)],
            input=PROBE_IR, text=True, capture_output=True, timeout=60,
            check=False)
        if result.returncode != 0:
            return False, result.stderr
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=1:halt_on_error=1",
                   UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
        run = subprocess.run([str(probe)], env=env, text=True,
                             capture_output=True, timeout=60, check=False)
        if run.returncode != 0 or run.stderr:
            return False, run.stderr
    return True, ""


def ir_clang() -> str:
    """First clang that parses LLVM 23 IR; hard failure if none."""
    candidates, pinned = _candidates()
    errors = []
    for candidate in candidates:
        ok, error = _probe(candidate, [])
        if ok:
            return candidate
        errors.append(f"{candidate}: {error.strip().splitlines()[-1] if error.strip() else 'probe failed'}")
    raise RelinkFailure(
        "no clang that parses LLVM 23 IR found for relink "
        f"({'CLAW_SANITIZER_CLANG pinned' if pinned else 'probed clang-23..clang'}); "
        "install clang 23 or set CLAW_SANITIZER_CLANG to the LLVM SDK clang. "
        + "; ".join(errors))


def sanitizer_clang() -> str | None:
    """First clang that parses LLVM 23 IR and links ASan/UBSan/LSan.

    Returns None when no candidate has a working sanitizer runtime;
    the caller decides whether that is a hard failure (Linux) or an
    explicit skip (parked Windows). A pinned CLAW_SANITIZER_CLANG that
    fails is always a hard failure.
    """
    candidates, pinned = _candidates()
    errors = []
    for candidate in candidates:
        ok, error = _probe(candidate, SAN_FLAGS)
        if ok:
            return candidate
        errors.append(f"{candidate}: {error.strip().splitlines()[-1] if error.strip() else 'probe failed'}")
    if pinned:
        raise RelinkFailure(
            "CLAW_SANITIZER_CLANG does not parse LLVM 23 IR with "
            "ASan/UBSan/LSan: " + "; ".join(errors))
    return None


if __name__ == "__main__":
    # Manual check: python3 compiler/claw_tests/claw_runtime_ir.py [claw]
    try:
        print("ir clang:", ir_clang())
        print("sanitizer clang:", sanitizer_clang())
        if len(sys.argv) > 1:
            with tempfile.TemporaryDirectory() as tmp:
                print("runtime-ir:", runtime_ir(Path(sys.argv[1]), Path(tmp)))
    except RelinkFailure as exc:
        print(f"relink helper check failed: {exc}", file=sys.stderr)
        raise SystemExit(1)
