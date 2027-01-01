#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CLAW_DIR="$(cd -- "$SCRIPT_DIR/../../.." && pwd)"
FIXTURE_DIR="$CLAW_DIR/compiler/claw_tests/semantic/fixtures"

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
printf '%s\n' '[cli-status/pass] default debug native build succeeds with truthful task status'
if ! env TMPDIR="$success_tmp" "$CLAW_EXE" build "$FIXTURE_DIR/revise_maybe.cat" "$success_output" >"$success_stdout" 2>"$success_stderr"; then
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
actual_program_output="$("$success_output" | tr -d '\r')"
[[ "$actual_program_output" == $'42\n0\nC@\nworld' ]] || fail "built Cat program output changed: $actual_program_output"

failure_stdout="$TEST_DIR/failure.stdout"
failure_stderr="$TEST_DIR/failure.stderr"
printf '%s\n' '[cli-status/pass] source error keeps diagnostics and reports failed phase'
set +e
"$CLAW_EXE" build "$FIXTURE_DIR/revise_bad_char_empty.cat" "$TEST_DIR/failure.exe" >"$failure_stdout" 2>"$failure_stderr"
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
"$CLAW_EXE" build "$TEST_DIR/does-not-exist.cat" "$TEST_DIR/missing.exe" >"$missing_stdout" 2>"$missing_stderr"
missing_rc=$?
set -e
[[ "$missing_rc" -eq 1 ]] || fail "missing input exit code changed: $missing_rc"
grep -Eq 'input path unresolved|input.*not found|failed|error' "$missing_stderr" || fail "early failure status missing"

# Shell metacharacters in the output path are argv data, not shell
# syntax: the default in-process link must preserve the path exactly
# and never execute it.
injection_output="$TEST_DIR/output\"; touch \"$TEST_DIR/shell-injected\"; #.exe"
printf '%s\n' '[cli-status/pass] output paths preserve spaces and shell metacharacters without shell execution'
"$CLAW_EXE" build "$FIXTURE_DIR/revise_maybe.cat" "$injection_output" >"$TEST_DIR/injection.stdout" 2>"$TEST_DIR/injection.stderr" || fail "default build failed for a shell-sensitive output path"
[[ -f "$injection_output" ]] || fail "output path containing shell characters was not preserved"
[[ ! -e "$TEST_DIR/shell-injected" ]] || fail "shell metacharacters in output path executed a command"
[[ ! -s "$TEST_DIR/injection.stdout" ]] || fail "shell-sensitive build wrote success stdout"
grep -Fq "     Output $injection_output" "$TEST_DIR/injection.stderr" || fail "shell-sensitive output path missing from status"

if python3 -c 'import pty, tty' >/dev/null 2>&1; then
  pty_success_stderr="$TEST_DIR/pty-success.stderr"
  pty_success_stdout="$TEST_DIR/pty-success.stdout"
  pty_success_tmp="$TEST_DIR/pty-success-tmp"
  mkdir -p "$pty_success_tmp"
    printf '%s\n' '[cli-status/pass] PTY success honors platform color policy and reuses a compact line'
  set +e
  env -u NO_COLOR TMPDIR="$pty_success_tmp" TERM=xterm-256color \
    python3 "$SCRIPT_DIR/capture_pty.py" "$pty_success_stderr" "$pty_success_stdout" color -- \
    "$CLAW_EXE" build "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-success.exe"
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

    # CAT0301 dead code is an amber (orange-yellow) warning on a color
    # terminal, and claw run ends Completed -> green Running -> output.
    printf '%s\n' '[cli-status/pass] PTY dead-code warning is amber and claw run Running is green'
    printf 'fn main() -> Int32 { val unused_value: Int32 = 1 println("pty-run") return 0 }\n' >"$TEST_DIR/pty-dead.cat"
    set +e
    env -u NO_COLOR TERM=xterm-256color \
      python3 "$SCRIPT_DIR/capture_pty.py" "$TEST_DIR/pty-run.stderr" "$TEST_DIR/pty-run.stdout" color -- \
      "$CLAW_EXE" run "$TEST_DIR/pty-dead.cat" "$TEST_DIR/pty-run.exe"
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
    TERM=xterm-256color \
      python3 "$SCRIPT_DIR/capture_pty.py" "$pty_plain_stderr" "$pty_plain_stdout" no-color -- \
      "$CLAW_EXE" build "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-no-color.exe"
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
    env -u NO_COLOR TERM=dumb \
      python3 "$SCRIPT_DIR/capture_pty.py" "$pty_dumb_stderr" "$pty_dumb_stdout" color -- \
      "$CLAW_EXE" build "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-term-dumb.exe"
    pty_dumb_rc=$?
    set -e
    [[ "$pty_dumb_rc" -eq 0 ]] || fail "TERM=dumb PTY build failed: $pty_dumb_rc"
    if has_ansi_color "$pty_dumb_stderr"; then
      fail "TERM=dumb did not suppress ANSI color codes in a PTY"
    fi
    grep -Fq 'Completed' "$pty_dumb_stderr" || fail "TERM=dumb PTY success summary missing"

    # TERM unset or empty is plain too (integration batch 30: both used
    # to color on a TTY, contradicting the help/docs contract).
    for term_case in unset empty; do
      pty_term_stderr="$TEST_DIR/pty-term-$term_case.stderr"
      pty_term_stdout="$TEST_DIR/pty-term-$term_case.stdout"
      printf '%s\n' "[cli-status/pass] TERM $term_case suppresses ANSI in a PTY"
      set +e
      if [[ "$term_case" == unset ]]; then
        env -u NO_COLOR -u TERM \
          python3 "$SCRIPT_DIR/capture_pty.py" "$pty_term_stderr" "$pty_term_stdout" color -- \
          "$CLAW_EXE" build "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-term-$term_case.exe"
      else
        env -u NO_COLOR TERM= \
          python3 "$SCRIPT_DIR/capture_pty.py" "$pty_term_stderr" "$pty_term_stdout" color -- \
          "$CLAW_EXE" build "$FIXTURE_DIR/revise_maybe.cat" "$TEST_DIR/pty-term-$term_case.exe"
      fi
      pty_term_rc=$?
      set -e
      [[ "$pty_term_rc" -eq 0 ]] || fail "TERM $term_case PTY build failed: $pty_term_rc"
      if has_ansi_color "$pty_term_stderr"; then
        fail "TERM $term_case did not suppress ANSI color codes in a PTY"
      fi
      grep -Fq 'Completed' "$pty_term_stderr" || fail "TERM $term_case PTY success summary missing"
    done

    pty_compile_failure_stderr="$TEST_DIR/pty-compile-failure.stderr"
    pty_compile_failure_stdout="$TEST_DIR/pty-compile-failure.stdout"
    printf '%s\n' '[cli-status/pass] PTY compile error keeps diagnostics and honors platform color policy'
    set +e
    env -u NO_COLOR TERM=xterm-256color \
      python3 "$SCRIPT_DIR/capture_pty.py" "$pty_compile_failure_stderr" "$pty_compile_failure_stdout" color -- \
      "$CLAW_EXE" build "$FIXTURE_DIR/revise_bad_char_empty.cat" "$TEST_DIR/pty-compile-failure.exe"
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
# A parse failure happens while the project loads, before the
# package name and step total are known, so no progress line
# paints at all (integration44: no placeholder name or guessed
# total): the diagnostic is the first line, never appended to
# or interleaved with a progress line.
if diagnostic_at != 0:
    raise SystemExit(
        "pre-load compile diagnostic must be the first line, "
        f"with no progress line before it: {visible!r}")
if "Building" in visible or "Completed" in visible:
    raise SystemExit(
        f"pre-load compile failure painted progress: {visible!r}")
