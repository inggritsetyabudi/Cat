#!/usr/bin/env python3
"""Integration checks for the only native backend (llvm-direct-lld).

The backend must build admitted fixtures with a runtime object emitted
from IR by Claw itself and in-process LLD: PATH contains only spy wrappers for external compiler
and linker tools, and any spy invocation fails the test. Link failure and
admission rejection must leave a prior executable byte-identical.
"""
from __future__ import annotations

import argparse
import json
import struct
import os
from pathlib import Path
import shutil
import subprocess
import sys
from typing import Any

HERE = Path(__file__).resolve().parent
FIXTURES = HERE / "fixtures"

# Representative admitted fixtures: scalar, ownership, iteration, builtin,
# foreign c wrappers, and wide-integer print through the IR runtime.
CASES = {
    "single-file": (FIXTURES / "revise_single_file.cat", "3\n"),
    "tuples": (FIXTURES / "revise_tuples.cat",
               "42\n42\n42\n42\n42\n42\n42\nfloat-ok\n"),
    "string-owner": (
        FIXTURES / "revise_string_owner.cat",
        "static literal\nstatic literal\nstatic literal\nstatic literal\n"
        "static literal\nowned return\nowned return\nowned return\n\u00e9\n"),
    "try-contract": (FIXTURES / "revise_try_contract.cat",
                     "37\nstep-failed\n-1\n37\nstep-failed\n41\n"),
    "scan-reentry": (FIXTURES / "revise_scan_reentry.cat",
                     "97\n98\n10\n20\n30\n0\n7\n1\n8\n97\n98\n10\n20\n30\n0\n7\n1\n8\n"
                     "15\n16\n120\n121\n25\n26\n120\n121\n"),
    "builtin-string-span": (
        FIXTURES / "revise_builtin_string_span.cat",
        "5\nfalse\n5\n0\ntrue\n1\n17\ntrue\ntrue\ntrue\ntrue\nfalse\n"),
    "foreign-c-wrappers": (
        FIXTURES / "revise_foreign_c_wrappers" / "main.cat",
        "42\n123456789\ntrue\nfalse\n65\n7\n"),
    # PRD `foreign c` scalar signatures in code, called only
    # inside `raw { }`; libc resolves through the in-process LLD
    # link line, spy PATH stays empty.
    "foreign-c-scalar": (
        FIXTURES / "revise_foreign_c_scalar.cat",
        "42\n123456789\ntrue\nfalse\n65\n16777216\ntrue\n71876166\n1\n3\n4\n"),
    "print-wide-integers": (
        FIXTURES / "revise_print_wide_integers.cat",
        "-12345678901234567890|170141183460469231731687303715884105727\n"
        "0|340282366920938463463374607431768211455\n-1\n"
        "170141183460469231731687303715884105728\n"),
    # Cheap-REJECTED slice representatives through LLD + IR runtime.
    "duplicate-binding-branches": (
        FIXTURES / "revise_duplicate_binding_branches.cat",
        "even\nodd\neven\n20\n10\nyes\n1\nno\n2\n"),
    "float-zero-exponent": (
        FIXTURES / "revise_float_zero_exponent.cat",
        "float-zero-exponent-ok\n100\n2.5\n"),
    "ref-scalar-borrow": (
        FIXTURES / "revise_ref_scalar_borrow.cat",
        "41\n41\n41\n41\n123456789\n3.5\ntrue\n65\n41\n"),
    # View + ref[s] slice representatives through LLD + IR runtime.
    "view-shape": (FIXTURES / "revise_view_shape_scope.cat", "hello\n"),
    "scope-refs": (FIXTURES / "revise_scope_refs.cat", "scope\n"),
    "view-refs-edge": (
        FIXTURES / "revise_view_refs_edge.cat",
        "alpha\n5\nfalse\ntrue\n41\n7\n8\n10\nalpha\n41\nalpha\n"
        "beta\nalpha\nalpha\nafter\n"),
    "vec-literal": (FIXTURES / "revise_vec_literal.cat",
                    "1\n2\n3\n3\n3\nfalse\n10\n30\n60\n3\n20\n60\n0\n0\ntrue\n0\n0\n3\n7\n9\n4\n5\n42\n0\n18\n2\n12\n3\n2\n41\n2\n1\n2\n3\n3\n"),
    "vec-plain-scalars": (FIXTURES / "revise_vec_plain_scalars.cat",
                    "3\n3\n10000000000\n10000000014\n7\n10000000014\n4\n3\n0.25\n4\n4\n"
                    "true\nfalse\n2\ntrue\n97\n122\n97\n98\n122\n1\n"
                    "18446744073709551615\n1\n"
                    "170141183460469231731687303715884105727\n-1\n4\n42\n19\n4\n"),
    "span-float64-vec-len-param": (
        FIXTURES / "revise_span_float64_vec_len_param.cat",
        "3.75\n0.25\n1.5\n3\n2.25\n0.25\n6\n3\n2\n4\n0\n3\n2.5\n2.5\n2.5\n"),
    "borrowed-nested-field": (
        FIXTURES / "revise_borrowed_nested_field.cat",
        "7\n8\n42\nleft\nleft\n5\n20\n2\n15\n3\n30\n7\nright\n9\n"),
    "vec-span-return": (FIXTURES / "revise_vec_span_return.cat",
                        "1\n3\n3\n6\n"),
    "vec-push-pop": (FIXTURES / "revise_vec_push_pop.cat",
                     "0\ntrue\n10\ntrue\n1\n10\n55\n10\n9\n8\n99\nstored\n10\n100\n"
                     "7\nempty\n0\n8\n2\n250\n4\n4\n10000000005\n5\n3.75\n2.25\n"
                     "3\n1000\n2\n2\n2\n3\n6\n3\n2\n2\n20\n20\n1\n10\n"),
    # Arena heap slice (experimental) through LLD + IR runtime.
    "arena": (FIXTURES / "revise_arena.cat", "100\n200\n300\n"),
    "same-name-cross-module": (
        HERE / ".." / ".." / "semantic" / "fixtures" /
        "revise_same_name_cross_module",
        "1\n22\n5\n5\n4\n7\n10\n30\n1\n102\n111\n222\n"),
    # Arena final observability/recursion/collections (19 Des 2026):
    # ArenaError pick cases, recursive Arena[Node]/Anchor drop,
    # Id[T] stored in Array/Vec/Span.
    "arena-error-cases": (
        HERE / ".." / ".." / "semantic" / "fixtures" / "arena_final" / "revise_arena_final_error_cases.cat",
        "10\n2\nforeign-mut\nstale\n1\n30\n"),
    "arena-recursive-drop": (
        HERE / ".." / ".." / "semantic" / "fixtures" / "arena_final" / "revise_arena_final_recursive_drop.cat",
        "grandchild\nfirst\nsecond\nparent\nsibling\n2\n0\n"
        "fresh\n"),
    "arena-id-collections": (
        HERE / ".." / ".." / "semantic" / "fixtures" / "arena_final" / "revise_arena_final_id_collections.cat",
        "10\n30\nsame\n0\n10\n1\n30\n40\n30\n3\n30\n30\n30\n20\n30\n"
        "3\n20\n30\n20\n30\n0\ntrue\n2\n30\n30\n10\n"),
    # Dead user function (2027-01-01): CAT0301 is a warning in
    # every profile, so this builds debug and release; the
    # marker assertions below prove LLVM DCE drops the dead
    # function from the release binary while debug keeps it.
    "dead-fn-dce": (
        FIXTURES / "revise_dead_fn_dce.cat", "alive\n"),
    "arena-heap": (
        FIXTURES / "revise_arena_heap.cat",
        "100\n101\n111\nreset-done\n333\n444\n555\n666\n777\n7\n42\n7\n"
        "10\n20\n30\n123\ntrue\n65\n3.5\n1\n"
        "170141183460469231731687303715884105727\n"
        "1000\n199990000\narena-heap-ok\n"),
}
RELEASE_CASES = ("single-file", "string-owner", "foreign-c-wrappers",
                 "foreign-c-scalar", "arena-heap", "dead-fn-dce")
