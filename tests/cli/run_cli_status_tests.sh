#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CLAW_DIR="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
FIXTURE_DIR="$CLAW_DIR/tests/semantic/fixtures"

if [[ -z "${CLAW_EXE:-}" ]]; then
  if [[ -x "$CLAW_DIR/build/claw" ]]; then
    CLAW_EXE="$CLAW_DIR/build/claw"
  elif [[ -x "$CLAW_DIR/build-ucrt64-clang/claw.exe" ]]; then
    CLAW_EXE="$CLAW_DIR/build-ucrt64-clang/claw.exe"
  else
    CLAW_EXE="$CLAW_DIR/build-ucrt64-clang/claw-codex.exe"
  fi
fi

if [[ ! -x "$CLAW_EXE" ]]; then
  echo "missing compiler executable: $CLAW_EXE" >&2
  exit 1
fi

CLAW_EXE_DIR="$(cd -- "$(dirname -- "$CLAW_EXE")" && pwd)"
CLAW_EXE="$CLAW_EXE_DIR/$(basename -- "$CLAW_EXE")"
TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/claw-cli-status.XXXXXX")"
trap 'rm -rf "$TEST_DIR"' EXIT
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) IS_POSIX=0 ;;
  *) IS_POSIX=1 ;;
esac
fail() {
  echo "CLI status test failed: $*" >&2
  exit 1
}
assert_no_clang_diagnostics() {
  local directory="$1"
  if find "$directory" -maxdepth 1 -type f -name 'claw-clang-*' -print -quit | grep -q .; then
    fail "temporary clang diagnostics were not removed from $directory"
  fi
}
has_ansi_color() {
  grep -Eq $'\033\\[[0-9;]*m' "$1"
}
assert_ansi_color_policy() {
  local output_file="$1"
  local context="$2"
  if [[ "$IS_POSIX" -eq 1 ]]; then
    has_ansi_color "$output_file" || fail "$context did not contain ANSI color on POSIX"
  elif has_ansi_color "$output_file"; then
    fail "$context emitted ANSI color despite the Windows plain-text fallback"
  fi
}
native_output_path_for_comparison() {
  if [[ "$IS_POSIX" -eq 1 ]]; then
    printf '%s\n' "$1"
  else
    cygpath -m "$1"
  fi
}
normalized_cli_stdout() {
  tr -d '\r' <"$1" | sed 's#\\#/#g'
}

success_output="$TEST_DIR/success.exe"
success_stdout="$TEST_DIR/success.stdout"
success_stderr="$TEST_DIR/success.stderr"
success_tmp="$TEST_DIR/success-tmp"
mkdir -p "$success_tmp"
printf '%s\n' '[cli-status/pass] explicit legacy debug native build succeeds with truthful task status'
if ! env TMPDIR="$success_tmp" "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$success_output" >"$success_stdout" 2>"$success_stderr"; then
  cat "$success_stderr" >&2
  fail "valid Cat program did not build"
fi
expected_success_output="$(native_output_path_for_comparison "$success_output")"
actual_success_stdout="$(normalized_cli_stdout "$success_stdout")"
[[ -z "$actual_success_stdout" ]] || fail "successful build wrote to stdout: $actual_success_stdout"
grep -Eq '^Completed `\[debug \+ unoptimized\]` build in [0-9]+([.][0-9]+)?s$' "$success_stderr" || fail "missing timed completion summary"
grep -Fq "     Output $expected_success_output" "$success_stderr" || fail "missing absolute output path"
if grep -Eq '\b(Lower|Emit|Link)\b' "$success_stderr"; then fail "stage status used truncated names"; fi
grep -Eq '[0-9]+%' "$success_stderr" && fail "estimated percentage must not be shown"
if grep -q $'\033' "$success_stderr"; then
  fail "ANSI color codes should be omitted when stderr is redirected"
fi
if [[ "$IS_POSIX" -eq 1 ]]; then
  assert_no_clang_diagnostics "$success_tmp"
