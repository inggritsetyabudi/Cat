#!/usr/bin/env python3
"""Black-box tests for the native build progress and diagnostic contract.

Successful native builds pin the explicit legacy clang backend; the
product default (llvm-direct-lld) is covered by the ctest suites.
The legacy backend is deprecated (CAT0302): selecting it explicitly
warns once, in both build variants, without changing build behavior.
"""
from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
FIXTURES = HERE.parent / "semantic" / "fixtures"
WINDOWS_NATIVE = os.name == "nt" or sys.platform.startswith(("msys", "cygwin"))


def native_arg(path: Path) -> str:
    """Spell argv paths natively when Python is an MSYS/Cygwin interpreter."""
    if os.name != "nt" and WINDOWS_NATIVE:
        return subprocess.run(["cygpath", "-w", str(path)], capture_output=True,
                              text=True, check=True, timeout=10).stdout.strip()
    return str(path)


def compiler() -> Path:
    configured = os.environ.get("CLAW_EXE")
    candidates = [Path(configured)] if configured else [
        ROOT / "build" / "claw",
        ROOT / "build-ucrt64-clang" / "claw.exe",
        ROOT / "build-ucrt64-clang" / "claw-codex.exe",
    ]
    for candidate in candidates:
        if candidate.is_file() and (os.name == "nt" or os.access(candidate, os.X_OK)):
            return candidate.resolve()
    raise AssertionError("missing compiler executable; set CLAW_EXE")


CLAW = compiler()


def fail(message: str, result: subprocess.CompletedProcess[str] | None = None) -> None:
    if result is not None:
        message += f"\nstdout={result.stdout!r}\nstderr={result.stderr!r}"
    raise AssertionError(message)


def run(*args: str | Path, env: dict[str, str] | None = None,
        executable: Path = CLAW, cwd: Path | None = None) -> subprocess.CompletedProcess[str]:
    argv = [native_arg(executable)] + [native_arg(a) if isinstance(a, Path) else str(a) for a in args]
    # Keep executable= POSIX-spelled for MSYS Python, while native-spelling argv.
    return subprocess.run(argv, executable=str(executable), text=True, cwd=cwd,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, check=False, timeout=120)


def assert_build(result: subprocess.CompletedProcess[str], output: Path, profile: str) -> None:
    if result.returncode != 0:
        fail("native build failed", result)
    if result.stdout != "":
        fail("build status leaked onto stdout", result)
    if not output.is_absolute() or not output.exists():
        fail(f"build did not create absolute output {output}", result)
    if "\r" in result.stderr or "\x1b" in result.stderr:
        fail("redirected status contains carriage returns or ANSI escapes", result)
    summary = r"^Completed `(?:release|\[debug \+ unoptimized\])` build in [0-9]+(?:\.[0-9]+)?s$"
    if not re.search(summary, result.stderr, re.MULTILINE):
        fail(f"missing timed {profile} completion summary", result)
    if f"Output {native_arg(output)}" not in result.stderr:
        fail("completion summary did not report the absolute output path", result)


def assert_stage_contract(stderr: str, modules: tuple[str, ...]) -> None:
    if "\r" in stderr or "\x1b" in stderr:
        raise AssertionError("non-interactive progress must not animate")
    if "Completed" not in stderr:
        raise AssertionError("missing Completed summary")


def assert_no_override(stderr: str) -> None:
    """Real native builds must not need Clang's module-triple override suppression."""
    if "override-module" in stderr.lower() or "overriding the module target triple" in stderr.lower():
        raise AssertionError(f"native build emitted override-module message/diagnostic flag: {stderr!r}")


