#!/usr/bin/env python3
"""Black-box tests for the native build progress and diagnostic contract.

Successful native builds use the product default (llvm-direct-lld,
no flag). The legacy --native-backend=clang backend was retired in
Fase 3: selecting it is rejected with error[CAT0302] and no artifact
is produced; the frontend-only no-LLVM build rejects build/run
honestly while its help line stays variant-true.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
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
    debug = run("build", dead, root / "dead.exe")
    assert_build(debug, root / "dead.exe", "debug + unoptimized")
    for expect in ("warning[CAT0301]: unused private function 'unused_helper'",
                   "warning[CAT0301]: unused variable 'unused_value': its value is never read",
                   "warning[CAT0301]: unreachable code: this statement can never run "
                   "because the 'return' above it always leaves the function",
                   "= help:"):
        if expect not in debug.stderr:
            fail(f"debug build missing dead-code diagnostic: {expect}", debug)

    release_output = root / "dead-release.exe"
    release = run("build", "--release", dead, release_output)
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
    single = run("run", hello, cwd=root)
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
    projected = run("run", project, cwd=project)
    if projected.returncode != 0:
        fail("claw run project failed", projected)
    if projected.stdout.replace("\r\n", "\n") != "hello-project\n":
        fail("claw run project output is not clean on stdout", projected)
    if "     Running target/debug/my_project" not in projected.stderr:
        fail("claw run project Running line must show target/debug/<name>", projected)
    if projected.stderr.find("Completed") > projected.stderr.find("     Running "):
        fail("claw run project must print Completed before Running", projected)


def retired_header(token: str) -> str:
    return (f"error[CAT0302]: the legacy '--native-backend={token}' "
            "backend has been retired")


def retired_help_product(token: str) -> str:
    return (f" = help: remove '--native-backend={token}' to use the "
            "default 'llvm-direct-lld' backend (no external clang)")
RETIRED_HELP_FRONTEND_ONLY = (
    " = help: the replacement is the product default "
    "'llvm-direct-lld' backend (no external clang), which this "
    "frontend-only build does not include; rebuild Claw with LLVM "
    "SDK 23.1.3")


def is_frontend_only_variant() -> bool:
    version = run("--version")
    if version.returncode != 0:
        fail("claw --version failed", version)
    return "no-LLVM frontend-only variant" in version.stdout


def assert_retired_backend(result: subprocess.CompletedProcess[str],
                           frontend_only: bool,
                           token: str = "clang") -> None:
    """Exactly one CAT0302 error, exact text, variant-honest help."""
    if result.returncode != 1 or result.stdout:
        fail("retired backend selection must fail on stderr only", result)
    if result.stderr.count("CAT0302") != 1:
        fail("retired backend must print CAT0302 exactly once", result)
    help_line = (RETIRED_HELP_FRONTEND_ONLY if frontend_only
                 else retired_help_product(token))
    for expect in (retired_header(token), help_line):
        if expect not in result.stderr:
            fail(f"retired backend text changed, missing: {expect}", result)
    if "Completed" in result.stderr or "Output " in result.stderr:
        fail("retired backend rejection produced a success summary", result)


def run_retired_backend_tests(root: Path) -> None:
    """CAT0302: explicit legacy selection is rejected (build, build
    --release, and run), prior artifacts stay byte-identical, and the
    default build never prints CAT0302. On the frontend-only build
    the default itself is rejected honestly, still without CAT0302,
    because the retired flag was not selected."""
    frontend_only = is_frontend_only_variant()
    hello = root / "retired-hello.cat"
    hello.write_text('fn main() -> Int32 { println("retired-hello") return 0 }\n',
                     encoding="utf-8")

    retired_output = root / "retired-legacy.exe"
    sentinels = {
        retired_output: b"sentinel-executable\n",
        retired_output.with_suffix(".ll"): b"sentinel-llvm-ir\n",
        Path(str(retired_output) + ".cat.o"): b"sentinel-object\n",
    }
    for path, content in sentinels.items():
        path.write_bytes(content)
    retired = run("build", "--native-backend=clang", hello, retired_output)
    assert_retired_backend(retired, frontend_only)
    for path, content in sentinels.items():
        if path.read_bytes() != content:
            fail(f"retired backend rejection overwrote prior artifact: {path}",
                 retired)

    release = run("build", "--native-backend=clang", "--release", hello,
                  root / "retired-legacy-release.exe")
    assert_retired_backend(release, frontend_only)
    if (root / "retired-legacy-release.exe").exists():
        fail("retired release rejection created an executable", release)

    ran = run("run", "--native-backend=clang", hello, cwd=root)
    assert_retired_backend(ran, frontend_only)

    # Default build (no flag): never CAT0302. Product builds and
    # runs; frontend-only rejects build/run by name instead.
    default_output = root / "retired-default.exe"
    default = run("build", hello, default_output)
    if "CAT0302" in default.stderr:
        fail("default build must not print the retired-backend error", default)
    if frontend_only:
        if default.returncode == 0 or "frontend-only" not in default.stderr:
            fail("frontend-only default build must be rejected honestly",
                 default)
    else:
        assert_build(default, default_output, "debug + unoptimized")
        executed = subprocess.run([native_arg(default_output)],
                                  executable=str(default_output),
                                  capture_output=True, text=True, timeout=30)
        if executed.returncode != 0 or executed.stdout.replace("\r\n", "\n") != "retired-hello\n":
            fail("default build behavior changed", executed)
        # Explicitly naming the default backend is not retired either.
        explicit_output = root / "retired-explicit-default.exe"
        explicit = run("build", "--native-backend=llvm-direct-lld", hello,
                       explicit_output)
        assert_build(explicit, explicit_output, "debug + unoptimized")
        if "CAT0302" in explicit.stderr:
            fail("explicit llvm-direct-lld must not print CAT0302", explicit)

    # A rejected command line never selected a backend for a build, so
    # it must not print CAT0302: the duplicate-flag error stands alone.
    duplicate = run("build", "--native-backend=clang",
                    "--native-backend=clang", hello, root / "dup.exe")
    if duplicate.returncode == 0 or "CAT0302" in duplicate.stderr:
        fail("duplicate backend flag must fail without CAT0302", duplicate)

    # Fase 4: llvm-direct and llvm-object retired the same way, no
    # deprecation pause; emit-llvm alias retired by name with hint.
    for token in ("llvm-direct", "llvm-object"):
        rejected = run("build", f"--native-backend={token}", hello,
                       root / f"retired-{token}.exe")
        assert_retired_backend(rejected, frontend_only, token)
        if (root / f"retired-{token}.exe").exists():
            fail(f"retired {token} rejection created an executable", rejected)
    alias = run("emit-llvm", hello)
    if (alias.returncode != 1 or alias.stdout
            or "the 'emit-llvm' alias has been retired" not in alias.stderr
            or "use 'claw llvm'" not in alias.stderr):
        fail("emit-llvm must be rejected by name with claw llvm hint", alias)
    # claw llvm: product prints direct-builder IR; frontend-only
    # rejects honestly (inspection needs the builder).
    inspected = run("llvm", hello)
    if frontend_only:
        if (inspected.returncode != 1 or inspected.stdout
                or "'claw llvm' is unavailable" not in inspected.stderr
                or "frontend-only" not in inspected.stderr):
            fail("frontend-only claw llvm must be rejected honestly",
                 inspected)
    else:
        if (inspected.returncode != 0
                or "define i32 @main" not in inspected.stdout
                or "target datalayout" not in inspected.stdout):
            fail("claw llvm must print direct-builder IR", inspected)
        # Library inspection: no fn main prints the admitted
        # functions with no native entry wrapper.
        library = root / "library.cat"
        library.write_text(
            "share fn answer() -> Int32 {\n    return 42\n}\n",
            encoding="utf-8")
        inspected_library = run("llvm", library)
        if (inspected_library.returncode != 0
                or "library::answer" not in inspected_library.stdout
                or "define i32 @main" in inspected_library.stdout):
            fail("claw llvm library inspection wrong", inspected_library)


def main() -> int:
    single = FIXTURES / "revise_maybe.cat"
    workspace = FIXTURES / "revise_nested_scoped_workspace"
    with tempfile.TemporaryDirectory(prefix="claw-build-ux-") as directory:
        root = Path(directory)
        run_retired_backend_tests(root)
        default_output = root / "default.exe"
        default = run("build", single, default_output)
        assert_build(default, default_output, "debug + unoptimized")
        assert_stage_contract(default.stderr, ("revise_maybe::main",))
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(default.stderr)
        if "-O0" not in default.stderr and "unoptimized" not in default.stderr:
            fail("default build was not reported as unoptimized", default)
        warning_source = root / "warning with spaces.cat"
        warning_source.write_text("/// A documented private entry produces a real Cat warning.\nfn main() -> Int32 { return 0 }\n", encoding="utf-8")
        warning_result = run("build", warning_source, root / "warning output.exe")
        assert_build(warning_result, root / "warning output.exe", "debug + unoptimized")
        source_warning = re.search(r"warning\[", warning_result.stderr)
        warning = source_warning.start() if source_warning else -1
        ownership_stage = warning_result.stderr.find("Completed")
        if warning < 0 or ownership_stage < warning:
            fail("Cat warning did not print before safe ownership/codegen continuation", warning_result)

        release_output = root / "release.exe"
        release = run("build", "--release", single, release_output)
        assert_build(release, release_output, "optimized")
        assert_stage_contract(release.stderr, ("revise_maybe::main",))
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(release.stderr)
        if "-O2" not in release.stderr and "`release`" not in release.stderr:
            fail("--release build was not reported as optimized", release)

        workspace_output = root / "workspace.exe"
        workspace_result = run("build", workspace, workspace_output)
        assert_build(workspace_result, workspace_output, "debug + unoptimized")
        assert_stage_contract(workspace_result.stderr, ("main::main", "main::src::nested"))
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(workspace_result.stderr)
        workspace_release_output = root / "workspace-release.exe"
        workspace_release = run("build", "--release", workspace, workspace_release_output)
        assert_build(workspace_release, workspace_release_output, "optimized")
        if sys.platform.startswith("linux") or WINDOWS_NATIVE:
            assert_no_override(workspace_release.stderr)

        invalid = run("build", "--not-a-real-build-flag", single, root / "bad.exe")
        if invalid.returncode == 0 or invalid.stdout:
            fail("invalid build flags changed failure stream contract", invalid)
        if "Completed" in invalid.stderr or "Output " in invalid.stderr:
            fail("invalid build flags produced a success summary", invalid)

        parse = run("build", FIXTURES / "revise_bad_char_empty.cat", root / "bad-source.exe")
        if parse.returncode == 0 or parse.stdout:
            fail("source parse failure changed build stream contract", parse)
        if "error[CAT0002]: Character literal must contain exactly one Unicode scalar value." not in parse.stderr:
            fail("compact source diagnostic text is missing", parse)

        ownership = run("build", FIXTURES / "revise_bad_str_branch_owner_move.cat", root / "bad-owner.exe")
        if ownership.returncode == 0 or ownership.stdout:
            fail("ownership failure changed build stream contract", ownership)
        if "error[CAT0201]: Cannot move `first`" not in ownership.stderr:
            fail("compact ownership diagnostic header is incorrect", ownership)
        if "borrow starts here" not in ownership.stderr or "move occurs here" not in ownership.stderr:
            fail("ownership diagnostic omitted borrow-start and move-occurs labels", ownership)
        if "revise_bad_str_branch_owner_move.cat" not in ownership.stderr or "^" not in ownership.stderr:
            fail("ownership diagnostic omitted source path/snippet", ownership)
        if "revise_bad_str_branch_owner_move.cat:12:17" not in ownership.stderr or "revise_bad_str_branch_owner_move.cat:8:" not in ownership.stderr:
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
        for argv in [("build", single, release_output, "--release"),
                     ("build-native", "--release", single, release_output)]:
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

    print("[build-ux/pass] native build UX contract")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.SubprocessError) as error:
        print(f"build UX test failed: {error}", file=sys.stderr)
        raise SystemExit(1)