fi
actual_program_output="$("$success_output" | tr -d '\r')"
[[ "$actual_program_output" == $'42\n0\nC@\nworld' ]] || fail "built Cat program output changed: $actual_program_output"

failure_stdout="$TEST_DIR/failure.stdout"
failure_stderr="$TEST_DIR/failure.stderr"
printf '%s\n' '[cli-status/pass] source error keeps diagnostics and reports failed phase'
set +e
"$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_bad_char_empty.cat" "$TEST_DIR/failure.exe" >"$failure_stdout" 2>"$failure_stderr"
failure_rc=$?
set -e
[[ "$failure_rc" -eq 1 ]] || fail "source error exit code changed: $failure_rc"
[[ ! -s "$failure_stdout" ]] || fail "failed build unexpectedly wrote success stdout"
grep -Fq 'error[CAT0002]: Character literal must contain exactly one Unicode scalar value.' "$failure_stderr" || fail "original parse diagnostic missing"
grep -Fq 'error[CAT0002]: Character literal must contain exactly one Unicode scalar value.' "$failure_stderr" || fail "compact parse diagnostic missing"
if grep -Fq 'Completed' "$failure_stderr"; then fail "failed source build reported success summary"; fi
if grep -q $'\033' "$failure_stderr"; then
  fail "ANSI color codes should be omitted when stderr is redirected"
fi

missing_stdout="$TEST_DIR/missing.stdout"
missing_stderr="$TEST_DIR/missing.stderr"
printf '%s\n' '[cli-status/pass] unresolved input gets failure status'
set +e
"$CLAW_EXE" build --native-backend=clang "$TEST_DIR/does-not-exist.cat" "$TEST_DIR/missing.exe" >"$missing_stdout" 2>"$missing_stderr"
missing_rc=$?
set -e
[[ "$missing_rc" -eq 1 ]] || fail "missing input exit code changed: $missing_rc"
grep -Eq 'input path unresolved|input.*not found|failed|error' "$missing_stderr" || fail "early failure status missing"

# A slow fake linker gives the PTY test enough time to observe settled stage output.
FAKE_CLANG_DIR="$TEST_DIR/fake-bin"
mkdir -p "$FAKE_CLANG_DIR"
if [[ "$IS_POSIX" -eq 1 ]]; then
  cat >"$FAKE_CLANG_DIR/clang" <<'SH'
#!/bin/sh
sleep 0.36
case "${CLAW_TEST_CLANG_MODE:-success}" in
  fail)
    printf '%s\n' 'simulated clang failure: exit 23' >&2
    exit 23
    ;;
  signal)
    ulimit -c 0
    kill -ILL "$$"
    ;;
  large-fail)
    printf '%s\n' 'LARGE-BEGIN' >&2
    python3 -c 'import sys; sys.stderr.write("x" * (4 * 1024 * 1024))'
    printf '\nLARGE-END\n' >&2
    exit 23
    ;;
  replace-diagnostics-path)
    printf '%s\n' 'ORIGINAL-DESCRIPTOR-DIAGNOSTIC' >&2
    set -- "$TMPDIR"/claw-clang-*
    if [ "$#" -ne 1 ] || [ ! -f "$1" ]; then
      printf '%s\n' 'could not identify the clang diagnostics tempfile' >&2
      exit 91
    fi
    rm -- "$1"
    printf '%s\n' 'PATHNAME-REPLACEMENT-TRAP' >"$1"
    exit 23
    ;;
  success)
    for argument do output="$argument"; done
    : >"$output"
    ;;
  *)
    printf 'unknown fake clang mode: %s\n' "$CLAW_TEST_CLANG_MODE" >&2
    exit 2
    ;;
esac
SH
  chmod +x "$FAKE_CLANG_DIR/clang"