PY

    # The interleaving guard itself belongs to a failure after
    # the project loads: the progress line is open, and the
    # semantic diagnostic must start on the line below it,
    # never on the progress line itself.
    printf '%s\n' '[cli-status/pass] PTY semantic error closes the progress line before its diagnostic'
    printf 'fn main() -> Int32 { val x: Int32 = "no" return 0 }\n' >"$TEST_DIR/pty-semantic-failure.cat"
    set +e
    env -u NO_COLOR TERM=xterm-256color \
      python3 "$SCRIPT_DIR/capture_pty.py" "$TEST_DIR/pty-semantic-failure.stderr" "$TEST_DIR/pty-semantic-failure.stdout" color -- \
      "$CLAW_EXE" build "$TEST_DIR/pty-semantic-failure.cat" "$TEST_DIR/pty-semantic-failure.exe"
    pty_semantic_failure_rc=$?
    set -e
    [[ "$pty_semantic_failure_rc" -eq 1 ]] || fail "PTY semantic failure exit code changed: $pty_semantic_failure_rc"
    grep -Fq 'build failed for' "$TEST_DIR/pty-semantic-failure.stderr" || fail "PTY semantic failure summary missing"
    assert_ansi_color_policy "$TEST_DIR/pty-semantic-failure.stderr" "PTY semantic failure summary"
    python3 - "$TEST_DIR/pty-semantic-failure.stderr" "$IS_POSIX" <<'PY'
import re
import sys
from pathlib import Path
raw = Path(sys.argv[1]).read_bytes()
text = raw.decode(errors="replace")
visible = re.sub(r"\x1b\[[0-9;]*m", "", text)
diagnostic_at = visible.find("error[CAT0101]: Initializer type mismatch")
if diagnostic_at < 0:
    raise SystemExit(f"PTY semantic diagnostic missing: {visible!r}")
if "Completed" in visible or "[6/6]" in visible:
    raise SystemExit(f"failed build reported full progress: {visible!r}")
if sys.argv[2] == "1":
    prefix = visible[:diagnostic_at]
    if "Building" not in prefix or "Checking" not in prefix \
            or "[1/6]" not in prefix:
        raise SystemExit(
            f"post-load failure lost its progress line: {visible!r}")
    if not prefix.endswith("\n"):
        raise SystemExit(
            "semantic diagnostic was interleaved with the "
            f"progress line: {visible!r}")
elif diagnostic_at != 0 or b"\x1b" in raw:
    raise SystemExit("Windows emitted progress or an ANSI escape")
PY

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
# fmt normalizes builtin type names to lowercase surface form
# (ratified design decision, 2026-12-23), preserving strings and comments, and is
# idempotent; user type names never change.
cat > "$strict_dir/builtin_case.cat" <<'CAT'
// Int32 in a comment stays
@derive(Show)
shape Point { x: Int32, label: String }
fn main() -> Int32 {
    val values: Vec[Int32] = vec[255_UInt8 as Int32]
    val text: String = "Int32 Vec".to_string()
    print(values[0])
    print(text)
    return 0
}
CAT
"$CLAW_EXE" fmt "$strict_dir/builtin_case.cat" >/dev/null
grep -q '^// Int32 in a comment stays$' "$strict_dir/builtin_case.cat" || fail "fmt rewrote a comment"
grep -q '^@derive(show)$' "$strict_dir/builtin_case.cat" || fail "fmt did not lowercase derive contract"
grep -q '^shape Point { x: int32, label: string }$' "$strict_dir/builtin_case.cat" || fail "fmt did not lowercase builtin field types or changed user type"
grep -q 'val values: vec\[int32\] = vec\[255_uint8 as int32\]' "$strict_dir/builtin_case.cat" || fail "fmt did not lowercase container/suffix/cast"
grep -q 'val text: string = "Int32 Vec".to_string()' "$strict_dir/builtin_case.cat" || fail "fmt rewrote a string literal or missed associated head"
if ! "$CLAW_EXE" fmt --check "$strict_dir/builtin_case.cat" >/dev/null 2>&1; then
  fail "fmt is not idempotent for builtin type names"
fi
# fmt safety (2026-12-25): invalid source is a coded error with a
# nonzero exit and byte-identical files, project traversal skips
# target/, build/, and hidden trees, and spacing is normalized
# without touching string/comment/f-string contents.
fmt_dir="$TEST_DIR/fmt-safety"
mkdir -p "$fmt_dir/proj/src" "$fmt_dir/proj/target/debug" \
  "$fmt_dir/proj/.hidden" "$fmt_dir/proj/build" "$fmt_dir/proj2" \
  "$fmt_dir/empty"
printf 'fn main() -> Int32 { val x = ; return 0 }\n' > "$fmt_dir/bad.cat"
cp "$fmt_dir/bad.cat" "$fmt_dir/bad.orig"
if "$CLAW_EXE" fmt "$fmt_dir/bad.cat" >"$fmt_dir/bad.out" 2>"$fmt_dir/bad.err"; then
  fail "fmt reported success on invalid source"
fi
cmp -s "$fmt_dir/bad.orig" "$fmt_dir/bad.cat" || fail "fmt rewrote invalid source"
grep -q 'error\[CAT' "$fmt_dir/bad.err" || fail "fmt invalid-source error has no diagnostic code"
grep -q 'no files were changed' "$fmt_dir/bad.err" || fail "fmt invalid-source error does not say files are unchanged"
if "$CLAW_EXE" fmt --check "$fmt_dir/bad.cat" >/dev/null 2>&1; then
  fail "fmt --check reported success on invalid source"
fi
cmp -s "$fmt_dir/bad.orig" "$fmt_dir/bad.cat" || fail "fmt --check rewrote invalid source"
# One invalid file blocks the whole project: no partial formatting.
printf 'fn main( )->Int32{\nreturn 0\n}\n' > "$fmt_dir/proj2/a.cat"
cp "$fmt_dir/proj2/a.cat" "$fmt_dir/proj2/a.orig"
cp "$fmt_dir/bad.cat" "$fmt_dir/proj2/b.cat"
if "$CLAW_EXE" fmt "$fmt_dir/proj2" >/dev/null 2>&1; then
  fail "fmt reported success on a project with an invalid file"
fi
cmp -s "$fmt_dir/proj2/a.orig" "$fmt_dir/proj2/a.cat" || fail "fmt partially formatted a project with an invalid file"
# Traversal formats only real sources.
for f in proj/src/a.cat proj/target/debug/c.cat proj/.hidden/d.cat \
         proj/build/e.cat proj/.top.cat; do
  printf 'fn f( )->Int32{return 0}\n' > "$fmt_dir/$f"
  cp "$fmt_dir/$f" "$fmt_dir/$f.orig"
done
fmt_out="$("$CLAW_EXE" fmt "$fmt_dir/proj")"
[[ "$fmt_out" == "Formatted 1 file" ]] || fail "fmt project traversal formatted the wrong set: $fmt_out"
grep -q '^fn f() -> int32 { return 0 }$' "$fmt_dir/proj/src/a.cat" || fail "fmt did not format the project source"
for f in proj/target/debug/c.cat proj/.hidden/d.cat proj/build/e.cat proj/.top.cat; do
  cmp -s "$fmt_dir/$f.orig" "$fmt_dir/$f" || fail "fmt traversal rewrote $f"
done
# An explicitly named file is honored even inside target/.
"$CLAW_EXE" fmt "$fmt_dir/proj/target/debug/c.cat" >/dev/null
grep -q '^fn f() -> int32 { return 0 }$' "$fmt_dir/proj/target/debug/c.cat" || fail "fmt refused an explicitly named file"
if [[ "$IS_POSIX" -eq 1 ]]; then
  printf 'fn g( )->Int32{return 0}\n' > "$fmt_dir/outside.cat"
  cp "$fmt_dir/outside.cat" "$fmt_dir/outside.orig"
  ln -s "$fmt_dir/outside.cat" "$fmt_dir/proj/src/link.cat"
  fmt_out="$("$CLAW_EXE" fmt "$fmt_dir/proj")"
  [[ "$fmt_out" == "Formatted 0 files" ]] || fail "fmt traversal followed a symlink: $fmt_out"
  cmp -s "$fmt_dir/outside.orig" "$fmt_dir/outside.cat" || fail "fmt traversal rewrote through a symlink"