def assert_native_target(argv: list[str], flag: str, ir_path: Path) -> None:
    if sys.platform.startswith("linux") or WINDOWS_NATIVE:
        targets = [arg for arg in argv if arg.startswith("--target=")]
        if len(targets) != 1:
            raise AssertionError(f"native Clang must receive exactly one --target= argument: {argv!r}")
        ir_paths = [arg for arg in argv if arg.lower().endswith(".ll")]
        if ir_paths != [native_arg(ir_path)]:
            raise AssertionError(f"native Clang argv did not identify the generated IR file: {argv!r}")
        # Use the interpreter-native path for I/O, not the Win32 argv spelling.
        match = re.search(r'^target triple = "([^"]+)"$', ir_path.read_text(encoding="utf-8"), re.MULTILINE)
        if not match or targets[0] != "--target=" + match.group(1):
            raise AssertionError(f"native target did not match generated IR triple: {argv!r}")
    options = [arg for arg in argv if re.fullmatch(r"-O[0-9sz]", arg)]
    if options != [flag]:
        raise AssertionError(f"native profile sent incorrect optimization flags: {argv!r}")


def run_sentinel_builds(root: Path) -> None:
    """Use a copied compiler/runtime fixture to prove genuine Clang warnings survive."""
    sentinel_dir = root / "sentinel compiler"
    runtime_dir = sentinel_dir / "runtime"
    runtime_dir.mkdir(parents=True)
    sentinel_exe = sentinel_dir / CLAW.name
    shutil.copy2(CLAW, sentinel_exe)
    runtime = ROOT / "runtime" / "legacy" / "native_runtime.c"
    (runtime_dir / "native_runtime.c").write_text(
        "#warning claw-native-target-diagnostic-sentinel\n" + runtime.read_text(encoding="utf-8"),
        encoding="utf-8")
    single = FIXTURES / "revise_maybe.cat"
    for args, profile in [((), "debug + unoptimized"), (("--release",), "optimized")]:
        output = root / ("sentinel-" + ("debug" if not args else "release") + ".exe")
        result = run("build", "--native-backend=clang", *args, single, output, executable=sentinel_exe)
        assert_build(result, output, profile)
        if "claw-native-target-diagnostic-sentinel" not in result.stderr or "warning:" not in result.stderr:
            fail("genuine Clang sentinel warning was not preserved", result)
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(result.stderr)
        executed = subprocess.run([native_arg(output)], executable=str(output),
                                  capture_output=True, text=True, timeout=30)
        if executed.returncode != 0 or executed.stdout.replace("\r\n", "\n") != "42\n0\nC@\nworld\n":
            fail("Clang sentinel changed native executable behavior", executed)


def verify_native_flags(root: Path, single: Path) -> None:
    """Record native argv with a compiled, platform-native fake Clang."""
    fake_dir = root / "fake clang"
    fake_dir.mkdir()
    c_source = root / "record_clang.c"
    c_source.write_text(r'''#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    FILE *log = fopen(getenv("CLAW_ARG_LOG"), "wb");
    if (!log) return 90;
    for (int i = 1; i < argc; ++i) fprintf(log, "%s\n", argv[i]);
    fclose(log);
    for (int i = 1; i + 1 < argc; ++i) if (!strcmp(argv[i], "-o")) {
        FILE *out = fopen(argv[i + 1], "wb");
        if (!out) return 91;
        return fclose(out) == 0 ? 0 : 92;
    }
    return 93;
}
''', encoding="utf-8")
    real_clang = shutil.which("clang")
    if not real_clang:
        raise AssertionError("native Clang is required for argv regression")
    fake = fake_dir / ("clang.exe" if WINDOWS_NATIVE else "clang")
    compiled = subprocess.run([native_arg(Path(real_clang)), native_arg(c_source), "-o", native_arg(fake)],
                              executable=real_clang, capture_output=True, text=True, timeout=60)
    if compiled.returncode:
        fail("could not compile native argv recorder", compiled)
    log = root / "clang-argv.log"
    env = dict(os.environ, CLAW_ARG_LOG=native_arg(log))
    env["PATH"] = str(fake_dir) + os.pathsep + os.environ["PATH"]
    for flag, args in [("-O0", ()), ("-O2", ("--release",))]:
        output = root / (flag + " output.exe")
        result = run("build", "--native-backend=clang", *args, single, output, env=env)
        assert_build(result, output, "optimized" if args else "debug + unoptimized")
        actual = log.read_text(encoding="utf-8").splitlines()
        assert_native_target(actual, flag, output.with_suffix(".ll"))