else
  real_clang="$(command -v clang || true)"
  [[ -n "$real_clang" && -x "$real_clang" ]] || fail "native Clang compiler needed to build the Windows fake linker"
  cat >"$TEST_DIR/fake-clang.c" <<'C'
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    const char *mode = getenv("CLAW_TEST_CLANG_MODE");
    if (mode == NULL) mode = "success";
    Sleep(360);
    if (strcmp(mode, "fail") == 0) {
        fputs("simulated clang failure: exit 23\n", stderr);
        return 23;
    }
    if (strcmp(mode, "success") == 0) {
        for (int i = 1; i + 1 < argc; ++i) {
            if (strcmp(argv[i], "-o") == 0) {
                FILE *output = fopen(argv[i + 1], "wb");
                if (output == NULL) {
                    fputs("could not create fake linker output\n", stderr);
                    return 91;
                }
                return fclose(output) == 0 ? 0 : 92;
            }
        }
        fputs("fake linker did not receive an -o output path\n", stderr);
        return 93;
    }
    fprintf(stderr, "unknown fake clang mode: %s\n", mode);
    return 2;
}
C
  "$real_clang" -std=c11 -O2 "$TEST_DIR/fake-clang.c" -o "$FAKE_CLANG_DIR/clang.exe" || \
    fail "could not compile native Windows fake linker"
fi

if [[ "$IS_POSIX" -eq 1 ]]; then
  fake_failure_tmp="$TEST_DIR/fake-failure-tmp"
  mkdir -p "$fake_failure_tmp"
  fake_failure_stdout="$TEST_DIR/fake-failure.stdout"
  fake_failure_stderr="$TEST_DIR/fake-failure.stderr"
  printf '%s\n' '[cli-status/pass] exit 23 is classified as a clang process failure with diagnostics preserved'
  set +e
  env TMPDIR="$fake_failure_tmp" PATH="$FAKE_CLANG_DIR:$PATH" CLAW_TEST_CLANG_MODE=fail \
    "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/fake-failure.exe" >"$fake_failure_stdout" 2>"$fake_failure_stderr"
  fake_failure_rc=$?
  set -e
  [[ "$fake_failure_rc" -eq 1 ]] || fail "failed linker changed CLI failure exit code: $fake_failure_rc"
  [[ ! -s "$fake_failure_stdout" ]] || fail "failed linker unexpectedly wrote success stdout"
  grep -Fq 'simulated clang failure: exit 23' "$fake_failure_stderr" || fail "original fake clang diagnostic missing"
  grep -Fq '`clang` exited with status 23' "$fake_failure_stderr" || fail "exit 23 was not classified as a clang process failure"
  if grep -Fq 'Failed to launch' "$fake_failure_stderr"; then
    fail "a running clang process was incorrectly classified as a launch failure"
  fi
  assert_no_clang_diagnostics "$fake_failure_tmp"

  missing_clang_tmp="$TEST_DIR/missing-clang-tmp"
  mkdir -p "$missing_clang_tmp"
  missing_clang_stderr="$TEST_DIR/missing-clang.stderr"
  printf '%s\n' '[cli-status/pass] missing clang is classified as an executable lookup failure, not exit 127'
  set +e
  env TMPDIR="$missing_clang_tmp" PATH="$TEST_DIR/missing-clang-bin" \
    "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/missing-clang.exe" >"$TEST_DIR/missing-clang.stdout" 2>"$missing_clang_stderr"
  missing_clang_rc=$?
  set -e
  [[ "$missing_clang_rc" -eq 1 ]] || fail "missing clang changed CLI failure exit code: $missing_clang_rc"
  grep -Fq '`clang` could not be found or executed from PATH (posix_spawnp: No such file or directory).' "$missing_clang_stderr" || fail "missing clang was not classified as an executable lookup failure"
  if grep -Fq '`clang` exited with status 127' "$missing_clang_stderr"; then
    fail "missing clang was incorrectly classified as a normal exit 127"
  fi
  assert_no_clang_diagnostics "$missing_clang_tmp"

  closed_stderr_tmp="$TEST_DIR/closed-stderr-tmp"
  mkdir -p "$closed_stderr_tmp"
  printf '%s\n' '[cli-status/pass] closed parent stderr does not capture progress into the diagnostics tempfile'
  set +e
  env TMPDIR="$closed_stderr_tmp" PATH="$FAKE_CLANG_DIR:$PATH" CLAW_TEST_CLANG_MODE=fail \
    "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/closed-stderr.exe" >/dev/null 2>&-
  closed_stderr_rc=$?
  set -e
  [[ "$closed_stderr_rc" -eq 1 ]] || fail "closed stderr changed linker failure exit code: $closed_stderr_rc"
  assert_no_clang_diagnostics "$closed_stderr_tmp"

  signal_tmp="$TEST_DIR/signal-tmp"
  mkdir -p "$signal_tmp"
  signal_stderr="$TEST_DIR/signal.stderr"
  printf '%s\n' '[cli-status/pass] clang terminated by SIGILL is classified as signal death, not exit 132'
  set +e
  env TMPDIR="$signal_tmp" PATH="$FAKE_CLANG_DIR:$PATH" CLAW_TEST_CLANG_MODE=signal \
    "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/signal.exe" >"$TEST_DIR/signal.stdout" 2>"$signal_stderr"
  signal_rc=$?
  set -e
  [[ "$signal_rc" -eq 1 ]] || fail "signal-terminated linker changed CLI failure exit code: $signal_rc"
  grep -Fq '`clang` terminated by signal 4.' "$signal_stderr" || fail "SIGILL was not classified as signal death"
  if grep -Fq '`clang` exited with status 132' "$signal_stderr"; then
    fail "signal-terminated clang was incorrectly classified as normal exit 132"
  fi
  assert_no_clang_diagnostics "$signal_tmp"

  injection_output="$TEST_DIR/output\"; touch \"$TEST_DIR/shell-injected\"; #.exe"
  printf '%s\n' '[cli-status/pass] linker arguments preserve spaces and shell metacharacters without shell execution'
  env PATH="$FAKE_CLANG_DIR:$PATH" CLAW_TEST_CLANG_MODE=success \
    "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$injection_output" >"$TEST_DIR/injection.stdout" 2>"$TEST_DIR/injection.stderr" || fail "linker failed for a shell-sensitive output path"
  [[ -f "$injection_output" ]] || fail "linker output path containing shell characters was not preserved"
  [[ ! -e "$TEST_DIR/shell-injected" ]] || fail "shell metacharacters in linker arguments executed a command"
  [[ ! -s "$TEST_DIR/injection.stdout" ]] || fail "shell-sensitive build wrote success stdout"