SPY_TOOLS = ("clang", "clang++", "gcc", "g++", "cc", "c++", "ld", "ld.lld",
             "lld", "as", "ar", "ranlib", "objcopy")


class Failure(Exception):
    pass


class Runner:
    def __init__(self, artifacts: Path) -> None:
        self.artifacts = artifacts
        self.artifacts.mkdir(parents=True, exist_ok=True)
        self.spy_dir = artifacts / "spy-bin"
        self.spy_dir.mkdir(exist_ok=True)
        self.spy_log = artifacts / "spy-invocations.log"
        self.spy_log.write_text("")
        for tool in SPY_TOOLS:
            spy = self.spy_dir / tool
            spy.write_text(
                "#!/bin/sh\n"
                f"echo \"{tool} $*\" >> \"{self.spy_log}\"\n"
                "echo 'spy: external tool invocation is forbidden' >&2\n"
                "exit 99\n")
            spy.chmod(0o755)
        self.env = dict(os.environ)
        # PATH without any real compiler/linker: only the spies resolve.
        self.env["PATH"] = str(self.spy_dir)
        self.results: dict[str, Any] = {"cases": {}, "sentinels": {}}

    def run(self, args: list[object], **kwargs: Any) -> subprocess.CompletedProcess[str]:
        return subprocess.run([str(a) for a in args], env=self.env,
                              text=True, capture_output=True, timeout=120, **kwargs)

    def check_spy(self, where: str) -> None:
        invoked = self.spy_log.read_text()
        if invoked:
            raise Failure(f"external tool invoked during {where}:\n{invoked}")

    def build(self, claw: Path, source: Path, output: Path,
              release: bool = False) -> subprocess.CompletedProcess[str]:
        # One backend, no selection flag.
        args: list[object] = [claw, "build"]
        if release:
            args.append("--release")
        args += [source, output]
        return self.run(args)