def run_dead_code_and_run_tests(root: Path) -> None:
    """CAT0301: amber warning in debug, error in release; claw run
    prints Completed, then the green Running line, then program output."""
    dead = root / "dead.cat"
    dead.write_text(
        "fn unused_helper() -> Int32 { 41 }\n"
        "fn main() -> Int32 {\n"
        "    val unused_value: Int32 = 1\n"
        "    println(\"alive\")\n"
        "    return 0\n"
        "    println(\"unreachable\")\n"
        "    return 1\n"
        "}\n", encoding="utf-8")
    debug = run("build", "--native-backend=clang", dead, root / "dead.exe")
    assert_build(debug, root / "dead.exe", "debug + unoptimized")
    for expect in ("warning[CAT0301]: unused private function 'unused_helper'",
                   "warning[CAT0301]: unused variable 'unused_value': its value is never read",
                   "warning[CAT0301]: unreachable code: this statement can never run "
                   "because the 'return' above it always leaves the function",
                   "= help:"):
        if expect not in debug.stderr:
            fail(f"debug build missing dead-code diagnostic: {expect}", debug)

    release_output = root / "dead-release.exe"
    release = run("build", "--native-backend=clang", "--release", dead, release_output)
    if release.returncode == 0 or release.stdout:
        fail("release build with dead code must be rejected on stderr only", release)
    for expect in ("error[CAT0301]: unused private function 'unused_helper'",
                   "error[CAT0301]: unreachable code",
                   "error[CAT0008]: warnings are treated as errors in a release build, "
                   "and dead code (CAT0301) must be fixed before release"):
        if expect not in release.stderr:
            fail(f"release build missing dead-code rejection: {expect}", release)
    if "warning[CAT0301]" in release.stderr or "Completed" in release.stderr:
        fail("release dead-code rejection must not warn-and-continue", release)
    if release_output.exists():
        fail("release dead-code rejection created an executable", release)

    # claw run, single file: Completed -> Running <path> -> program output.
    hello = root / "hello.cat"
    hello.write_text('fn main() -> Int32 { println("hello-run") return 0 }\n',
                     encoding="utf-8")
    single = run("run", "--native-backend=clang", hello, cwd=root)
    if single.returncode != 0:
        fail("claw run single file failed", single)
    if single.stdout.replace("\r\n", "\n") != "hello-run\n":
        fail("claw run program output is not clean on stdout", single)
    if "\r" in single.stderr or "\x1b" in single.stderr:
        fail("non-interactive claw run must not animate or colorize", single)
    completed = single.stderr.find("Completed `[debug + unoptimized]` build in ")
    running = single.stderr.find("     Running ")
    if completed < 0 or running < completed:
        fail("claw run must print Completed before the Running line", single)
    if "build/hello.exe" not in single.stderr[running:]:
        fail("claw run Running line must name the target binary", single)

    # claw run, project folder: Running target/debug/<name> relative path.
    project = root / "my_project"
    (project / "src").mkdir(parents=True)
    (project / "claw.toml").write_text(
        '[project]\nname = "my_project"\nversion = "0.1.0"\n'
        'edition = "2025"\nlicense = "MIT"\nentry = "src/main.cat"\n\n'
        '[dependencies]\n', encoding="utf-8")
    (project / "src" / "main.cat").write_text(
        'fn main() -> Int32 { println("hello-project") return 0 }\n',
        encoding="utf-8")
    projected = run("run", "--native-backend=clang", project, cwd=project)
    if projected.returncode != 0:
        fail("claw run project failed", projected)
    if projected.stdout.replace("\r\n", "\n") != "hello-project\n":
        fail("claw run project output is not clean on stdout", projected)
    if "     Running target/debug/my_project" not in projected.stderr:
        fail("claw run project Running line must show target/debug/<name>", projected)
    if projected.stderr.find("Completed") > projected.stderr.find("     Running "):
        fail("claw run project must print Completed before Running", projected)