grep -Fq "     Output $injection_output" "$TEST_DIR/injection.stderr" || fail "shell-sensitive output path missing from status"

  large_tmp="$TEST_DIR/large-diagnostics-tmp"
  mkdir -p "$large_tmp"
  large_stderr="$TEST_DIR/large-diagnostics.stderr"
  printf '%s\n' '[cli-status/pass] large linker diagnostics are streamed intact and temporary files are removed'
  set +e
  env TMPDIR="$large_tmp" PATH="$FAKE_CLANG_DIR:$PATH" CLAW_TEST_CLANG_MODE=large-fail \
    "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/large-failure.exe" >"$TEST_DIR/large-diagnostics.stdout" 2>"$large_stderr"
  large_rc=$?
  set -e
  [[ "$large_rc" -eq 1 ]] || fail "large-diagnostic linker failure exit code changed: $large_rc"
  python3 - "$large_stderr" <<'PY'
import sys
from pathlib import Path
raw = Path(sys.argv[1]).read_bytes()
begin = b"LARGE-BEGIN\n"
end = b"\nLARGE-END\n"
start = raw.find(begin)
finish = raw.find(end, start + len(begin))
if start < 0 or finish < 0:
    raise SystemExit("large linker diagnostic markers were truncated")
payload = raw[start + len(begin):finish]
if payload != b"x" * (4 * 1024 * 1024):
    raise SystemExit(f"large linker diagnostic length/content changed: {len(payload)} bytes")