fi
fmt_out="$("$CLAW_EXE" fmt "$fmt_dir/empty")"
[[ "$fmt_out" == "Formatted 0 files" ]] || fail "fmt on an empty folder: $fmt_out"
# Spacing normalization is exact, idempotent, and semantics-preserving.
cat > "$fmt_dir/spacing.cat" <<'CAT'
// Int32 comment { stays }
shape Point{x:Int32,y:Int32}
choice Signal{ready,done(Int32)}
fn main( )->Int32{
val p=Point{x:1,y:2}
val values:Vec[Int32]=vec[1,2,3]
val f:fn(Int32)->Int32=|x:Int32|x*2+1
val bits:Int32=(p.x|p.y)&3
val text:String=f"p.x={p.x}  Int32 {{x}}"
val signal:Signal=done(42)
println(text)
println( f(values[0])+bits )
scan i over 0..3{println(i)}
pick signal{ready{println("ready")}done(v){println(v)}}
val neg:Int32=-p.x+ -1
if neg<0 and p.y>=2{println("neg")}else{println("pos")}
return 0
}
CAT
cat > "$fmt_dir/spacing.expected" <<'CAT'
// Int32 comment { stays }
shape Point { x: int32, y: int32 }
choice Signal { ready, done(int32) }
fn main() -> int32 {
    val p = Point { x: 1, y: 2 }
    val values: vec[int32] = vec[1, 2, 3]
    val f: fn(int32) -> int32 = |x: int32| x * 2 + 1
    val bits: int32 = (p.x | p.y) & 3
    val text: string = f"p.x={p.x}  Int32 {{x}}"
    val signal: Signal = done(42)
    println(text)
    println(f(values[0]) + bits)
    scan i over 0..3 { println(i) }
    pick signal { ready { println("ready") } done(v) { println(v) } }
    val neg: int32 = -p.x + -1
    if neg < 0 and p.y >= 2 { println("neg") } else { println("pos") }
    return 0
}
CAT
"$CLAW_EXE" fmt "$fmt_dir/spacing.cat" >/dev/null
cmp -s "$fmt_dir/spacing.expected" "$fmt_dir/spacing.cat" || fail "fmt spacing output differs from the expected style"
"$CLAW_EXE" fmt --check "$fmt_dir/spacing.cat" >/dev/null || fail "fmt spacing is not idempotent"
"$CLAW_EXE" check "$fmt_dir/spacing.cat" >/dev/null 2>&1 || fail "fmt spacing output does not check"
# Multi-line block comments keep their interior byte for byte.
cat > "$fmt_dir/block_comment.cat" <<'CAT'
fn main() -> int32 {
/* multi
   line { comment
     kept as-is */
val x:Int32=1 /* inline */+2
return x-3
}
CAT
cat > "$fmt_dir/block_comment.expected" <<'CAT'
fn main() -> int32 {
    /* multi
   line { comment
     kept as-is */
    val x: int32 = 1 /* inline */ + 2
    return x - 3
}
CAT
"$CLAW_EXE" fmt "$fmt_dir/block_comment.cat" >/dev/null
cmp -s "$fmt_dir/block_comment.expected" "$fmt_dir/block_comment.cat" || fail "fmt rewrote a block comment interior"
"$CLAW_EXE" fmt --check "$fmt_dir/block_comment.cat" >/dev/null || fail "fmt block comment handling is not idempotent"
# Import names keep their case exactly; only spacing is normalized.
printf 'import src.lib.{Show,Token}\nfn main() -> int32 { return 0 }\n' > "$fmt_dir/import_case.cat"
"$CLAW_EXE" fmt "$fmt_dir/import_case.cat" >/dev/null
grep -q '^import src.lib.{ Show, Token }$' "$fmt_dir/import_case.cat" || fail "fmt changed import name case"
# CRLF input becomes LF output.
printf 'fn main() -> int32 {\r\nreturn 0\r\n}\r\n' > "$fmt_dir/crlf.cat"
"$CLAW_EXE" fmt "$fmt_dir/crlf.cat" >/dev/null
if grep -q $'\r' "$fmt_dir/crlf.cat"; then
  fail "fmt kept CRLF line endings"
fi
grep -q '^    return 0$' "$fmt_dir/crlf.cat" || fail "fmt did not indent CRLF input"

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


# claw clean / claw init / claw.toml contract: clean only ever
# removes the documented artifact folders of a project folder
# (claw.toml present), never a file's parent folder, the
# filesystem root, or the home folder; init creates root
# main.cat with a claw.toml that parses back for any folder
# name; invalid TOML is a coded CAT0005 rejection in check,
# validate, and build, never a silent pass.
clean_init_dir="$TEST_DIR/clean-init"
mkdir -p "$clean_init_dir"
make_probe_project() {
  mkdir -p "$1"
  printf '[project]\nname = "probe"\nversion = "0.1.0"\nedition = "2025"\nlicense = "MIT"\nentry = "main.cat"\n\n[dependencies]\n' > "$1/claw.toml"
  printf 'fn main() -> Int32 { return 0 }\n' > "$1/main.cat"
}
clean_out="$clean_init_dir/clean.stdout"
clean_err="$clean_init_dir/clean.stderr"

proj="$clean_init_dir/proj"
make_probe_project "$proj"
mkdir -p "$proj/target/debug" "$proj/target/release" "$proj/target/build/cache" "$proj/build"
touch "$proj/target/debug/a" "$proj/target/release/b" "$proj/target/build/cache/c" "$proj/build/d" "$proj/keep.txt"
if "$CLAW_EXE" clean "$proj/main.cat" >"$clean_out" 2>"$clean_err"; then
  fail "clean accepted a regular file as the project root"
fi
grep -Fq "never from a file's parent folder" "$clean_err" || fail "clean file rejection does not tutor the project folder"
[[ -f "$proj/target/debug/a" && -f "$proj/build/d" ]] || fail "clean on a file removed parent artifacts"

"$CLAW_EXE" clean "$proj" >"$clean_out" 2>"$clean_err"
grep -Fq "target/debug (2 entries)" "$clean_out" || fail "clean default message does not name target/debug with its real count"
grep -Fq "target/release (2 entries)" "$clean_out" || fail "clean default message does not name target/release with its real count"
grep -Fq "3 artifact paths, 6 entries removed" "$clean_out" || fail "clean default summary count is not exact"
if [[ "$IS_POSIX" -eq 1 ]]; then
  grep -Fq "Removed $proj/target/debug (2 entries)" "$clean_out" || fail "clean message does not name the exact removed path"
  grep -Fq "Removed $proj/build (2 entries)" "$clean_out" || fail "clean message does not name the exact legacy build path"
fi
[[ ! -e "$proj/target/debug" && ! -e "$proj/target/release" && ! -e "$proj/build" ]] || fail "clean default left in-scope artifacts"
[[ -f "$proj/target/build/cache/c" && -f "$proj/keep.txt" && -f "$proj/main.cat" ]] || fail "clean default removed out-of-scope files"