def check_elf(runner: Runner, binary: Path) -> None:
    readelf = shutil.which("readelf")
    if readelf is None:
        runner.results["elf"] = "readelf unavailable; interpreter/NEEDED unchecked"
        return
    out = subprocess.run([readelf, "-l", "-d", str(binary)],
                         text=True, capture_output=True, timeout=30)
    if out.returncode != 0:
        raise Failure(f"readelf failed for {binary}: {out.stderr}")
    if "Requesting program interpreter: /lib64/ld-linux-x86-64.so.2" not in out.stdout:
        raise Failure(f"unexpected interpreter for {binary}:\n{out.stdout}")
    if "Shared library: [libc.so.6]" not in out.stdout:
        raise Failure(f"libc.so.6 NEEDED missing for {binary}:\n{out.stdout}")
    runner.results["elf"] = "interpreter /lib64/ld-linux-x86-64.so.2, NEEDED libc.so.6"



def elf_section_names(binary: Path) -> set[str]:
    """Section names from the ELF64 header alone (no readelf needed)."""
    data = binary.read_bytes()
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        raise Failure(f"{binary} is not a little-endian ELF64 file")
    shoff = struct.unpack_from("<Q", data, 0x28)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 0x3A)
    if shoff == 0 or shentsize < 64 or shnum == 0 or shstrndx >= shnum:
        raise Failure(f"{binary} has no usable section header table")
    headers = []
    for index in range(shnum):
        offset = shoff + index * shentsize
        name_at = struct.unpack_from("<I", data, offset)[0]
        sh_offset, sh_size = struct.unpack_from("<QQ", data, offset + 0x18)
        headers.append((name_at, sh_offset, sh_size))
    _, str_offset, str_size = headers[shstrndx]
    strings = data[str_offset:str_offset + str_size]
    names = set()
    for name_at, _, _ in headers:
        end = strings.find(b"\x00", name_at)
        names.add(strings[name_at:end].decode())
    return names

