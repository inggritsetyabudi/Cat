#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CLAW_DIR="$(cd -- "$SCRIPT_DIR/../../../.." && pwd)"
FIXTURE_DIR="$SCRIPT_DIR/owned_shape"
ARTIFACT_DIR="$SCRIPT_DIR/artifacts/owned_shape"
RUN_DIR="$(mktemp -d "${TMPDIR:-/tmp}/claw-owned-shape.XXXXXX")"
trap 'rm -rf -- "$RUN_DIR"' EXIT
# The parent supplies its exact compiler as an argument across shell boundaries.
# Keep the environment/default fallback for standalone invocations only.
CLAW_EXE="${1:-${CLAW_EXE:-$CLAW_DIR/build/claw}}"
[[ -x "$CLAW_EXE" ]] || { echo "missing compiler executable: $CLAW_EXE" >&2; exit 1; }
mkdir -p "$ARTIFACT_DIR"
PROJECTION='= help: borrow the field, call `clone()` for an explicit copy, or move the complete shape.'
MOVED='= help: use the value before moving it, or call `clone()` when a separate owned copy is required.'
normalize() { tr -d '\r'; }
expect_no_outputs() { [[ ! -e "$1" && ! -e "${1%.exe}.ll" ]] || { echo "unexpected native artifact for rejected fixture: $1" >&2; exit 1; }; }
run_negative() {
  local name="$1" diag="$2" src="$FIXTURE_DIR/$1.cat"
  [[ -f "$src" ]] || { echo "missing negative fixture: $src" >&2; exit 1; }
  for mode in check mir llvm; do
    local log="$RUN_DIR/$name.$mode.log"
    if "$CLAW_EXE" "$mode" "$src" >"$RUN_DIR/$name.$mode.stdout" 2>"$log"; then echo "$mode unexpectedly accepted $name" >&2; exit 1; fi
    [[ ! -s "$RUN_DIR/$name.$mode.stdout" ]] || { echo "unexpected stdout for $name/$mode" >&2; exit 1; }
    [[ "$(grep -Foc "$diag" "$log" || true)" == 1 && "$(grep -Ec '^error\[' "$log" || true)" == 1 ]] || { echo "non-exact diagnostic for $name/$mode" >&2; cat "$log" >&2; exit 1; }
  done
  local out="$ARTIFACT_DIR/$name.exe"; rm -f "$out" "${out%.exe}.ll"
  if "$CLAW_EXE" build "$src" "$out" >"$RUN_DIR/$name.build.log" 2>&1; then echo "build unexpectedly accepted $name" >&2; exit 1; fi
  build_errors="$(grep -Ec '^error(\[|:)' "$RUN_DIR/$name.build.log" || true)"
  build_failure="$(grep -Foc "error: build failed for \`$name\`" "$RUN_DIR/$name.build.log" || true)"
  [[ "$(grep -Foc "$diag" "$RUN_DIR/$name.build.log" || true)" == 1 && "$build_errors" == 2 && "$build_failure" == 1 ]] || { echo "non-exact diagnostic for $name/build" >&2; cat "$RUN_DIR/$name.build.log" >&2; exit 1; }
  expect_no_outputs "$out"
  echo "[check/mir/llvm/build/pass] $name"
}
projection_negatives=(multi_owned_first multi_owned_middle multi_owned_last one_owned mixed_plain_owned nested_local chained_local temporary_chain initializer assignment argument return_value if_branch pick_branch loop_body remaining_field owned_receiver method_body_projection view_shape_owned method_tail_projection_negative method_explicit_return_projection_negative static_constructor_projection_negative operator_owned_lhs_negative operator_owned_rhs_negative)
for name in "${projection_negatives[@]}"; do run_negative "$name" "$PROJECTION"; done
run_negative method_receiver_moved_use_negative "$MOVED"
run_negative owned_receiver_caller_moved_use_negative '= help: use the value before moving it, or call `clone()` when a separate owned copy is required.'
run_negative operator_borrow_move_conflict_negative $'= help: end the view\'s scope before moving or replacing its owner.'

# Every positive is checked through semantic analysis, MIR, LLVM, native link/run.
declare -A EXPECTED=(
  [owned_shapes_positive]=$'first\nsecond\nthird\nfirst\nsecond\nthird\nsecond\nfirst\nthird\nsecond\ninner\nouter\nparam\nparam\nbranch\nthird\nthird\nsecond\nthird\nfirst\nsecond\nnew\nkept'
  [whole_shape_receiver_positive]=$'left'
  [alias_borrowed_owner]=$'left\nright'
  [ref_view_nested]=$'left'
  [owned_receiver_transfer_positive]=$'temporary'
  [multi_param_method_positive]=$'chosen'
  [operator_owned_full_positive]=$'left'
  [operator_borrowed_same_root_positive]=$'root'
)
declare -A CLASSIFIED=()
for name in "${projection_negatives[@]}" method_receiver_moved_use_negative owned_receiver_caller_moved_use_negative operator_borrow_move_conflict_negative "${!EXPECTED[@]}"; do
  [[ -z "${CLASSIFIED[$name]:-}" ]] || { echo "duplicate fixture classification: $name" >&2; exit 1; }
  CLASSIFIED[$name]=1
done
for src in "$FIXTURE_DIR"/*.cat; do
  name="$(basename "$src" .cat)"
  [[ -n "${CLASSIFIED[$name]:-}" ]] || { echo "unclassified fixture: $name" >&2; exit 1; }
done
for name in "${!EXPECTED[@]}"; do
  src="$FIXTURE_DIR/$name.cat"; out="$ARTIFACT_DIR/$name.exe"; ll="${out%.exe}.ll"
  [[ -f "$src" ]] || { echo "missing positive fixture: $src" >&2; exit 1; }
  for mode in check mir llvm; do "$CLAW_EXE" "$mode" "$src" >"$RUN_DIR/$name.$mode.log" 2>&1; done
  rm -f "$out" "$ll"; "$CLAW_EXE" build "$src" "$out" >"$RUN_DIR/$name.build.log" 2>&1
  [[ -x "$out" && ! -e "$ll" ]] || { echo "positive build artifacts wrong (executable + no sibling .ll expected): $name" >&2; exit 1; }
  # IR for the sanitizer relink below is on demand via claw llvm.
  "$CLAW_EXE" llvm "$src" >"$ll" 2>/dev/null
  [[ -s "$ll" ]] || { echo "claw llvm IR missing: $name" >&2; exit 1; }
  actual="$($out | normalize)"; [[ "$actual" == "${EXPECTED[$name]}" ]] || { echo "stdout mismatch: $name" >&2; printf '%s\n' "$actual" >&2; exit 1; }
  echo "[check/mir/llvm/build/run/pass] $name"
done

case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) echo "[sanitizer/skip] Windows sanitizer runtime is explicitly skipped"; exit 0 ;;
esac
# Sanitizer relink uses the combined whole-program module: the
# claw-runtime-ir helper merges program+runtime IR and marks every
# defined function sanitize_address (--whole-program-sanitizer), and
# clang relinks that one module at -O0. A bare -fsanitize over the
# separate program/runtime IR instruments no memory access
# (measured 25 Dec 2026), so a pre-generated CLAW_RUNTIME_IR=.ll is
# not enough here; the helper binary beside claw (or a non-.ll
# CLAW_RUNTIME_IR helper path) is required. Missing helper is a
# hard failure.
CLAW_EXE_DIR="$(cd -- "$(dirname -- "$CLAW_EXE")" && pwd)"
if [[ -n "${CLAW_RUNTIME_IR:-}" && "$CLAW_RUNTIME_IR" != *.ll ]]; then
  runtime_ir_helper="$CLAW_RUNTIME_IR"
elif [[ -x "$CLAW_EXE_DIR/claw-runtime-ir" ]]; then
  runtime_ir_helper="$CLAW_EXE_DIR/claw-runtime-ir"
else
  runtime_ir_helper="$CLAW_EXE_DIR/claw-runtime-ir.exe"
fi
[[ -x "$runtime_ir_helper" ]] || { echo "claw-runtime-ir helper required for combined sanitizer relink beside claw: $CLAW_EXE_DIR (set CLAW_RUNTIME_IR to the helper path)" >&2; exit 1; }
# Relink clang must parse LLVM 23 IR: probe candidates with
# current-dialect IR (nuw GEP) plus the sanitizer flags, not a C
# hello-world. First clang on PATH may lack compiler-rt.
SANITIZER_CLANG="${CLAW_SANITIZER_CLANG:-}"
if [[ -z "$SANITIZER_CLANG" ]]; then
  for candidate in clang-23 clang-22 clang-21 clang-20 clang-19 clang-18 clang-17 clang-16 clang-15 clang-14 clang; do
    if command -v "$candidate" >/dev/null 2>&1 && \
       printf 'define i32 @main() {\n  %%p = alloca i32\n  %%q = getelementptr inbounds nuw i32, ptr %%p, i32 0\n  store i32 0, ptr %%q\n  ret i32 0\n}\n' | "$candidate" -fsanitize=address,undefined,leak -x ir - -o "$RUN_DIR/probe" >/dev/null 2>&1 && \
       "$RUN_DIR/probe" >/dev/null 2>&1; then
      SANITIZER_CLANG="$candidate"; break
    fi
  done
fi
if [[ -z "$SANITIZER_CLANG" ]]; then
  [[ "${CLAW_REQUIRE_SANITIZERS:-0}" != 1 ]] || { echo "CLAW_REQUIRE_SANITIZERS=1 but sanitizer runtime is unavailable" >&2; exit 1; }
  echo "[sanitizer/skip] ASan/UBSan/LSan runtime unavailable"; exit 0
fi
for name in "${!EXPECTED[@]}"; do
  ll="$ARTIFACT_DIR/$name.ll"
  combined="$RUN_DIR/$name.combined.ll"
  "$runtime_ir_helper" --whole-program-sanitizer "$ll" "$combined" || { echo "claw-runtime-ir --whole-program-sanitizer failed: $name" >&2; exit 1; }
  san="$RUN_DIR/$name.san"
  "$SANITIZER_CLANG" -Wno-override-module -fsanitize=address,undefined,leak -fno-omit-frame-pointer -O0 -g "$combined" -o "$san"
  actual="$(ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 LSAN_OPTIONS=exitcode=23 "$san" | normalize)"
  [[ "$actual" == "${EXPECTED[$name]}" ]] || { echo "sanitized stdout mismatch: $name combined" >&2; exit 1; }
done
echo "[asan/lsan/combined-O0/pass] ${#EXPECTED[@]} positives (-fsanitize=undefined creates no IR checks)"
echo "owned-shape safety tests passed: ${#projection_negatives[@]} projection negatives + 2 moved-use negatives + 1 borrow-conflict negative; ${#EXPECTED[@]} positives"