# clean --cache is the real build cache (integrasi63 stage 3):
# legacy cache/, the object cache objects/, and the
# fingerprint records fingerprints/ all go, with real counts;
# target/build/ itself and out-of-scope files stay.
mkdir -p "$proj/target/build/objects" "$proj/target/build/fingerprints"
touch "$proj/target/build/objects/deadbeef.cat.o" "$proj/target/build/fingerprints/probe-debug.json"
"$CLAW_EXE" clean --cache "$proj" >"$clean_out" 2>"$clean_err"
grep -Fq "target/build/cache (2 entries)" "$clean_out" || fail "clean --cache message does not name the legacy cache with its real count"
grep -Fq "target/build/objects (2 entries)" "$clean_out" || fail "clean --cache message does not name the object cache with its real count"
grep -Fq "target/build/fingerprints (2 entries)" "$clean_out" || fail "clean --cache message does not name the fingerprint records with its real count"
grep -Fq "3 artifact paths, 6 entries removed" "$clean_out" || fail "clean --cache summary count is not exact"
[[ ! -e "$proj/target/build/cache" && ! -e "$proj/target/build/objects" && ! -e "$proj/target/build/fingerprints" && -d "$proj/target/build" && -f "$proj/keep.txt" ]] || fail "clean --cache removed more or less than the real cache"

mkdir -p "$proj/target/debug" "$proj/build"
touch "$proj/target/debug/a" "$proj/build/d"
"$CLAW_EXE" clean --all "$proj" >"$clean_out" 2>"$clean_err"
[[ ! -e "$proj/target" && ! -e "$proj/build" && -f "$proj/keep.txt" ]] || fail "clean --all did not remove exactly target/ plus legacy build/"
"$CLAW_EXE" clean "$proj" >"$clean_out" 2>"$clean_err"
grep -Fq "Nothing to clean in" "$clean_out" || fail "clean with no artifacts does not say so"
grep -Fq "no target/debug, target/release, or build" "$clean_out" || fail "clean empty message does not name the scope"

# A non-folder intermediate (`target` is a regular file) blocks
# every scope under it: default, --cache, and --all refuse alike
# instead of --cache/default reporting "nothing to clean".
file_proj="$clean_init_dir/file-target"
make_probe_project "$file_proj"
printf 'not a folder\n' > "$file_proj/target"
for clean_mode in "" "--cache" "--all"; do
  if "$CLAW_EXE" clean $clean_mode "$file_proj" >"$clean_out" 2>"$clean_err"; then
    fail "clean $clean_mode accepted a regular file as the target/ intermediate"
  fi
  grep -Fq "exists but is not a folder" "$clean_err" || fail "clean $clean_mode target-file rejection does not name the non-folder"
  [[ -f "$file_proj/target" && -f "$file_proj/main.cat" ]] || fail "clean $clean_mode on a target file removed project files"
done

# Diagnostic echo stays valid UTF-8 and names editor-common
# causes: a non-UTF8 claw.toml byte is echoed as '?', never raw;
# a BOM and a non-ASCII identifier get named tutors.
printf '[project]\nname = "x\377"\nentry = "main.cat"\n' > "$file_proj/claw.toml"
rm "$file_proj/target"
if "$CLAW_EXE" check "$file_proj/main.cat" >"$clean_out" 2>"$clean_err"; then
  fail "check accepted a non-UTF8 claw.toml"
fi
grep -Fq 'name = "x?"' "$clean_err" || fail "non-UTF8 claw.toml diagnostic does not echo the bad byte as ?"
if LC_ALL=C grep -q '[^ -~[:space:]]' "$clean_err"; then
  fail "non-UTF8 claw.toml diagnostic leaked raw non-UTF8 bytes to stderr"
fi
printf '\357\273\277fn main() -> Int32 { return 0 }\n' > "$clean_init_dir/bom.cat"
if "$CLAW_EXE" check "$clean_init_dir/bom.cat" >"$clean_out" 2>"$clean_err"; then
  fail "check accepted a BOM"
fi
grep -Fq "byte-order mark (BOM)" "$clean_err" || fail "BOM diagnostic does not name the BOM"
grep -Fq "UTF-8 without a BOM" "$clean_err" || fail "BOM diagnostic does not tutor re-saving without a BOM"
printf 'fn main() -> Int32 { val caf\303\251 = 1 return 0 }\n' > "$clean_init_dir/cafe.cat"
if "$CLAW_EXE" check "$clean_init_dir/cafe.cat" >"$clean_out" 2>"$clean_err"; then
  fail "check accepted a non-ASCII identifier"
fi
grep -Fq "identifiers and keywords are ASCII" "$clean_err" || fail "non-ASCII identifier diagnostic does not tutor ASCII identifiers"
# Non-UTF-8 bytes inside a comment are invalid source, not
# skipped bytes (integration batch 31): check/validate reject with
# the coded UTF-8 tutor, and fmt leaves the file unchanged.
printf '// \377\376 comment\nfn main() -> Int32 { return 0 }\n' > "$clean_init_dir/badcomment.cat"
for verb in check validate; do
  if "$CLAW_EXE" $verb "$clean_init_dir/badcomment.cat" >"$clean_out" 2>"$clean_err"; then
    fail "$verb accepted a non-UTF-8 comment"
  fi
  grep -Fq "error[CAT0002]: Invalid UTF-8 in source file" "$clean_err" || fail "$verb non-UTF-8 comment diagnostic is not the coded UTF-8 error"
  grep -Fq "including comments and strings" "$clean_err" || fail "$verb non-UTF-8 comment diagnostic does not tutor UTF-8 comments"
done
printf '/* \377 */\nfn main() -> Int32 { return 0 }\n' > "$clean_init_dir/badblock.cat"
if "$CLAW_EXE" check "$clean_init_dir/badblock.cat" >"$clean_out" 2>"$clean_err"; then
  fail "check accepted a non-UTF-8 block comment"
fi
grep -Fq "Invalid UTF-8 in source file" "$clean_err" || fail "block comment diagnostic does not name invalid UTF-8"
cp "$clean_init_dir/badcomment.cat" "$clean_init_dir/badcomment.before"
if "$CLAW_EXE" fmt "$clean_init_dir/badcomment.cat" >"$clean_out" 2>"$clean_err"; then
  fail "fmt accepted a non-UTF-8 comment"
fi
cmp -s "$clean_init_dir/badcomment.cat" "$clean_init_dir/badcomment.before" || fail "fmt modified a non-UTF-8 source file"
# A dangling explicit init symlink is named exactly: a link
# whose target does not exist, never "already exists and is
# not a folder"; nothing is created through it.
if [[ "$IS_POSIX" -eq 1 ]]; then
  ln -s "$clean_init_dir/no-such-target" "$clean_init_dir/init-dangle"
  if "$CLAW_EXE" init "$clean_init_dir/init-dangle" >"$clean_out" 2>"$clean_err"; then
    fail "init accepted a dangling symlink folder"
  fi
  grep -Fq "is a symlink to" "$clean_err" || fail "init dangling diagnostic does not name the symlink"
  grep -Fq "which does not exist" "$clean_err" || fail "init dangling diagnostic does not name the missing target"
  [[ -L "$clean_init_dir/init-dangle" && ! -e "$clean_init_dir/no-such-target" ]] || fail "init dangling refusal created the target or removed the link"
  ln -s "$clean_init_dir/init-loop-b" "$clean_init_dir/init-loop-a"
  ln -s "$clean_init_dir/init-loop-a" "$clean_init_dir/init-loop-b"
  if "$CLAW_EXE" init "$clean_init_dir/init-loop-a" >"$clean_out" 2>"$clean_err"; then
    fail "init accepted a symlink loop folder"
  fi
  grep -Fq "symlink loop" "$clean_err" || fail "init loop diagnostic does not name the loop"
fi

nomarker="$clean_init_dir/nomarker"
mkdir -p "$nomarker/target/debug"
touch "$nomarker/target/debug/keep"
if "$CLAW_EXE" clean "$nomarker" >"$clean_out" 2>"$clean_err"; then
  fail "clean accepted a folder without claw.toml"
fi
grep -Fq "no claw.toml" "$clean_err" || fail "clean no-marker rejection does not name claw.toml"
[[ -f "$nomarker/target/debug/keep" ]] || fail "clean without a marker removed artifacts"
if "$CLAW_EXE" clean "$clean_init_dir/nope" >"$clean_out" 2>"$clean_err"; then
  fail "clean accepted a missing path"