LEGACY_DEPRECATION_HEADER = (
    "warning[CAT0302]: the legacy '--native-backend=clang' backend is "
    "deprecated and will be removed in a future release")
LEGACY_DEPRECATION_HELP_PRODUCT = (
    " = help: remove '--native-backend=clang' to use the default "
    "'llvm-direct-lld' backend (no external clang); "
    "this build still uses the legacy backend")
LEGACY_DEPRECATION_HELP_NO_LLVM = (
    " = help: the replacement is the product compiler's default "
    "'llvm-direct-lld' backend (no external clang), which this no-LLVM "
    "build does not include; this build still uses the legacy backend")


def is_no_llvm_variant() -> bool:
    version = run("--version")
    if version.returncode != 0:
        fail("claw --version failed", version)
    return "no-LLVM legacy-only variant" in version.stdout


def assert_legacy_deprecation(result: subprocess.CompletedProcess[str],
                              no_llvm: bool) -> None:
    """Exactly one CAT0302, exact text, variant-honest help line."""
    if result.stderr.count("CAT0302") != 1:
        fail("legacy build must print the CAT0302 deprecation exactly once",
             result)
    help_line = (LEGACY_DEPRECATION_HELP_NO_LLVM if no_llvm
                 else LEGACY_DEPRECATION_HELP_PRODUCT)
    for expect in (LEGACY_DEPRECATION_HEADER, help_line):
        if expect not in result.stderr:
            fail(f"legacy deprecation text changed, missing: {expect}", result)
    if result.stdout and "CAT0302" in result.stdout:
        fail("legacy deprecation leaked onto stdout", result)


def run_legacy_deprecation_tests(root: Path) -> None:
    """CAT0302: explicit legacy selection warns once and still builds
    and runs (debug and --release alike; the deprecation is not a
    warnings-as-errors rejection). The default build never warns.
    The no-LLVM variant's only native backend is the legacy one, so
    its help line must not tell the user to drop the flag there."""
    no_llvm = is_no_llvm_variant()
    hello = root / "deprecation-hello.cat"
    hello.write_text('fn main() -> Int32 { println("deprecation-hello") return 0 }\n',
                     encoding="utf-8")

    legacy_output = root / "deprecation-legacy.exe"
    legacy = run("build", "--native-backend=clang", hello, legacy_output)
    assert_build(legacy, legacy_output, "debug + unoptimized")
    assert_legacy_deprecation(legacy, no_llvm)
    executed = subprocess.run([native_arg(legacy_output)],
                              executable=str(legacy_output),
                              capture_output=True, text=True, timeout=30)
    if executed.returncode != 0 or executed.stdout.replace("\r\n", "\n") != "deprecation-hello\n":
        fail("legacy build after deprecation warning changed behavior", executed)

    # --release: warnings are errors for source diagnostics, but the
    # backend deprecation alone must not reject an otherwise clean
    # legacy release build.
    release_output = root / "deprecation-legacy-release.exe"
    release = run("build", "--native-backend=clang", "--release", hello,
                  release_output)
    assert_build(release, release_output, "optimized")
    assert_legacy_deprecation(release, no_llvm)
    if "error[CAT0302]" in release.stderr or "error[CAT0008]" in release.stderr:
        fail("legacy deprecation must not become a release error", release)

    # claw run with the explicit legacy flag: warning on stderr,
    # program output clean on stdout.
    ran = run("run", "--native-backend=clang", hello, cwd=root)
    if ran.returncode != 0:
        fail("claw run on the legacy backend failed", ran)
    assert_legacy_deprecation(ran, no_llvm)
    if ran.stdout.replace("\r\n", "\n") != "deprecation-hello\n":
        fail("claw run program output is not clean on stdout", ran)

    # Default build (no flag): never a deprecation warning. On the
    # product compiler it builds and runs; on the no-LLVM variant it
    # is rejected by name instead -- still without CAT0302, because
    # the legacy backend was not selected.
    default_output = root / "deprecation-default.exe"
    default = run("build", hello, default_output)
    # No CAT0302 warning; the no-LLVM rejection may still name the
    # deprecated flag it points at, which is not the warning itself.
    if "CAT0302" in default.stderr or LEGACY_DEPRECATION_HEADER in default.stderr:
        fail("default build must not print the legacy deprecation", default)
    if no_llvm:
        if default.returncode == 0:
            fail("no-LLVM default build must be rejected, not silently built",
                 default)
    else:
        assert_build(default, default_output, "debug + unoptimized")
        executed = subprocess.run([native_arg(default_output)],
                                  executable=str(default_output),
                                  capture_output=True, text=True, timeout=30)
        if executed.returncode != 0 or executed.stdout.replace("\r\n", "\n") != "deprecation-hello\n":
            fail("default build behavior changed", executed)
        # Explicitly naming the default backend is not deprecated either.
        explicit_output = root / "deprecation-explicit-default.exe"
        explicit = run("build", "--native-backend=llvm-direct-lld", hello,
                       explicit_output)
        assert_build(explicit, explicit_output, "debug + unoptimized")
        if "CAT0302" in explicit.stderr or LEGACY_DEPRECATION_HEADER in explicit.stderr:
            fail("explicit llvm-direct-lld must not print the deprecation",
                 explicit)

    # A rejected command line never selected a backend for a build, so
    # it must not warn: the duplicate-flag error stands alone.
    duplicate = run("build", "--native-backend=clang",
                    "--native-backend=clang", hello, root / "dup.exe")
    if duplicate.returncode == 0 or "CAT0302" in duplicate.stderr:
        fail("duplicate backend flag must fail without a deprecation warning",
             duplicate)