def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", required=True, type=Path)
    parser.add_argument("--artifacts", required=True, type=Path)
    args = parser.parse_args()
    claw = args.compiler.resolve()
    runner = Runner(args.artifacts.resolve())
    try:
        for name, (source, expected) in CASES.items():
            for mode in ("debug", "release") if name in RELEASE_CASES else ("debug",):
                output = runner.artifacts / f"lld-{mode}-{name}.exe"
                result = runner.build(claw, source, output, release=mode == "release")
                runner.check_spy(f"{mode}/{name} build")
                if result.returncode != 0:
                    raise Failure(f"{mode}/{name} build failed:\n{result.stdout}{result.stderr}")
                run = runner.run([output])
                if run.returncode != 0 or run.stdout != expected or run.stderr:
                    raise Failure(
                        f"{mode}/{name} run mismatch: rc={run.returncode} "
                        f"stdout={run.stdout!r} expected={expected!r} stderr={run.stderr!r}")
                runner.results["cases"][f"{mode}/{name}"] = "exact"
        check_elf(runner, runner.artifacts / "lld-debug-single-file.exe")

        # Release whole-program LLVM (25 Des 2026): program+runtime
        # merge into one module, internalize except the audited
        # preserve list, globaldce + O2, function/data sections and
        # LLD --gc-sections. Unreachable runtime helpers must be gone
        # from a scalar release binary, the stack guard must survive
        # (its fatal message; install/handler may inline into main,
        # so the symbol name is not the root proof -- the stack
        # guard suite proves the behaviour), and debug keeps the
        # full separate runtime. This is backend DCE, distinct from
        # Cat's CAT0301 frontend dead-code diagnostic, which is
        # a warning in every profile and never rejects a build:
        # the dead-fn-dce case carries an unused private function
        # whose unique marker must survive in debug and be gone
        # from the release binary (user-code DCE, not just
        # unreachable runtime helpers).
        dead_release = (runner.artifacts
                        / "lld-release-dead-fn-dce.exe").read_bytes()
        dead_debug = (runner.artifacts
                      / "lld-debug-dead-fn-dce.exe").read_bytes()
        if b"dead-fn-marker-i74" in dead_release:
            raise Failure("release binary kept the dead user function")
        if b"dead-fn-marker-i74" not in dead_debug:
            raise Failure("debug binary lost the dead user function")
        if b"alive" not in dead_release:
            raise Failure("release dead-fn-dce binary lost live code")
        release_bytes = (runner.artifacts / "lld-release-single-file.exe").read_bytes()
        debug_bytes = (runner.artifacts / "lld-debug-single-file.exe").read_bytes()
        for dropped in (b"claw.runtime.arena.new", b"claw.runtime.string.alloc",
                        b"claw.runtime.closure.alloc"):
            if dropped in release_bytes:
                raise Failure(f"release whole-program kept unreachable {dropped!r}")
            if dropped not in debug_bytes:
                raise Failure(f"debug binary unexpectedly dropped {dropped!r}")
        if b"fatal: stack overflow" not in release_bytes:
            raise Failure("release whole-program dropped the stack guard")
        if b"claw.runtime.stack_guard.install" not in debug_bytes:
            raise Failure("debug binary lost the stack guard install root")
        # Preserve-list proof on the release objects themselves:
        # the only defined global symbols may be `main` (CRT root)
        # and the stack guard install root; every other Cat/runtime
        # definition is internalized (local) or globaldce'd away,
        # and foreign c declarations stay undefined for LLD/libc.
        nm = shutil.which("nm")
        if nm is None:
            runner.results["release-whole-program"] = (
                "unreachable runtime dropped, stack guard kept; "
                "nm unavailable, preserve list unchecked")
        else:
            for case in ("single-file", "string-owner", "arena-heap",
                         "foreign-c-scalar", "dead-fn-dce"):
                obj = runner.artifacts / f"lld-release-{case}.exe.cat.o"
                out = subprocess.run([nm, str(obj)], text=True,
                                     capture_output=True, timeout=30)
                if out.returncode != 0:
                    raise Failure(f"nm failed for {obj}: {out.stderr}")
                defined_global = set()
                undefined = set()
                for line in out.stdout.splitlines():
                    parts = line.split()
                    if len(parts) == 3 and parts[1] in "TDBR":
                        defined_global.add(parts[2])
                    elif len(parts) == 2 and parts[0] == "U":
                        undefined.add(parts[1])
                allowed = {"main", "claw.runtime.stack_guard.install"}
                if not defined_global <= allowed or "main" not in defined_global:
                    raise Failure(
                        f"release {case} object global symbols "
                        f"{sorted(defined_global)} exceed preserve list")
                if case == "foreign-c-scalar" and not (
                        {"getauxval", "rand", "srand"} <= undefined):
                    raise Failure(
                        "release foreign-c-scalar object lost foreign "
                        f"undefined symbols: {sorted(undefined)}")
            runner.results["release-whole-program"] = (
                "unreachable runtime dropped, stack guard kept, "
                "object globals within preserve list, foreign undefined")


        # Release strip (ratified 28 Dec 2026): release links with
        # LLD --strip-all and .comment -- kept by LLD even under
        # --strip-all -- is removed in-process, so no .symtab,
        # .strtab or .comment survives; the build-id note,
        # .eh_frame/.eh_frame_hdr, .dynsym and the .claw.artifact
        # identity section stay. Debug is not stripped at all.
        # The spy PATH above already proves no external objcopy ran.
        for case in RELEASE_CASES:
            sections = elf_section_names(
                runner.artifacts / f"lld-release-{case}.exe")
            for gone in (".symtab", ".strtab", ".comment"):
                if gone in sections:
                    raise Failure(
                        f"release {case} kept {gone} after strip: "
                        f"{sorted(sections)}")
            for kept in (".note.gnu.build-id", ".eh_frame",
                         ".eh_frame_hdr", ".dynsym", ".claw.artifact"):
                if kept not in sections:
                    raise Failure(
                        f"release {case} lost {kept} to strip: "
                        f"{sorted(sections)}")
        debug_sections = elf_section_names(
            runner.artifacts / "lld-debug-single-file.exe")
        for kept in (".symtab", ".strtab", ".comment",
                     ".note.gnu.build-id", ".eh_frame"):
            if kept not in debug_sections:
                raise Failure(
                    f"debug single-file lost {kept}; debug must not "
                    f"strip: {sorted(debug_sections)}")
        runner.results["release-strip"] = (
            "release: no .symtab/.strtab/.comment, build-id + "
            "eh_frame + dynsym + claw.artifact kept; debug unstripped")

        # The only backend: plain `claw build`, no selection flag.
        # PATH holds only spies, so any external clang/linker use fails.
        for name in ("single-file", "string-owner", "foreign-c-wrappers",
                     "view-refs-edge", "arena", "arena-heap"):
            source, expected = CASES[name]
            output = runner.artifacts / f"default-{name}.exe"
            result = runner.run([claw, "build", source, output])
            runner.check_spy(f"default/{name} build")
            if result.returncode != 0:
                raise Failure(f"default/{name} build failed:\n{result.stdout}{result.stderr}")
            if not Path(str(output) + ".cat.o").is_file():
                raise Failure(f"default/{name} omitted the direct object artifact")
            run = runner.run([output])
            if run.returncode != 0 or run.stdout != expected or run.stderr:
                raise Failure(f"default/{name} run mismatch: rc={run.returncode} "
                              f"stdout={run.stdout!r} expected={expected!r}")
            runner.results["cases"][f"default/{name}"] = "exact"

        # Usage offers no backend-selection flag at all: one backend,
        # one spelling (`claw build [--release] [input] [output]`).
        usage = runner.run([claw, "--help"])
        if usage.returncode != 0 or usage.stderr:
            raise Failure(f"--help must succeed on stdout only:\n{usage.stdout}{usage.stderr}")
        if "--native-backend" in usage.stdout:
            raise Failure(f"usage still offers a backend flag:\n{usage.stdout}")
        if "claw build [--release] [input] [output]" not in usage.stdout:
            raise Failure(f"usage does not name the one build form:\n{usage.stdout}")
        if "\x1b" in usage.stdout:
            raise Failure("piped --help must be plain text, no escapes")

        # Link failure sentinel: a `foreign c` signature naming a
        # symbol no library provides must fail in LLD, name the
        # symbol, and leave the prior executable byte-identical.
        # The claw.toml beside it holds configuration only.
        missing = runner.artifacts / "missing-symbol"
        missing.mkdir(exist_ok=True)
        (missing / "claw.toml").write_text(
            '[project]\nname = "missing_symbol"\nversion = "0.1.0"\nedition = "0.3"\n\n'
            '[dependencies]\n')
        (missing / "main.cat").write_text(
            "foreign c {\n"
            "    fn missing_symbol_xyz_qq(value: Int32) -> Int32\n"
            "}\n\n"
            "fn probe(value: Int32) -> Int32 {\n"
            "    raw {\n        return missing_symbol_xyz_qq(value)\n    }\n}\n\n"
            "fn main() {\n    println(probe(1))\n}\n")
        sentinel = runner.artifacts / "lld-link-failure.exe"
        sentinel.write_bytes(b"sentinel-executable-bytes")
        sentinel.with_suffix(".ll").unlink(missing_ok=True)
        result = runner.build(claw, missing / "main.cat", sentinel)
        runner.check_spy("link-failure build")
        if result.returncode == 0:
            raise Failure("missing-symbol build unexpectedly succeeded")
        if sentinel.read_bytes() != b"sentinel-executable-bytes":
            raise Failure("link failure overwrote the prior executable")
        if "missing_symbol_xyz_qq" not in result.stdout + result.stderr:
            raise Failure(f"link diagnostic does not name the symbol:\n{result.stdout}{result.stderr}")
        if sentinel.with_suffix(".ll").exists():
            raise Failure("link failure left a sibling .ll behind")
        if "claw llvm" not in result.stderr or "> output.ll" not in result.stderr:
            raise Failure(f"link failure must tutor on-demand IR:\n{result.stderr}")
        runner.results["sentinels"]["link-failure"] = \
            "prior executable byte-identical, no .ll, claw llvm tutored"

        # Admission rejection sentinel: an untyped dependency call
        # (no signature anywhere; claw.toml declares none) stays
        # rejected by name before any artifact is written, with no
        # external tool involved.
        rejected = runner.artifacts / "lld-rejected.exe"
        rejected_sentinels = {rejected: b"sentinel-executable-bytes",
                              rejected.with_suffix(".ll"): b"sentinel-ll-bytes",
                              Path(str(rejected) + ".cat.o"): b"sentinel-object-bytes"}
        for path, data in rejected_sentinels.items():
            path.write_bytes(data)
        result = runner.build(
            claw, FIXTURES / "revise_foreign_raw_rejected" / "main.cat", rejected)
        runner.check_spy("rejected build")
        if result.returncode == 0:
            raise Failure("raw foreign fixture unexpectedly succeeded via llvm-direct-lld")
        if "raw-only or opaque external call 'abs' is not supported by " \
                "the native backend yet" not in \
                result.stdout + result.stderr:
            raise Failure("unsupported-program diagnostic not pinned:\n"
                          f"{result.stdout}{result.stderr}")
        for path, data in rejected_sentinels.items():
            if path.read_bytes() != data:
                raise Failure(f"unsupported-program rejection overwrote prior artifact {path}")
        runner.results["sentinels"]["admission-rejection"] = "prior artifacts byte-identical"

        # Staging is unique: a pre-existing user file with the old
        # predictable staging name survives, a symlinked sibling .ll
        # is left completely untouched (builds write no .ll), and a
        # prior 0600 explicitly-named executable keeps its mode.
        guarded = runner.artifacts / "guarded.exe"
        user_staging = Path(str(guarded) + ".claw-link-staging")
        user_staging.write_bytes(b"user file, do not delete\n")
        victim = runner.artifacts / "victim.txt"
        victim.write_bytes(b"victim\n")
        guarded.with_suffix(".ll").unlink(missing_ok=True)
        # Symlink behavior is POSIX-proven only; Windows/MSYS
        # symlink behavior is not live-proven, so the link
        # sentinel is skipped there, never claimed.
        windows_native = os.name == "nt" or sys.platform.startswith(
            ("msys", "cygwin"))
        if not windows_native:
            guarded.with_suffix(".ll").symlink_to(victim)
        guarded.write_bytes(b"prior\n")
        guarded.chmod(0o600)
        source, expected = CASES["single-file"]
        result = runner.run([claw, "build", source, guarded])
        runner.check_spy("guarded build")
        if result.returncode != 0:
            raise Failure(f"guarded build failed:\n{result.stdout}{result.stderr}")
        if user_staging.read_bytes() != b"user file, do not delete\n":
            raise Failure("build deleted a pre-existing staging-named user file")
        if victim.read_bytes() != b"victim\n":
            raise Failure("build wrote through the symlinked .ll")
        if not windows_native and \
                not guarded.with_suffix(".ll").is_symlink():
            raise Failure("build touched the symlinked sibling .ll")
        if guarded.stat().st_mode & 0o777 != 0o700:
            raise Failure("prior 0600 mode not preserved as owner-only 0700: "
                          f"{oct(guarded.stat().st_mode & 0o777)}")
        run = runner.run([guarded])
        if run.returncode != 0 or run.stdout != expected:
            raise Failure(f"guarded run mismatch: rc={run.returncode} stdout={run.stdout!r}")
        runner.results["sentinels"]["staging-unique"] = \
            "user staging file, .ll symlink + target and owner-only mode preserved"

        # Artifact guard: an implicit .cat.o path holding a user
        # file (not a prior ELF object) is refused, sentinel and
        # prior executable byte-identical; a source file named like
        # the old sibling .ll is no longer clobbered either.
        collide = runner.artifacts / "collide"
        collide.mkdir(exist_ok=True)
        (collide / "bar.cat").write_text(
            "fn main() -> Int32 { println(42) return 0 }\n")
        (collide / "bar").write_bytes(b"prior-executable\n")
        (collide / "bar.cat.o").write_bytes(b"user data, not an object\n")
        result = runner.run([claw, "build", collide / "bar.cat", collide / "bar"])
        runner.check_spy("guarded .cat.o build")
        if result.returncode == 0:
            raise Failure("build overwrote a user file at the .cat.o path")
        if "refusing to overwrite" not in result.stderr \
                or "not a prior Claw build artifact" not in result.stderr:
            raise Failure(f".cat.o guard must tutor:\n{result.stderr}")
        if (collide / "bar.cat.o").read_bytes() != b"user data, not an object\n" \
                or (collide / "bar").read_bytes() != b"prior-executable\n":
            raise Failure(".cat.o guard refusal modified a sentinel")
        (collide / "foo.ll").write_text(
            "fn main() -> Int32 { println(7) return 0 }\n")
        result = runner.run([claw, "build", collide / "foo.ll", collide / "foo"])
        runner.check_spy("source named .ll build")
        if result.returncode != 0:
            raise Failure(f"source named foo.ll must build:\n{result.stdout}{result.stderr}")
        if "println(7)" not in (collide / "foo.ll").read_text():
            raise Failure("build replaced the foo.ll source with IR")
        run = runner.run([collide / "foo"])
        if run.returncode != 0 or run.stdout != "7\n":
            raise Failure(f"foo.ll program run mismatch: {run.stdout!r}")
        runner.results["sentinels"]["artifact-guard"] = \
            "user .cat.o refused intact; foo.ll source preserved"

        # No staging file may leak from any build above, success or failure.
        leaked = sorted(
            str(path) for path in runner.artifacts.iterdir()
            if ("claw-link-staging" in path.name and path != user_staging)
            or "claw-runtime-staging" in path.name
            or ".tmp-" in path.name)
        if leaked:
            raise Failure(f"staging files leaked: {leaked}")
        runner.results["sentinels"]["staging"] = "no staging leakage"
    except Failure as exc:
        print(f"[llvm-direct-lld/fail] {exc}", file=sys.stderr)
        return 1
    (runner.artifacts / "llvm-direct-lld-test-results.json").write_text(
        json.dumps(runner.results, indent=2) + "\n")
    print(f"[llvm-direct-lld/pass] {len(runner.results['cases'])} exact runs, "
          f"spy log empty, results in {runner.artifacts / 'llvm-direct-lld-test-results.json'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