fi
grep -Fq "path does not exist" "$clean_err" || fail "clean missing-path message changed"

fake_home="$clean_init_dir/fake-home"
make_probe_project "$fake_home"
mkdir -p "$fake_home/target/debug"
touch "$fake_home/target/debug/keep"
if HOME="$fake_home" "$CLAW_EXE" clean "$fake_home" >"$clean_out" 2>"$clean_err"; then
  fail "clean accepted the home folder"
fi
grep -Fq "home folder" "$clean_err" || fail "clean home rejection does not name the home folder"
[[ -f "$fake_home/target/debug/keep" ]] || fail "clean on the home folder removed artifacts"
if HOME="$fake_home" "$CLAW_EXE" clean "$clean_init_dir" >"$clean_out" 2>"$clean_err"; then
  fail "clean accepted a folder containing the home folder"
fi
[[ -f "$fake_home/target/debug/keep" ]] || fail "clean on a home ancestor removed artifacts"
# A bogus HOME cannot switch the home guard off: on POSIX
# the passwd home for the real uid is unioned in, so
# cleaning a folder containing it still refuses by name.
if [[ "$IS_POSIX" -eq 1 ]]; then
  passwd_home="$(python3 -c 'import pwd, os; print(pwd.getpwuid(os.getuid()).pw_dir)')"
  if [[ "$passwd_home" != "/" && -d "$passwd_home" ]]; then
    if HOME="/nonexistent-claw-home" USERPROFILE="/nonexistent-claw-home" "$CLAW_EXE" clean "$passwd_home" >"$clean_out" 2>"$clean_err"; then
      fail "clean with bogus HOME accepted the passwd home folder"
    fi
    grep -Fq "home folder" "$clean_err" || fail "bogus-HOME clean rejection does not name the home folder"
  fi
fi
if "$CLAW_EXE" clean / >"$clean_out" 2>"$clean_err"; then
  fail "clean accepted the filesystem root"
fi
grep -Fq "filesystem root" "$clean_err" || fail "clean root rejection does not name the filesystem root"

if [[ "$IS_POSIX" -eq 1 ]]; then
  # A symlink root is judged by its real target and the message
  # names the real paths; the link itself stays.
  link_proj="$clean_init_dir/link-proj"
  make_probe_project "$link_proj"
  mkdir -p "$link_proj/target/debug"
  touch "$link_proj/target/debug/a"
  ln -s "$link_proj" "$clean_init_dir/link"
  "$CLAW_EXE" clean "$clean_init_dir/link" >"$clean_out" 2>"$clean_err"
  grep -Fq "Removed $link_proj/target/debug (2 entries)" "$clean_out" || fail "clean through a symlink root does not name the real path"
  [[ ! -e "$link_proj/target/debug" && -L "$clean_init_dir/link" ]] || fail "clean through a symlink root removed the link or left artifacts"

  # An artifact path that is a symlink loses only the link.
  outside="$clean_init_dir/outside"
  mkdir -p "$outside"
  touch "$outside/keep"
  art_proj="$clean_init_dir/art-proj"
  make_probe_project "$art_proj"
  mkdir -p "$art_proj/target/release"
  touch "$art_proj/target/release/b"
  ln -s "$outside" "$art_proj/target/debug"
  "$CLAW_EXE" clean "$art_proj" >"$clean_out" 2>"$clean_err"
  [[ ! -e "$art_proj/target/debug" && ! -L "$art_proj/target/debug" ]] || fail "clean left the artifact symlink"
  [[ -f "$outside/keep" ]] || fail "clean deleted through an artifact symlink"
  [[ ! -e "$art_proj/target/release" ]] || fail "clean skipped a real artifact beside a symlink"

  # A symlinked intermediate would move the removal outside the
  # project: refuse everything, including the in-scope build/.
  mid_proj="$clean_init_dir/mid-proj"
  make_probe_project "$mid_proj"
  mkdir -p "$outside/debug" "$mid_proj/build"
  touch "$outside/debug/keep" "$mid_proj/build/d"
  ln -s "$outside" "$mid_proj/target"
  if "$CLAW_EXE" clean "$mid_proj" >"$clean_out" 2>"$clean_err"; then
    fail "clean accepted a symlinked target/ intermediate"
  fi
  grep -Fq "is a symlink" "$clean_err" || fail "clean intermediate-symlink rejection does not name the symlink"
  [[ -f "$outside/debug/keep" && -f "$mid_proj/build/d" ]] || fail "clean with a symlinked intermediate removed anything"

  # A regular file at an artifact path is not an artifact
  # folder: refuse everything before removing anything.
  file_proj="$clean_init_dir/file-proj"
  make_probe_project "$file_proj"
  mkdir -p "$file_proj/target" "$file_proj/build"
  touch "$file_proj/target/debug" "$file_proj/build/d"
  if "$CLAW_EXE" clean "$file_proj" >"$clean_out" 2>"$clean_err"; then
    fail "clean accepted a regular file at target/debug"
  fi
  [[ -f "$file_proj/target/debug" && -f "$file_proj/build/d" ]] || fail "clean with a file artifact removed anything"

  # A regular file at an intermediate (target itself) refuses
  # the whole clean too, including the in-scope build/.
  midfile_proj="$clean_init_dir/midfile-proj"
  make_probe_project "$midfile_proj"
  mkdir -p "$midfile_proj/build"
  touch "$midfile_proj/target" "$midfile_proj/build/d"
  if "$CLAW_EXE" clean "$midfile_proj" >"$clean_out" 2>"$clean_err"; then
    fail "clean accepted a regular file at target/"
  fi
  grep -Fq "exists but is not a folder" "$clean_err" || fail "clean intermediate-file rejection does not name the file"
  [[ -f "$midfile_proj/target" && -f "$midfile_proj/build/d" ]] || fail "clean with a file intermediate removed anything"

  # A project subfolder is not a clean root; the tutor names
  # the project root and nothing is removed.
  sub_proj="$clean_init_dir/sub-proj"
  make_probe_project "$sub_proj"
  mkdir -p "$sub_proj/src" "$sub_proj/target/debug"
  touch "$sub_proj/target/debug/a"
  if "$CLAW_EXE" clean "$sub_proj/src" >"$clean_out" 2>"$clean_err"; then
    fail "clean accepted a project subfolder"
  fi
  grep -Fq "clean the project root instead" "$clean_err" || fail "clean subfolder rejection does not tutor the root"
  [[ -f "$sub_proj/target/debug/a" ]] || fail "clean on a subfolder removed artifacts"

  # A symlink nested inside an artifact tree loses only the
  # link under --all; the outside target stays intact.
  nested_proj="$clean_init_dir/nested-proj"
  make_probe_project "$nested_proj"
  mkdir -p "$nested_proj/target/debug"
  touch "$nested_proj/target/debug/a"
  ln -s "$outside" "$nested_proj/target/debug/out-link"
  "$CLAW_EXE" clean --all "$nested_proj" >"$clean_out" 2>"$clean_err"
  [[ ! -e "$nested_proj/target" ]] || fail "clean --all left the artifact tree"
  [[ -f "$outside/keep" ]] || fail "clean --all deleted through a nested symlink"
fi