if b"`clang` exited with status 23" not in raw:
    raise SystemExit("large linker diagnostic omitted exit status classification")
PY
  assert_no_clang_diagnostics "$large_tmp"

  replaced_path_tmp="$TEST_DIR/replaced-diagnostics-path-tmp"
  mkdir -p "$replaced_path_tmp"
  replaced_path_stderr="$TEST_DIR/replaced-diagnostics-path.stderr"
  printf '%s\n' '[cli-status/pass] diagnostic replay uses the original open descriptor after its pathname is replaced'
  set +e
  env TMPDIR="$replaced_path_tmp" PATH="$FAKE_CLANG_DIR:$PATH" CLAW_TEST_CLANG_MODE=replace-diagnostics-path \
    "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/replaced-path-failure.exe" >"$TEST_DIR/replaced-diagnostics-path.stdout" 2>"$replaced_path_stderr"
  replaced_path_rc=$?
  set -e
  [[ "$replaced_path_rc" -eq 1 ]] || fail "replaced diagnostic pathname changed CLI failure exit code: $replaced_path_rc"
  grep -Fq 'ORIGINAL-DESCRIPTOR-DIAGNOSTIC' "$replaced_path_stderr" || fail "diagnostic from original open descriptor was not replayed"
  if grep -Fq 'PATHNAME-REPLACEMENT-TRAP' "$replaced_path_stderr"; then
    fail "diagnostic replay reopened the replaced tempfile pathname"
  fi
  grep -Fq '`clang` exited with status 23' "$replaced_path_stderr" || fail "replaced diagnostic path omitted clang exit status"
  assert_no_clang_diagnostics "$replaced_path_tmp"
fi

if python3 -c 'import pty, tty' >/dev/null 2>&1; then
  pty_success_stderr="$TEST_DIR/pty-success.stderr"
  pty_success_stdout="$TEST_DIR/pty-success.stdout"
  pty_success_tmp="$TEST_DIR/pty-success-tmp"
  mkdir -p "$pty_success_tmp"
    printf '%s\n' '[cli-status/pass] PTY success honors platform color policy and reuses a compact line'
  set +e
  env -u NO_COLOR TMPDIR="$pty_success_tmp" PATH="$FAKE_CLANG_DIR:$PATH" TERM=xterm-256color CLAW_TEST_CLANG_MODE=success \
    python3 "$SCRIPT_DIR/capture_pty.py" "$pty_success_stderr" "$pty_success_stdout" color -- \
    "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-success.exe"
  pty_rc=$?
  set -e
  if [[ "$pty_rc" -eq 77 ]]; then
    printf '%s\n' '[cli-status/skip] PTY capture is unavailable on this platform'
  else
    [[ "$pty_rc" -eq 0 ]] || fail "PTY success build failed: $pty_rc"
    grep -Fq 'Completed' "$pty_success_stderr" || fail "PTY success summary missing"
    assert_ansi_color_policy "$pty_success_stderr" "interactive PTY success status"
    python3 - "$pty_success_stderr" "$IS_POSIX" <<'PALETTE'
import sys
from pathlib import Path
raw = Path(sys.argv[1]).read_bytes()
if sys.argv[2] == "1":
    for token in (b"\x1b[36mBuilding", b"\x1b[33mResolving",
                  b"\x1b[32mCompleted", b"\x1b[36;2m     Output"):
        if token not in raw:
            raise SystemExit(f"missing structural palette token: {token!r}")
elif b"\x1b" in raw:
    raise SystemExit("Windows emitted an ANSI escape")
