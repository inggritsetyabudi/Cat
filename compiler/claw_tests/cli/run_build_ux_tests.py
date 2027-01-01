#!/usr/bin/env python3
"""Black-box tests for the native build progress and diagnostic contract.

There is one native backend (llvm-direct-lld) and no flag selects
it: every value of the retired backend-selection flag is a generic
unknown-option error on every verb, tutoring the one usage form.
Help is colored on a TTY and exact plain text through a pipe or
under NO_COLOR; builds write no sibling .ll (IR is `claw llvm`
on demand, `--release` for the exact whole-program module); and
implicit artifact paths refuse to clobber source/user files. The
frontend-only no-LLVM build rejects build/run honestly.
"""
from __future__ import annotations

import os
import re
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
FIXTURES = HERE.parent / "semantic" / "fixtures"
WINDOWS_NATIVE = os.name == "nt" or sys.platform.startswith(("msys", "cygwin"))
EXE_SUFFIX = ".exe" if WINDOWS_NATIVE else ""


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


def assert_diagnostic_order(result: subprocess.CompletedProcess[str],
                            expected: tuple[str, ...]) -> None:
    """Each pinned diagnostic appears exactly once, in this order."""
    positions = []
    for token in expected:
        if result.stderr.count(token) != 1:
            fail(f"diagnostic must appear exactly once: {token}", result)
        positions.append(result.stderr.find(token))
    if positions != sorted(positions):
        fail(f"diagnostics out of order: {expected}", result)