fresh="$clean_init_dir/fresh"
"$CLAW_EXE" init "$fresh" >"$clean_out" 2>"$clean_err"
[[ -f "$fresh/claw.toml" && -f "$fresh/main.cat" && ! -e "$fresh/src" ]] || fail "init did not create claw.toml + root main.cat only"
grep -Fq 'entry = "main.cat"' "$fresh/claw.toml" || fail "init claw.toml entry is not root main.cat"
printf '[project]\nname = "fresh"\nversion = "0.1.0"\nedition = "2026"\nentry = "main.cat"\n\n[dependencies]\n' > "$clean_init_dir/fresh-expected.toml"
cmp -s "$clean_init_dir/fresh-expected.toml" "$fresh/claw.toml" || fail "init claw.toml is not the exact license-free template"
if grep -Fq 'license' "$fresh/claw.toml"; then fail "init template still writes a license field"; fi
"$CLAW_EXE" run "$fresh" >"$clean_out" 2>"$clean_err" || fail "init project does not run"
grep -Fqx "Hello, Cat!" "$clean_out" || fail "init project run output changed"
"$CLAW_EXE" check "$fresh" >"$clean_out" 2>"$clean_err" || fail "init project does not pass claw check"
"$CLAW_EXE" validate "$fresh" >"$clean_out" 2>"$clean_err" || fail "init project does not pass claw validate"
grep -Fq "for project fresh (edition" "$clean_out" || fail "validate does not report the init project name"
if "$CLAW_EXE" init "$fresh" >"$clean_out" 2>"$clean_err"; then
  fail "init accepted an existing project"
fi
grep -Fq "already exists" "$clean_err" || fail "init existing-project rejection changed"

# Folder names with quotes, backslashes, spaces, and unicode
# round-trip through claw.toml escaping exactly.
for folder_name in 'sp ace' 'proyek-ü'; do
  named="$clean_init_dir/$folder_name"
  "$CLAW_EXE" init "$named" >"$clean_out" 2>"$clean_err" || fail "init failed for folder name: $folder_name"
  "$CLAW_EXE" validate "$named" >"$clean_out" 2>"$clean_err" || fail "validate failed for folder name: $folder_name"
  grep -Fq "for project $folder_name (edition" "$clean_out" || fail "project name did not round-trip for: $folder_name"
done
if [[ "$IS_POSIX" -eq 1 ]]; then
  for folder_name in 'bad"name' 'bad\name'; do
    named="$clean_init_dir/$folder_name"
    "$CLAW_EXE" init "$named" >"$clean_out" 2>"$clean_err" || fail "init failed for folder name: $folder_name"
    "$CLAW_EXE" validate "$named" >"$clean_out" 2>"$clean_err" || fail "validate failed for folder name: $folder_name"
    grep -Fq "for project $folder_name (edition" "$clean_out" || fail "project name did not round-trip for: $folder_name"
  done
  grep -Fq 'name = "bad\"name"' "$clean_init_dir/bad\"name/claw.toml" || fail "init did not escape a quote in the project name"
  grep -Fq 'name = "bad\\name"' "$clean_init_dir/bad\name/claw.toml" || fail "init did not escape a backslash in the project name"

  # A non-UTF-8 folder name is refused before anything is made.
  bad_utf8_name="$(printf 'bad\xffname')"
  if "$CLAW_EXE" init "$clean_init_dir/$bad_utf8_name" >"$clean_out" 2>"$clean_err"; then
    fail "init accepted a non-UTF-8 folder name"
  fi
  grep -Fq "not valid UTF-8" "$clean_err" || fail "init non-UTF-8 rejection does not tutor UTF-8"
  [[ ! -e "$clean_init_dir/$bad_utf8_name" ]] || fail "init created a folder for a refused name"

  # An existing main.cat symlink is never written through, and
  # the refused init writes no claw.toml either.
  link_entry="$clean_init_dir/link-entry"
  mkdir -p "$link_entry"
  printf 'fn main() -> Int32 { return 7 }\n' > "$clean_init_dir/outside-main.cat"
  ln -s "$clean_init_dir/outside-main.cat" "$link_entry/main.cat"
  if "$CLAW_EXE" init "$link_entry" >"$clean_out" 2>"$clean_err"; then
    fail "init accepted a symlinked main.cat"
  fi
  [[ ! -e "$link_entry/claw.toml" ]] || fail "refused init still wrote claw.toml"
  grep -Fq "return 7" "$clean_init_dir/outside-main.cat" || fail "init wrote through a main.cat symlink"
fi

# A trailing separator still names the folder.
"$CLAW_EXE" init "$clean_init_dir/trail/" >"$clean_out" 2>"$clean_err"
grep -Fq 'name = "trail"' "$clean_init_dir/trail/claw.toml" || fail "init with a trailing separator derived the wrong name"

# An existing regular main.cat is kept as-is.
kept="$clean_init_dir/kept"
mkdir -p "$kept"
printf 'fn main() -> Int32 { println("kept-entry") return 0 }\n' > "$kept/main.cat"
"$CLAW_EXE" init "$kept" >"$clean_out" 2>"$clean_err"
grep -Fq "kept-entry" "$kept/main.cat" || fail "init overwrote an existing main.cat"
grep -Fq "kept the existing main.cat" "$clean_out" || fail "init does not report keeping main.cat"

if [[ "$IS_POSIX" -eq 1 ]]; then
  # Init through a dangling symlink ancestor refuses and
  # creates nothing at the link target.
  ln -s "$clean_init_dir/nowhere" "$clean_init_dir/dangling"
  if "$CLAW_EXE" init "$clean_init_dir/dangling/newproj" >"$clean_out" 2>"$clean_err"; then
    fail "init accepted a dangling symlink ancestor"
  fi
  [[ ! -e "$clean_init_dir/nowhere" ]] || fail "init created through a dangling symlink"
  # Init into an existing folder named through a symlink
  # writes into the real folder; the link name is the project
  # name, as before.
  mkdir -p "$clean_init_dir/real-folder"
  ln -s "$clean_init_dir/real-folder" "$clean_init_dir/linked-folder"
  "$CLAW_EXE" init "$clean_init_dir/linked-folder" >"$clean_out" 2>"$clean_err" \
    || fail "init into a symlinked existing folder failed"
  [[ -f "$clean_init_dir/real-folder/claw.toml" && -f "$clean_init_dir/real-folder/main.cat" ]] \
    || fail "init through a folder symlink did not write into the real folder"
  grep -Fq 'name = "linked-folder"' "$clean_init_dir/real-folder/claw.toml" \
    || fail "init through a folder symlink derived the wrong name"
fi

# Invalid TOML never passes check/validate/build.
toml_case_index=0
check_bad_toml() {
  toml_case_index=$((toml_case_index + 1))
  local case_dir="$clean_init_dir/toml-bad-$toml_case_index"
  mkdir -p "$case_dir"
  printf 'fn main() -> Int32 { return 0 }\n' > "$case_dir/main.cat"
  printf '%s\n' "$1" > "$case_dir/claw.toml"
  if "$CLAW_EXE" check "$case_dir" >"$clean_out" 2>"$clean_err"; then
    fail "check accepted invalid claw.toml: $1"
  fi
  grep -Fq "error[CAT0005]" "$clean_err" || fail "check invalid claw.toml is not CAT0005: $1"
  grep -Fq "= help:" "$clean_err" || fail "check invalid claw.toml has no tutor help: $1"
  if "$CLAW_EXE" validate "$case_dir" >"$clean_out" 2>"$clean_err"; then
    fail "validate accepted invalid claw.toml: $1"
  fi
  grep -Fq "error[CAT0005]" "$clean_err" || fail "validate invalid claw.toml is not CAT0005: $1"
}
toml_head='[project]'
toml_tail='version = "0.1.0"
edition = "2025"
license = "MIT"
entry = "main.cat"

[dependencies]'
check_bad_toml "$toml_head
name = \"bad\"name\"
$toml_tail"
check_bad_toml "$toml_head
name = \"bad\\qname\"
$toml_tail"
check_bad_toml "$toml_head
name = \"unterminated
$toml_tail"
check_bad_toml "$toml_head
name = \"ok\" junk
$toml_tail"
check_bad_toml "$toml_head
name = 123
$toml_tail"
check_bad_toml "$toml_head
name = \"bad\\uD800\"
$toml_tail"
check_bad_toml "$toml_head
name = \"dup\"
name = \"dup2\"
$toml_tail"
check_bad_toml "$toml_head
name = \"probe\"
version = \"0.1.0\"
edition = \"2025\"
license = \"MIT\"
entry = \"src/main.cat\"