PALETTE
    [[ "$(tr -cd '\r' <"$pty_success_stderr" | wc -c)" -gt 0 ]] || fail "TTY status did not reuse its progress line"
    if grep -Eq '[0-9]+%' "$pty_success_stderr"; then
      fail "PTY output contains an estimated percentage"
    fi
    if [[ "$IS_POSIX" -eq 1 ]]; then
      assert_no_clang_diagnostics "$pty_success_tmp"
    fi

    # CAT0301 dead code is an amber (orange-yellow) warning on a color
    # terminal, and claw run ends Completed -> green Running -> output.
    printf '%s\n' '[cli-status/pass] PTY dead-code warning is amber and claw run Running is green'
    printf 'fn main() -> Int32 { val unused_value: Int32 = 1 println("pty-run") return 0 }\n' >"$TEST_DIR/pty-dead.cat"
    set +e
    env -u NO_COLOR TERM=xterm-256color \
      python3 "$SCRIPT_DIR/capture_pty.py" "$TEST_DIR/pty-run.stderr" "$TEST_DIR/pty-run.stdout" color -- \
      "$CLAW_EXE" run --native-backend=clang "$TEST_DIR/pty-dead.cat" "$TEST_DIR/pty-run.exe"
    pty_run_rc=$?
    set -e
    [[ "$pty_run_rc" -eq 0 ]] || fail "PTY claw run failed: $pty_run_rc"
    grep -Fq 'pty-run' "$TEST_DIR/pty-run.stdout" || fail "PTY claw run program output missing"
    python3 - "$TEST_DIR/pty-run.stderr" "$IS_POSIX" <<'PALETTE'
import sys
from pathlib import Path
raw = Path(sys.argv[1]).read_bytes()
if sys.argv[2] == "1":
    for token in (b"\x1b[1;38;5;214mwarning[CAT0301]",
                  b"\x1b[1;32m     Running\x1b[0m "):
        if token not in raw:
            raise SystemExit(f"missing dead-code/Running palette token: {token!r}")
    if raw.find(b"Completed") > raw.find(b"Running"):
        raise SystemExit("Running printed before Completed")
elif b"\x1b" in raw:
    raise SystemExit("Windows emitted an ANSI escape")
PALETTE

    pty_plain_stderr="$TEST_DIR/pty-no-color.stderr"
    pty_plain_stdout="$TEST_DIR/pty-no-color.stdout"
    printf '%s\n' '[cli-status/pass] NO_COLOR suppresses ANSI color SGR in a capable PTY'
    set +e
    PATH="$FAKE_CLANG_DIR:$PATH" TERM=xterm-256color CLAW_TEST_CLANG_MODE=success \
      python3 "$SCRIPT_DIR/capture_pty.py" "$pty_plain_stderr" "$pty_plain_stdout" no-color -- \
      "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-no-color.exe"
    pty_plain_rc=$?
    set -e
    [[ "$pty_plain_rc" -eq 0 ]] || fail "NO_COLOR PTY build failed: $pty_plain_rc"
    if has_ansi_color "$pty_plain_stderr"; then
      python3 -c 'import pathlib, sys; print("NO_COLOR PTY stderr bytes:", repr(pathlib.Path(sys.argv[1]).read_bytes()[:256]))' "$pty_plain_stderr" >&2
      fail "NO_COLOR did not suppress ANSI color codes in a PTY"
    fi
    grep -Fq 'Completed' "$pty_plain_stderr" || fail "NO_COLOR PTY success summary missing"

    pty_dumb_stderr="$TEST_DIR/pty-term-dumb.stderr"
    pty_dumb_stdout="$TEST_DIR/pty-term-dumb.stdout"
    printf '%s\n' '[cli-status/pass] TERM=dumb suppresses ANSI in a PTY'
    set +e
    env -u NO_COLOR PATH="$FAKE_CLANG_DIR:$PATH" TERM=dumb CLAW_TEST_CLANG_MODE=success \
      python3 "$SCRIPT_DIR/capture_pty.py" "$pty_dumb_stderr" "$pty_dumb_stdout" color -- \
      "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-term-dumb.exe"
    pty_dumb_rc=$?
    set -e
    [[ "$pty_dumb_rc" -eq 0 ]] || fail "TERM=dumb PTY build failed: $pty_dumb_rc"
    if has_ansi_color "$pty_dumb_stderr"; then
      fail "TERM=dumb did not suppress ANSI color codes in a PTY"
    fi
    grep -Fq 'Completed' "$pty_dumb_stderr" || fail "TERM=dumb PTY success summary missing"

    pty_compile_failure_stderr="$TEST_DIR/pty-compile-failure.stderr"
    pty_compile_failure_stdout="$TEST_DIR/pty-compile-failure.stdout"
    printf '%s\n' '[cli-status/pass] PTY compile error keeps diagnostics and honors platform color policy'
    set +e
    env -u NO_COLOR TERM=xterm-256color \
      python3 "$SCRIPT_DIR/capture_pty.py" "$pty_compile_failure_stderr" "$pty_compile_failure_stdout" color -- \
      "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_bad_char_empty.cat" "$TEST_DIR/pty-compile-failure.exe"
    pty_compile_failure_rc=$?
    set -e
    [[ "$pty_compile_failure_rc" -eq 1 ]] || fail "PTY compile failure exit code changed: $pty_compile_failure_rc"
    if [[ "$IS_POSIX" -eq 1 ]]; then
      grep -Fq 'build failed for' "$pty_compile_failure_stderr" || fail "PTY compile failure summary missing"
    else
      grep -Fq 'build failed for' "$pty_compile_failure_stderr" || fail "Windows plain-text compile failure summary missing"
    fi
    assert_ansi_color_policy "$pty_compile_failure_stderr" "PTY compile failure summary"
    python3 - "$pty_compile_failure_stderr" <<'PY'