def run_dead_code_error_order_tests(root: Path) -> None:
    """Dead code must neither hide nor be hidden by a real error.

    Warnings stay warnings in every profile, release included
    (ratified 2027-01-01; LLVM DCE removes dead code from the
    release binary instead of the build being rejected). The
    pinned order in every mode is: stage errors first (coded,
    span, tutor help), then the CAT0301 warning. A release build
    with dead code plus a real error fails on that error alone.
    """
    type_error = ("error[CAT0101]: Initializer type mismatch for 'n': "
                  "expected Int32, got Str.")
    dead_warning = "warning[CAT0301]: unused private function 'unused_helper'"
    retired_summary = "error[CAT" "0008]"

    dead_type = root / "dead-type.cat"
    dead_type.write_text(
        "fn unused_helper() -> Int32 { return 41 }\n"
        "fn main() -> Int32 {\n"
        "    val n: Int32 = \"not a number\"\n"
        "    println(n)\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    for argv in (("check", dead_type),
                 ("build", dead_type, root / "dead-type.exe")):
        result = run(*argv)
        if result.returncode != 1 or result.stdout:
            fail("dead code + type error must fail on stderr only", result)
        assert_diagnostic_order(result, (type_error, dead_warning))
        if "= help: make this value `Int32`" not in result.stderr:
            fail("type error lost its tutor help", result)
    release_output = root / "dead-type-release.exe"
    release = run("build", "--release", dead_type, release_output)
    if release.returncode != 1 or release.stdout:
        fail("release dead code + type error must fail on stderr only", release)
    assert_diagnostic_order(release, (type_error, dead_warning))
    if "error[CAT0301]" in release.stderr or retired_summary in release.stderr \
            or "Completed" in release.stderr:
        fail("release dead code must stay a warning beside the type "
             "error, with no promotion summary", release)
    if release_output.exists():
        fail("release dead code + type error created an executable", release)

    # Borrow conflict (ownership CAT0202) and MIR-gate escape
    # (CAT0202 at the MIR -> LIR boundary) likewise outrank the
    # CAT0301 warning in a release build instead of being
    # covered by it.
    dead_borrow = root / "dead-borrow.cat"
    dead_borrow.write_text(
        "fn unused_helper() -> Int32 { return 41 }\n"
        "fn main() {\n"
        "    var x = 1\n"
        "    val a: ref mut Int32 = ref mut x\n"
        "    a = 5\n"
        "    val b: ref mut Int32 = ref mut x\n"
        "    println(a + b)\n"
        "}\n", encoding="utf-8")
    borrow = run("build", "--release", dead_borrow, root / "dead-borrow.exe")
    if borrow.returncode != 1 or borrow.stdout:
        fail("release dead code + borrow error must fail", borrow)
    assert_diagnostic_order(borrow, (
        "error[CAT0202]: Cannot create ref mut view of `x` while `x` is "
        "still borrowed.", dead_warning))

    dead_mir = root / "dead-mir.cat"
    dead_mir.write_text(
        "fn unused_helper() -> Int32 { return 41 }\n"
        "shape Box {\n"
        "    text: String\n"
        "}\n"
        "implements Box {\n"
        "    fn view(self: ref) -> Str {\n"
        "        return self.text.as_str()\n"
        "    }\n"
        "}\n"
        "fn make() -> Box {\n"
        "    return Box { text: \"hello\".to_string() }\n"
        "}\n"
        "fn main() -> Int32 {\n"
        "    var part: Maybe[Str] = None\n"
        "    part = Some(make().view())\n"
        "    pick part {\n"
        "        Some(slice) { println(slice) }\n"
        "        None { println(\"none\") }\n"
        "    }\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    mir = run("build", "--release", dead_mir, root / "dead-mir.exe")
    if mir.returncode != 1 or mir.stdout:
        fail("release dead code + MIR error must fail", mir)
    assert_diagnostic_order(mir, (
        "error[CAT0202]: 'part' borrows a temporary value that is destroyed "
        "at the end of the statement.", dead_warning))

    # Dead code in an imported module plus a type error in main:
    # both files are named, main's error first.
    project = root / "dead-import"
    (project / "src").mkdir(parents=True)
    (project / "claw.toml").write_text(
        '[project]\nname = "dead-import"\nversion = "0.1.0"\n'
        'edition = "0.3"\nentry = "main.cat"\n\n'
        "[dependencies]\n", encoding="utf-8")
    (project / "src" / "lib.cat").write_text(
        "fn unused_in_lib() -> Int32 { return 9 }\n"
        "share fn add(left: Int32, right: Int32) -> Int32 {\n"
        "    return left + right\n"
        "}\n", encoding="utf-8")
    (project / "main.cat").write_text(
        "import src.lib.{ add }\n"
        "fn main() -> Int32 {\n"
        "    val n: Int32 = \"not a number\"\n"
        "    println(add(n, 1))\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    imported = run("build", "--release", project / "main.cat",
                   root / "dead-import.exe")
    if imported.returncode != 1 or imported.stdout:
        fail("release imported dead code + type error must fail", imported)
    assert_diagnostic_order(imported, (
        type_error,
        "warning[CAT0301]: unused private function 'unused_in_lib'"))
    if "lib.cat:1:4" not in imported.stderr:
        fail("imported dead code must point at the defining module", imported)

    # Many dead declarations plus many type errors: every one of
    # them is reported once, errors before dead code.
    many = root / "dead-many.cat"
    many.write_text(
        "fn unused_one() -> Int32 { return 1 }\n"
        "fn unused_two() -> Int32 { return 2 }\n"
        "fn main() -> Int32 {\n"
        "    val unused_value: Int32 = 7\n"
        "    val n: Int32 = \"not a number\"\n"
        "    val flag: Bool = 42\n"
        "    println(n)\n"
        "    println(flag)\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    many_release = run("build", "--release", many, root / "dead-many.exe")
    if many_release.returncode != 1 or many_release.stdout:
        fail("release many dead + many errors must fail", many_release)
    assert_diagnostic_order(many_release, (
        type_error,
        "error[CAT0101]: Initializer type mismatch for 'flag': "
        "expected Bool, got integer literal.",
        "warning[CAT0301]: unused private function 'unused_one'",
        "warning[CAT0301]: unused private function 'unused_two'",
        "warning[CAT0301]: unused variable 'unused_value'"))

    # Dead code alone passes check and builds release, warning
    # only, rc 0 in both.
    dead_only = root / "dead-only.cat"
    dead_only.write_text(
        "fn unused_helper() -> Int32 { return 41 }\n"
        "fn main() -> Int32 {\n"
        "    println(\"alive\")\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    checked = run("check", dead_only)
    if checked.returncode != 0 or "Check passed" not in checked.stdout:
        fail("dead code alone must pass check", checked)
    assert_diagnostic_order(checked, (dead_warning,))
    dead_release_output = root / "dead-only-release.exe"
    dead_release = run("build", "--release", dead_only,
                       dead_release_output)
    assert_build(dead_release, dead_release_output, "release")
    assert_diagnostic_order(dead_release, (dead_warning,))
    if "error[" in dead_release.stderr or retired_summary in dead_release.stderr:
        fail("release dead code alone must warn and build", dead_release)


def run_semantic_warning_profile_tests(root: Path) -> None:
    """Per-unit semantic warnings stay warnings in release.

    The only per-unit semantic warnings are CAT0106 (non-final
    expression value ignored) and CAT0118 (deprecated use).
    Like CAT0301 they follow the one warning contract in every
    profile (ratified 2027-01-01): warning in check, debug, and
    release (rc 0 and an artifact when alone), stage errors
    first, exactly once, and no artifact when a real error
    rejects the program.
    """
    nonfinal_warning = ("warning[CAT0106]: Non-final expression value is "
                        "ignored; only the final expression in a block "
                        "returns implicitly.")
    deprecated_warning = "warning[CAT0118]: 'old_answer' is deprecated."
    retired_summary = "error[CAT" "0008]"

    nonfinal = root / "warn-nonfinal.cat"
    nonfinal.write_text(
        "fn main() -> Int32 {\n"
        "    9\n"
        "    println(\"alive\")\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    deprecated = root / "warn-deprecated.cat"
    deprecated.write_text(
        "@deprecated\n"
        "fn old_answer() -> Int32 {\n"
        "    return 41\n"
        "}\n"
        "fn main() -> Int32 {\n"
        "    println(old_answer() + 1)\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    for source, warning in (
            (nonfinal, nonfinal_warning),
            (deprecated, deprecated_warning)):
        checked = run("check", source)
        if checked.returncode != 0 or "Check passed" not in checked.stdout:
            fail("semantic warning alone must pass check", checked)
        assert_diagnostic_order(checked, (warning,))
        debug_output = root / f"{source.stem}-debug.exe"
        debug = run("build", source, debug_output)
        assert_build(debug, debug_output, "debug + unoptimized")
        assert_diagnostic_order(debug, (warning,))
        release_output = root / f"{source.stem}-release.exe"
        release = run("build", "--release", source, release_output)
        assert_build(release, release_output, "release")
        assert_diagnostic_order(release, (warning,))
        if "error[" in release.stderr or retired_summary in release.stderr:
            fail("release semantic warning must stay a warning and "
                 "build", release)

    # Both semantic warnings plus dead code: one deterministic
    # order (semantic warnings in analysis order, then CAT0301)
    # in debug and release alike, each exactly once.
    both_dead = root / "warn-both-dead.cat"
    both_dead.write_text(
        "@deprecated\n"
        "fn old_answer() -> Int32 {\n"
        "    return 41\n"
        "}\n"
        "fn unused_helper() -> Int32 { return 7 }\n"
        "fn main() -> Int32 {\n"
        "    9\n"
        "    println(old_answer() + 1)\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    both_debug_output = root / "warn-both-dead-debug.exe"
    both_debug = run("build", both_dead, both_debug_output)
    assert_build(both_debug, both_debug_output, "debug + unoptimized")
    assert_diagnostic_order(both_debug, (
        nonfinal_warning, deprecated_warning,
        "warning[CAT0301]: unused private function 'unused_helper'"))
    both_release_output = root / "warn-both-dead-release.exe"
    both_release = run("build", "--release", both_dead, both_release_output)
    assert_build(both_release, both_release_output, "release")
    assert_diagnostic_order(both_release, (
        nonfinal_warning, deprecated_warning,
        "warning[CAT0301]: unused private function 'unused_helper'"))
    if "error[" in both_release.stderr or retired_summary in both_release.stderr:
        fail("release semantic warnings + dead code must warn and "
             "build, never promote", both_release)

    # Semantic warnings never cover a stage error: the type error
    # comes first in every mode, then the warnings, still
    # warnings in release.
    type_error = ("error[CAT0101]: Initializer type mismatch for 'n': "
                  "expected Int32, got Str.")
    warn_type = root / "warn-type-error.cat"
    warn_type.write_text(
        "@deprecated\n"
        "fn old_answer() -> Int32 {\n"
        "    return 41\n"
        "}\n"
        "fn main() -> Int32 {\n"
        "    9\n"
        "    val n: Int32 = \"not a number\"\n"
        "    println(old_answer() + n)\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    for argv in (("check", warn_type),
                 ("build", warn_type, root / "warn-type-debug.exe")):
        result = run(*argv)
        if result.returncode != 1 or result.stdout:
            fail("semantic warnings + type error must fail on stderr "
                 "only", result)
        assert_diagnostic_order(result, (
            type_error, nonfinal_warning, deprecated_warning))
    warn_type_release_output = root / "warn-type-release.exe"
    warn_type_release = run("build", "--release", warn_type,
                            warn_type_release_output)
    if warn_type_release.returncode != 1 or warn_type_release.stdout:
        fail("release semantic warnings + type error must fail",
             warn_type_release)
    assert_diagnostic_order(warn_type_release, (
        type_error, nonfinal_warning, deprecated_warning))
    if retired_summary in warn_type_release.stderr:
        fail("release type error must not gain a promotion summary",
             warn_type_release)
    if warn_type_release_output.exists():
        fail("release semantic warnings + type error created an "
             "executable", warn_type_release)

    # An ownership error likewise outranks a semantic warning.
    warn_borrow = root / "warn-borrow.cat"
    warn_borrow.write_text(
        "fn main() {\n"
        "    9\n"
        "    var x = 1\n"
        "    val a: ref mut Int32 = ref mut x\n"
        "    a = 5\n"
        "    val b: ref mut Int32 = ref mut x\n"
        "    println(a + b)\n"
        "}\n", encoding="utf-8")
    borrow_release_output = root / "warn-borrow-release.exe"
    borrow_release = run("build", "--release", warn_borrow,
                         borrow_release_output)
    if borrow_release.returncode != 1 or borrow_release.stdout:
        fail("release semantic warning + borrow error must fail",
             borrow_release)
    assert_diagnostic_order(borrow_release, (
        "error[CAT0202]: Cannot create ref mut view of `x` while `x` is "
        "still borrowed.", nonfinal_warning))
    if borrow_release_output.exists():
        fail("release semantic warning + borrow error created an "
             "executable", borrow_release)

    # Per-unit means every unit: a non-final expression inside an
    # imported module and a deprecated call in main both warn in
    # release too, each pointing at its own file.
    project = root / "warn-import"
    (project / "src").mkdir(parents=True)
    (project / "claw.toml").write_text(
        '[project]\nname = "warn-import"\nversion = "0.1.0"\n'
        'edition = "0.3"\nentry = "main.cat"\n\n'
        "[dependencies]\n", encoding="utf-8")
    (project / "src" / "lib.cat").write_text(
        "@deprecated\n"
        "share fn old_add(left: Int32, right: Int32) -> Int32 {\n"
        "    3\n"
        "    return left + right\n"
        "}\n", encoding="utf-8")
    (project / "main.cat").write_text(
        "import src.lib.{ old_add }\n"
        "fn main() -> Int32 {\n"
        "    println(old_add(1, 2))\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    imported_checked = run("check", project / "main.cat")
    if imported_checked.returncode != 0:
        fail("imported semantic warnings must pass check",
             imported_checked)
    # Unit analysis order: the entry unit first, then the import.
    assert_diagnostic_order(imported_checked, (
        "warning[CAT0118]: 'old_add' is deprecated.",
        nonfinal_warning))
    imported_release_output = root / "warn-import-release.exe"
    imported_release = run("build", "--release", project / "main.cat",
                           imported_release_output)
    assert_build(imported_release, imported_release_output, "release")
    assert_diagnostic_order(imported_release, (
        "warning[CAT0118]: 'old_add' is deprecated.",
        nonfinal_warning))
    if "lib.cat:3:5" not in imported_release.stderr:
        fail("imported non-final warning must point at the defining "
             "module", imported_release)
    if "error[" in imported_release.stderr \
            or retired_summary in imported_release.stderr:
        fail("release imported semantic warnings must warn and build",
             imported_release)


def run_dead_code_and_run_tests(root: Path) -> None:
    """CAT0301: amber warning in debug and release alike; the
    release build succeeds and LLVM DCE drops the dead function
    (its unique marker string) from the binary, while debug
    keeps it. claw run prints Completed, then the green Running
    line, then program output."""
    dead = root / "dead.cat"
    dead.write_text(
        "fn unused_helper() -> Int32 {\n"
        "    println(\"dead-fn-marker-i74\")\n"
        "    return 41\n"
        "}\n"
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
    assert_build(release, release_output, "release")
    for expect in ("warning[CAT0301]: unused private function 'unused_helper'",
                   "warning[CAT0301]: unused variable 'unused_value'",
                   "warning[CAT0301]: unreachable code",
                   "= help:"):
        if expect not in release.stderr:
            fail(f"release build missing dead-code warning: {expect}", release)
    if "error[" in release.stderr or "error[CAT" "0008]" in release.stderr:
        fail("release dead code must warn and build, never promote",
             release)
    # DCE proof: the dead function's marker is in the debug
    # binary and gone from the release binary, which still runs.
    if b"dead-fn-marker-i74" not in (root / "dead.exe").read_bytes():
        fail("debug binary lost the dead function marker", debug)
    if b"dead-fn-marker-i74" in release_output.read_bytes():
        fail("release binary kept the dead function (DCE failed)",
             release)
    if b"unreachable" in release_output.read_bytes():
        fail("release binary kept the unreachable statement string",
             release)
    ran = subprocess.run([native_arg(release_output)], text=True,
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                         check=False, timeout=120)
    if ran.returncode != 0 or ran.stdout != "alive\n" or ran.stderr:
        fail("release dead-code binary must run clean", ran)

    # claw run --release with dead code: warning, Completed
    # `release`, Running, then program output; rc 0.
    release_run = run("run", "--release", dead, cwd=root)
    if release_run.returncode != 0 or release_run.stdout != "alive\n":
        fail("claw run --release with dead code must warn and run",
             release_run)
    if "warning[CAT0301]" not in release_run.stderr \
            or "error[" in release_run.stderr \
            or "Completed `release` build in " not in release_run.stderr \
            or "     Running " not in release_run.stderr:
        fail("claw run --release dead-code contract broken", release_run)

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
    if f"build/hello{EXE_SUFFIX}" not in single.stderr[running:]:
        fail("claw run Running line must name the target binary", single)

    # Explicit output path is used exactly as given: no suffix is
    # appended on any platform, and an explicit .exe name chosen by
    # the user stays .exe even where the target suffix is empty.
    explicit = run("build", hello, root / "explicit-out", cwd=root)
    assert_build(explicit, root / "explicit-out", "debug + unoptimized")
    if (root / "explicit-out.exe").exists() and EXE_SUFFIX == "":
        fail("explicit output without extension gained a .exe suffix", explicit)
    chosen = run("build", hello, root / "chosen.exe", cwd=root)
    assert_build(chosen, root / "chosen.exe", "debug + unoptimized")

    # claw run, project folder: Running target/debug/<name> relative path.
    project = root / "my_project"
    project.mkdir(parents=True)
    (project / "claw.toml").write_text(
        '[project]\nname = "my_project"\nversion = "0.1.0"\n'
        'edition = "0.3"\nlicense = "MIT"\nentry = "main.cat"\n\n'
        '[dependencies]\n', encoding="utf-8")
    (project / "main.cat").write_text(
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


def run_run_exec_and_validate_tests(root: Path) -> None:
    """`claw validate` is `claw check` plus a required entry point,
    MIR gate included; `claw run` execs the built program without
    a shell and forwards its exit status exactly.

    Validate used to return success after semantic/ownership
    analysis without running the MIR gate check/build run, so the
    Maybe[Str] temporary-borrow escape was CAT0202 in check/build
    yet validate exited 0. Run used to interpolate the binary
    path into a quoted std::system command, so a folder named
    `evil"; touch PWNED; echo "` executed the touch, never ran
    the program, and still exited 0; every nonzero program exit
    also collapsed to 1.
    """
    ir_fixtures = HERE.parent / "ir" / "fixtures"
    escape = ir_fixtures / "mir-temporary-borrow-maybe-escape.cat"
    imported_escape = ir_fixtures / "mir-check-imported-escape" / "main.cat"
    for path in (escape, imported_escape):
        for mode in ("check", "validate"):
            result = run(mode, path)
            if result.returncode != 1 or result.stdout:
                fail(f"{mode} must reject the Maybe[Str] temporary "
                     f"escape ({path.name}) on stderr only", result)
            if ("error[CAT0202]" not in result.stderr
                    or "borrows a temporary value" not in result.stderr
                    or "Workspace graph validated" in result.stderr):
                fail(f"{mode} escape rejection must be the CAT0202 "
                     "MIR diagnostic, with no success summary", result)
    imported = run("validate", imported_escape)
    if "lib.cat:17:5" not in imported.stderr:
        fail("validate MIR finding in an imported module must point "
             "at the defining file", imported)

    # The named-owner pair is legal and validates, entry included.
    named = ir_fixtures / "mir-temporary-borrow-maybe-named.cat"
    legal = run("validate", named)
    if legal.returncode != 0 or not legal.stdout.startswith(
            "Workspace graph validated"):
        fail("validate must pass the named-owner Maybe pair", legal)
    if "entry module: mir-temporary-borrow-maybe-named" not in legal.stdout:
        fail("validate success must name the entry module", legal)

    # Entry is still required by validate alone: a library module
    # passes check but not validate.
    library = root / "validate-library.cat"
    library.write_text(
        "share fn answer() -> Int32 {\n    return 42\n}\n",
        encoding="utf-8")
    if run("check", library).returncode != 0:
        fail("check must keep passing a library without main")
    no_entry = run("validate", library)
    if (no_entry.returncode != 1 or no_entry.stdout
            or "Entry module must define `fn main()`"
            not in no_entry.stderr):
        fail("validate must still require an entry point", no_entry)

    # Warnings keep check semantics in validate: dead code and a
    # semantic warning warn and pass; with a MIR escape the error
    # comes first and the warning after it, exactly as in check.
    dead_warning = ("warning[CAT0301]: unused private function "
                    "'unused_helper'")
    dead_only = root / "validate-dead-only.cat"
    dead_only.write_text(
        "fn unused_helper() -> Int32 { return 41 }\n"
        "fn main() -> Int32 {\n"
        "    9\n"
        "    println(\"alive\")\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    warned = run("validate", dead_only)
    if warned.returncode != 0 or not warned.stdout.startswith(
            "Workspace graph validated"):
        fail("validate with warnings alone must pass like check", warned)
    assert_diagnostic_order(warned, (
        "warning[CAT0106]: Non-final expression value is ignored",
        dead_warning))
    dead_escape = root / "validate-dead-escape.cat"
    escape_source = escape.read_text(encoding="utf-8")
    dead_escape.write_text(
        "fn unused_helper() -> Int32 { return 41 }\n"
        + escape_source[escape_source.index("shape Box"):],
        encoding="utf-8")
    rejected = run("validate", dead_escape)
    if rejected.returncode != 1 or rejected.stdout:
        fail("validate dead code + MIR escape must fail", rejected)
    assert_diagnostic_order(rejected, (
        "error[CAT0202]: 'part' borrows a temporary value that is "
        "destroyed at the end of the statement.", dead_warning))

    if WINDOWS_NATIVE:
        # No native Windows backend exists yet, and the metacharacter
        # folder names below are not legal Windows paths.
        return

    # Exact exit-status forwarding, stdout untouched, Running line
    # still printed before the program runs.
    for code in (2, 7, 42, 101, 255):
        source = root / f"run-exit-{code}.cat"
        source.write_text(
            f'fn main() -> Int32 {{ println("exit-{code}") '
            f"return {code} }}\n", encoding="utf-8")
        result = run("run", source, cwd=root)
        if result.returncode != code:
            fail(f"claw run must forward exit status {code} exactly",
                 result)
        if result.stdout.replace("\r\n", "\n") != f"exit-{code}\n":
            fail("claw run program stdout must stay clean", result)
        if "     Running " not in result.stderr:
            fail("claw run must keep the Running line", result)

    # Shell metacharacters in the folder name are a literal path,
    # never shell input: the program runs, nothing else does.
    evil = root / 'evil"; touch PWNED; echo "'
    evil.mkdir()
    (evil / "main.cat").write_text(
        'fn main() -> Int32 { println("ran-marker") return 7 }\n',
        encoding="utf-8")
    injected = run("run", evil / "main.cat", cwd=root)
    if (root / "PWNED").exists():
        fail("claw run executed shell syntax from the folder name",
             injected)
    if injected.returncode != 7 or injected.stdout != "ran-marker\n":
        fail("claw run in a metacharacter folder must run the "
             "program and forward its exit status", injected)
    if "     Running " not in injected.stderr:
        fail("claw run metacharacter path lost the Running line",
             injected)

    # An explicit output path is likewise one literal path.
    plain = root / "run-explicit.cat"
    plain.write_text(
        'fn main() -> Int32 { println("explicit-marker") return 42 }\n',
        encoding="utf-8")
    explicit_out = root / 'out"; touch PWNED; echo "'
    explicit = run("run", plain, explicit_out, cwd=root)
    if (root / "PWNED").exists():
        fail("claw run executed shell syntax from the output path",
             explicit)
    if explicit.returncode != 42 or explicit.stdout != "explicit-marker\n":
        fail("claw run with a metacharacter output path must run "
             "the program and forward its exit status", explicit)

    subst = root / "sp ace $(touch PWNED2) `touch PWNED3` 'quoted'"
    subst.mkdir()
    (subst / "main.cat").write_text(
        'fn main() -> Int32 { println("subst-marker") return 0 }\n',
        encoding="utf-8")
    substituted = run("run", subst / "main.cat", cwd=root)
    if (root / "PWNED2").exists() or (root / "PWNED3").exists():
        fail("claw run executed a substitution from the folder name",
             substituted)
    if substituted.returncode != 0 or substituted.stdout != "subst-marker\n":
        fail("claw run in a space/quote/substitution folder must run "
             "the program", substituted)

    # A program killed by a signal (integer-overflow fatal aborts)
    # kills claw by the same signal; its stdout before the defect
    # and the fatal line on stderr both survive intact.
    overflow = root / "run-overflow.cat"
    overflow.write_text(
        "fn main() -> Int32 {\n"
        "    println(\"before-overflow\")\n"
        "    var x: Int32 = 2147483647\n"
        "    x = x + 1\n"
        "    println(x)\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    crashed = run("run", overflow, cwd=root)
    if os.name == "posix" and crashed.returncode != -signal.SIGABRT:
        fail("claw run must die by the program's signal (SIGABRT)",
             crashed)
    if crashed.stdout != "before-overflow\n":
        fail("claw run lost program stdout before the defect", crashed)
    if ("     Running " not in crashed.stderr
            or "fatal: integer overflow" not in crashed.stderr):
        fail("claw run must keep Running line and program stderr",
             crashed)


def is_frontend_only_variant() -> bool:
    version = run("--version")
    if version.returncode != 0:
        fail("claw --version failed", version)
    return "no-LLVM frontend-only variant" in version.stdout


def assert_unknown_backend(result: subprocess.CompletedProcess[str],
                           token: str, verb: str = "build") -> None:
    """The retired backend-selection flag is a generic unknown
    option on every verb: no special recognition, no artifact, no
    success summary, and the one usage form as tutor."""
    if result.returncode != 1 or result.stdout:
        fail("unknown backend selection must fail on stderr only", result)
    expect = f"error: unknown build option --native-backend={token}"
    if expect not in result.stderr:
        fail(f"unknown backend must print the generic error: {expect}",
             result)
    form = ("claw run [--release] [input] [output]" if verb == "run"
            else "claw build [--release] [input] [output]")
    if f"use '{form}'" not in result.stderr:
        fail(f"unknown backend must tutor '{form}'", result)
    if "Completed" in result.stderr or "Output " in result.stderr:
        fail("unknown backend rejection produced a success summary", result)


COMMANDS = ("build", "run", "check", "validate", "init", "fmt", "clean",
            "doc", "ast", "hir", "mir", "mir-check", "lir", "llvm", "help",
            "version")


def run_help_surface_tests(root: Path) -> None:
    """One help surface, three spellings, stdout + exit 0, plain
    exact text through a pipe; usage errors named on stderr."""
    global_help = run("--help")
    for argv in (("-h",), ("help",)):
        alias = run(*argv)
        if alias.returncode != 0 or alias.stderr \
                or alias.stdout != global_help.stdout:
            fail(f"claw {argv[0]} must print the global help on stdout",
                 alias)
    if global_help.returncode != 0 or global_help.stderr:
        fail("claw --help must succeed on stdout only", global_help)
    if "\x1b" in global_help.stdout:
        fail("piped --help must contain no escape bytes", global_help)
    if "--native-backend" in global_help.stdout:
        fail("help still offers a backend-selection flag", global_help)
    for needle in ("Claw, the C@ compiler", "Usage:", "Commands:",
                   "claw build [--release] [input] [output]",
                   "claw llvm [--release] [input]",
                   "claw help [command]"):
        if needle not in global_help.stdout:
            fail(f"global help missing {needle!r}", global_help)
    for command in COMMANDS:
        via_flag = run(command, "--help")
        via_short = run(command, "-h")
        via_help = run("help", command)
        for label, result in (("--help", via_flag), ("-h", via_short),
                              ("help", via_help)):
            if result.returncode != 0 or result.stderr or not result.stdout:
                fail(f"claw {command} {label} must print help on stdout, "
                     f"exit 0", result)
            if "\x1b" in result.stdout:
                fail(f"piped claw {command} help must be plain", result)
        if not (via_flag.stdout == via_short.stdout == via_help.stdout):
            fail(f"claw {command} help spellings disagree", via_flag)
        if f"claw {command}" not in via_flag.stdout:
            fail(f"claw {command} --help must name its usage", via_flag)
    # Symlink/output contracts are stated in help exactly as
    # implemented (ratified design decision, 26 Dec 2026).
    for command, needles in (
            ("build", ("may", "replace the regular file it names",
                       "followed to its target file, link preserved",
                       "never a", "source/input file",
                       "forged ELF header is not proof",
                       "proven on POSIX (Linux)",
                       "Windows symlink behavior is not",
                       "live-proven yet")),
            ("run", ("symlink is followed to its target file",
                     "proven on POSIX (Linux)",
                     "not live-proven yet")),
            ("init", ("symlink folder is followed",
                      "real target folder",
                      "Windows", "not live-proven yet")),
            ("clean", ("symlink root", "real target",
                       "artifact symlink loses",
                       "symlinked intermediate folder",
                       "proven on", "POSIX (Linux)",
                       "not", "live-proven yet")),
            ("fmt", ("symlink", "target formatted, link preserved",
                     "symlink folder is followed to its real",
                     "symlinks found inside the tree",
                     "proven on POSIX (Linux)",
                     "not live-proven yet"))):
        help_text = run(command, "--help").stdout
        for needle in needles:
            if needle not in help_text:
                fail(f"claw {command} --help must state {needle!r}")
    # Usage errors: named, stderr, exit 1, did-you-mean when close.
    typo = run("chek", root / "hello.cat")
    if typo.returncode != 1 or typo.stdout \
            or "error: unknown command 'chek'" not in typo.stderr \
            or "did you mean 'claw check'?" not in typo.stderr \
            or "Usage:" not in typo.stderr:
        fail("typo command must error with did-you-mean + usage", typo)
    far = run("frobnicate")
    if far.returncode != 1 or far.stdout \
            or "error: unknown command 'frobnicate'" not in far.stderr \
            or "did you mean" in far.stderr:
        fail("far unknown command must error without a suggestion", far)
    extra = run("--help", "hello.cat")
    if extra.returncode != 1 or extra.stdout \
            or "unexpected argument 'hello.cat' after '--help'" not in extra.stderr:
        fail("--help with an extra argument must be a usage error", extra)
    for argv in (("build", "-h", "hello.cat"), ("build", "hello.cat", "-h"),
                 ("check", "--help", "hello.cat")):
        result = run(*argv)
        if result.returncode != 1 or result.stdout \
                or "unexpected argument 'hello.cat' with 'claw " not in result.stderr \
                or "on its own" not in result.stderr:
            fail(f"claw {' '.join(argv)} must be a usage error, not help "
                 "ignoring the extra argument", result)
    unknown_help = run("help", "chek")
    if unknown_help.returncode != 1 or unknown_help.stdout \
            or "did you mean 'claw check'?" not in unknown_help.stderr:
        fail("claw help <typo> must suggest the near command", unknown_help)
    for argv in (("check", "--bogus", "x.cat"), ("llvm", "--bogus", "x.cat"),
                 ("doc", "--bogus"), ("fmt", "--bogus"), ("clean", "--bogus"),
                 ("init", "--bogus"), ("check", "a.cat", "b.cat")):
        result = run(*argv)
        if result.returncode != 1 or result.stdout \
                or "error:" not in result.stderr \
                or "Usage:" not in result.stderr:
            fail(f"claw {' '.join(argv)} must be a named usage error",
                 result)


def run_pty(args: list[str], env_extra: dict[str, str],
            cwd: Path) -> tuple[int, bytes]:
    """Run claw with stdout+stderr on one raw pty (POSIX only)."""
    import pty as pty_module
    import select
    import tty as tty_module
    master, slave = pty_module.openpty()
    tty_module.setraw(slave)
    env = dict(os.environ, TERM="xterm")
    env.pop("NO_COLOR", None)
    for key, value in env_extra.items():
        if value is None:
            env.pop(key, None)
        else:
            env[key] = value
    process = subprocess.Popen(
        [str(CLAW), *args], stdin=subprocess.DEVNULL, stdout=slave,
        stderr=slave, cwd=cwd, env=env, close_fds=True)
    os.close(slave)
    output = bytearray()
    try:
        while True:
            ready, _, _ = select.select([master], [], [], 30)
            if not ready:
                process.kill()
                raise AssertionError(f"pty run timed out: {args}")
            try:
                chunk = os.read(master, 8192)
            except OSError:
                break
            if not chunk:
                break
            output.extend(chunk)
    finally:
        os.close(master)
    return process.wait(), bytes(output)


def strip_ansi(data: bytes) -> bytes:
    return re.sub(rb"\x1b\[[0-9;]*m", b"", data)


def plain_pty(data: bytes) -> bytes:
    """PTY bytes with every escape sequence removed, CR kept."""
    return re.sub(rb"\x1b\[[0-9;]*[A-Za-z]", b"", data)


def progress_counters(data: bytes) -> list[bytes]:
    return [done + b"/" + total for done, total in
            re.findall(rb"\[(\d+)/(\d+)\]", plain_pty(data))]


def assert_full_progress(label: str, data: bytes,
                         counters: list[bytes], package: bytes,
                         version: bytes, total: int) -> bytes:
    """The progress counter sequence is exact, the one-short
    render is overwritten (never frozen with a newline), and the
    full line closes before any continuation line below it."""
    if progress_counters(data) != counters:
        raise AssertionError(
            f"{label}: progress counters {progress_counters(data)} "
            f"!= exact {counters}: {data!r}")
    short = b"[%d/%d]\x1b[0m" % (total - 1, total)
    if short + b"\r\x1b[K" not in data or short + b"\n" in data:
        raise AssertionError(
            f"{label}: one-short progress render must be overwritten "
            f"by the full render, not frozen above Completed: {data!r}")
    plain = plain_pty(data)
    full_line = (b"Building " + package + b" v" + version +
                 b" [====================] Linking [%d/%d]\n"
                 % (total, total))
    if plain.count(full_line) != 1:
        raise AssertionError(
            f"{label}: exact full progress line {full_line!r} must "
            f"appear once: {plain!r}")
    # No placeholder identity ever paints: every render names
    # the real package and version from the first line on
    # (integration44: the initial render used to paint the
    # placeholder `app` v0.1.0 with a guessed total).
    identities = re.findall(rb"Building (\S+) v(\S+)", plain)
    if not identities or any(
            identity != (package, version)
            for identity in identities):
        raise AssertionError(
            f"{label}: every progress render must name "
            f"{package!r} v{version!r}, got {identities!r}: "
            f"{plain!r}")
    return plain


def progress_passes(data: bytes) -> list[bytes]:
    """The pass label of every progress render, in order."""
    return re.findall(
        rb"\] (Resolving|Checking ownership|Checking|Preparing|"
        rb"Generating code|Linking) \[",
        plain_pty(data))


def run_pty_color_tests(root: Path, frontend_only: bool) -> None:
    """TTY help/usage errors are colored in the Claw palette;
    NO_COLOR is byte-exact plain; progress emits no ESC[K unless
    the terminal is color-capable."""
    if os.name == "nt" or sys.platform.startswith(("msys", "cygwin")):
        return
    pipe_help = run("--help").stdout.encode()
    rc, colored = run_pty(["--help"], {}, root)
    if rc != 0:
        raise AssertionError(f"pty --help rc={rc}: {colored!r}")
    for code in (b"\x1b[1;36m", b"\x1b[1;32m", b"\x1b[33m", b"\x1b[37m"):
        if code not in colored:
            raise AssertionError(
                f"pty --help missing palette code {code!r}: {colored!r}")
    if strip_ansi(colored) != pipe_help:
        raise AssertionError(
            "pty --help stripped of color must equal the pipe text")
    rc, plain = run_pty(["--help"], {"NO_COLOR": "1"}, root)
    if rc != 0 or b"\x1b" in plain or plain != pipe_help:
        raise AssertionError(
            f"NO_COLOR pty --help must be exact plain text: {plain!r}")
    rc, command_help = run_pty(["build", "--help"], {}, root)
    if rc != 0 or b"\x1b[1;36m" not in command_help \
            or strip_ansi(command_help) != run("build", "--help").stdout.encode():
        raise AssertionError(f"pty build --help wrong: {command_help!r}")
    rc, usage_error = run_pty(["chek", "x.cat"], {}, root)
    if rc != 1 or b"\x1b[1;31merror:\x1b[0m" not in usage_error \
            or b"did you mean 'claw check'?" not in strip_ansi(usage_error):
        raise AssertionError(f"pty usage error must be colored: {usage_error!r}")
    rc, plain_error = run_pty(["chek", "x.cat"], {"NO_COLOR": "1"}, root)
    if rc != 1 or b"\x1b" in plain_error:
        raise AssertionError(f"NO_COLOR usage error must be plain: {plain_error!r}")
    # TERM unset, empty, or dumb is plain even on a TTY
    # (integration batch 30: unset/empty used to color).
    for label, extra in (("TERM unset", {"TERM": None}),
                         ("TERM empty", {"TERM": ""}),
                         ("TERM dumb", {"TERM": "dumb"})):
        rc, plain_term = run_pty(["--help"], extra, root)
        if rc != 0 or b"\x1b" in plain_term or plain_term != pipe_help:
            raise AssertionError(
                f"{label} pty --help must be exact plain text: "
                f"{plain_term!r}")
    if frontend_only:
        return
    hello = root / "pty-hello.cat"
    hello.write_text('fn main() -> Int32 { println("pty") return 0 }\n',
                     encoding="utf-8")
    rc, progress = run_pty(
        ["build", str(hello), str(root / "pty-out")], {"NO_COLOR": "1"}, root)
    if rc != 0 or b"\x1b" in progress or b"\r" in progress \
            or b"Building" in progress \
            or not re.fullmatch(
                rb"Completed `\[debug \+ unoptimized\]` build in "
                rb"[0-9.]+s\n     Output " +
                re.escape(str(root / "pty-out").encode()) + rb"\n",
                progress):
        raise AssertionError(
            f"NO_COLOR pty build must be the exact plain summary, "
            f"no progress or escapes at all: {progress!r}")
    if (root / "pty-out.ll").exists():
        raise AssertionError("pty build wrote a sibling .ll")
    rc, progress = run_pty(
        ["build", str(hello), str(root / "pty-out")], {}, root)
    if rc != 0 or b"\x1b[K" not in progress or b"Completed" not in progress:
        raise AssertionError(
            f"color pty build must animate with ESC[K: {progress!r}")

    # Progress order (integration batch 40): the counter reaches
    # full first and that line stays, with Completed and every
    # continuation below it. It used to stop at 5/6 -- the line
    # was closed before linking even ran and the final step was
    # counted in succeed() without ever being rendered -- so
    # Completed appeared under an unfinished bar. The counted
    # steps are the real ones: resolving, checking and checking
    # ownership per unit, lowering, generating code, linking.
    def write_project(name: str, version: str, main: str,
                      extra_toml: str = "") -> Path:
        project = root / name
        project.mkdir(parents=True, exist_ok=True)
        (project / "claw.toml").write_text(
            f'[project]\nname = "{name}"\nversion = "{version}"\n'
            'edition = "0.3"\nentry = "main.cat"\n' + extra_toml +
            '\n[dependencies]\n', encoding="utf-8")
        (project / "main.cat").write_text(main, encoding="utf-8")
        return project

    # One-unit project: exactly six steps, exact byte order at
    # the tail, for build, build --release, and build-native.
    prog6 = write_project(
        "prog6", "0.1.0",
        'fn main() -> Int32 { println("prog6") return 0 }\n')
    # Exact renders (integration44): the first line already
    # names the real package/total, and Checking paints once
    # per unit at its own counter, never twice at [1/6].
    counters6 = [b"0/6", b"1/6", b"2/6", b"3/6", b"4/6",
                 b"5/6", b"6/6"]
    passes6 = [b"Resolving", b"Checking", b"Checking ownership",
               b"Preparing", b"Generating code", b"Linking",
               b"Linking"]
    for label, argv, profile, folder in (
            ("build", ["build", str(prog6)],
             rb"`\[debug \+ unoptimized\]`", "debug"),
            ("build --release", ["build", "--release", str(prog6)],
             rb"`release`", "release"),
            ("build-native", ["build-native", str(prog6)],
             rb"`\[debug \+ unoptimized\]`", "debug")):
        rc, data = run_pty(argv, {}, root)
        plain = assert_full_progress(
            label, data, counters6, b"prog6", b"0.1.0", 6)
        tail = (rb"Building prog6 v0\.1\.0 \[====================\] "
                rb"Linking \[6/6\]\nCompleted prog6 v0\.1\.0\n"
                rb"Completed " + profile + rb" build in [0-9.]+s\n"
                rb"     Output " + re.escape(
                    str(prog6 / "target" / folder / "prog6").encode()) +
                rb"\n\Z")
        if rc != 0 or not re.search(tail, plain):
            raise AssertionError(
                f"{label}: full progress, then Completed, then "
                f"Output, in that exact order: {plain!r}")
        if b"[6/6]\x1b[0m\n\x1b[32mCompleted\x1b[0m" not in data:
            raise AssertionError(
                f"{label}: Completed must start on the line directly "
                f"below the full progress line: {data!r}")
        if progress_passes(data) != passes6:
            raise AssertionError(
                f"{label}: exact pass sequence {passes6} "
                f"expected, got {progress_passes(data)}: "
                f"{plain!r}")

    # Non-TTY pipe: no progress bytes at all, exact summary only.
    piped = run("build", prog6)
    if piped.returncode != 0 or piped.stdout or not re.fullmatch(
            r"Completed `\[debug \+ unoptimized\]` build in [0-9.]+s\n"
            r"     Output " + re.escape(
                str(prog6 / "target" / "debug" / "prog6")) + r"\n",
            piped.stderr):
        fail("non-TTY build must print only the exact plain summary",
             piped)

    # Bare build / build --release in the workspace root (batch
    # 50) paint the same exact progress as the explicit folder
    # form; NO_COLOR is the exact plain summary; a bare build in
    # a single-file folder paints no progress and its colored
    # tutor strips to the exact pipe text.
    for label, argv, profile, folder in (
            ("bare build", ["build"],
             rb"`\[debug \+ unoptimized\]`", "debug"),
            ("bare build --release", ["build", "--release"],
             rb"`release`", "release")):
        rc, data = run_pty(argv, {}, prog6)
        plain = assert_full_progress(
            label, data, counters6, b"prog6", b"0.1.0", 6)
        if rc != 0 or not re.search(
                rb"Linking \[6/6\]\nCompleted prog6 v0\.1\.0\n"
                rb"Completed " + profile + rb" build in [0-9.]+s\n"
                rb"     Output " + re.escape(
                    str(prog6 / "target" / folder / "prog6").encode())
                + rb"\n\Z", plain):
            raise AssertionError(
                f"{label}: full progress, Completed, Output in "
                f"exact order: {plain!r}")
        if progress_passes(data) != passes6:
            raise AssertionError(
                f"{label}: exact pass sequence {passes6} expected, "
                f"got {progress_passes(data)}: {plain!r}")
    rc, data = run_pty(["build"], {"NO_COLOR": "1"}, prog6)
    if rc != 0 or b"\x1b" in data or b"\r" in data \
            or not re.fullmatch(
                rb"Completed `\[debug \+ unoptimized\]` build in "
                rb"[0-9.]+s\n     Output " + re.escape(
                    str(prog6 / "target" / "debug" / "prog6").encode())
                + rb"\n", data):
        raise AssertionError(
            f"NO_COLOR bare build must be the exact plain summary: "
            f"{data!r}")
    single = root / "pty-single"
    single.mkdir(exist_ok=True)
    (single / "hello.cat").write_text(
        'fn main() -> Int32 { println("hello") return 0 }\n',
        encoding="utf-8")
    piped_single = run("build", cwd=single)
    rc, data = run_pty(["build"], {}, single)
    if rc != 1 or b"Building" in data or b"Completed" in data \
            or b"\x1b[1;31m" not in data \
            or strip_ansi(data) != piped_single.stderr.encode() \
            or b"has no claw.toml" not in strip_ansi(data) \
            or b"error: build failed for `pty-single`" \
            not in strip_ansi(data):
        raise AssertionError(
            f"pty bare build in a single-file folder must be the "
            f"colored tutor, no progress: {data!r}")
    rc, data = run_pty(["build"], {"NO_COLOR": "1"}, single)
    if rc != 1 or b"\x1b" in data \
            or data != piped_single.stderr.encode():
        raise AssertionError(
            f"NO_COLOR bare build rejection must equal the pipe "
            f"text exactly: {data!r}")

    # Two-unit project: eight steps (2 per unit + 4), and claw
    # run keeps the same order through Running and program output.
    multi = write_project(
        "progmulti", "0.2.0",
        "import src.lib.{ add }\n"
        "fn main() -> Int32 { println(add(20, 22)) return 0 }\n")
    (multi / "src").mkdir(exist_ok=True)
    (multi / "src" / "lib.cat").write_text(
        "share fn add(left: Int32, right: Int32) -> Int32 "
        "{ return left + right }\n", encoding="utf-8")
    counters8 = [b"0/8", b"1/8", b"2/8", b"3/8", b"4/8",
                 b"5/8", b"6/8", b"7/8", b"8/8"]
    passes8 = [b"Resolving", b"Checking", b"Checking",
               b"Checking ownership", b"Checking ownership",
               b"Preparing", b"Generating code", b"Linking",
               b"Linking"]
    rc, data = run_pty(["build", str(multi)], {}, root)
    plain = assert_full_progress(
        "multi build", data, counters8, b"progmulti", b"0.2.0", 8)
    if progress_passes(data) != passes8:
        raise AssertionError(
            f"multi build: exact pass sequence {passes8} "
            f"expected, got {progress_passes(data)}: {plain!r}")
    if rc != 0 or not re.search(
            rb"Linking \[8/8\]\nCompleted progmulti v0\.2\.0\n"
            rb"Completed `\[debug \+ unoptimized\]` build in "
            rb"[0-9.]+s\n     Output " + re.escape(
                str(multi / "target" / "debug" / "progmulti").encode()) +
            rb"\n\Z", plain):
        raise AssertionError(
            f"multi build: 8/8, then Completed, then Output: {plain!r}")
    rc, data = run_pty(["run", str(multi)], {}, multi)
    plain = assert_full_progress(
        "multi run", data, counters8, b"progmulti", b"0.2.0", 8)
    if rc != 0 or not re.search(
            rb"Linking \[8/8\]\nCompleted progmulti v0\.2\.0\n"
            rb"Completed `\[debug \+ unoptimized\]` build in "
            rb"[0-9.]+s\n     Running target/debug/progmulti\n42\n\Z",
            plain):
        raise AssertionError(
            f"multi run: 8/8, Completed, Running, program output, "
            f"in that exact order: {plain!r}")

    # Warnings are a continuation line too, debug and release
    # alike: full progress first, then the warning, then
    # Completed and Output.
    warn = write_project(
        "progwarn", "0.1.0",
        "fn unused_helper() -> Int32 { return 41 }\n"
        'fn main() -> Int32 { println("warn") return 0 }\n')
    rc, data = run_pty(["build", str(warn)], {}, root)
    plain = assert_full_progress(
        "warnings build", data, counters6, b"progwarn", b"0.1.0", 6)
    order = [plain.find(token) for token in (
        b"Linking [6/6]\nwarning[CAT0301]: unused private function "
        b"'unused_helper'",
        b"Completed progwarn v0.1.0",
        b"Completed `[debug + unoptimized]` build in ",
        b"     Output ")]
    if rc != 0 or -1 in order or order != sorted(order):
        raise AssertionError(
            f"warnings build: 6/6, warning, Completed, Output, in "
            f"that exact order: {plain!r}")

    # The same warning in release: still a warning, full
    # progress, Completed `release`, Output under target/release.
    rc, data = run_pty(["build", "--release", str(warn)], {}, root)
    plain = assert_full_progress(
        "release warnings build", data, counters6, b"progwarn",
        b"0.1.0", 6)
    order = [plain.find(token) for token in (
        b"Linking [6/6]\nwarning[CAT0301]: unused private function "
        b"'unused_helper'",
        b"Completed progwarn v0.1.0",
        b"Completed `release` build in ",
        b"     Output ")]
    if rc != 0 or -1 in order or order != sorted(order) \
            or b"error[" in plain \
            or not (warn / "target" / "release" / "progwarn").exists():
        raise AssertionError(
            f"release warnings build: 6/6, warning, Completed "
            f"release, Output, artifact, in that exact order: {plain!r}")

    # Failure never claims the full counter or Completed: a link
    # failure stops at 5/6 with the error below the frozen line.
    bad = write_project(
        "progbad", "0.1.0",
        'fn main() -> Int32 { println("bad") return 0 }\n',
        extra_toml='\n[link]\nlibraries = ["claw_missing_lib_xyz"]\n')
    rc, data = run_pty(["build", str(bad)], {}, root)
    plain = plain_pty(data)
    if rc != 1 or progress_counters(data) != counters6[:-1] \
            or b"[6/6]" in plain or b"Completed" in plain \
            or b"[5/6]\x1b[0m\n" not in data \
            or not (plain.find(b"Linking [5/6]\nerror: Cat LLD link "
                                b"failed")
                    < plain.find(b"error: build failed for `progbad`")) \
            or (bad / "target" / "debug" / "progbad").exists():
        raise AssertionError(
            f"link failure must stop at 5/6 with no full counter "
            f"and no Completed: {plain!r}")
    # A failure before the project loads (missing input)
    # paints no progress line at all: no placeholder name,
    # no counter, no Completed, just the error.
    rc, data = run_pty(
        ["build", str(root / "missing-input.cat")], {}, root)
    plain = plain_pty(data)
    if rc != 1 or b"Building" in plain or b"Completed" in plain \
            or progress_counters(data) \
            or b"missing-input" not in plain:
        raise AssertionError(
            f"missing-input failure must print no progress "
            f"line: {plain!r}")


def run_artifact_guard_tests(root: Path) -> None:
    """Implicit artifact paths never clobber source/user files;
    explicit output is the user's instruction; rebuilds over prior
    artifacts keep working."""
    collide = root / "collide"
    collide.mkdir()
    hello = collide / "hello.cat"
    hello.write_text('fn main() -> Int32 { println("guard") return 0 }\n',
                     encoding="utf-8")
    # Source named like the old sibling .ll: build succeeds and the
    # source is byte-identical afterwards (no .ll is written).
    foo_ll = collide / "foo.ll"
    foo_ll.write_text('fn main() -> Int32 { println(7) return 0 }\n',
                      encoding="utf-8")
    built = run("build", foo_ll, collide / "foo")
    assert_build(built, collide / "foo", "debug + unoptimized")
    if "println(7)" not in foo_ll.read_text(encoding="utf-8"):
        fail("build replaced the foo.ll source", built)
    # Output naming the source itself is refused, source intact.
    refused = run("build", hello, hello)
    if refused.returncode != 1 or "same file as the input source" not in refused.stderr:
        fail("output == source must be refused with a tutor", refused)
    if "println(\"guard\")" not in hello.read_text(encoding="utf-8"):
        fail("refused build modified the source", refused)
    # User file at the implicit .cat.o path: refused, both intact.
    # (A loaded source at that path hits the same guard's
    # same-file-as-source refusal.)
    bar = collide / "bar"
    bar.write_bytes(b"prior-executable\n")
    bar_obj = collide / "bar.cat.o"
    bar_obj.write_bytes(b"user data\n")
    refused = run("build", hello, bar)
    if refused.returncode != 1 \
            or "refusing to overwrite" not in refused.stderr \
            or "not a prior Claw build artifact" not in refused.stderr:
        fail("user file at .cat.o path must be refused with a tutor", refused)
    if bar.read_bytes() != b"prior-executable\n" \
            or bar_obj.read_bytes() != b"user data\n":
        fail(".cat.o guard refusal modified a sentinel", refused)
    # Symlinked artifact destinations are refused, link +
    # target intact. POSIX-proven only: skipped on Windows/
    # MSYS, where symlink behavior is not live-proven.
    if not WINDOWS_NATIVE:
        victim = collide / "victim.txt"
        victim.write_bytes(b"victim\n")
        link_obj = collide / "link.cat.o"
        link_obj.symlink_to(victim)
        refused = run("build", hello, collide / "link")
        if refused.returncode != 1 \
                or "is a symlink" not in refused.stderr:
            fail("symlinked .cat.o must be refused", refused)
        if not link_obj.is_symlink() \
                or victim.read_bytes() != b"victim\n":
            fail("symlink guard modified the link or its target",
                 refused)
    # An explicit output symlink is followed to its target
    # (ratified design decision, 26 Dec 2026): covered in detail below; the
    # implicit .cat.o symlink above stays refused.
    # Default (implicit) output over a user file is refused.
    project = collide / "standalone"
    (project / "build").mkdir(parents=True)
    (project / "app.cat").write_text(
        'fn main() -> Int32 { println("app") return 0 }\n', encoding="utf-8")
    default_out = project / "build" / f"app{EXE_SUFFIX}"
    default_out.write_bytes(b"user file, not an executable\n")
    refused = run("build", project / "app.cat", cwd=project)
    if refused.returncode != 1 \
            or "not a prior Claw build artifact" not in refused.stderr:
        fail("default output over a user file must be refused", refused)
    if default_out.read_bytes() != b"user file, not an executable\n":
        fail("default-output guard modified the user file", refused)
    # Forged ELF headers are not prior-artifact proof
    # (integration batch 30 audit): a 64-byte ET_REL/ET_EXEC/ET_DYN
    # header plus sentinel text at an implicit path is refused
    # with the sentinel byte-identical, rc nonzero.
    def forged_elf(elf_type: int) -> bytes:
        header = bytearray(64)
        header[0:4] = b"\x7fELF"
        header[4] = 2  # ELFCLASS64
        header[5] = 1  # ELFDATA2LSB
        header[6] = 1  # EV_CURRENT
        header[16:18] = elf_type.to_bytes(2, "little")
        header[18:20] = (62).to_bytes(2, "little")  # EM_X86_64
        return bytes(header) + b"SENTINEL-USER-DATA\n"
    fake_obj = collide / "fake-rel.cat.o"
    fake_obj.write_bytes(forged_elf(1))  # ET_REL
    refused = run("build", hello, collide / "fake-rel")
    if refused.returncode != 1 \
            or "not a prior Claw build artifact" not in refused.stderr:
        fail("forged ET_REL .cat.o must be refused with a tutor", refused)
    if fake_obj.read_bytes() != forged_elf(1) \
            or (collide / "fake-rel").exists():
        fail("forged ET_REL refusal modified the sentinel", refused)
    for label, elf_type in (("ET_EXEC", 2), ("ET_DYN", 3)):
        fake_project = collide / f"fake-{label.lower()}"
        (fake_project / "build").mkdir(parents=True)
        (fake_project / "app.cat").write_text(
            'fn main() -> Int32 { println("app") return 0 }\n',
            encoding="utf-8")
        fake_default = fake_project / "build" / f"app{EXE_SUFFIX}"
        fake_default.write_bytes(forged_elf(elf_type))
        refused = run("build", fake_project / "app.cat", cwd=fake_project)
        if refused.returncode != 1 \
                or "not a prior Claw build artifact" not in refused.stderr:
            fail(f"forged {label} default output must be refused", refused)
        if fake_default.read_bytes() != forged_elf(elf_type):
            fail(f"forged {label} refusal modified the sentinel", refused)
    # A minimal forged legacy symtab is not proof either
    # (integration batch 32): FILE `claw` + defined `main` symbols
    # without a genuine artifact's structure (sized global
    # FUNC main in executable code; entry + program headers
    # for an executable) are refused byte-identical at both
    # implicit paths.
    def forged_symtab_elf(elf_type: int) -> bytes:
        import struct
        strtab = b"\x00claw\x00main\x00"
        shstr = b"\x00.symtab\x00.strtab\x00.shstrtab\x00"
        def sym(name, info, shndx):
            return struct.pack("<IBBHQQ", name, info, 0, shndx, 0, 0)
        symtab = (sym(0, 0, 0) + sym(1, 0x04, 0xfff1)
                  + sym(6, 0x12, 1))
        symoff = 64
        stroff = symoff + len(symtab)
        shstroff = stroff + len(strtab)
        shoff = (shstroff + len(shstr) + 7) & ~7
        header = bytearray(64)
        header[0:4] = b"\x7fELF"
        header[4] = 2
        header[5] = 1
        header[6] = 1
        struct.pack_into("<HHIQQQIHHHHHH", header, 16, elf_type,
                         62, 1, 0, 0, shoff, 0, 64, 0, 0, 64, 4, 3)
        def section(name, typ, offset, size, link, info, align,
                    entsize):
            return struct.pack("<IIQQQQIIQQ", name, typ, 0, 0,
                               offset, size, link, info, align,
                               entsize)
        sections = b"".join([
            section(0, 0, 0, 0, 0, 0, 0, 0),
            section(1, 2, symoff, len(symtab), 2, 1, 8, 24),
            section(9, 3, stroff, len(strtab), 0, 0, 1, 0),
            section(17, 3, shstroff, len(shstr), 0, 0, 1, 0),
        ])
        data = bytes(header) + symtab + strtab + shstr
        data += b"\x00" * (shoff - len(data)) + sections
        return data + b"SENTINEL-USER-DATA\n"
    forged_obj = collide / "forged-symtab.cat.o"
    forged_obj.write_bytes(forged_symtab_elf(1))
    refused = run("build", hello, collide / "forged-symtab")
    if refused.returncode != 1 \
            or "not a prior Claw build artifact" not in refused.stderr:
        fail("forged legacy symtab .cat.o must be refused", refused)
    if forged_obj.read_bytes() != forged_symtab_elf(1) \
            or (collide / "forged-symtab").exists():
        fail("forged symtab refusal modified the sentinel", refused)
    forged_project = collide / "forged-symtab-project"
    (forged_project / "build").mkdir(parents=True)
    (forged_project / "app.cat").write_text(
        'fn main() -> Int32 { println("app") return 0 }\n',
        encoding="utf-8")
    forged_default = forged_project / "build" / f"app{EXE_SUFFIX}"
    forged_default.write_bytes(forged_symtab_elf(3))
    refused = run("build", forged_project / "app.cat",
                  cwd=forged_project)
    if refused.returncode != 1 \
            or "not a prior Claw build artifact" not in refused.stderr:
        fail("forged legacy symtab default output must be refused",
             refused)
    if forged_default.read_bytes() != forged_symtab_elf(3):
        fail("forged symtab default refusal modified the sentinel",
             refused)
    # A genuine pre-marker artifact still rebuilds: zero the
    # marker magic in a real build's executable and .cat.o
    # and the structural legacy proof accepts both.
    legacy_out = collide / "legacy-genuine"
    assert_build(run("build", hello, legacy_out), legacy_out,
                 "debug + unoptimized")
    for artifact in (legacy_out, Path(str(legacy_out) + ".cat.o")):
        data = artifact.read_bytes().replace(
            b"claw-artifact-v1\n", b"\x00" * 17)
        artifact.write_bytes(data)
    assert_build(run("build", hello, legacy_out), legacy_out,
                 "debug + unoptimized")
    # The release legacy shape rebuilds too: its runtime
    # internalized away, so the proof is the LLD comment +
    # `_start` entry + interp/executable-load structure.
    assert_build(run("build", "--release", hello, legacy_out),
                 legacy_out, "optimized")
    for artifact in (legacy_out, Path(str(legacy_out) + ".cat.o")):
        data = artifact.read_bytes().replace(
            b"claw-artifact-v1\n", b"\x00" * 17)
        artifact.write_bytes(data)
    assert_build(run("build", "--release", hello, legacy_out),
                 legacy_out, "optimized")
    # A foreign ELF with genuine-looking FILE `claw` + sized
    # `main` in `.text` but no runtime evidence is not
    # proof (integrasi33): renaming every `claw.runtime.*`
    # symbol in the object, and in the executable also the
    # LLD comment, leaves a C-artifact shape that must be
    # refused byte-identical at both implicit paths. This
    # is still an anti-clobber guard, not a signature: a
    # deliberately complete imitation stays out of scope.
    foreign_out = collide / "foreign-legacy"
    assert_build(run("build", hello, foreign_out), foreign_out,
                 "debug + unoptimized")
    foreign_obj = Path(str(foreign_out) + ".cat.o")
    foreign_obj_bytes = foreign_obj.read_bytes().replace(
        b"claw-artifact-v1\n", b"\x00" * 17).replace(
        b"claw.runtime.", b"claw.runtimX.")
    foreign_obj.write_bytes(foreign_obj_bytes)
    refused = run("build", hello, foreign_out)
    if refused.returncode != 1 \
            or "not a prior Claw build artifact" not in refused.stderr:
        fail("foreign legacy .cat.o without runtime evidence "
             "must be refused", refused)
    if foreign_obj.read_bytes() != foreign_obj_bytes:
        fail("foreign legacy .cat.o refusal modified the "
             "sentinel", refused)
    foreign_obj.unlink()
    assert_build(run("build", hello, foreign_out), foreign_out,
                 "debug + unoptimized")
    foreign_exe_bytes = foreign_out.read_bytes().replace(
        b"claw-artifact-v1\n", b"\x00" * 17).replace(
        b"claw.runtime.", b"claw.runtimX.").replace(
        b"Linker: LLD", b"Linker: XXX")
    foreign_project = collide / "foreign-legacy-project"
    (foreign_project / "build").mkdir(parents=True)
    (foreign_project / "app.cat").write_text(
        'fn main() -> Int32 { println("app") return 0 }\n',
        encoding="utf-8")
    foreign_default = foreign_project / "build" / f"app{EXE_SUFFIX}"
    foreign_default.write_bytes(foreign_exe_bytes)
    refused = run("build", foreign_project / "app.cat",
                  cwd=foreign_project)
    if refused.returncode != 1 \
            or "not a prior Claw build artifact" not in refused.stderr:
        fail("foreign legacy executable without runtime/LLD "
             "evidence must be refused", refused)
    if foreign_default.read_bytes() != foreign_exe_bytes:
        fail("foreign legacy executable refusal modified the "
             "sentinel", refused)
    # One lone legacy-shaped build-info file proves nothing;
    # the complete exact-form trio a structured build writes
    # together rebuilds (integration batch 32).
    for label, files in (
            ("lone-version",
             {"compiler-version": b"0.3.0\n"}),
            ("lone-json",
             {"build.json": b'{"name":"p","profile":"debug",'
                            b'"entry":"main.cat"}\n'}),
            ("lone-deps", {"dependency-info": b""})):
        lone_project = collide / label
        lone_project.mkdir()
        (lone_project / "claw.toml").write_text(
            '[project]\nname = "p"\nversion = "0.1.0"\n'
            'edition = "0.3"\nentry = "main.cat"\n\n'
            '[dependencies]\n', encoding="utf-8")
        (lone_project / "main.cat").write_text(
            'fn main() -> Int32 { println("lone") return 0 }\n',
            encoding="utf-8")
        lone_info = (lone_project / "target" / "debug"
                     / "build-info")
        lone_info.mkdir(parents=True)
        for name, content in files.items():
            (lone_info / name).write_bytes(content)
        refused = run("build", lone_project, cwd=collide)
        if refused.returncode != 1 \
                or "implicit build-info path" not in refused.stderr:
            fail(f"lone legacy build-info {label} must be refused",
                 refused)
        for name, content in files.items():
            if (lone_info / name).read_bytes() != content:
                fail(f"lone legacy {label} refusal modified the "
                     "sentinel", refused)
    trio_project = collide / "legacy-trio"
    trio_project.mkdir()
    (trio_project / "claw.toml").write_text(
        '[project]\nname = "p"\nversion = "0.1.0"\n'
        'edition = "0.3"\nentry = "main.cat"\n\n'
        '[dependencies]\n', encoding="utf-8")
    (trio_project / "main.cat").write_text(
        'fn main() -> Int32 { println("trio") return 0 }\n',
        encoding="utf-8")
    trio_info = trio_project / "target" / "debug" / "build-info"
    trio_info.mkdir(parents=True)
    (trio_info / "build.json").write_bytes(
        b'{"name":"p","profile":"debug","entry":"main.cat"}\n')
    (trio_info / "compiler-version").write_bytes(b"0.2.0\n")
    (trio_info / "dependency-info").write_bytes(b"")
    built = run("build", trio_project, cwd=collide)
    if built.returncode != 0:
        fail("genuine legacy build-info trio must rebuild", built)
    # Explicit output symlink (ratified design decision, 26 Dec 2026): followed to
    # its regular-file target, target replaced, link preserved;
    # the .cat.o lands beside the named output. A symlink (or
    # hardlink) to a source is still refused, source intact.
    if not WINDOWS_NATIVE:
        explicit_target = collide / "explicit-target"
        explicit_target.write_bytes(b"old user file\n")
        explicit_link = collide / "explicit-link"
        explicit_link.symlink_to(explicit_target)
        built = run("build", hello, explicit_link)
        assert_build(built, explicit_link, "debug + unoptimized")
        if not explicit_link.is_symlink() \
                or os.readlink(explicit_link) != str(explicit_target):
            fail("explicit output symlink must be preserved", built)
        if explicit_target.read_bytes()[:4] != b"\x7fELF":
            fail("explicit output symlink target must be replaced", built)
        if not Path(str(explicit_link) + ".cat.o").is_file():
            fail(".cat.o must land beside the named output", built)
        dangling_target = collide / "dangling-target"
        dangling_link = collide / "dangling-link"
        dangling_link.symlink_to(dangling_target)
        built = run("build", hello, dangling_link)
        assert_build(built, dangling_link, "debug + unoptimized")
        if not dangling_link.is_symlink() \
                or dangling_target.read_bytes()[:4] != b"\x7fELF":
            fail("dangling explicit symlink must create its target", built)
        source_link = collide / "source-link"
        source_link.symlink_to(hello)
        refused = run("build", hello, source_link)
        if refused.returncode != 1 \
                or "same file as the input source" not in refused.stderr:
            fail("output symlink to source must be refused", refused)
        if "println(\"guard\")" not in hello.read_text(encoding="utf-8"):
            fail("source-symlink refusal modified the source", refused)
        hard_link = collide / "hard-link"
        os.link(hello, hard_link)
        refused = run("build", hello, hard_link)
        if refused.returncode != 1 \
                or "same file as the input source" not in refused.stderr:
            fail("output hardlink to source must be refused", refused)
        if "println(\"guard\")" not in hello.read_text(encoding="utf-8"):
            fail("hardlink refusal modified the source", refused)
        # Implicit build-info user file: refused before writing.
        info_project = collide / "info-project"
        info_project.mkdir()
        (info_project / "claw.toml").write_text(
            '[project]\nname = "info-project"\nversion = "0.1.0"\n'
            'edition = "0.3"\nentry = "main.cat"\n\n[dependencies]\n',
            encoding="utf-8")
        (info_project / "main.cat").write_text(
            'fn main() -> Int32 { println("info") return 0 }\n',
            encoding="utf-8")
        info_dir = info_project / "target" / "debug" / "build-info"
        info_dir.mkdir(parents=True)
        (info_dir / "build.json").write_bytes(b"user build info\n")
        refused = run("build", info_project, cwd=collide)
        if refused.returncode != 1 \
                or "implicit build-info path" not in refused.stderr:
            fail("user build-info file must be refused", refused)
        if (info_dir / "build.json").read_bytes() != b"user build info\n":
            fail("build-info refusal modified the sentinel", refused)
        # Merely similar build-info shapes are not prior-
        # artifact proof (integration batch 31): each is refused with
        # the sentinel byte-identical, while a genuine marked
        # build-info set rebuilds exact.
        for label, name, content in (
                ("dep-words", "dependency-info", b"hello world"),
                ("dep-words-nl", "dependency-info", b"hello world\n"),
                ("ver-other", "compiler-version", b"1.2.3"),
                ("ver-other-nl", "compiler-version", b"1.2.3\n"),
                ("json-entry", "build.json",
                 b'{"name":"mine","profile":"debug","entry":"x"}'),
                ("json-entry-nl", "build.json",
                 b'{"name":"mine","profile":"debug","entry":"x"}\n')):
            shape_project = collide / f"shape-{label}"
            shape_project.mkdir()
            (shape_project / "claw.toml").write_text(
                '[project]\nname = "p"\nversion = "0.1.0"\n'
                'edition = "0.3"\nentry = "main.cat"\n\n'
                '[dependencies]\n', encoding="utf-8")
            (shape_project / "main.cat").write_text(
                'fn main() -> Int32 { println("shape") return 0 }\n',
                encoding="utf-8")
            shape_info = (shape_project / "target" / "debug"
                          / "build-info")
            shape_info.mkdir(parents=True)
            (shape_info / name).write_bytes(content)
            refused = run("build", shape_project, cwd=collide)
            if refused.returncode != 1 \
                    or "implicit build-info path" not in refused.stderr:
                fail(f"similar build-info {label} must be refused",
                     refused)
            if (shape_info / name).read_bytes() != content:
                fail(f"build-info {label} refusal modified the "
                     "sentinel", refused)
        genuine_project = collide / "genuine-info"
        genuine_project.mkdir()
        # A real path dependency: a version-only dependency is
        # never opaque since i72 (paw.lock + cache), so the
        # dependency-info shape is proven with the local form.
        foo_lib = collide / "foo-lib"
        foo_lib.mkdir()
        (foo_lib / "claw.toml").write_text(
            '[project]\nname = "foo"\nversion = "0.1.0"\n'
            'edition = "0.3"\nentry = "lib.cat"\n\n'
            '[dependencies]\n', encoding="utf-8")
        (foo_lib / "lib.cat").write_text(
            'share fn answer() -> Int32 { return 42 }\n',
            encoding="utf-8")
        (genuine_project / "claw.toml").write_text(
            '[project]\nname = "p"\nversion = "0.1.0"\n'
            'edition = "0.3"\nentry = "main.cat"\n\n'
            '[dependencies]\nfoo = { path = "../foo-lib" }\n',
            encoding="utf-8")
        (genuine_project / "main.cat").write_text(
            'fn main() -> Int32 { println("genuine") return 0 }\n',
            encoding="utf-8")
        for _ in range(2):
            built = run("build", genuine_project, cwd=collide)
            if built.returncode != 0:
                fail("genuine build-info rebuild must succeed", built)
        genuine_info = (genuine_project / "target" / "debug"
                        / "build-info")
        if b'"generator":"claw-artifact-v1"' not in \
                (genuine_info / "build.json").read_bytes() \
                or not (genuine_info / "compiler-version") \
                .read_bytes().endswith(b"\nclaw-artifact-v1\n") \
                or (genuine_info / "dependency-info").read_bytes() \
                != b"# claw-artifact-v1\nfoo path:../foo-lib\n":
            fail("marked build-info contents changed shape", built)
        # Dangling explicit output chain: out -> mid -> created
        # (absent) creates the final target, links preserved;
        # a loop, a FIFO target, and /dev/null stay refused
        # whole.
        chain_dir = collide / "chain"
        chain_dir.mkdir()
        (chain_dir / "mid").symlink_to(chain_dir / "created")
        (chain_dir / "out").symlink_to(chain_dir / "mid")
        built = run("build", hello, chain_dir / "out")
        assert_build(built, chain_dir / "out", "debug + unoptimized")
        if not (chain_dir / "out").is_symlink() \
                or not (chain_dir / "mid").is_symlink() \
                or (chain_dir / "created").read_bytes()[:4] != b"\x7fELF":
            fail("dangling output chain must create its final "
                 "target with links preserved", built)
        (chain_dir / "loop-a").symlink_to(chain_dir / "loop-b")
        (chain_dir / "loop-b").symlink_to(chain_dir / "loop-a")
        refused = run("build", hello, chain_dir / "loop-a")
        if refused.returncode != 1 \
                or "symlink loop" not in refused.stderr:
            fail("output symlink loop must be refused by name",
                 refused)
        # A chain longer than the 40-hop limit is refused
        # naming the limit, not mislabeled a loop.
        long_dir = collide / "long-chain"
        long_dir.mkdir()
        for i in range(46, 0, -1):
            (long_dir / f"link{i}").symlink_to(
                long_dir / f"link{i + 1}")
        refused = run("build", hello, long_dir / "link1")
        if refused.returncode != 1 \
                or "symlink chain longer than 40 hops" \
                not in refused.stderr \
                or "symlink loop" in refused.stderr:
            fail("over-long output symlink chain must name "
                 "the hop limit", refused)
        if (long_dir / "link47").exists():
            fail("over-long chain refusal created its target",
                 refused)
        os.mkfifo(chain_dir / "pipe")
        (chain_dir / "fifo-out").symlink_to(chain_dir / "pipe")
        refused = run("build", hello, chain_dir / "fifo-out")
        if refused.returncode != 1 \
                or "not a regular file" not in refused.stderr:
            fail("output symlink to FIFO must be refused", refused)
        refused = run("build", hello, "/dev/null")
        if refused.returncode != 1 \
                or "not a regular file" not in refused.stderr:
            fail("explicit /dev/null output must be refused", refused)
        # Implicit output parent symlink is never followed.
        parent_project = collide / "parent-project"
        parent_project.mkdir()
        (parent_project / "app.cat").write_text(
            'fn main() -> Int32 { println("parent") return 0 }\n',
            encoding="utf-8")
        outside = collide / "parent-outside"
        outside.mkdir()
        (parent_project / "build").symlink_to(outside, target_is_directory=True)
        refused = run("build", parent_project / "app.cat",
                      cwd=parent_project)
        if refused.returncode != 1 \
                or "not a real folder" not in refused.stderr:
            fail("symlinked implicit build/ must be refused", refused)
        if list(outside.iterdir()):
            fail("build wrote through the symlinked build/ folder", refused)
    # Rebuild over prior artifacts (ELF executable + .cat.o) works,
    # and still writes no .ll.
    out = collide / "rebuild"
    assert_build(run("build", hello, out), out, "debug + unoptimized")
    assert_build(run("build", "--release", hello, out), out, "optimized")
    assert_build(run("build", hello, out), out, "debug + unoptimized")
    if (collide / "rebuild.ll").exists():
        fail("rebuild wrote a sibling .ll")
    if not Path(str(out) + ".cat.o").is_file():
        fail("rebuild omitted the .cat.o object")
    # Prior-artifact proof marker rides in both artifacts,
    # debug and release alike.
    leaked = [path.name for path in collide.iterdir()
              if path.name.endswith(".claw-staging")]
    if leaked:
        fail(f"staging files leaked from artifact-guard builds: {leaked}")
    for artifact in (out, Path(str(out) + ".cat.o")):
        data = artifact.read_bytes()
        if b".claw.artifact" not in data \
                or b"claw-artifact-v1\n" not in data:
            fail(f"artifact marker missing from {artifact}")


def run_workspace_default_tests(root: Path, frontend_only: bool) -> None:
    """One default-input rule (integration batch 50): every project
    verb with no [input] means the current folder, which must be a
    project root -- `claw build` and `claw build --release`
    included, exactly like `claw run` already did. A folder
    without claw.toml (a lone .cat file, a project subfolder) is
    rejected with the init/single-file/project-root tutor on
    every verb, never searched for an entry. `claw doc`
    defaults to the project entry file. fmt/clean/init
    already defaulted to the current folder."""
    project = root / "wsdefault-folder"
    (project / "src").mkdir(parents=True)
    (project / "claw.toml").write_text(
        '[project]\nname = "wsdefault"\nversion = "0.1.0"\n'
        'edition = "0.3"\nentry = "main.cat"\n\n[dependencies]\n',
        encoding="utf-8")
    (project / "main.cat").write_text(
        "import src.lib.{ add }\n\n"
        "fn main() -> int32 {\n"
        "    println(add(20, 22))\n"
        "    return 0\n"
        "}\n", encoding="utf-8")
    (project / "src" / "lib.cat").write_text(
        "share fn add(left: int32, right: int32) -> int32 {\n"
        "    return left + right\n"
        "}\n", encoding="utf-8")

    # Bare inspection/check verbs in the project root print
    # exactly what the explicit project folder prints.
    for verb in ("check", "validate", "ast", "hir", "mir",
                 "mir-check", "lir"):
        bare = run(verb, cwd=project)
        explicit = run(verb, project, cwd=root)
        if bare.returncode != 0 or bare.stderr \
                or bare.stdout != explicit.stdout or not bare.stdout:
            fail(f"bare claw {verb} in a project root must match "
                 f"the explicit folder form exactly", bare)
        if "\x1b" in bare.stdout:
            fail(f"piped bare claw {verb} must be plain", bare)
    checked = run("check", cwd=project)
    if checked.stdout != "Check passed for module: main\n":
        fail("bare claw check summary changed", checked)
    validated = run("validate", cwd=project)
    if validated.stdout != ("Workspace graph validated for project "
                            "wsdefault (edition 0.3), entry module: "
                            "main\n"):
        fail("bare claw validate summary changed", validated)
    ast_json = run("ast", "--json", cwd=project)
    if ast_json.returncode != 0 or '"add"' not in ast_json.stdout \
            or '"main"' not in ast_json.stdout:
        fail("bare claw ast --json must dump every module", ast_json)
    formatted = run("fmt", "--check", cwd=project)
    if formatted.returncode != 0 \
            or formatted.stdout != "Would format 0 files\n":
        fail("bare claw fmt --check in a project root changed",
             formatted)

    # doc defaults to the project entry like every verb; an
    # undocumented entry explains itself on stderr, never silent.
    doc = run("doc", cwd=project)
    if doc.returncode != 0 or doc.stdout \
            or "no documented share items" not in doc.stderr \
            or "\x1b" in doc.stderr:
        fail("bare claw doc must document the entry or explain", doc)

    if frontend_only:
        # The frontend-only variant rejects bare build/run/llvm
        # honestly, naming the current folder, never `<input>`.
        for argv in (("build",), ("build", "--release"), ("run",)):
            rejected = run(*argv, cwd=project)
            if rejected.returncode != 1 or rejected.stdout \
                    or "frontend-only" not in rejected.stderr \
                    or "error: build failed for `wsdefault-folder`" \
                    not in rejected.stderr \
                    or "<input>" in rejected.stderr:
                fail(f"frontend-only bare claw {' '.join(argv)} "
                     f"rejection wrong", rejected)
        rejected = run("llvm", cwd=project)
        if rejected.returncode != 1 or rejected.stdout \
                or "'claw llvm' is unavailable" not in rejected.stderr:
            fail("frontend-only bare claw llvm rejection wrong",
                 rejected)
    else:
        for verb in ("llvm",):
            bare = run(verb, cwd=project)
            explicit = run(verb, project, cwd=root)
            if bare.returncode != 0 or bare.stderr \
                    or bare.stdout != explicit.stdout \
                    or "define i32 @main" not in bare.stdout:
                fail("bare claw llvm must match the explicit form",
                     bare)
        bare_release_ir = run("llvm", "--release", cwd=project)
        explicit_release_ir = run("llvm", "--release", project,
                                  cwd=root)
        if bare_release_ir.returncode != 0 \
                or bare_release_ir.stdout != explicit_release_ir.stdout:
            fail("bare claw llvm --release must match the explicit "
                 "form", bare_release_ir)

        # The headline forms: bare build and bare build --release
        # in the workspace root, exact plain summary through a
        # pipe, default target/debug|release/<name> output.
        debug = run("build", cwd=project)
        debug_output = project / "target" / "debug" / \
            f"wsdefault{EXE_SUFFIX}"
        if debug.returncode != 0 or debug.stdout or not re.fullmatch(
                r"Completed `\[debug \+ unoptimized\]` build in "
                r"[0-9.]+s\n     Output " + re.escape(
                    str(debug_output)) + r"\n", debug.stderr):
            fail("bare claw build summary/output wrong", debug)
        executed = subprocess.run(
            [native_arg(debug_output)], executable=str(debug_output),
            capture_output=True, text=True, timeout=30)
        if executed.returncode != 0 \
                or executed.stdout.replace("\r\n", "\n") != "42\n":
            fail("bare claw build program output changed", executed)
        release = run("build", "--release", cwd=project)
        release_output = project / "target" / "release" / \
            f"wsdefault{EXE_SUFFIX}"
        if release.returncode != 0 or release.stdout \
                or not re.fullmatch(
                    r"Completed `release` build in [0-9.]+s\n"
                    r"     Output " + re.escape(
                        str(release_output)) + r"\n",
                    release.stderr):
            fail("bare claw build --release summary/output wrong",
                 release)
        alias = run("build-native", cwd=project)
        if alias.returncode != 0 or alias.stdout \
                or "Completed `[debug + unoptimized]` build in " \
                not in alias.stderr:
            fail("bare claw build-native must build the workspace",
                 alias)
        emit_alias = run("emit-ast", "--json", cwd=project)
        if emit_alias.returncode != 0 \
                or emit_alias.stdout != ast_json.stdout:
            fail("bare claw emit-ast must match bare claw ast",
                 emit_alias)
        ran = run("run", cwd=project)
        if ran.returncode != 0 \
                or ran.stdout.replace("\r\n", "\n") != "42\n" \
                or "     Running target/debug/wsdefault" \
                not in ran.stderr:
            fail("bare claw run in a project root changed", ran)
        # Bare clean removes the default scopes of this root.
        cleaned = run("clean", cwd=project)
        if cleaned.returncode != 0 \
                or (project / "target" / "debug").exists() \
                or (project / "target" / "release").exists():
            fail("bare claw clean in a project root changed", cleaned)

    # Invalid usage stays exact with the default in place: the
    # first positional is always the input, never an output.
    for argv, needle in (
            (("build", "--bogus"),
             "error: unknown build option --bogus for 'claw build'"),
            (("build", "--release", "--release"),
             "error: option --release was given more than once"),
            (("check", "a.cat", "b.cat"),
             "unexpected extra argument 'b.cat' for 'claw check'"),
            (("build", "a.cat", "b.out", "c.out"),
             "unexpected extra argument 'c.out' for 'claw build'")):
        result = run(*argv, cwd=project)
        if result.returncode != 1 or result.stdout \
                or needle not in result.stderr \
                or "\x1b" in result.stderr:
            fail(f"claw {' '.join(argv)} usage error wrong", result)
    bogus = run("build", "--bogus", cwd=project)
    if "use 'claw build [--release] [input] [output]'" \
            not in bogus.stderr \
            or "error: build failed for `wsdefault-folder`" \
            not in bogus.stderr:
        fail("bare build usage error must tutor the [input] form "
             "and name the folder", bogus)

    # A lone .cat file does not make its folder a workspace:
    # every bare project verb rejects it with the same tutor
    # naming the single-file form and claw init, and build
    # creates nothing.
    single = root / "single-hello"
    single.mkdir()
    (single / "hello.cat").write_text(
        'fn main() -> Int32 { println("hello") return 0 }\n',
        encoding="utf-8")
    for argv in (("build",), ("build", "--release"), ("run",),
                 ("check",), ("validate",), ("ast",), ("hir",),
                 ("mir",), ("mir-check",), ("lir",), ("llvm",),
                 ("llvm", "--release")):
        result = run(*argv, cwd=single)
        if frontend_only and argv[0] in ("build", "run", "llvm"):
            if result.returncode != 1 or result.stdout \
                    or "frontend-only" not in result.stderr \
                    or "Completed" in result.stderr:
                fail(f"frontend-only bare claw {' '.join(argv)} in "
                     f"a single-file folder must reject honestly",
                     result)
            continue
        if result.returncode != 1 or result.stdout \
                or f"Folder '{single}' has no claw.toml" \
                not in result.stderr \
                or "only a single .cat file is loaded, never a " \
                "folder" not in result.stderr \
                or "hello.cat" not in result.stderr \
                or "claw init" not in result.stderr \
                or "Completed" in result.stderr \
                or "\x1b" in result.stderr:
            fail(f"bare claw {' '.join(argv)} in a single-file "
                 f"folder must reject with the tutor", result)
        if argv[0] in ("build", "run") and \
                "error: build failed for `single-hello`" \
                not in result.stderr:
            fail(f"bare claw {' '.join(argv)} failure must name "
                 f"the folder", result)
    if (single / "target").exists() or (single / "build").exists():
        fail("bare build in a single-file folder created output")

    # A project subfolder is not the root either.
    for argv in (("check",), ("build",), ("validate",)):
        result = run(*argv, cwd=project / "src")
        if frontend_only and argv[0] == "build":
            continue
        if result.returncode != 1 or result.stdout \
                or "is not the project root" not in result.stderr \
                or str(project) not in result.stderr:
            fail(f"bare claw {argv[0]} in a project subfolder must "
                 f"tutor the root", result)
    print("[build-ux/pass] workspace default input on every "
          "project verb")


def run_cli_surface_tests(root: Path) -> None:
    """No backend flag on any verb; default build writes no .ll;
    `claw llvm [--release]` is the on-demand IR surface. On the
    frontend-only build the default itself is rejected honestly,
    while the flag still fails as an unknown option first."""
    frontend_only = is_frontend_only_variant()
    run_help_surface_tests(root)
    run_pty_color_tests(root, frontend_only)
    run_workspace_default_tests(root, frontend_only)
    hello = root / "unknown-backend-hello.cat"
    hello.write_text('fn main() -> Int32 { println("unknown-backend-hello") return 0 }\n',
                     encoding="utf-8")

    unknown_output = root / "unknown-backend.exe"
    sentinels = {
        unknown_output: b"sentinel-executable\n",
        unknown_output.with_suffix(".ll"): b"sentinel-llvm-ir\n",
        Path(str(unknown_output) + ".cat.o"): b"sentinel-object\n",
    }
    for path, content in sentinels.items():
        path.write_bytes(content)
    # Every value -- including the one backend's own name, empty,
    # and the space-separated form -- on build, build --release,
    # run, check, and llvm.
    for token in ("llvm-direct-lld", "clang", "llvm-direct",
                  "llvm-object", "bogus", ""):
        unknown = run("build", f"--native-backend={token}", hello,
                      unknown_output)
        assert_unknown_backend(unknown, token)
        for path, content in sentinels.items():
            if path.read_bytes() != content:
                fail(f"unknown backend rejection overwrote prior artifact: {path}",
                     unknown)
    release = run("build", "--native-backend=llvm-direct-lld", "--release",
                  hello, root / "unknown-backend-release.exe")
    assert_unknown_backend(release, "llvm-direct-lld")
    if (root / "unknown-backend-release.exe").exists():
        fail("unknown backend release rejection created an executable",
             release)
    ran = run("run", "--native-backend=llvm-direct-lld", hello, cwd=root)
    assert_unknown_backend(ran, "llvm-direct-lld", verb="run")
    spaced = run("build", "--native-backend", "llvm-direct-lld", hello,
                 root / "spaced.exe")
    if spaced.returncode != 1 \
            or "error: unknown build option --native-backend" not in spaced.stderr:
        fail("space-separated backend flag must be unknown", spaced)
    for verb in ("check", "llvm"):
        result = run(verb, "--native-backend=llvm-direct-lld", hello)
        if result.returncode != 1 or result.stdout \
                or "unknown option --native-backend=llvm-direct-lld" not in result.stderr:
            fail(f"claw {verb} must reject the backend flag generically",
                 result)

    # Default build (no flag). Product builds and runs, writing the
    # executable + .cat.o and no .ll; frontend-only rejects
    # build/run by name instead.
    default_output = root / "unknown-backend-default.exe"
    default = run("build", hello, default_output)
    if frontend_only:
        if default.returncode == 0 or "frontend-only" not in default.stderr:
            fail("frontend-only default build must be rejected honestly",
                 default)
    else:
        assert_build(default, default_output, "debug + unoptimized")
        if default_output.with_suffix(".ll").exists():
            fail("default build wrote a sibling .ll", default)
        if not Path(str(default_output) + ".cat.o").is_file():
            fail("default build omitted the .cat.o object", default)
        executed = subprocess.run([native_arg(default_output)],
                                  executable=str(default_output),
                                  capture_output=True, text=True, timeout=30)
        if executed.returncode != 0 or executed.stdout.replace("\r\n", "\n") != "unknown-backend-hello\n":
            fail("default build behavior changed", executed)
        run_artifact_guard_tests(root)
    # Missing input is a coded input error on every verb,
    # never covered by a backend rejection.
    for argv in (("llvm", "--release", root / "missing.cat"),
                 ("llvm", root / "missing.cat"),
                 ("check", root / "missing.cat")):
        missing = run(*argv)
        if missing.returncode != 1 or missing.stdout \
                or "error[CAT0003]: input path not found:" \
                not in missing.stderr \
                or "missing.cat" not in missing.stderr:
            fail(f"claw {' '.join(map(str, argv))} must report the "
                 "missing input with CAT0003", missing)
    # Explicit symlink roots for init/fmt are followed to the
    # real target; symlinks inside a fmt tree are skipped.
    if not WINDOWS_NATIVE:
        real_project = root / "init-real"
        real_project.mkdir()
        link_project = root / "init-link"
        link_project.symlink_to(real_project, target_is_directory=True)
        inited = run("init", link_project)
        if inited.returncode != 0 \
                or not (real_project / "claw.toml").is_file() \
                or not (real_project / "main.cat").is_file() \
                or 'name = "init-link"' not in \
                (real_project / "claw.toml").read_text(encoding="utf-8"):
            fail("init through an explicit symlink root must create "
                 "the project in the real target", inited)
        fmt_real = root / "fmt-real"
        fmt_real.mkdir()
        (fmt_real / "a.cat").write_text(
            "fn main( ) -> Int32 {\nreturn 0\n}\n", encoding="utf-8")
        fmt_outside = root / "fmt-outside"
        fmt_outside.mkdir()
        (fmt_outside / "b.cat").write_text(
            "fn main( ) -> Int32 {\nreturn 9\n}\n", encoding="utf-8")
        (fmt_real / "dir-link").symlink_to(fmt_outside,
                                           target_is_directory=True)
        (fmt_real / "file-link.cat").symlink_to(fmt_outside / "b.cat")
        fmt_link = root / "fmt-link"
        fmt_link.symlink_to(fmt_real, target_is_directory=True)
        formatted = run("fmt", fmt_link)
        if formatted.returncode != 0 \
                or formatted.stdout != "Formatted 1 file\n":
            fail("fmt through an explicit symlink root must format "
                 "the real target tree only", formatted)
        if (fmt_real / "a.cat").read_text(encoding="utf-8") \
                .startswith("fn main( )"):
            fail("fmt symlink root did not format the real file",
                 formatted)
        if not (fmt_outside / "b.cat").read_text(encoding="utf-8") \
                .startswith("fn main( )"):
            fail("fmt traversal followed a symlink inside the tree",
                 formatted)
        explicit_target = root / "fmt-explicit-target.cat"
        explicit_target.write_text(
            "fn main( ) -> Int32 {\nreturn 3\n}\n", encoding="utf-8")
        explicit_link = root / "fmt-explicit-link.cat"
        explicit_link.symlink_to(explicit_target)
        formatted = run("fmt", explicit_link)
        if formatted.returncode != 0 \
                or not explicit_link.is_symlink() \
                or explicit_target.read_text(encoding="utf-8") \
                .startswith("fn main( )"):
            fail("fmt explicit symlink file must format its target "
                 "and preserve the link", formatted)
    # An unknown command is the generic unknown-command error plus
    # usage; `claw llvm` below is the one IR-printing name.
    alias = run("emit-llvm", hello)
    if (alias.returncode != 1 or alias.stdout
            or "error: unknown command 'emit-llvm'" not in alias.stderr
            or "Usage:" not in alias.stderr):
        fail("unknown command must print the generic error and usage",
             alias)
    # claw llvm: product prints direct-builder IR; --release prints
    # the exact whole-program module; frontend-only rejects both.
    inspected = run("llvm", hello)
    inspected_release = run("llvm", "--release", hello)
    if frontend_only:
        for result in (inspected, inspected_release):
            if (result.returncode != 1 or result.stdout
                    or "'claw llvm' is unavailable" not in result.stderr
                    or "frontend-only" not in result.stderr):
                fail("frontend-only claw llvm must be rejected honestly",
                     result)
    else:
        if (inspected.returncode != 0
                or "define i32 @main" not in inspected.stdout
                or "target datalayout" not in inspected.stdout):
            fail("claw llvm must print direct-builder IR", inspected)
        # Debug IR declares the runtime; release IR is the merged
        # whole program: runtime definitions internalized in, no
        # (entry wrapper is main(i32 argc, ptr argv) since i67
        # process capture; the regex pins that signature)
        # claw.runtime declarations left to link against.
        if "declare" not in inspected.stdout \
                or "@claw.runtime." not in inspected.stdout:
            fail("debug claw llvm must declare the runtime it links",
                 inspected)
        if (inspected_release.returncode != 0
                or not re.search(r"^define .*@main\(i32",
                                 inspected_release.stdout, re.MULTILINE)
                or "target datalayout" not in inspected_release.stdout):
            fail("claw llvm --release must print whole-program IR",
                 inspected_release)
        if re.search(r"^declare .*@claw\.runtime\.", inspected_release.stdout,
                     re.MULTILINE):
            fail("release IR must not declare claw.runtime symbols; "
                 "the runtime is merged in", inspected_release)
        if not re.search(r"^define .*@claw\.runtime\.stack_guard\.install\(\)",
                         inspected_release.stdout, re.MULTILINE):
            fail("release IR must define the merged runtime, not "
                 "declare it", inspected_release)
        if inspected_release.stdout == inspected.stdout:
            fail("release IR must differ from debug program IR",
                 inspected_release)
        # Library inspection: no fn main prints the admitted
        # functions with no native entry wrapper; --release follows
        # release-build admission and requires the entry point.
        library = root / "library.cat"
        library.write_text(
            "share fn answer() -> Int32 {\n    return 42\n}\n",
            encoding="utf-8")
        inspected_library = run("llvm", library)
        if (inspected_library.returncode != 0
                or "library::answer" not in inspected_library.stdout
                or "define i32 @main" in inspected_library.stdout):
            fail("claw llvm library inspection wrong", inspected_library)
        library_release = run("llvm", "--release", library)
        if library_release.returncode == 0 or library_release.stdout:
            fail("claw llvm --release on a library must follow "
                 "release-build admission (entry required)",
                 library_release)


def main() -> int:
    single = FIXTURES / "revise_maybe.cat"
    workspace = FIXTURES / "revise_nested_scoped_workspace"
    with tempfile.TemporaryDirectory(prefix="claw-build-ux-") as directory:
        root = Path(directory)
        run_cli_surface_tests(root)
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
        for argv in [("build", single, root / "one.exe", root / "extra.exe")]:
            result = run(*argv)
            if result.returncode != 1 or result.stdout or "error: build failed for" not in result.stderr:
                fail("invalid build usage must fail on stderr only", result)
        # Strict CLI arguments: a non-build command rejects an extra
        # positional instead of silently ignoring it.
        check = run("check", single, "ignored-output")
        if check.returncode != 1 or check.stdout or "Usage:" not in check.stderr:
            fail("check must reject an extra positional argument", check)
        run_dead_code_and_run_tests(root)
        run_dead_code_error_order_tests(root)
        run_semantic_warning_profile_tests(root)
        run_run_exec_and_validate_tests(root)

    print("[build-ux/pass] native build UX contract")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.SubprocessError) as error:
        print(f"build UX test failed: {error}", file=sys.stderr)
        raise SystemExit(1)