[dependencies]"
check_bad_toml "$toml_head
name = \"probe\"
$toml_tail
foo = \"1.0\"junk"
check_bad_toml "$toml_head
name = \"probe\"
$toml_tail
foo = { version = \"1\\q\" }"
check_bad_toml "$toml_head
name = \"probe\"
$toml_tail
foo = { version = \"1.0\", }"

# The same invalid manifest fails build with CAT0005 and makes
# no executable.
bad_build="$clean_init_dir/toml-bad-build"
mkdir -p "$bad_build"
printf 'fn main() -> Int32 { return 0 }\n' > "$bad_build/main.cat"
printf '[project]\nname = "bad"name"\nversion = "0.1.0"\nedition = "2025"\nentry = "main.cat"\n\n[dependencies]\n' > "$bad_build/claw.toml"
if "$CLAW_EXE" build "$bad_build" >"$clean_out" 2>"$clean_err"; then
  fail "build accepted invalid claw.toml"
fi
grep -Fq "error[CAT0005]" "$clean_err" || fail "build invalid claw.toml is not CAT0005"
[[ ! -e "$bad_build/target/debug" ]] || fail "build with invalid claw.toml produced artifacts"

# Valid TOML string forms decode exactly: literal strings keep
# '#' and backslashes, basic escapes decode.
literal_proj="$clean_init_dir/literal-proj"
mkdir -p "$literal_proj"
printf 'fn main() -> Int32 { return 0 }\n' > "$literal_proj/main.cat"
printf "[project]\nname = 'lit#name'\nversion = \"0.1.0\"\nedition = \"2025\"\nentry = \"main.cat\"\n\n[dependencies]\n" > "$literal_proj/claw.toml"
"$CLAW_EXE" validate "$literal_proj" >"$clean_out" 2>"$clean_err" || fail "validate rejected a literal-string project name"
grep -Fq "for project lit#name (edition" "$clean_out" || fail "literal-string name did not decode exactly"
escape_proj="$clean_init_dir/escape-proj"
mkdir -p "$escape_proj"
printf 'fn main() -> Int32 { return 0 }\n' > "$escape_proj/main.cat"
printf '[project]\nname = "a\\"b\\\\c"\nversion = "0.1.0"\nedition = "2025"\nentry = "main.cat"\n\n[dependencies]\n' > "$escape_proj/claw.toml"
"$CLAW_EXE" validate "$escape_proj" >"$clean_out" 2>"$clean_err" || fail "validate rejected escaped project name"
grep -Fq 'for project a"b\c (edition' "$clean_out" || fail "escaped project name did not decode exactly"

# src/main.cat alone is not a workspace entry any more.
src_only="$clean_init_dir/src-only"
mkdir -p "$src_only/src"
printf 'fn main() -> Int32 { return 0 }\n' > "$src_only/src/main.cat"
printf '[project]\nname = "probe"\nversion = "0.1.0"\nedition = "2025"\nentry = "main.cat"\n\n[dependencies]\n' > "$src_only/claw.toml"
if "$CLAW_EXE" check "$src_only" >"$clean_out" 2>"$clean_err"; then
  fail "check accepted src/main.cat as the workspace entry"
fi
grep -Fq "error[CAT0004]" "$clean_err" || fail "src-only workspace rejection is not CAT0004"
grep -Fq "main.cat in the project root" "$clean_err" || fail "src-only workspace rejection does not tutor root main.cat"

printf '%s\n' '[cli-status/pass] clean/init/claw.toml root, symlink, name-escape, and CAT0005 contract'

# Folder matrix (integration batch 29): one input rule for every project
# verb. A project is a folder containing claw.toml (entry root
# main.cat, output target/debug|release/<name>); without
# claw.toml only a single .cat file loads (output build/<stem>,
# local imports rejected with an init tutor); a folder without
# claw.toml -- including a project subfolder, which used to
# become its own package root and write src/target/... -- is
# rejected by check/validate/build/run/llvm alike. A module
# file inside a project can be checked/inspected in project
# context, but build/run/validate/llvm --release reject it
# with a tutor to the project root. fmt/doc keep their
# file-tool forms (fmt: .cat file or recursive folder; doc:
# one .cat file).
matrix_dir="$TEST_DIR/folder-matrix"
mkdir -p "$matrix_dir/alone" "$matrix_dir/single-main" \
  "$matrix_dir/single-hello" "$matrix_dir/no-toml-multi" \
  "$matrix_dir/proj/src" "$matrix_dir/yamlproj"
printf 'fn main() -> int32 {\n    println("matrix-main")\n    return 0\n}\n' \
  > "$matrix_dir/alone/hello.cat"
printf '/// The answer.\nshare fn answer() -> int32 {\n    return 42\n}\n' \
  > "$matrix_dir/alone/lib.cat"
printf 'fn main()  ->  int32 { return 0 }\n' > "$matrix_dir/alone/notes.txt"
cp "$matrix_dir/alone/hello.cat" "$matrix_dir/single-main/main.cat"
cp "$matrix_dir/alone/hello.cat" "$matrix_dir/single-hello/hello.cat"
printf 'import util as util\n\nfn main() -> int32 {\n    println(util.answer())\n    return 0\n}\n' \
  > "$matrix_dir/no-toml-multi/main.cat"
cp "$matrix_dir/alone/lib.cat" "$matrix_dir/no-toml-multi/util.cat"
printf '[project]\nname = "proj"\nversion = "0.1.0"\nedition = "2025"\nentry = "main.cat"\n\n[dependencies]\n' \
  > "$matrix_dir/proj/claw.toml"
printf 'import src.util as util\n\nfn main() -> int32 {\n    println(util.answer())\n    return 0\n}\n' \
  > "$matrix_dir/proj/main.cat"
cp "$matrix_dir/alone/lib.cat" "$matrix_dir/proj/src/util.cat"
cp "$matrix_dir/alone/hello.cat" "$matrix_dir/proj/src/main.cat"
printf 'project:\n  name: "yamlproj"\n' > "$matrix_dir/yamlproj/claw.yaml"
cp "$matrix_dir/alone/hello.cat" "$matrix_dir/yamlproj/main.cat"
matrix_out="$matrix_dir/out.stdout"
matrix_err="$matrix_dir/out.stderr"
expect_matrix_reject() {
  # verb, input, exact stderr fragment
  if "$CLAW_EXE" "$1" "$2" >"$matrix_out" 2>"$matrix_err"; then
    fail "folder matrix: claw $1 accepted $2"
  fi
  grep -Fq "$3" "$matrix_err" \
    || fail "folder matrix: claw $1 $2 rejection lacks: $3"
}
# Folder without claw.toml: every project verb rejects alike.
for verb in check validate build run llvm; do
  expect_matrix_reject "$verb" "$matrix_dir/single-hello" "has no claw.toml"
  expect_matrix_reject "$verb" "$matrix_dir/no-toml-multi" "claw init"
  expect_matrix_reject "$verb" "$matrix_dir/proj/src" "is not the project root"
  expect_matrix_reject "$verb" "$matrix_dir/yamlproj" "claw.yaml"
done
[[ ! -e "$matrix_dir/proj/src/target" ]] \
  || fail "folder matrix: subfolder input created src/target"
# Module file inside a project: check + llvm inspect it in
# project context; entry verbs reject with the root tutor.
"$CLAW_EXE" check "$matrix_dir/proj/src/util.cat" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: check of a project module failed"
"$CLAW_EXE" llvm "$matrix_dir/proj/src/util.cat" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: llvm of a project module failed"
for verb in validate build run; do
  expect_matrix_reject "$verb" "$matrix_dir/proj/src/util.cat" \
    "fn main lives only in root main.cat"
done
if "$CLAW_EXE" llvm --release "$matrix_dir/proj/src/util.cat" \
    >"$matrix_out" 2>"$matrix_err"; then
  fail "folder matrix: llvm --release accepted a module file"
fi
grep -Fq "fn main lives only in root main.cat" "$matrix_err" \
  || fail "folder matrix: llvm --release module rejection lacks the tutor"
# fn main in a subfolder module is rejected even by check.
expect_matrix_reject check "$matrix_dir/proj/src/main.cat" \
  "only allowed in root main.cat"
# An explicitly named file loads as given whatever its
# extension (integration batch 28: a source named foo.ll builds and
# stays byte-identical); a legacy manifest spelling is the
# one named reject.
"$CLAW_EXE" check "$matrix_dir/alone/notes.txt" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: check of an explicit non-.cat file failed"
expect_matrix_reject check "$matrix_dir/yamlproj/claw.yaml" \
  "the manifest is claw.toml only"
# Standalone single file: check/build/run, output build/<stem>;
# a lone main.cat is standalone too (build/main, no target/).
"$CLAW_EXE" check "$matrix_dir/alone/lib.cat" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: check of a standalone library failed"
expect_matrix_reject validate "$matrix_dir/alone/lib.cat" \
  "Entry module must define"
"$CLAW_EXE" build "$matrix_dir/single-main/main.cat" \
  >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: build of a lone main.cat failed"
compgen -G "$matrix_dir/single-main/build/main*" >/dev/null \
  || fail "folder matrix: lone main.cat did not default to build/main"
[[ ! -e "$matrix_dir/single-main/target" ]] \
  || fail "folder matrix: lone main.cat created a project target/"
# Standalone local import: rejected with the init tutor.
mkdir -p "$matrix_dir/alone-import"
cp "$matrix_dir/no-toml-multi/main.cat" "$matrix_dir/alone-import/hello.cat"
cp "$matrix_dir/alone/lib.cat" "$matrix_dir/alone-import/util.cat"
expect_matrix_reject check "$matrix_dir/alone-import/hello.cat" \
  "Single-file mode cannot import local module"
# Project forms agree: folder, claw.toml, and root main.cat
# all build the project into target/debug/<name>.
"$CLAW_EXE" build "$matrix_dir/proj" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: build of the project folder failed"
compgen -G "$matrix_dir/proj/target/debug/proj*" >/dev/null \
  || fail "folder matrix: project build did not write target/debug/proj"
[[ ! -e "$matrix_dir/proj/src/target" ]] \
  || fail "folder matrix: project build created src/target"
"$CLAW_EXE" validate "$matrix_dir/proj/claw.toml" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: validate of claw.toml failed"
"$CLAW_EXE" check "$matrix_dir/proj/main.cat" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: check of root main.cat failed"
# run with no input: project cwd runs; single-hello folder and
# project subfolder reject with the same tutor as other verbs.
(cd "$matrix_dir/proj" && "$CLAW_EXE" run >"$matrix_out" 2>"$matrix_err") \
  || fail "folder matrix: claw run in the project root failed"
grep -Fqx "42" "$matrix_out" \
  || fail "folder matrix: claw run project output changed"
if (cd "$matrix_dir/single-hello" && "$CLAW_EXE" run >"$matrix_out" 2>"$matrix_err"); then
  fail "folder matrix: claw run accepted a folder without claw.toml"
fi
grep -Fq "has no claw.toml" "$matrix_err" \
  || fail "folder matrix: claw run folder rejection lacks the tutor"
if (cd "$matrix_dir/proj/src" && "$CLAW_EXE" run >"$matrix_out" 2>"$matrix_err"); then
  fail "folder matrix: claw run accepted a project subfolder"
fi
grep -Fq "is not the project root" "$matrix_err" \
  || fail "folder matrix: claw run subfolder rejection lacks the tutor"
# Bare project verbs (batch 50): no [input] means the current
# folder on build/build --release/check/validate/ast/llvm/
# mir-check exactly like run; a single-file folder and a
# project subfolder reject with the same tutor, and bare doc
# still requires its file.
(cd "$matrix_dir/proj" && "$CLAW_EXE" build >"$matrix_out" 2>"$matrix_err") \
  || fail "folder matrix: bare claw build in the project root failed"
compgen -G "$matrix_dir/proj/target/debug/proj*" >/dev/null \
  || fail "folder matrix: bare claw build did not write target/debug/proj"
(cd "$matrix_dir/proj" && "$CLAW_EXE" build --release >"$matrix_out" 2>"$matrix_err") \
  || fail "folder matrix: bare claw build --release in the project root failed"
compgen -G "$matrix_dir/proj/target/release/proj*" >/dev/null \
  || fail "folder matrix: bare claw build --release did not write target/release/proj"
for bare_verb in check validate ast llvm mir-check; do
  (cd "$matrix_dir/proj" && "$CLAW_EXE" "$bare_verb" >"$matrix_out" 2>"$matrix_err") \
    || fail "folder matrix: bare claw $bare_verb in the project root failed"
done
if (cd "$matrix_dir/single-hello" && "$CLAW_EXE" build >"$matrix_out" 2>"$matrix_err"); then
  fail "folder matrix: bare claw build accepted a folder without claw.toml"
fi
grep -Fq "has no claw.toml" "$matrix_err" \
  || fail "folder matrix: bare claw build folder rejection lacks the tutor"
grep -Fq 'error: build failed for `single-hello`' "$matrix_err" \
  || fail "folder matrix: bare claw build failure must name the folder"
[[ ! -e "$matrix_dir/single-hello/target" && ! -e "$matrix_dir/single-hello/build" ]] \
  || fail "folder matrix: bare claw build in a single-file folder created output"
if (cd "$matrix_dir/proj/src" && "$CLAW_EXE" build >"$matrix_out" 2>"$matrix_err"); then
  fail "folder matrix: bare claw build accepted a project subfolder"
fi
grep -Fq "is not the project root" "$matrix_err" \
  || fail "folder matrix: bare claw build subfolder rejection lacks the tutor"
(cd "$matrix_dir/proj" && "$CLAW_EXE" doc >"$matrix_out" 2>"$matrix_err") \
  || fail "folder matrix: bare claw doc in a project root failed"
grep -Fq "no documented share items" "$matrix_err" \
  || fail "folder matrix: bare claw doc empty result must explain itself"
# fmt/doc file-tool forms: fmt formats an explicit file as
# given and a folder recursively; doc takes a project folder
# (entry file) or one .cat file.
if fmt_notes_out="$("$CLAW_EXE" fmt --check "$matrix_dir/alone/notes.txt")"; then
  fail "folder matrix: fmt --check of an unformatted explicit file passed"
fi
[[ "$fmt_notes_out" == "Would format 1 file" ]] \
  || fail "folder matrix: fmt explicit-file form changed: $fmt_notes_out"
fmt_matrix_out="$("$CLAW_EXE" fmt --check "$matrix_dir/proj")" \
  || fail "folder matrix: fmt --check of a project folder failed"
[[ "$fmt_matrix_out" == "Would format 0 files" ]] \
  || fail "folder matrix: fmt folder traversal changed: $fmt_matrix_out"
"$CLAW_EXE" doc "$matrix_dir/proj" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: doc of a project folder failed"
grep -Fq "no documented share items" "$matrix_err" \
  || fail "folder matrix: doc folder empty result must explain itself"
"$CLAW_EXE" doc "$matrix_dir/proj/src/util.cat" >"$matrix_out" 2>"$matrix_err" \
  || fail "folder matrix: doc of a module file failed"
grep -Fqx "# answer" "$matrix_out" \
  || fail "folder matrix: doc output changed"
printf '%s\n' '[cli-status/pass] folder matrix: one project/single-file rule per verb, no src/target'


printf '%s\n' 'All CLI status tests passed.'