import re
import sys
from pathlib import Path
raw = Path(sys.argv[1]).read_bytes()
text = raw.decode(errors="replace")
visible = re.sub(r"\x1b\[[0-9;]*m", "", text)
if "error[CAT0002]: Character literal must contain exactly one Unicode scalar value." not in visible:
    raise SystemExit("PTY compile diagnostic missing")
if "compile rejected" not in visible.rstrip() and "failed" not in visible.rstrip():
    raise SystemExit("final PTY line is not the settled compile failure status")
diagnostic_at = visible.find("error[CAT0002]: Character literal")
if diagnostic_at < 0 or not visible[:diagnostic_at].endswith("\n"):
    raise SystemExit("compile diagnostic was interleaved with the progress line")
PY

    pty_failure_stderr="$TEST_DIR/pty-link-failure.stderr"
    pty_failure_stdout="$TEST_DIR/pty-link-failure.stdout"
    pty_failure_tmp="$TEST_DIR/pty-failure-tmp"
    mkdir -p "$pty_failure_tmp"
    printf '%s\n' '[cli-status/pass] PTY linker failure classifies exit 23 and honors platform color policy'
    set +e
    env -u NO_COLOR TMPDIR="$pty_failure_tmp" PATH="$FAKE_CLANG_DIR:$PATH" TERM=xterm-256color CLAW_TEST_CLANG_MODE=fail \
      python3 "$SCRIPT_DIR/capture_pty.py" "$pty_failure_stderr" "$pty_failure_stdout" color -- \
      "$CLAW_EXE" build --native-backend=clang "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-link-failure.exe"
    pty_failure_rc=$?
    set -e
    [[ "$pty_failure_rc" -eq 1 ]] || fail "PTY linker failure exit code changed: $pty_failure_rc"
    assert_ansi_color_policy "$pty_failure_stderr" "interactive failure status"
    python3 - "$pty_failure_stderr" "$IS_POSIX" <<'PY'
import re
import sys
from pathlib import Path
raw = Path(sys.argv[1]).read_bytes()
text = raw.decode(errors="replace")
visible = re.sub(r"\x1b\[[0-9;]*m", "", text)
if "simulated clang failure: exit 23" not in visible:
    raise SystemExit("simulated linker diagnostic missing")
if "`clang` exited with status 23" not in visible:
    raise SystemExit("PTY linker failure omitted exit 23 classification")