def main() -> int:
    single = FIXTURES / "revise_maybe.cat"
    workspace = FIXTURES / "revise_nested_scoped_workspace"
    with tempfile.TemporaryDirectory(prefix="claw-build-ux-") as directory:
        root = Path(directory)
        run_legacy_deprecation_tests(root)
        default_output = root / "default.exe"
        default = run("build", "--native-backend=clang", single, default_output)
        assert_build(default, default_output, "debug + unoptimized")
        assert_stage_contract(default.stderr, ("revise_maybe::main",))
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(default.stderr)
        if "-O0" not in default.stderr and "unoptimized" not in default.stderr:
            fail("default build was not reported as unoptimized", default)
        warning_source = root / "warning with spaces.cat"
        warning_source.write_text("/// A documented private entry produces a real Cat warning.\nfn main() -> Int32 { return 0 }\n", encoding="utf-8")
        warning_result = run("build", "--native-backend=clang", warning_source, root / "warning output.exe")
        assert_build(warning_result, root / "warning output.exe", "debug + unoptimized")
        # The source warning, not the CAT0302 legacy deprecation that
        # selecting --native-backend=clang now prints first.
        source_warning = re.search(r"warning\[(?!CAT0302\])", warning_result.stderr)
        warning = source_warning.start() if source_warning else -1
        ownership_stage = warning_result.stderr.find("Completed")
        if warning < 0 or ownership_stage < warning:
            fail("Cat warning did not print before safe ownership/codegen continuation", warning_result)

        release_output = root / "release.exe"
        release = run("build", "--native-backend=clang", "--release", single, release_output)
        assert_build(release, release_output, "optimized")
        assert_stage_contract(release.stderr, ("revise_maybe::main",))
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(release.stderr)
        if "-O2" not in release.stderr and "`release`" not in release.stderr:
            fail("--release build was not reported as optimized", release)

        workspace_output = root / "workspace.exe"
        workspace_result = run("build", "--native-backend=clang", workspace, workspace_output)
        assert_build(workspace_result, workspace_output, "debug + unoptimized")
        assert_stage_contract(workspace_result.stderr, ("main::main", "main::src::nested"))
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(workspace_result.stderr)
        workspace_release_output = root / "workspace-release.exe"
        workspace_release = run("build", "--native-backend=clang", "--release", workspace, workspace_release_output)
        assert_build(workspace_release, workspace_release_output, "optimized")
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(workspace_release.stderr)

        invalid = run("build", "--not-a-real-build-flag", single, root / "bad.exe")
        if invalid.returncode == 0 or invalid.stdout:
            fail("invalid build flags changed failure stream contract", invalid)
        if "Completed" in invalid.stderr or "Output " in invalid.stderr:
            fail("invalid build flags produced a success summary", invalid)

        parse = run("build", "--native-backend=clang", FIXTURES / "revise_bad_char_empty.cat", root / "bad-source.exe")
        if parse.returncode == 0 or parse.stdout:
            fail("source parse failure changed build stream contract", parse)
        if "error[CAT0002]: Character literal must contain exactly one Unicode scalar value." not in parse.stderr:
            fail("compact source diagnostic text is missing", parse)

        ownership = run("build", "--native-backend=clang", FIXTURES / "revise_bad_str_branch_owner_move.cat", root / "bad-owner.exe")
        if ownership.returncode == 0 or ownership.stdout:
            fail("ownership failure changed build stream contract", ownership)
        if "error[CAT0201]: Cannot move `first`" not in ownership.stderr:
            fail("compact ownership diagnostic header is incorrect", ownership)
        if "borrow starts here" not in ownership.stderr or "move occurs here" not in ownership.stderr:
            fail("ownership diagnostic omitted borrow-start and move-occurs labels", ownership)
        if "revise_bad_str_branch_owner_move.cat" not in ownership.stderr or "^" not in ownership.stderr:
            fail("ownership diagnostic omitted source path/snippet", ownership)
        if "revise_bad_str_branch_owner_move.cat:8:17" not in ownership.stderr or "revise_bad_str_branch_owner_move.cat:4:" not in ownership.stderr:
            fail("ownership labels do not identify the actual move and original borrow lines", ownership)
        if not re.search(r"error: build failed for `revise_bad_str_branch_owner_move`", ownership.stderr):
            fail("failed build omitted its final named failure status", ownership)

        # Check executable behavior, not just that Clang created a pathname.
        executed = subprocess.run([native_arg(default_output)], executable=str(default_output),
                                  capture_output=True, text=True, timeout=30)
        if executed.returncode != 0 or executed.stdout.replace("\r\n", "\n") != "42\n0\nC@\nworld\n":
            fail("default native program behavior changed", executed)
        for output, expected in [(release_output, "42\n0\nC@\nworld\n"),
                                 (workspace_output, "workspace\n")]:
            executed = subprocess.run([native_arg(output)], executable=str(output),
                                      capture_output=True, text=True, timeout=30)
            if executed.returncode != 0 or executed.stdout.replace("\r\n", "\n") != expected:
                fail(f"native program behavior changed for {output.name}", executed)
        for argv in [("build", "--native-backend=clang", single, release_output, "--release"),
                     ("build-native", "--release", "--native-backend=clang", single, release_output)]:
            assert_build(run(*argv), release_output, "optimized")
        for argv in [("build",), ("build", "--release"),
                     ("build", single, root / "one.exe", root / "extra.exe")]:
            result = run(*argv)
            if result.returncode != 1 or result.stdout or "error: build failed for" not in result.stderr:
                fail("invalid build usage must fail on stderr only", result)
        # Strict CLI arguments: a non-build command rejects an extra
        # positional instead of silently ignoring it.
        check = run("check", single, "ignored-output")
        if check.returncode != 1 or check.stdout or "Usage:" not in check.stderr:
            fail("check must reject an extra positional argument", check)
        run_dead_code_and_run_tests(root)
        verify_native_flags(root, single)
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            run_sentinel_builds(root)

    print("[build-ux/pass] native build UX contract")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.SubprocessError) as error:
        print(f"build UX test failed: {error}", file=sys.stderr)
        raise SystemExit(1)