if not re.search(r"(?:failed|error|rejected)", visible.rstrip(), re.I):
    raise SystemExit("final PTY line is not the settled native-link failure status")
diagnostic_at = visible.find("simulated clang failure: exit 23")
if diagnostic_at < 0 or not visible[:diagnostic_at].endswith("\n"):
    raise SystemExit("linker diagnostic was interleaved with the active progress line")
if sys.argv[2] != "1" and raw.rstrip().endswith(b"\x1b[0m"):
    raise SystemExit("Windows plain-text fallback unexpectedly emitted ANSI styling")
PY
    if [[ "$IS_POSIX" -eq 1 ]]; then
      assert_no_clang_diagnostics "$pty_failure_tmp"
    fi
  fi
else
  printf '%s\n' '[cli-status/skip] Python pseudo-terminal support is unavailable'
fi

# Strict argument parsing: a typo must never fall through to a destructive
# or write-mode default (clean --al, fmt --chek, init --bogus).
strict_dir="$TEST_DIR/strict-args"
mkdir -p "$strict_dir/build" "$strict_dir/target/debug"
touch "$strict_dir/build/keep.txt"
if (cd "$strict_dir" && "$CLAW_EXE" clean --al >/dev/null 2>&1); then
  fail "clean accepted unknown option --al"
fi
[[ -f "$strict_dir/build/keep.txt" ]] || fail "clean --al removed build artifacts"
if (cd "$strict_dir" && "$CLAW_EXE" clean a b >/dev/null 2>&1); then
  fail "clean accepted an extra argument"
fi
if (cd "$strict_dir" && "$CLAW_EXE" clean missing-dir >/dev/null 2>&1); then
  fail "clean accepted a missing path"
fi
printf 'fn main() -> Int32 {\nreturn 0\n}\n' > "$strict_dir/ugly.cat"
if (cd "$strict_dir" && "$CLAW_EXE" fmt --check ugly.cat >/dev/null 2>&1); then
  fail "fmt --check before the path reported no changes"
fi
grep -q '^return' "$strict_dir/ugly.cat" || fail "fmt --check rewrote the file"
if (cd "$strict_dir" && "$CLAW_EXE" fmt ugly.cat --chek >/dev/null 2>&1); then
  fail "fmt accepted unknown option --chek"
fi
grep -q '^return' "$strict_dir/ugly.cat" || fail "fmt --chek rewrote the file"
if (cd "$strict_dir" && "$CLAW_EXE" fmt missing.cat >/dev/null 2>&1); then
  fail "fmt accepted a missing path"
fi
touch "$strict_dir/afile"
if (cd "$strict_dir" && "$CLAW_EXE" init afile >/dev/null 2>&1); then
  fail "init reported success on an existing file"
fi
if (cd "$strict_dir" && "$CLAW_EXE" init --bogus >/dev/null 2>&1); then
  fail "init accepted a flag as the folder name"
fi
[[ ! -e "$strict_dir/--bogus" ]] || fail "init created a folder named --bogus"
printf 'fn main() -> Int32 { return 0 }\n' > "$strict_dir/main.cat"
if (cd "$strict_dir" && "$CLAW_EXE" check main.cat extra >/dev/null 2>&1); then
  fail "check accepted a second positional argument"
fi
# Building onto the input source itself must refuse, not replace the
# .cat file with the executable.
if (cd "$strict_dir" && "$CLAW_EXE" build main.cat ./main.cat >/dev/null 2>&1); then
  fail "build accepted the input source as its output path"
fi
grep -q '^fn main' "$strict_dir/main.cat" || fail "build overwrote its input source"
if (cd "$strict_dir" && "$CLAW_EXE" run main.cat main.cat >/dev/null 2>&1); then
  fail "run accepted the input source as its output path"
fi
grep -q '^fn main' "$strict_dir/main.cat" || fail "run overwrote its input source"


printf '%s\n' 'All CLI status tests passed.'
