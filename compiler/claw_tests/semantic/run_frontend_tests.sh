#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CLAW_DIR="$(cd -- "$SCRIPT_DIR/../../.." && pwd)"
FIXTURE_DIR="$SCRIPT_DIR/fixtures"

if [[ -z "${CLAW_EXE:-}" ]]; then
  if [[ -x "$CLAW_DIR/build/claw" ]]; then
    CLAW_EXE="$CLAW_DIR/build/claw"
  elif [[ -x "$CLAW_DIR/build-ucrt64-clang/claw.exe" ]]; then
    CLAW_EXE="$CLAW_DIR/build-ucrt64-clang/claw.exe"
  else
    CLAW_EXE="$CLAW_DIR/build-ucrt64-clang/claw-codex.exe"
  fi
fi

export PATH="/c/msys64/ucrt64/bin:/c/msys64/usr/bin:$PATH"

if [[ ! -x "$CLAW_EXE" ]]; then
  echo "missing compiler executable: $CLAW_EXE" >&2
  exit 1
fi

FRONTEND_CASES=0
count_case() { FRONTEND_CASES=$((FRONTEND_CASES + 1)); }

run_check_pass() {
  count_case
  local label="$1"
  local path="$2"
  echo "[check/pass] $label"
  "$CLAW_EXE" check "$path"
}

run_check_warning_code() {
  count_case
  local label="$1"
  local path="$2"
  local code="$3"
  local expect="$4"
  echo "[check/warning] $label"
  local output
  if ! output="$("$CLAW_EXE" check "$path" 2>&1)"; then
    echo "$label unexpectedly failed:\n$output" >&2
    exit 1
  fi
  if [[ "$output" != *"warning[$code]"* || "$output" != *"$expect"* ]]; then
    echo "$label did not report the expected nonfatal warning[$code]: $expect" >&2
    echo "$output" >&2
    exit 1
  fi
}

run_validate_pass() {
  count_case
  local label="$1"
  local path="$2"
  echo "[validate/pass] $label"
  "$CLAW_EXE" validate "$path"
}

run_check_fail() {
  count_case
  local label="$1"
  local path="$2"
  local expect="$3"
  echo "[check/fail] $label"
  local output
  if output="$("$CLAW_EXE" check "$path" 2>&1)"; then
    echo "expected $label to fail, but it passed" >&2
    exit 1
  fi
  if [[ "$output" != *"$expect"* ]]; then
    echo "$label did not report expected diagnostic substring: $expect" >&2
    echo "$output" >&2
    exit 1
  fi
}

# Exactly one error[CAT0202] and no other error:
# the dangerous neighbours of an exact form must
# not double-report the same drop.
run_check_fail_once_cat0202() {
  count_case
  local label="$1"
  local path="$2"
  echo "[check/fail-once] $label"
  local output
  if output="$("$CLAW_EXE" check "$path" 2>&1)"; then
    echo "expected $label to fail, but it passed" >&2
    exit 1
  fi
  local errors
  errors="$(printf '%s\n' "$output" | grep -c '^error\[' || true)"
  local cat0202
  cat0202="$(printf '%s\n' "$output" | grep -c '^error\[CAT0202\]' || true)"
  if [[ "$errors" != "1" || "$cat0202" != "1" ]]; then
    echo "$label reported $errors errors ($cat0202 CAT0202), expected exactly one CAT0202" >&2
    echo "$output" >&2
    exit 1
  fi
}

# Exactly one error[CAT0201] and no other error:
# a temporary owned-payload pick scrutinee reports
# the tutor diagnostic alone.
run_check_fail_once_cat0201() {
  count_case
  local label="$1"
  local path="$2"
  echo "[check/fail-once] $label"
  local output
  if output="$("$CLAW_EXE" check "$path" 2>&1)"; then
    echo "expected $label to fail, but it passed" >&2
    exit 1
  fi
  local errors
  errors="$(printf '%s\n' "$output" | grep -c '^error\[' || true)"
  local cat0201
  cat0201="$(printf '%s\n' "$output" | grep -c '^error\[CAT0201\]' || true)"
  if [[ "$errors" != "1" || "$cat0201" != "1" ]]; then
    echo "$label reported $errors errors ($cat0201 CAT0201), expected exactly one CAT0201" >&2
    echo "$output" >&2
    exit 1
  fi
}

# Exactly one error[CAT0109] and no other error:
# an indirect whole-value replacement inside
# `drop` is the same contract danger as the
# direct `self = ...` form, reported once.
run_check_fail_once_cat0109() {
  count_case
  local label="$1"
  local path="$2"
  echo "[check/fail-once] $label"
  local output
  if output="$("$CLAW_EXE" check "$path" 2>&1)"; then
    echo "expected $label to fail, but it passed" >&2
    exit 1
  fi
  local errors
  errors="$(printf '%s\n' "$output" | grep -c '^error\[' || true)"
  local cat0109
  cat0109="$(printf '%s\n' "$output" | grep -c '^error\[CAT0109\]' || true)"
  if [[ "$errors" != "1" || "$cat0109" != "1" ]]; then
    echo "$label reported $errors errors ($cat0109 CAT0109), expected exactly one CAT0109" >&2
    echo "$output" >&2
    exit 1
  fi
}

# Exactly N error[CAT0202] and no other error:
# two distinct guarded elements are two
# dangers, one per carrier, never doubled.
run_check_fail_count_cat0202() {
  count_case
  local label="$1"
  local path="$2"
  local want="$3"
  echo "[check/fail-count] $label"
  local output
  if output="$("$CLAW_EXE" check "$path" 2>&1)"; then
    echo "expected $label to fail, but it passed" >&2
    exit 1
  fi
  local errors
  errors="$(printf '%s\n' "$output" | grep -c '^error\[' || true)"
  local cat0202
  cat0202="$(printf '%s\n' "$output" | grep -c '^error\[CAT0202\]' || true)"
  if [[ "$errors" != "$want" || "$cat0202" != "$want" ]]; then
    echo "$label reported $errors errors ($cat0202 CAT0202), expected exactly $want CAT0202" >&2
    echo "$output" >&2
    exit 1
  fi
}

run_validate_fail() {
  count_case
  local label="$1"
  local path="$2"
  local expect="$3"
  echo "[validate/fail] $label"
  local output
  if output="$("$CLAW_EXE" validate "$path" 2>&1)"; then
    echo "expected $label to fail validation, but it passed" >&2
    exit 1
  fi
  if [[ "$output" != *"$expect"* ]]; then
    echo "$label did not report expected diagnostic substring: $expect" >&2
    echo "$output" >&2
    exit 1
  fi
}

run_hir_fail() {
  count_case
  local label="$1"
  local path="$2"
  local expect="$3"
  echo "[hir/fail] $label"
  local output
  if output="$("$CLAW_EXE" hir "$path" 2>&1)"; then
    echo "expected HIR generation for $label to fail, but it passed" >&2
    exit 1
  fi
  if [[ "$output" != *"$expect"* ]]; then
    echo "$label HIR did not report expected diagnostic substring: $expect" >&2
    echo "$output" >&2
    exit 1
  fi
}

echo "[check/pass] test_frontend/revise_surface.cat"
"$CLAW_EXE" check "$FIXTURE_DIR/revise_surface.cat"
run_check_pass "top-level documentation comments and unchanged nested comments" "$FIXTURE_DIR/revise_doc_comments.cat"

# CAT0301 dead code: warning (non-fatal) in every profile, with
# the exact tutor texts; the clean fixture must produce none.
# Release behavior is pinned in run_build_ux_tests.py.
count_case
echo "[check/warning] dead code CAT0301 scope"
dead_code_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_dead_code.cat" 2>&1)" || {
  echo "dead-code fixture unexpectedly failed check:\n$dead_code_output" >&2; exit 1; }
for expect in \
  "warning[CAT0301]: unused private function 'unused_helper'" \
  "warning[CAT0301]: unused private function 'dead_chain'" \
  "warning[CAT0301]: unreachable code: this statement can never run because every path through the code above it leaves this block" \
  "warning[CAT0301]: unused variable 'unused_value': its value is never read" \
  "warning[CAT0301]: unused variable 'written_only': its value is never read" \
  "warning[CAT0301]: unreachable code: this 'else' branch can never run because the condition above is always true" \
  "warning[CAT0301]: unreachable code: this loop body can never run because the condition is always false" \
  "warning[CAT0301]: unreachable code: this statement can never run because the 'skip' above it always moves to the next iteration" \
  "warning[CAT0301]: unreachable code: this statement can never run because the 'return' above it always leaves the function" \
  "warning[CAT0301]: unused parameter 'unused_param': its value is never read" \
  "warning[CAT0301]: unused scan binding 'item': its value is never read" \
  "warning[CAT0301]: unused scan index binding 'index': its value is never read" \
  "warning[CAT0301]: unused pattern binding 'bound': its value is never read" \
  "warning[CAT0301]: unused pattern binding 'second': its value is never read" \
  "warning[CAT0301]: unused try binding 'tried': its value is never read" \
  "warning[CAT0301]: unused try failure binding 'err': its value is never read" \
  "warning[CAT0301]: unused closure parameter 'closure_param': its value is never read" \
  "warning[CAT0301]: variant 'right' of choice 'Route' is never used" \
  "= help: remove it, call it from reachable code, or mark it 'share'"; do
  if [[ "$dead_code_output" != *"$expect"* ]]; then
    echo "dead-code fixture missing expected diagnostic: $expect\n$dead_code_output" >&2
    exit 1
  fi
done
if [[ "$dead_code_output" == *"shared_unused"* ]]; then
  echo "dead-code analysis reported an exempt share name:\n$dead_code_output" >&2
  exit 1
fi
count_case
echo "[check/pass] no dead-code false positives on clean fixture"
dead_code_clean_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_dead_code_clean.cat" 2>&1)" || {
  echo "clean dead-code fixture unexpectedly failed check:\n$dead_code_clean_output" >&2; exit 1; }
if [[ "$dead_code_clean_output" == *"CAT0301"* ]]; then
  echo "clean fixture produced a CAT0301 false positive:\n$dead_code_clean_output" >&2
  exit 1
fi
# CAT0301 unused imports: group item, module alias, and super item
# reported per name; used imports in the same files are not. The
# clean workspace exercises named and implicit uses (receiver,
# field, and contract methods, pick variants, derived show,
# f-string) and must produce no CAT0301 at all.
count_case
echo "[check/warning] dead code CAT0301 unused imports"
unused_import_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_dead_code_unused_import" 2>&1)" || {
  echo "unused-import fixture unexpectedly failed check:\n$unused_import_output" >&2; exit 1; }
for expect in \
  "warning[CAT0301]: unused import 'unused_fn': it is never used in this module" \
  "warning[CAT0301]: unused import 'lib': it is never used in this module" \
  "warning[CAT0301]: unused import 'helper': it is never used in this module" \
  "= help: remove 'unused_fn' from the import" \
  "= help: remove the import"; do
  if [[ "$unused_import_output" != *"$expect"* ]]; then
    echo "unused-import fixture missing expected diagnostic: $expect\n$unused_import_output" >&2
    exit 1
  fi
done
for absent in "unused import 'Point'" "unused import 'add'" "unused import 'service'"; do
  if [[ "$unused_import_output" == *"$absent"* ]]; then
    echo "unused-import analysis reported a used import: $absent\n$unused_import_output" >&2
    exit 1
  fi
done
count_case
echo "[check/pass] no unused-import false positives on clean workspace"
unused_import_clean_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_dead_code_unused_import_clean" 2>&1)" || {
  echo "clean unused-import workspace unexpectedly failed check:\n$unused_import_clean_output" >&2; exit 1; }
if [[ "$unused_import_clean_output" == *"CAT0301"* ]]; then
  echo "clean workspace produced a CAT0301 false positive:\n$unused_import_clean_output" >&2
  exit 1
fi
# CAT0301 unused private methods: inherent private methods are
# module-local, so unreachable ones are provably dead (recursive-
# only and dead-chain calls included). Share methods, contract
# methods (bound/operator/f-string/cross-module dispatch), and
# operator methods used by their operator must not be reported;
# the clean fixture and the cross-module workspace pin that.
count_case
echo "[check/warning] dead code CAT0301 unused private methods"
unused_method_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_unused_method.cat" 2>&1)" || {
  echo "unused-method fixture unexpectedly failed check:\n$unused_method_output" >&2; exit 1; }
for expect in \
  "warning[CAT0301]: unused private method 'unused_priv' on 'Point'" \
  "warning[CAT0301]: unused private method 'spin' on 'Point'" \
  "warning[CAT0301]: unused private method 'outer_dead' on 'Point'" \
  "warning[CAT0301]: unused private method 'inner_dead' on 'Point'" \
  "warning[CAT0301]: unused private method 'calls_dead_helper' on 'Point'" \
  "warning[CAT0301]: unused private associated function 'make_unused' on 'Point'" \
  "warning[CAT0301]: unused private method 'old_unused' on 'Point'" \
  "warning[CAT0301]: unused private method 'priv_on_share' on 'Size'" \
  "warning[CAT0301]: unused private method 'unused_code' on 'Signal'" \
  "warning[CAT0301]: unused private method 'unused_get' on 'Box'" \
  "warning[CAT0301]: unused private method 'add' on 'Counter'" \
  "warning[CAT0301]: unused private function 'helper_only_from_dead_method'" \
  "warning[CAT0301]: unused private function 'dead_fn_calls_method'" \
  "warning[CAT0301]: variant 'on' of choice 'Signal' is never used" \
  "warning[CAT0301]: field 'value' of shape 'Box' is never read" \
  "= help: remove it, call it from reachable code, or mark it 'share'"; do
  if [[ "$unused_method_output" != *"$expect"* ]]; then
    echo "unused-method fixture missing expected diagnostic: $expect\n$unused_method_output" >&2
    exit 1
  fi
done
for absent in "'used'"; do
  if [[ "$unused_method_output" == *"$absent"* ]]; then
    echo "unused-method analysis reported an exempt or used name: $absent\n$unused_method_output" >&2
    exit 1
  fi
done
count_case
echo "[check/pass] no unused-method false positives on clean fixture"
unused_method_clean_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_unused_method_clean.cat" 2>&1)" || {
  echo "clean unused-method fixture unexpectedly failed check:\n$unused_method_clean_output" >&2; exit 1; }
if [[ "$unused_method_clean_output" == *"CAT0301"* ]]; then
  echo "clean fixture produced a CAT0301 false positive:\n$unused_method_clean_output" >&2
  exit 1
fi
count_case
echo "[check/warning] dead code CAT0301 unused private method across modules"
unused_method_xm_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_unused_method_cross_module" 2>&1)" || {
  echo "unused-method workspace unexpectedly failed check:\n$unused_method_xm_output" >&2; exit 1; }
if [[ "$unused_method_xm_output" != *"warning[CAT0301]: unused private method 'secret_unused' on 'Point'"* ]]; then
  echo "unused-method workspace missing expected diagnostic:\n$unused_method_xm_output" >&2
  exit 1
fi
for absent in "secret_used" "reveal" "doubled"; do
  if [[ "$unused_method_xm_output" == *"unused private method '$absent'"* ]]; then
    echo "unused-method analysis reported an entry-point method: $absent\n$unused_method_xm_output" >&2
    exit 1
  fi
done
# CAT0301 unused private declarations: shape/choice/contract/
# static (including a static Pool never claimed with take() and
# a @derive shape nothing references), the cascade through a
# dead function, a never-read field, a variant mentioned
# nowhere (pick-handled variants are used, integration batch 28), and
# names shadowed by a type parameter
# or a local binding, which are not references. The clean
# fixture reaches every declaration through a resolved
# reference (share signature, implements/bound, variant tag,
# derived Show, take()) and must produce no CAT0301 at all.
count_case
echo "[check/warning] dead code CAT0301 unused private declarations"
dead_decls_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_dead_code_decls.cat" 2>&1)" || {
  echo "dead-decls fixture unexpectedly failed check:\n$dead_decls_output" >&2; exit 1; }
for expect in \
  "warning[CAT0301]: unused private shape 'UnusedShape'" \
  "warning[CAT0301]: unused private choice 'UnusedChoice'" \
  "warning[CAT0301]: unused private contract 'UnusedContract'" \
  "warning[CAT0301]: unused private static 'unused_counter'" \
  "warning[CAT0301]: unused private static 'pool'" \
  "warning[CAT0301]: unused private shape 'PoolNode'" \
  "warning[CAT0301]: unused private shape 'DerivedUnused'" \
  "warning[CAT0301]: unused private shape 'OnlyDeadFn'" \
  "warning[CAT0301]: unused private static 'only_dead_static'" \
  "warning[CAT0301]: unused private shape 'Shadowed'" \
  "warning[CAT0301]: unused private static 'shadowed_counter'" \
  "warning[CAT0301]: field 'y' of shape 'Point' is never read" \
  "warning[CAT0301]: variant 'extra' of choice 'Route' is never used" \
  "= help: remove it, use it from reachable code, or mark it 'share'"; do
  if [[ "$dead_decls_output" != *"$expect"* ]]; then
    echo "dead-decls fixture missing expected diagnostic: $expect\n$dead_decls_output" >&2
    exit 1
  fi
done
for absent in "unused private shape 'Point'" "unused private choice 'Route'" "variant 'left'" "variant 'right'" "variant 'up'"; do
  if [[ "$dead_decls_output" == *"$absent"* ]]; then
    echo "dead-decls analysis reported a used declaration: $absent\n$dead_decls_output" >&2
    exit 1
  fi
done
count_case
echo "[check/pass] no dead-decl false positives on clean fixture"
dead_decls_clean_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_dead_code_decls_clean.cat" 2>&1)" || {
  echo "clean dead-decls fixture unexpectedly failed check:\n$dead_decls_clean_output" >&2; exit 1; }
if [[ "$dead_decls_clean_output" == *"CAT0301"* ]]; then
  echo "clean fixture produced a CAT0301 false positive:\n$dead_decls_clean_output" >&2
  exit 1
fi
count_case
echo "[hir] static declarations are emitted, not dropped"
static_hir_output="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_char_literals.cat")"
if [[ "$static_hir_output" != *"hir.static accent: Char = 233"* ]]; then
  echo "HIR dropped the static declaration:\n$static_hir_output" >&2
  exit 1
fi
run_check_warning_code "implicit block-tail return" "$FIXTURE_DIR/revise_implicit_return.cat" "CAT0106" "only the final expression in a block returns implicitly"
run_check_fail "middle expression is not an implicit return" "$FIXTURE_DIR/revise_bad_implicit_return.cat" "must end with a value of type Int32 or use explicit return."
run_check_pass "Int32 ranges, membership, Float64 literals, and tuple projections" "$SCRIPT_DIR/../codegen/native/fixtures/revise_int32_range.cat"
run_check_pass "Range[Int32] scans with optional USize index" "$SCRIPT_DIR/../codegen/native/fixtures/revise_int32_range_scan.cat"
run_check_pass "Range[Char] construction, membership, scans, and Unicode scalar boundaries" "$SCRIPT_DIR/../codegen/native/fixtures/revise_char_range.cat"
run_check_pass "Range[UInt8] construction, membership, scans, USize indexes, and inclusive maximum" "$SCRIPT_DIR/../codegen/native/fixtures/revise_uint8_range.cat"
run_check_pass "Range[Int8] construction, inference, membership, scans, and signed boundaries" "$SCRIPT_DIR/../codegen/native/fixtures/revise_int8_range.cat"
run_check_pass "Range[Int16] construction, inference, membership, ordinary/indexed scans, and signed boundaries" "$SCRIPT_DIR/../codegen/native/fixtures/revise_int16_range.cat"
run_check_pass "Range[Int64], Range[UInt16/32/64], and Range[USize] construction, membership, and scans" "$SCRIPT_DIR/../codegen/native/fixtures/revise_wide_integer_ranges.cat"
run_check_pass "Range[Char] type annotations" "$FIXTURE_DIR/revise_bad_range_char_type.cat"
run_check_pass "ordinary local shadowing across nested branches, tuples, and scans" "$SCRIPT_DIR/../codegen/native/fixtures/revise_local_shadowing_binding_identity.cat"
run_check_pass "builtin member receiver shadowing preserves binding identity" "$SCRIPT_DIR/../codegen/native/fixtures/revise_builtin_member_receiver_shadowing.cat"
run_check_pass "try result shadowing preserves binding identity" "$SCRIPT_DIR/../codegen/native/fixtures/revise_try_result_shadowing.cat"
run_check_pass "choice payload shadowing preserves binding identity" "$SCRIPT_DIR/../codegen/native/fixtures/revise_pick_payload_shadowing.cat"
run_check_pass "Anchor choice payload shadowing preserves cleanup identity" "$SCRIPT_DIR/../codegen/native/fixtures/revise_pick_anchor_payload_shadowing.cat"
run_check_fail "same-scope duplicate local names remain rejected" "$FIXTURE_DIR/revise_bad_same_scope_duplicate_binding.cat" "Duplicate variable declaration: repeated"
run_check_fail "indexed scans reject Str" "$FIXTURE_DIR/revise_bad_indexed_scan_str.cat" "An indexed scan is supported only over supported Range values or a fixed Array[T, N]."
range_scan_hir_output="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_int32_range_scan.cat")"
if [[ "$range_scan_hir_output" != *"scan item: Int32 over (1 .. 4) : Range[Int32]"* ]] ||
   [[ "$range_scan_hir_output" != *"scan item: Int32, index: USize over (3 ..= 5) : Range[Int32]"* ]]; then
  echo "Range scan HIR did not preserve optional index binding or item/index types" >&2
  echo "$range_scan_hir_output" >&2
  exit 1
fi
run_check_pass "Int64 range endpoints are supported" "$FIXTURE_DIR/revise_bad_int32_range_int64.cat"
run_check_fail "floating-point range endpoints remain unsupported" "$FIXTURE_DIR/revise_bad_int32_range_float.cat" "Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char"
run_check_fail "Range endpoints reject mixed scalar types" "$FIXTURE_DIR/revise_bad_range_mixed_bounds.cat" "Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char with matching types"
run_check_fail "Range[Char] cannot be returned as Range[Int32]" "$FIXTURE_DIR/revise_bad_int32_range_char.cat" "expected Range[Int32], got Range[Char]"
run_check_fail "Range membership rejects mixed scalar types" "$FIXTURE_DIR/revise_bad_range_mixed_membership.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "Int16 and Int8 range bounds cannot be mixed" "$FIXTURE_DIR/revise_bad_int16_range_mixed_bounds.cat" "Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char with matching types"
run_check_fail "Int8 membership rejects Range[Int16]" "$FIXTURE_DIR/revise_bad_int8_in_int16_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "Int16 membership rejects Range[Int8]" "$FIXTURE_DIR/revise_bad_int16_in_int8_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "Str slicing takes Range[USize]" "$FIXTURE_DIR/revise_bad_str_char_range_index.cat" 'A byte-range view on `Str` takes `Range[USize]`'
run_check_fail "Str slicing takes Range[USize] for Int16" "$FIXTURE_DIR/revise_bad_str_int16_range_index.cat" 'A byte-range view on `Str` takes `Range[USize]`'
run_check_fail "Str slicing rejects Range[UInt8]" "$FIXTURE_DIR/revise_bad_str_uint8_range_index.cat" 'A byte-range view on `Str` takes `Range[USize]`'
run_check_fail "Int8 and UInt8 range bounds cannot be mixed" "$FIXTURE_DIR/revise_bad_int8_range_uint8_bounds.cat" "Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char with matching types"
run_check_fail "Int8 and Int32 range bounds cannot be mixed" "$FIXTURE_DIR/revise_bad_int8_range_int32_bounds.cat" "Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char with matching types"
run_check_fail "UInt8 membership requires Range[Int8] to reject a mixed pair" "$FIXTURE_DIR/revise_bad_uint8_in_int8_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "Int8 membership requires Range[UInt8] to reject a mixed pair" "$FIXTURE_DIR/revise_bad_int8_in_uint8_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "Int8 membership requires Range[Int32] to reject a mixed pair" "$FIXTURE_DIR/revise_bad_int8_in_int32_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "Int32 membership requires Range[Int8] to reject a mixed pair" "$FIXTURE_DIR/revise_bad_int32_in_int8_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_pass "Range[Int64] annotations are supported" "$FIXTURE_DIR/revise_bad_range_int64.cat"
run_check_pass "Range[UInt16] annotations are supported" "$FIXTURE_DIR/revise_bad_range_uint16.cat"
run_check_pass "Range[Int128] construction and annotations are supported" "$FIXTURE_DIR/revise_bad_range_int128.cat"
run_check_pass "Range[UInt128] construction and annotations are supported" "$FIXTURE_DIR/revise_bad_range_uint128.cat"
run_check_pass "Range[Int128]/Range[UInt128] boundaries, membership, and ordinary/indexed scans" "$SCRIPT_DIR/../codegen/native/fixtures/revise_int128_uint128_ranges.cat"
run_check_fail "wide range bounds reject mixed Int64 and UInt64 types" "$FIXTURE_DIR/revise_bad_wide_range_mixed_bounds.cat" "Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char with matching types"
run_check_fail "Range[Int128]/Range[UInt128] bounds reject mixed types" "$FIXTURE_DIR/revise_bad_range_int128_uint128_mixed_bounds.cat" "Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char with matching types"
run_check_fail "Int128 membership rejects Range[UInt128]" "$FIXTURE_DIR/revise_bad_int128_in_uint128_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "UInt128 membership rejects Range[Int128]" "$FIXTURE_DIR/revise_bad_uint128_in_int128_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "UInt64 membership rejects Range[USize] despite matching LLVM width" "$FIXTURE_DIR/revise_bad_uint64_in_usize_range.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "Str range negative endpoint is unrepresentable in USize" "$SCRIPT_DIR/../codegen/native/fixtures/revise_str_range_negative_defect.cat" "does not fit target type USize"
run_check_fail "Str slicing takes Range[USize] for Int64" "$FIXTURE_DIR/revise_bad_str_int64_range_index.cat" 'A byte-range view on `Str` takes `Range[USize]`'
run_check_fail "Str slicing takes Range[USize] for Int128" "$FIXTURE_DIR/revise_bad_str_int128_range_index.cat" 'A byte-range view on `Str` takes `Range[USize]`'
run_check_fail "membership requires a Range right operand" "$FIXTURE_DIR/revise_bad_range_membership_rhs.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "membership rejects a non-scalar left operand" "$FIXTURE_DIR/revise_bad_range_membership_left.cat" 'Operator `in` requires a matching Int8/Range[Int8], Int16/Range[Int16], Int32/Range[Int32], Int64/Range[Int64], Int128/Range[Int128], UInt8/Range[UInt8], UInt16/Range[UInt16], UInt32/Range[UInt32], UInt64/Range[UInt64], UInt128/Range[UInt128], USize/Range[USize], or Char/Range[Char] pair'
run_check_fail "Str slicing rejects Range[Int8]" "$FIXTURE_DIR/revise_bad_str_int8_range_index.cat" 'A byte-range view on `Str` takes `Range[USize]`'
run_check_fail "range operators are non-associative" "$FIXTURE_DIR/revise_bad_int32_range_chain.cat" 'Range operators `..` and `..=` are non-associative'
run_check_fail "range comparisons are not implicit membership" "$FIXTURE_DIR/revise_bad_range_comparison.cat" 'Range values support `in` membership only'
run_check_fail "trailing decimal dot remains a single-dot projection" "$FIXTURE_DIR/revise_bad_trailing_decimal_dot.cat" "error[CAT0103]: Type 'IntLiteral' does not expose fields."
run_check_pass "plain tuple literals, types, projections, and branch values" "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuples.cat"
run_check_pass "inline value composition in builtin/user calls, nested branches, pick, widths, and owned Strings" "$SCRIPT_DIR/../codegen/native/fixtures/revise_inline_value_composition.cat"
run_check_fail "inline if branches reject incompatible types" "$FIXTURE_DIR/revise_bad_inline_incompatible_branch.cat" "Incompatible branch types in if expression: Int32 and String."
run_check_fail "inline if values require an else branch" "$FIXTURE_DIR/revise_bad_inline_missing_else.cat" "'if' as a value requires an 'else' branch."
run_check_fail "concrete Unit parameters retain branch expected-type checking" "$FIXTURE_DIR/revise_bad_inline_unit_arg.cat" "Branch type mismatch in if expression: expected Unit, got integer literal."
python3 "$SCRIPT_DIR/run_inline_value_errors.py" "$CLAW_EXE"
run_check_pass "nested tuple projection assignment stores through the place" "$FIXTURE_DIR/revise_nested_tuple_assignment.cat"
run_check_fail "tuple projection index out of range" "$FIXTURE_DIR/revise_bad_tuple_projection.cat" "Tuple projection index 2 is out of range"
run_check_fail "tuple fields without a safe destructor remain rejected" "$FIXTURE_DIR/revise_bad_tuple_owned_field.cat" "Tuple fields must be concrete plain values, Anchor[T] with concrete plain T"
run_check_fail "tuple literal does not match expected arity" "$FIXTURE_DIR/revise_bad_tuple_arity.cat" "Tuple literal has 1 element, but the expected tuple type has 2."
run_check_pass "plain tuple destructuring with wildcard and singleton patterns" "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_destructuring.cat"
run_check_pass "nested plain tuple destructuring with wildcard and singleton patterns" "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_nested_destructuring.cat"
run_check_fail "nested tuple patterns require tuple-typed fields" "$FIXTURE_DIR/revise_bad_tuple_destructuring.cat" "Nested tuple destructuring pattern at element 0 requires a tuple value, got Int32."
run_check_fail "nested tuple destructuring pattern arity mismatch" "$FIXTURE_DIR/revise_bad_nested_tuple_destructuring_arity.cat" "Tuple destructuring pattern at element 0 expects 2 bindings, but the tuple has 1 field."
run_check_fail "nested tuple destructuring rejects owned tuple values" "$FIXTURE_DIR/revise_bad_nested_tuple_destructuring_owned.cat" "Nested tuple destructuring currently supports only plain, concrete, non-view tuple values"
run_check_fail "tuple destructuring pattern arity mismatch" "$FIXTURE_DIR/revise_bad_tuple_destructuring_arity.cat" "Tuple destructuring expects 2 bindings, but the tuple has 3 fields."
run_check_fail "tuple destructuring requires a tuple value" "$FIXTURE_DIR/revise_bad_tuple_destructuring_non_tuple.cat" "Tuple destructuring requires a tuple value"
run_check_fail "tuple destructuring consumes the source tuple" "$FIXTURE_DIR/revise_bad_tuple_destructuring_reuse.cat" "Use of moved value -> pair"
run_check_fail "tuple destructuring of a view tuple remains unsupported" "$FIXTURE_DIR/revise_bad_tuple_destructuring_view.cat" "cannot destructure a view tuple"
run_check_fail "tuple view fields remain unsupported" "$FIXTURE_DIR/revise_bad_tuple_view_field.cat" "Tuple fields must be concrete plain values, Anchor[T] with concrete plain T"
run_check_fail "generic tuple fields remain unsupported" "$FIXTURE_DIR/revise_bad_tuple_destructuring_generic.cat" "Tuple fields must be concrete plain values, Anchor[T] with concrete plain T"
run_check_fail "Span borrow-carrier tuple fields remain unsupported" "$FIXTURE_DIR/revise_bad_tuple_destructuring_span.cat" "Tuple destructuring currently supports plain fields and Anchor[T] fields with plain T; element 0 has type Span[Int32]."
run_check_fail "mutable tuple destructuring remains unsupported" "$FIXTURE_DIR/revise_bad_tuple_destructuring_mutable.cat" 'Tuple destructuring is currently supported only for `val` bindings.'
run_check_pass "owned Anchor tuple destructuring and recursive cleanup" "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_owned_destructuring.cat"
run_check_fail "tuple Anchor payload without a destructor remains unsupported" "$FIXTURE_DIR/revise_bad_tuple_anchor_owned_payload.cat" "Tuple fields must be concrete plain values, Anchor[T] with concrete plain T"
run_check_fail "owned tuple alias cannot reuse moved source" "$FIXTURE_DIR/revise_bad_tuple_owned_alias.cat" "Use of moved value -> pair"
run_check_fail "owned tuple field cannot be moved through projection" "$FIXTURE_DIR/revise_bad_tuple_owned_projection_move.cat" "Cannot move an owned tuple field through numeric projection"
run_check_fail "owned tuple field cannot be replaced directly" "$FIXTURE_DIR/revise_bad_tuple_owned_field_replace.cat" "Replacing an owned tuple field directly is unsupported"
run_check_fail "nested owned tuple projection cannot be partially destructured" "$FIXTURE_DIR/revise_bad_tuple_owned_nested_projection.cat" "Cannot destructure an owned tuple projection"
run_check_pass "recursive tuple patterns in pick statements and expressions" "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_pick.cat"
run_check_fail "tuple pattern requires tuple selector in statement pick" "$FIXTURE_DIR/revise_bad_tuple_pick_pattern.cat" "Tuple pick pattern at value requires a tuple value"
run_check_fail "tuple pattern requires tuple selector in pick expression" "$FIXTURE_DIR/revise_bad_tuple_pick_expression_pattern.cat" "Tuple pick pattern at value requires a tuple value"
run_check_fail "nested tuple pick pattern type mismatch" "$FIXTURE_DIR/revise_bad_tuple_pick_nested_type.cat" "Tuple pick pattern at value.0 requires a tuple value"
run_check_fail "nested tuple pick pattern arity mismatch" "$FIXTURE_DIR/revise_bad_tuple_pick_arity.cat" "Tuple pick pattern at value.0 expects 1 field, but the tuple has 2."
run_check_fail "tuple pick wildcard must be last" "$FIXTURE_DIR/revise_bad_tuple_pick_wildcard_nonfinal.cat" "The '_' catch-all branch must be the last branch in a pick."
run_check_fail "tuple pick branch after wildcard is unreachable" "$FIXTURE_DIR/revise_bad_tuple_pick_wildcard_nonfinal.cat" "Unreachable pick branch after the '_' catch-all branch."
run_check_fail "tuple pick consumes the source tuple" "$FIXTURE_DIR/revise_bad_tuple_pick_reuse.cat" "Use of moved value -> pair"
run_check_fail "branch after irrefutable tuple pick pattern is unreachable" "$FIXTURE_DIR/revise_bad_tuple_pick_after_irrefutable.cat" "Unreachable pick branch after an irrefutable tuple pattern."
run_check_fail "tuple pick rejects view tuple fields" "$FIXTURE_DIR/revise_bad_tuple_pick_view.cat" "Tuple pick patterns currently support only plain, concrete, non-view fields"
run_check_fail "tuple pick rejects owned tuple fields" "$FIXTURE_DIR/revise_bad_tuple_pick_owned.cat" "Tuple pick patterns currently support only plain, concrete, non-view fields"
run_check_fail "tuple pick rejects Span borrow-carrier fields" "$FIXTURE_DIR/revise_bad_tuple_pick_span.cat" "Tuple pick patterns currently support only plain, concrete, non-view fields"
run_check_fail "owned tuple pick patterns remain unsupported" "$FIXTURE_DIR/revise_bad_tuple_owned_pick.cat" "Tuple pick patterns currently support only plain, concrete, non-view fields"
run_check_fail "pick cannot leak a temporary owned tuple through wildcard" "$FIXTURE_DIR/revise_bad_tuple_owned_pick_temporary.cat" "Pick over a temporary owned tuple is unsupported"
run_check_pass "static Str literal view can be returned safely" "$FIXTURE_DIR/revise_static_str_return.cat"
run_check_fail "nested Anchor payload requires recursive destruction" "$FIXTURE_DIR/revise_bad_anchor_nested_payload.cat" 'Anchor.new(...) cannot store payload type `Anchor[Int32]` because it contains a nested Anchor'
run_check_fail "nested Anchor payload type is unsupported" "$FIXTURE_DIR/revise_bad_anchor_nested_type.cat" "is unsupported because an Anchor payload cannot contain another Anchor"
run_check_fail "generic Shape specialization cannot nest Anchor payloads" "$FIXTURE_DIR/revise_bad_anchor_nested_shape_specialization.cat" 'is unsupported because an Anchor payload cannot contain another Anchor'
run_check_fail "Anchor.new cannot wrap a Shape with an Anchor field" "$FIXTURE_DIR/revise_bad_anchor_nested_shape_payload.cat" 'is unsupported because an Anchor payload cannot contain another Anchor'
run_check_pass "valid AnchorBox[Int32] and Anchor[Int32] specializations" "$SCRIPT_DIR/../codegen/native/fixtures/revise_anchor_box_specialization.cat"
run_check_fail "Anchor cannot store a borrowed Str payload" "$FIXTURE_DIR/revise_bad_anchor_borrowed_str.cat" '= help: create owned text with `view.to_string()` before anchoring it.'
run_check_warning_code "overloaded Add returning discarded Anchor" "$SCRIPT_DIR/../codegen/native/fixtures/revise_discarded_binary_anchor_temporary.cat" "CAT0106" "only the final expression in a block returns implicitly"
run_check_fail "discarded ShapeInit temporary is rejected with a discard hint" "$FIXTURE_DIR/revise_bad_discarded_shape_init.cat" '= help: bind it to a name'
run_check_fail "owned temporary as if-statement branch tail is rejected, not leaked" "$FIXTURE_DIR/revise_bad_discarded_owned_if_tail.cat" "Cannot discard owned temporary of type \`String\`"
run_check_fail "owned temporary as loop body tail is rejected, not leaked" "$FIXTURE_DIR/revise_bad_discarded_owned_loop_tail.cat" "Cannot discard owned temporary of type \`Vec[Int32]\`"
run_check_fail "owned temporary as pick-statement branch tail is rejected, not leaked" "$FIXTURE_DIR/revise_bad_discarded_owned_pick_tail.cat" "Cannot discard owned temporary of type \`String\`"
run_check_fail "Anchor temporary as if-statement branch tail is rejected, not leaked" "$FIXTURE_DIR/revise_bad_discarded_anchor_if_tail.cat" "Cannot discard owned temporary of type \`Anchor[String]\`"
run_check_fail "negative literal does not wrap into UInt8" "$FIXTURE_DIR/revise_bad_negative_unsigned_literal.cat" "does not fit target type UInt8"
run_check_fail "negative literal does not wrap into USize argument" "$FIXTURE_DIR/revise_bad_negative_usize_literal.cat" "does not fit target type USize"
run_check_fail "member projection from owned temporary is rejected" "$FIXTURE_DIR/revise_bad_discarded_member_temporary.cat" "Cannot discard an expression projected from an owned temporary"
run_check_pass "String temporary scan while the expression is live" "$FIXTURE_DIR/revise_index_from_string_temporary.cat"
run_check_fail "discarding a borrowed view from a temporary owner is rejected" "$FIXTURE_DIR/revise_bad_discarded_borrowed_receiver.cat" "Cannot discard a borrowed view whose owner is a temporary"
run_check_fail "borrowed String view cannot escape a temporary owner" "$FIXTURE_DIR/revise_bad_temporary_string_view.cat" "This view refers to a temporary value that is about to be destroyed"
run_check_fail "borrowed temporary cannot cross an if-expression branch join" "$FIXTURE_DIR/revise_bad_temporary_string_view_if.cat" 'Borrowed view from a temporary owner cannot cross an `if` expression branch'
run_check_fail "member assignment cannot store a borrowed temporary view" "$FIXTURE_DIR/revise_bad_temporary_string_member_assignment.cat" "This view refers to a temporary value that is about to be destroyed"
run_check_fail "branch-local String view cannot escape through an if value" "$FIXTURE_DIR/revise_bad_str_branch_local_escape.cat" "owner is destroyed when the branch ends"
branch_escape_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_bad_str_branch_local_escape.cat" 2>&1 || true)"
if [[ "$branch_escape_output" != *"= help:"* || "$branch_escape_output" != *"revise_bad_str_branch_local_escape.cat:4:"* || "$branch_escape_output" != *"owner.as_str()"* ]]; then
  echo "branch-local Str escape diagnostic did not retain an actionable source span and hint" >&2
  echo "$branch_escape_output" >&2
  exit 1
fi
run_check_fail "else-local String view cannot escape through an if value" "$FIXTURE_DIR/revise_bad_str_branch_else_local_escape.cat" "owner is destroyed when the branch ends"
# Literal `if true`: only the then branch flows out, so the view
# definitely borrows `outer` and moving it is the error (the
# dead else branch no longer triggers the merge-owners error).
run_check_fail "branch-derived view cannot outlive an outer owner move" "$FIXTURE_DIR/revise_bad_str_branch_outer_owner_move.cat" "Cannot move \`outer\` while \`outer\` is still borrowed"
run_check_fail "branch-derived view cannot outlive an outer owner overwrite" "$FIXTURE_DIR/revise_bad_str_branch_outer_owner_overwrite.cat" "Cannot assign to \`outer\` while \`outer\` is still borrowed"
run_check_fail "different outer owners cannot hide a branch view before move" "$FIXTURE_DIR/revise_bad_str_branch_different_owner_move.cat" "Cannot move \`first\` while \`first\` is still borrowed"
run_check_fail "nested branch-local String view cannot escape" "$FIXTURE_DIR/revise_bad_str_nested_branch_local_escape.cat" "owner is destroyed when the branch ends"
run_check_fail "branch-local String alias slice cannot escape" "$FIXTURE_DIR/revise_bad_str_branch_alias_slice_escape.cat" "owner is destroyed when the branch ends"
run_check_fail "branch-local String view cannot escape through Maybe" "$FIXTURE_DIR/revise_bad_str_branch_maybe_escape.cat" "owner is destroyed when the branch ends"
run_check_fail "owner view remains invalid after branch owner move" "$FIXTURE_DIR/revise_bad_str_branch_owner_move.cat" 'Cannot move `first` while `first` is still borrowed'
run_check_fail "mixed borrowed/static Str return cannot permit owner move" "$FIXTURE_DIR/revise_bad_string_mixed_static_borrow_return.cat" "still borrowed"
run_check_fail "branch aliases retain their outer owner borrow" "$FIXTURE_DIR/revise_bad_str_branch_alias_owner_move.cat" 'Cannot move `owner` while `owner` is still borrowed'
run_check_fail "pick branch-local String view cannot escape" "$FIXTURE_DIR/revise_bad_str_pick_local_escape.cat" "owner is destroyed when the branch ends"
run_check_fail "three pick branches merging two owners keep both borrowed against a move" "$FIXTURE_DIR/revise_bad_str_pick_different_owners.cat" "Cannot move \`owner\` while \`owner\` is still borrowed"
run_check_fail "a terminating branch cannot erase the live owner borrow" "$FIXTURE_DIR/revise_bad_str_branch_terminal_owner_move.cat" 'Cannot move `owner` while `owner` is still borrowed'
echo "[hir/pass] recursive tuple pick patterns"
tuple_pick_hir_output="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_pick.cat")"
if [[ "$tuple_pick_hir_output" != *"((left, _), right)"* ]] ||
   [[ "$tuple_pick_hir_output" != *"((_, middle), right)"* ]] ||
   [[ "$tuple_pick_hir_output" != *"(only,)"* ]]; then
  echo "tuple-pick HIR did not preserve recursive, wildcard, and singleton patterns" >&2
  echo "$tuple_pick_hir_output" >&2
  exit 1
fi

echo "[hir/golden] tuple expression values and nested arity"
# Keep these text goldens platform-independent when the Windows CRT emits CRLF.
tuple_expr_hir_output="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuples.cat" | tr -d '\r')"
if ! diff -u "$FIXTURE_DIR/revise_tuples.hir.golden" <(printf '%s\n' "$tuple_expr_hir_output"); then
  echo "tuple-expression HIR output differs from the golden" >&2
  exit 1
fi
if [[ "$tuple_expr_hir_output" == *"<expr>"* ]] ||
   [[ "$tuple_expr_hir_output" != *"return (40, 2) : Tuple[Int64, Int64]"* ]] ||
   [[ "$tuple_expr_hir_output" != *"return ((1, 2), 40) : Tuple[Tuple[Int32, Int32], Int32]"* ]] ||
   [[ "$tuple_expr_hir_output" != *"val singleton: Tuple[Int32] = (42,) : Tuple[Int32]"* ]] ||
   [[ "$tuple_expr_hir_output" != *"expr (20, 22) : Tuple[Int64, Int64]"* ]] ||
   [[ "$tuple_expr_hir_output" != *"expr (10, 32) : Tuple[Int64, Int64]"* ]] ||
   [[ "$tuple_expr_hir_output" != *"val grouped: Int32 = (20 + 22) : Int32"* ]]; then
  echo "tuple-expression HIR did not show tuple values/arity or changed grouping output" >&2
  echo "$tuple_expr_hir_output" >&2
  exit 1
fi

echo "[hir/pass] tuple destructuring pattern names"
tuple_destructuring_hir_output="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_destructuring.cat")"
if [[ "$tuple_destructuring_hir_output" != *"val (left, right) = pair : Tuple[Int32, Int32]"* ]] ||
   [[ "$tuple_destructuring_hir_output" != *"val (_, kept) ="* ]]; then
  echo "tuple destructuring HIR did not preserve named and wildcard pattern bindings" >&2
  echo "$tuple_destructuring_hir_output" >&2
  exit 1
fi

echo "[hir/pass] nested tuple destructuring patterns"
nested_tuple_destructuring_hir_output="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_nested_destructuring.cat")"
if [[ "$nested_tuple_destructuring_hir_output" != *"val ((left, middle), right) = input"* ]] ||
   [[ "$nested_tuple_destructuring_hir_output" != *"val ((_, kept), _) ="* ]] ||
   [[ "$nested_tuple_destructuring_hir_output" != *"val ((only,), _) ="* ]]; then
  echo "nested tuple destructuring HIR did not preserve recursive, wildcard, and singleton patterns" >&2
  echo "$nested_tuple_destructuring_hir_output" >&2
  exit 1
fi

echo "[hir/golden] completeness: foreign, cast, try, closure, escapes"
hir_completeness_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_hir_completeness.cat" | tr -d '\r')"
if ! diff -u "$FIXTURE_DIR/revise_hir_completeness.hir.golden" <(printf '%s\n' "$hir_completeness_output"); then
  echo "HIR completeness output differs from the golden" >&2
  exit 1
fi
count_case
if [[ "$hir_completeness_output" == *"[...]"* ]] ||
   [[ "$hir_completeness_output" == *"<unknown>"* ]] ||
   [[ "$hir_completeness_output" != *"hir.foreign c fn abs(value: Int32) -> Int32"* ]] ||
   [[ "$hir_completeness_output" != *"val payload: Anchor[String] = try"* ]] ||
   [[ "$hir_completeness_output" != *"val second: Anchor[String] = try"* ]] ||
   [[ "$hir_completeness_output" != *"|x: Int32| captures(factor: Int32)"* ]] ||
   [[ "$hir_completeness_output" != *"move |y: Int32| captures(var total: Int32)"* ]] ||
   [[ "$hir_completeness_output" != *"(total as Int64) : Int64"* ]] ||
   [[ "$hir_completeness_output" != *'val text: ref Str = "quote \" tab\t newline\n end" : ref Str'* ]] ||
   [[ "$hir_completeness_output" != *'f"total={total : Int32} braces={{{{}}}}" : String'* ]] ||
   [[ "$hir_completeness_output" != *"Arena[Int32].new() : Arena[Int32]"* ]] ||
   [[ "$hir_completeness_output" != *"Pool[Int32, 4].new() : Pool[Int32, 4]"* ]] ||
   [[ "$hir_completeness_output" != *"assign deferred : Int32 <- total : Int32"* ]]; then
  echo "HIR completeness fixture dropped or placeholder-rendered a form" >&2
  echo "$hir_completeness_output" >&2
  exit 1
fi

echo "[hir/pass] workspace HIR covers every module, not only the entry"
hir_workspace_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_cross_module_methods")"
count_case
if [[ "$hir_workspace_output" != *"import src.point.{Point, Size}"* ]] ||
   [[ "$hir_workspace_output" != *"hir.shape share Point"* ]] ||
   [[ "$hir_workspace_output" != *"hir.fn share sum(self: ref Point) -> Int32"* ]]; then
  echo "workspace HIR did not cover the imported module declarations" >&2
  echo "$hir_workspace_output" >&2
  exit 1
fi

echo "[hir/pass] test_frontend/revise_surface.cat"
revise_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_surface.cat")"
if [[ "$revise_hir_output" != *"hir.module revise_surface"* ]] ||
   [[ "$revise_hir_output" != *"val greeting: ref Str"* ]] ||
   [[ "$revise_hir_output" != *"var total: Int64 = 42 : Int64"* ]] ||
   [[ "$revise_hir_output" != *"scan item: UInt8 over greeting : ref Str"* ]]; then
  echo "revised surface HIR did not reflect the expected val/var and Str surface" >&2
  exit 1
fi

run_validate_pass "test_frontend/revise_pkg" "$FIXTURE_DIR/revise_pkg"
run_check_pass "test_frontend/revise_pkg" "$FIXTURE_DIR/revise_pkg"
run_check_pass "test_frontend/revise_module_aliases" "$FIXTURE_DIR/revise_module_aliases"
run_check_pass "same shape/choice/static names in different modules" "$FIXTURE_DIR/revise_same_name_cross_module"
run_check_pass "shared shape methods export across modules" "$FIXTURE_DIR/revise_cross_module_methods"
run_check_pass "shared choice methods export across modules" "$FIXTURE_DIR/revise_cross_module_choice_methods"
run_check_fail "cross-module method Span keeps its owner borrowed" "$FIXTURE_DIR/revise_bad_cross_module_method_span_push" "Cannot create ref mut view of \`h.values\` while"
run_check_fail "cross-module method ref keeps its owner borrowed" "$FIXTURE_DIR/revise_bad_cross_module_method_ref_reassign" "Cannot assign to \`h\` while \`h\` is still borrowed"
run_check_fail "cross-module method argument-sourced Span keeps the argument owner borrowed" "$FIXTURE_DIR/revise_bad_cross_module_method_arg_source" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_pass "cross-module method borrow used before owner mutation stays legal" "$FIXTURE_DIR/revise_cross_module_method_borrow"
run_check_pass "cross-module borrow sources are proven from the defining body" "$FIXTURE_DIR/revise_cross_module_borrow_precision"
run_check_pass "Maybe/Result carrier returns and generic-bound forwarding" "$FIXTURE_DIR/revise_borrow_carrier_returns.cat"
run_check_pass "Some(view)/None carrier branch merge keeps the view owner" "$FIXTURE_DIR/revise_borrow_carrier_merge_none.cat"
run_check_fail "merged Some(view)/None carrier keeps its owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_none_push.cat" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_fail "pick-merged Some(view)/None carrier keeps its owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_pick_push.cat" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_fail "merged Ok(ref)/Fail carrier keeps its owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_result_assign.cat" "Cannot mutate \`h.value\` while \`h.value\` is still borrowed"
run_check_pass "carrier merge with a proven multi-owner may-set binds every candidate" "$FIXTURE_DIR/revise_borrow_carrier_merge_mayset.cat"
run_check_fail "pick-merged two-owner carrier keeps the second owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_two_owners.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "merged multi-owner carrier keeps the second candidate borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_mayset_mutate_second.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "by-value merge temporary guards candidates against a ref mut alias argument" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_mayset_byvalue_alias.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "pick scrutinee temporary guards both candidates inside the branch" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_mayset_scrutinee_mutate.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "re-wrapped pick payload keeps both scrutinee candidates borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_mayset_rewrap_mutate.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "copy of a merged carrier keeps the second candidate borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_mayset_copy_mutate.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "try on a merged Result keeps the second owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_mayset_try_mutate.cat" "Cannot mutate \`h2.value\` while \`h2.value\` is still borrowed"
run_check_pass "multi-source return merge binds exactly the named sources" "$FIXTURE_DIR/revise_borrow_return_merge_mayset.cat"
run_check_pass "share multi-source return merge carries the exact may-set" "$FIXTURE_DIR/revise_borrow_return_merge_workspace"
run_check_fail "multi-source return keeps the second source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_merge_mutate_second.cat" "CAT0202"
run_check_fail "receiver/argument method merge keeps the receiver borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_merge_method_receiver.cat" "CAT0202"
run_check_fail "receiver/argument method merge keeps the argument borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_merge_method_arg.cat" "CAT0202"
run_check_fail "forwarded return merge keeps the third source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_merge_forward_third.cat" "CAT0202"
run_check_fail "conditional rebind return keeps the first source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_merge_cond_rebind.cat" "CAT0202"
run_check_fail "Result return merge keeps the second source borrowed after try" "$FIXTURE_DIR/revise_bad_borrow_return_merge_result_second.cat" "CAT0202"
run_check_fail "by-value multi-source temporary guards against a ref mut alias" "$FIXTURE_DIR/revise_bad_borrow_return_merge_byvalue_alias.cat" "CAT0202"
run_check_fail "share multi-source return keeps the second source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_merge_workspace" "CAT0202"
run_check_pass "integration batch 26 audit legal pairs: independent merges, copy rebind, loop/scan rebind, generic shared alias" "$FIXTURE_DIR/revise_borrow_carrier_merge_audit_legal.cat"
run_check_pass "contract-bound return carrier narrows to the resolved implementation subset" "$FIXTURE_DIR/revise_borrow_return_contract_subset.cat"
run_check_pass "implicit fn provenance: move closure capturing a Span parameter returns exact" "$FIXTURE_DIR/revise_closure_provenance_return_param.cat"
run_check_pass "implicit fn provenance: return/store/union/holder/ref-mut-read exact, source changes after last use" "$FIXTURE_DIR/revise_closure_provenance_implicit.cat"
run_check_pass "implicit fn provenance: parameter maker call result borrows from the maker" "$FIXTURE_DIR/revise_closure_provenance_maker_wrap.cat"
run_check_fail "implicit fn provenance: source cannot change while maker-wrapped closure lives" "$FIXTURE_DIR/revise_bad_closure_provenance_maker_wrap_live.cat" "CAT0202"
run_check_fail "implicit fn provenance: source cannot change while returned closure lives" "$FIXTURE_DIR/revise_bad_closure_provenance_mutate_live.cat" "CAT0202"
run_check_fail "implicit fn provenance: source cannot move while returned closure lives" "$FIXTURE_DIR/revise_bad_closure_provenance_move_live.cat" "CAT0202"
run_check_fail "implicit fn provenance: source cannot drop while stored closure lives" "$FIXTURE_DIR/revise_bad_closure_provenance_drop_scope.cat" "CAT0202"
run_check_fail "implicit fn provenance: static store of parameter closure rejected" "$FIXTURE_DIR/revise_bad_closure_provenance_static_store.cat" "CAT0202"
run_check_fail "implicit fn provenance: local carrier source is not provably a parameter" "$FIXTURE_DIR/revise_bad_closure_provenance_local_source.cat" "CAT0202"
run_check_fail "implicit fn provenance: container-hidden provenance still guards source" "$FIXTURE_DIR/revise_bad_closure_provenance_hidden_container.cat" "CAT0202"
run_check_fail "implicit fn provenance: ambiguous local/parameter branch rejected" "$FIXTURE_DIR/revise_bad_closure_provenance_ambiguous_branch.cat" "CAT0202"
run_check_pass "plain-fn parameter provenance: different source, last use, read-only, branch/field disjoint, contract, generic, container/store, extract, owned write exact" "$FIXTURE_DIR/revise_closure_provparam_exact.cat"
run_check_fail "plain-fn parameter provenance: direct mutate-then-call rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_direct.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: Span owner push/realloc rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_span_push.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: store then mutate in callee rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_store_callee.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: helper forwarding rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_helper_forward.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: generic parameter rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_generic.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: Maybe payload rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_maybe.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: method receiver owner rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_method_receiver.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: owned owner mutated in callee rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_owned_mutate.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: owned owner drop with escaping closure rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_owned_drop_escape.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: loop mutate-then-call rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_loop.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: nested closure capture rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_nested_capture.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: closure-value callee rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_closure_callee.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: maker parameter result rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_maker_param.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: extracted field closure keeps source guard" "$FIXTURE_DIR/revise_bad_closure_provparam_extract.cat" "CAT0202"
run_check_fail "plain-fn parameter provenance: share direct pair rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_workspace" "CAT0202"
run_check_fail "plain-fn parameter provenance: share store-effect extraction rejected" "$FIXTURE_DIR/revise_bad_closure_provparam_store_workspace" "CAT0202"
run_check_fail "captured ref mut view passed to ref mut parameter cannot write through environment" "$FIXTURE_DIR/revise_bad_closure_ref_mut_write_arg.cat" "CAT0114"
run_check_fail "move-capture carrier closure cannot forward to a storing helper" "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_store_helper.cat" "CAT0202"
run_check_fail "local carrier closure cannot store through a parameter container" "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_store_local_param.cat" "CAT0202"
run_check_fail "owner cannot change while a move-capture carrier closure lives" "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_move_mutate_live.cat" "CAT0202"
run_check_fail "loop-stored carrier closure keeps its owner until its last call" "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_loop_call_after_mutate.cat" "CAT0202"
run_check_fail "assigning through a captured ref mut carrier cannot reach the owner" "$FIXTURE_DIR/revise_bad_borrow_closure_ref_mut_assign.cat" "CAT0114"
run_check_fail "pick-stored carrier closure guards its table against insert" "$FIXTURE_DIR/revise_bad_borrow_closure_pick_store_mutate.cat" "CAT0202"
run_check_fail "pick-stored carrier closure guards its pool against reset" "$FIXTURE_DIR/revise_bad_borrow_closure_pool_store_reset.cat" "CAT0202"
run_check_fail "view-shape move capture guards the viewed owner" "$FIXTURE_DIR/revise_bad_borrow_viewshape_capture_mutate.cat" "CAT0202"
run_check_fail "generic return proven source stays guarded" "$FIXTURE_DIR/revise_bad_borrow_generic_return_source_mutate.cat" "CAT0201"
run_check_fail "borrow-capture closure is not an owned tuple field" "$FIXTURE_DIR/revise_bad_tuple_borrow_closure.cat" "CAT0111"
run_check_fail "generic carrier capture cannot forward to a storing helper" "$FIXTURE_DIR/revise_bad_borrow_closure_generic_forward_store.cat" "CAT0202"
run_check_fail "view-shape capture cannot forward to a storing helper" "$FIXTURE_DIR/revise_bad_borrow_closure_viewshape_forward_store.cat" "CAT0202"
run_check_fail "field-disjoint carrier still guards the borrowed field" "$FIXTURE_DIR/revise_bad_borrow_field_disjoint_alias.cat" "CAT0202"
run_check_fail "pick without write-back leaves the holder possibly moved" "$FIXTURE_DIR/revise_bad_pick_reinit_missing.cat" "CAT0201"
run_check_fail "conditional pick write-back leaves the holder possibly moved" "$FIXTURE_DIR/revise_bad_pick_reinit_conditional.cat" "CAT0201"
run_check_fail "holder cannot be read inside the consuming pick case" "$FIXTURE_DIR/revise_bad_pick_reinit_read_inside.cat" "CAT0201"
run_check_fail "wildcard that may match an owned payload leaves the holder consumed" "$FIXTURE_DIR/revise_bad_pick_wildcard_owned_remaining.cat" "CAT0201"
run_check_pass "wildcard left with payload-less variants reinitializes the holder" "$SCRIPT_DIR/../codegen/native/fixtures/revise_pick_reinit_native.cat"
run_check_pass "share contract-bound return carrier narrows per instantiation across modules" "$FIXTURE_DIR/revise_borrow_return_contract_subset_workspace"
run_check_fail "contract subset keeps the argument source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_contract_mutate_other.cat" "CAT0202"
run_check_fail "contract subset keeps the third source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_contract_mutate_third.cat" "CAT0202"
run_check_fail "contract subset keeps the argument source unmoved" "$FIXTURE_DIR/revise_bad_borrow_return_contract_move_other.cat" "CAT0201"
run_check_fail "contract subset keeps the selfish receiver borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_contract_selfish_self.cat" "CAT0202"
run_check_fail "generic impl subset keeps the argument source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_contract_box_other.cat" "CAT0202"
run_check_fail "nested generic contract subset keeps the argument source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_contract_nested_other.cat" "CAT0202"
run_check_fail "recursive generic contract subset keeps swapped sources borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_contract_walk_source.cat" "CAT0202"
run_check_fail "by-value contract subset guards sources against a ref mut alias" "$FIXTURE_DIR/revise_bad_borrow_return_contract_byvalue_alias.cat" "CAT0202"
run_check_fail "bound operator subset keeps the operand source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_contract_operator_other.cat" "CAT0202"
run_check_fail "bound operator local carrier keeps both candidate operands borrowed in the definition" "$FIXTURE_DIR/revise_bad_borrow_return_contract_operator_local.cat" "CAT0202"
run_check_fail "local source forwarded through contract dispatch cannot escape" "$FIXTURE_DIR/revise_bad_borrow_return_contract_local_escape.cat" "CAT0114"
run_check_fail "temporary source through generic impl cannot escape" "$FIXTURE_DIR/revise_bad_borrow_return_contract_temporary_source.cat" "CAT0114"
run_check_fail "share contract subset keeps the argument source borrowed" "$FIXTURE_DIR/revise_bad_borrow_return_contract_workspace" "CAT0202"
run_check_fail "generic carrier argument guards candidates against a ref mut alias" "$FIXTURE_DIR/revise_bad_borrow_carrier_generic_arg_refmut.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "generic carrier argument guards candidates against a move alias" "$FIXTURE_DIR/revise_bad_borrow_carrier_generic_arg_move.cat" "Cannot move \`b\` while \`b\` is still borrowed"
run_check_fail "closure call carrier argument guards candidates against a ref mut alias" "$FIXTURE_DIR/revise_bad_borrow_carrier_closure_call_refmut.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "closure call ref mut first still conflicts with a later carrier merge" "$FIXTURE_DIR/revise_bad_borrow_carrier_closure_call_refmut_first.cat" "Cannot create ref view of \`b\` while \`b\` is still borrowed"
run_check_fail "forwarded merge nested as an argument keeps both candidates borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_forward_nested_arg.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "method-forwarded merge nested as an argument keeps both candidates borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_method_forward_nested_arg.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "share fn merged carrier keeps the second candidate borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_share_merge_second" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "an unproven carrier call merged with None keeps its argument candidate borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_unproven.cat" "Cannot create ref mut view of \`other\` while \`other\` is still borrowed"
run_check_fail "a None branch cannot rescue a branch-local carrier owner" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_branch_local.cat" "owner is destroyed when the branch ends"
run_check_pass "unproven carrier call with one candidate owner merges with a payload-less branch" "$FIXTURE_DIR/revise_borrow_carrier_merge_call_candidate.cat"
run_check_fail "merged single-candidate carrier call keeps its candidate owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_call_candidate_push.cat" "Cannot create ref mut view of \`other\` while \`other\` is still borrowed"
run_check_fail "unproven carrier call with two distinct candidates merged with None keeps the second borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_call_two_candidates.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "merged Ok(call)/Fail carrier keeps its candidate owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_call_result_mutate.cat" "Cannot mutate \`h.value\` while \`h.value\` is still borrowed"
run_check_fail "a None branch cannot rescue a branch-local candidate owner" "$FIXTURE_DIR/revise_bad_borrow_carrier_merge_call_branch_local.cat" "owner is destroyed when the branch ends"
run_check_pass "payload-less carrier rebind releases the old owner at the mutation point" "$FIXTURE_DIR/revise_borrow_carrier_rebind_payloadless.cat"
run_check_fail "Some(view) assigned on one branch keeps the owner borrowed after the join" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_join_push.cat" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_fail "None rebind in one branch does not release the owner in the other" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_else_push.cat" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_fail "carrier copy keeps the owner after the original rebinds to None" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_copy_live.cat" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_fail "scan assigning Some(view) keeps the owner borrowed after the scan" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_scan_some_push.cat" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_fail "conditional None rebind keeps the owner borrowed after the branch" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_conditional_none_push.cat" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_fail "rebind to another view keeps the new owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_some_other_push_new.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_pass "carrier rebind from an unproven call releases owners outside its candidate inputs" "$FIXTURE_DIR/revise_borrow_carrier_rebind_call_candidates.cat"
run_check_fail "unproven call that may borrow the mutated owner keeps it borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_call_candidate_owner.cat" "Cannot create ref mut view of \`local\` while \`local\` is still borrowed"
run_check_fail "conditional rebind from an unproven call keeps the old owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_call_conditional.cat" "Cannot create ref mut view of \`local\` while \`local\` is still borrowed"
run_check_fail "carrier copy keeps the owner after the original rebinds from an unproven call" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_call_copy_live.cat" "Cannot create ref mut view of \`local\` while \`local\` is still borrowed"
run_check_fail "carrier-typed candidate argument keeps its owner borrowed after rebind" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_call_carrier_arg_owner.cat" "Cannot create ref mut view of \`local\` while \`local\` is still borrowed"
run_check_pass "carrier rebind from builtin Default or zero-candidate call releases the previous owner" "$FIXTURE_DIR/revise_borrow_carrier_rebind_default_stamp.cat"
run_check_fail "conditional carrier-default rebind keeps the old owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_default_conditional.cat" "Cannot create ref mut view of \`local\` while \`local\` is still borrowed"
run_check_fail "carrier copy keeps the owner after the original rebinds to the carrier default" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_default_copy_live.cat" "Cannot create ref mut view of \`local\` while \`local\` is still borrowed"
run_check_fail "conditional zero-candidate rebind keeps the old owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_default_generic_conditional.cat" "Cannot create ref mut view of \`local\` while \`local\` is still borrowed"
run_check_fail "rebind back to Some(view) after the carrier default binds the owner again" "$FIXTURE_DIR/revise_bad_borrow_carrier_rebind_default_then_some.cat" "Cannot create ref mut view of \`local\` while \`local\` is still borrowed"
run_check_pass "operator, scoped-field, view-aggregate, and move-capture carrier results carry stamped provenance" "$FIXTURE_DIR/revise_borrow_carrier_stamp_provenance.cat"
run_check_fail "operator Str result keeps its source owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_stamp_operator_str.cat" "error[CAT0202]: Cannot mutate \`a.text\` while \`a.text\` is still borrowed"
run_check_fail "operator Span result keeps its source owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_stamp_operator_span.cat" "error[CAT0202]: Cannot create ref mut view of \`a.values\` while \`a.values\` is still borrowed"
run_check_fail "operator Result[ref] payload keeps its source field borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_stamp_operator_result_ref.cat" "error[CAT0202]: Cannot mutate \`a.n\` while \`a.n\` is still borrowed"
run_check_fail "merged operator carrier keeps its candidate owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_stamp_operator_merge.cat" "error[CAT0202]: Cannot mutate \`a.text\` while \`a.text\` is still borrowed"
run_check_fail "scan over an operator Span keeps the scanned owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_stamp_operator_scan.cat" "error[CAT0202]: Cannot create ref mut view of \`a.values\` while \`a.values\` is still borrowed"
run_check_fail "by-value operator carrier temporary guards its candidate against a ref mut alias" "$FIXTURE_DIR/revise_bad_borrow_carrier_stamp_operator_byvalue_alias.cat" "error[CAT0202]: Cannot create ref mut view of \`b.values\` while \`b.values\` is still borrowed"
run_check_pass "move-capture closure over a Span carrier stays legal without owner mutation" "$FIXTURE_DIR/revise_borrow_carrier_stamp_closure_move.cat"
run_check_fail "move-captured Span carrier closure keeps its owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_stamp_closure_move.cat" "error[CAT0202]: Cannot create ref mut view of \`a\` while \`a\` is still borrowed"
run_check_pass "closure environment provenance legal shapes (move/static/borrow/field/immediate/merge/identity/pop/foreign scalar)" "$FIXTURE_DIR/revise_borrow_closure_env_provenance.cat"
run_check_pass "static closure copy result survives copy slot rebind" "$FIXTURE_DIR/revise_borrow_closure_env_static_copy.cat"
run_check_pass "parameter Fn container/closure transfer to new binding, pop then push" "$FIXTURE_DIR/revise_borrow_closure_env_param_transfer.cat"
run_check_fail "transferred Fn holder slot rebind under live result" "$FIXTURE_DIR/revise_bad_borrow_closure_env_transfer_rebind.cat" "error[CAT0201]: Cannot assign to"
run_check_pass "borrow-capture closure result survives slot rebind, owner changes after" "$FIXTURE_DIR/revise_borrow_closure_env_borrow_rebind.cat"
run_check_pass "move-captured carrier closure rebind releases the captured owner" "$FIXTURE_DIR/revise_borrow_closure_env_carrier_capture_release.cat"
run_check_fail "move-env closure result keeps the closure slot borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_move_rebind.cat" "error[CAT0201]: Cannot assign to"
run_check_fail "if-merge move-env closure result keeps the slot borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_if_merge_rebind.cat" "error[CAT0201]: Cannot assign to"
run_check_fail "immediate move-env literal result cannot bind past its environment" "$FIXTURE_DIR/revise_bad_borrow_closure_env_immediate_binding.cat" "error[CAT0202]"
run_check_fail "generic-returned move-env closure result keeps the slot borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_identity_rebind.cat" "error[CAT0201]: Cannot assign to"
run_check_fail "parameter closure copy result keeps the copy slot borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_param_copy_rebind.cat" "error[CAT0201]: Cannot assign to"
run_check_fail "mixed carrier+owned capture result keeps the slot borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_mixed_capture_rebind.cat" "error[CAT0201]: Cannot assign to"
run_check_fail "choice payload closure copy result keeps the slot borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_choice_payload_rebind.cat" "error[CAT0201]: Cannot assign to"
run_check_fail "returned move carrier-capture closure escapes its owner, wording names the view" "$FIXTURE_DIR/revise_bad_borrow_closure_env_return_carrier_capture.cat" "error[CAT0202]: This closure escapes its owner: it holds a view of"
run_check_fail "stored move carrier-capture closure escapes its owner, wording names the view" "$FIXTURE_DIR/revise_bad_move_carrier_store_escape.cat" "error[CAT0202]: This closure escapes its owner: it holds a view of"
run_check_pass "if/pick-merge carrier-capture closure transfer releases both owners after rebind" "$FIXTURE_DIR/revise_borrow_closure_env_if_merge_carrier_transfer.cat"
run_check_fail "if-merge carrier-capture transfer keeps the first owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_if_merge_carrier_mutate_first.cat" "error[CAT0202]: Cannot create ref mut view of \`a\` while \`a\` is still borrowed"
run_check_fail "if-merge carrier-capture transfer keeps the second owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_if_merge_carrier_mutate_second.cat" "error[CAT0202]: Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "if-merge closure bindings keep the second captured owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_closure_env_if_merge_bindings_mutate_second.cat" "error[CAT0202]: Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_pass "owned aggregate reassigned from an if/pick expression" "$SCRIPT_DIR/../codegen/native/fixtures/revise_assign_if_expr_owned_native.cat"
run_check_fail "Maybe[Span] carrier keeps its owner borrowed" "$FIXTURE_DIR/revise_bad_borrow_carrier_owner_push.cat" "Cannot create ref mut view of \`h.values\` while"
run_check_fail "branch-retargeted carrier keeps both owners borrowed" "$FIXTURE_DIR/revise_bad_borrow_branch_assign.cat" "Cannot create ref mut view of \`b\` while \`b\` is still borrowed"
run_check_fail "Vec cannot store a borrow carrier element" "$FIXTURE_DIR/revise_bad_vec_borrow_carrier.cat" "borrowed element type 'Maybe[Span[Int32]]' cannot be stored"
run_check_fail "generic substitution cannot nest a borrow carrier" "$FIXTURE_DIR/revise_bad_generic_nested_carrier.cat" "stores a borrowed view inside another type"
run_check_fail "same-named local sibling does not prove an imported method" "$FIXTURE_DIR/revise_bad_cross_module_sibling_collision" "Cannot create ref mut view of \`v\` while \`v\` is still borrowed"
run_check_pass "shared contract and its implementations export across modules" "$FIXTURE_DIR/revise_cross_module_contracts"
run_check_pass "shared contract bound keeps its identity through an alias" "$FIXTURE_DIR/revise_cross_module_contract_bounds"
run_check_fail "non-shared contract stays in its defining module" "$FIXTURE_DIR/revise_bad_private_contract_import" "does not share item 'Greeter'"
run_check_fail "contract implementation for an imported shape and contract is orphan" "$FIXTURE_DIR/revise_bad_cross_module_contract_orphan" "Orphan implementation: neither type 'Point' nor contract 'Greeter' is defined in this module"
run_check_fail "shape literal stays in its defining module" "$FIXTURE_DIR/revise_bad_cross_module_shape_literal" "cannot be constructed with a literal outside its defining module"
run_check_fail "view shape literal stays in its defining module" "$FIXTURE_DIR/revise_bad_cross_module_view_literal" "cannot be constructed with a literal outside its defining module"
run_check_pass "contract implementation in the shape module exports" "$FIXTURE_DIR/revise_contract_locality_shape_module"
run_check_pass "contract implementation in the contract module exports" "$FIXTURE_DIR/revise_contract_locality_contract_module"
run_check_fail "contract implementation in a third module is orphan" "$FIXTURE_DIR/revise_bad_contract_third_module" "Orphan implementation: neither type 'Point' nor contract 'Greeter' is defined in this module"
run_check_fail "duplicate contract implementations across modules overlap" "$FIXTURE_DIR/revise_bad_contract_duplicate_cross_module" "Overlapping implementations of contract 'Greeter' for type 'Point'"
run_check_pass "same-named contracts from different modules stay distinct" "$FIXTURE_DIR/revise_same_name_contracts"
run_check_pass "shared contract implementation for a builtin type exports" "$FIXTURE_DIR/revise_cross_module_contract_builtin_target"
run_check_pass "manual Show implementation exports with its shared shape" "$FIXTURE_DIR/revise_cross_module_manual_show"
run_check_pass "shared generic contract exports with its implementation" "$FIXTURE_DIR/revise_cross_module_generic_contract"
run_check_fail "non-shared method stays in its defining module" "$FIXTURE_DIR/revise_bad_cross_module_private_method" "error[CAT0110]: Type 'Point' does not provide method 'secret'"
run_check_fail "non-shared choice method stays in its defining module" "$FIXTURE_DIR/revise_bad_cross_module_private_choice_method" "error[CAT0110]: Type 'Signal' does not provide method 'secret_code'"
run_check_pass "shared fields read and write across modules" "$FIXTURE_DIR/revise_cross_module_fields"
run_check_fail "non-shared field read stays in its defining module" "$FIXTURE_DIR/revise_bad_cross_module_private_field_read" "error[CAT0110]: Field 'secret' of Vault (from src.vault) is private to its defining module"
run_check_fail "non-shared field write stays in its defining module" "$FIXTURE_DIR/revise_bad_cross_module_private_field_write" "error[CAT0110]: Field 'secret' of Vault (from src.vault) is private to its defining module"
run_check_fail "receiver method through the type name is rejected" "$FIXTURE_DIR/revise_bad_typepath_receiver_method.cat" "needs a receiver value, so \`Point.get(...)\` cannot call it through the type name"
run_check_fail "by-value, ref mut, and choice receiver methods through the type name are rejected" "$FIXTURE_DIR/revise_bad_typepath_receiver_method_kinds.cat" "needs a receiver value, so \`Signal.code(...)\` cannot call it through the type name"
run_check_fail "contract receiver method through type and contract names is rejected" "$FIXTURE_DIR/revise_bad_typepath_contract_method.cat" "needs a receiver value, so \`Measurable.measure(...)\` cannot call it through the contract name"
run_check_fail "shared receiver method through the type name is rejected across modules" "$FIXTURE_DIR/revise_bad_typepath_share_method" "needs a receiver value, so \`Vault.reveal(...)\` cannot call it through the type name"
run_check_fail "bare choice name as a value is rejected in every position" "$FIXTURE_DIR/revise_bare_name_choice.cat" "error[CAT0116]: \`Signal\` is a choice type, not a value"
run_check_fail "bare contract name as a value is rejected" "$FIXTURE_DIR/revise_bare_name_contract.cat" "error[CAT0116]: \`Measurable\` is a contract, not a value"
run_check_fail "bare module and imported type aliases as values are rejected" "$FIXTURE_DIR/revise_bare_name_module" "error[CAT0116]: \`logic\` is a module, not a value"
run_check_fail "bare builtin type and contract names as values are rejected by name" "$FIXTURE_DIR/revise_bare_name_builtin.cat" "error[CAT0116]: \`Int32\` is a builtin type, not a value"
run_check_fail "spelled type instantiation as a value is rejected" "$FIXTURE_DIR/revise_bare_name_instantiated.cat" "error[CAT0116]: \`Packet[Int32]\` is a choice type, not a value"
run_check_fail "qualified choice case construction is rejected" "$FIXTURE_DIR/revise_bare_name_qualified_variant.cat" "error[CAT0116]: \`Signal.on\` is not how a case is constructed"
run_check_fail "named function as a value is rejected" "$FIXTURE_DIR/revise_bare_name_fn_value.cat" "error[CAT0116]: \`double_it\` is a function, not a value"
run_check_fail "method name through its type as a value is rejected" "$FIXTURE_DIR/revise_bare_name_member.cat" "error[CAT0116]: \`Point.new\` is a function, not a value"
run_check_fail "unknown member of a choice or contract name is rejected" "$FIXTURE_DIR/revise_bare_name_unknown_member.cat" "error[CAT0103]: \`Signal\` does not declare a member \`bogus\`"
run_check_fail "calling a choice or contract name is rejected" "$FIXTURE_DIR/revise_bare_name_call.cat" "error[CAT0116]: \`Signal\` is a choice type, not a callable"
run_check_pass "legal spellings around a type name stay legal" "$FIXTURE_DIR/revise_bare_name_guards.cat"
run_check_pass "module alias calls and imported alias case stay legal" "$FIXTURE_DIR/revise_bare_name_module_guards"
run_check_fail "inherent methods on an imported shape are orphan" "$FIXTURE_DIR/revise_bad_cross_module_orphan_inherent" "Orphan implementation: inherent methods for 'Vault' can only be declared in its defining module"
run_check_fail "share fn in a contract implementation is rejected by name" "$FIXTURE_DIR/revise_bad_share_method_contract_impl" "share fn\` cannot be used inside a contract implementation"
run_check_fail "share fn on an unshared shape is rejected by name" "$FIXTURE_DIR/revise_bad_share_method_unshared_shape" "is not a \`share shape\` or \`share choice\` declared in this module"
run_check_fail "field access does not borrow a same-named shape from another module" "$FIXTURE_DIR/revise_bad_same_name_field_cross_module" "error[CAT0110]: Type Point (from src.left) does not expose its fields here"
run_check_fail "pick does not borrow a same-named choice from another module" "$FIXTURE_DIR/revise_bad_same_name_pick_cross_module" "Tag (from src.left), whose variants are not visible here"
run_check_fail "same-spelled shape from another module is a different type" "$FIXTURE_DIR/revise_bad_same_name_assign_cross_module" "expected Point (from support.right), got Point (from src.left)"
run_check_fail "method does not cross to a same-named shape from another module" "$FIXTURE_DIR/revise_bad_same_name_method_cross_module" "error[CAT0110]: Type 'Point' does not provide method 'get'"
run_check_fail "static stays private to its module" "$FIXTURE_DIR/revise_bad_module_static_access" "error[CAT0110]: Module 'left' does not expose a value member 'secret'"
run_check_fail "test_frontend/revise_bad_duplicate_module_aliases" "$FIXTURE_DIR/revise_bad_duplicate_module_aliases" "Duplicate imported name: math"
run_check_pass "test_frontend/revise_super_import" "$FIXTURE_DIR/revise_super_import"
run_check_fail "test_frontend/revise_bad_super_directory" "$FIXTURE_DIR/revise_bad_super_directory" "Unable to resolve sibling module 'ghost' via super import."
run_check_fail "test_frontend/revise_bad_case_module_path" "$FIXTURE_DIR/revise_bad_case_module_path" "Module name segment 'UpperMath' must start with a lowercase letter."
run_check_fail "test_frontend/revise_bad_case_module_alias" "$FIXTURE_DIR/revise_bad_case_module_alias" "Module name 'MathOps' must start with a lowercase letter."
run_check_fail "test_frontend/revise_bad_pub.cat" "$FIXTURE_DIR/revise_bad_pub.cat" "Unexpected token at top level."
run_check_fail "test_frontend/revise_bad_module_cycle" "$FIXTURE_DIR/revise_bad_module_cycle" "Cyclic module dependency detected."
run_check_fail "test_frontend/revise_bad_private_type_export" "$FIXTURE_DIR/revise_bad_private_type_export" "Unknown type: PrivatePayload"
run_check_fail "test_frontend/revise_bad_private_item_import" "$FIXTURE_DIR/revise_bad_private_item_import" "does not share item 'hidden'"
run_check_fail "private import item tutor names the missing share" "$FIXTURE_DIR/revise_bad_private_item_import" "is declared in 'src.api' without \`share\`, so it stays private to that module"
run_check_fail "missing import item tutor does not suggest share" "$FIXTURE_DIR/revise_bad_import_missing_item" "declares no item named 'nosuch'"
run_check_fail "import item case tutor suggests the exact spelling" "$FIXTURE_DIR/revise_bad_import_case_item" "names are case-sensitive; did you mean 'Point'?"
run_check_fail "static import tutor names the shared-function path" "$FIXTURE_DIR/revise_bad_import_static_item" "a \`static\` cannot be shared or imported"
run_check_fail "re-export import tutor names the defining module path" "$FIXTURE_DIR/revise_bad_import_reexport" "importing does not re-share an item"
run_check_fail "missing module tutor names the expected file" "$FIXTURE_DIR/revise_bad_import_missing_module" "create the file \`src/nosuch.cat\` under the workspace root"
run_check_fail "lowercase type alias tutor keeps alias case" "$FIXTURE_DIR/revise_bad_import_lowercase_type_alias" "an import alias keeps the case of what it names"
run_check_fail "duplicate import item tutor names the alias fix" "$FIXTURE_DIR/revise_bad_duplicate_import_item" "Duplicate imported name: Point"
run_check_fail "namespace private call tutor names the share boundary" "$FIXTURE_DIR/revise_bad_namespace_private_call" "only a \`share fn\` can be called through a module name"
run_check_fail "qualified type tutor names import by name" "$FIXTURE_DIR/revise_bad_qualified_type.cat" "Qualified type names are not part of Cat: \`api.Point\`"
run_check_fail "qualified bound contract tutor names import by name" "$FIXTURE_DIR/revise_bad_qualified_type_bound.cat" "Qualified type names are not part of Cat: \`api.Greeter\`"
run_check_fail "qualified constructor call tutor names import by name" "$FIXTURE_DIR/revise_bad_qualified_constructor_call" "Qualified type paths are not part of Cat: \`api.Point.new(...)\`"
run_check_fail "qualified shape literal tutor names import by name" "$FIXTURE_DIR/revise_bad_qualified_shape_literal" "Qualified shape literals are not part of Cat"
run_check_fail "generic literal without expected type tutor annotates the binding" "$FIXTURE_DIR/revise_bad_generic_literal_no_expected.cat" "annotate the binding with the concrete type, for example \`val value: Box[Int32] = Box { ... }\`"
run_check_fail "spelled generic literal tutor moves type arguments to the binding" "$FIXTURE_DIR/revise_bad_generic_literal_spelled.cat" "type arguments do not go on the literal"
run_check_pass "generic constructor literal builds from the Box[T] return type" "$FIXTURE_DIR/revise_generic_constructor_literal.cat"
run_check_pass "generic literal in closure checks from the fn() -> Box[T] expected type" "$FIXTURE_DIR/revise_generic_literal_closure.cat"
run_check_fail "generic literal field mismatch is checked at the definition" "$FIXTURE_DIR/revise_bad_generic_literal_field_mismatch.cat" "Shape literal field type mismatch for 'value': expected T, got String"
# The headline of each generic-literal rejection names the
# same cause as its help; it must not suggest spelling the
# type arguments on the literal (`Box[SomeType]`).
run_check_fail "generic literal headline matches its help (no expected type)" "$FIXTURE_DIR/revise_bad_generic_literal_no_expected.cat" "Generic shape literal 'Box' cannot be built without a type for its type arguments."
run_check_fail "generic literal headline matches its help (spelled type arguments)" "$FIXTURE_DIR/revise_bad_generic_literal_spelled.cat" "Generic shape literal 'Box[Int32]' cannot be built with type arguments on the literal."
run_check_fail "generic @constructor tutor names the concrete constructor" "$FIXTURE_DIR/revise_bad_generic_constructor_annotation.cat" "write a concrete constructor by hand, for example \`implements Crate[Int32] { share fn new(...) -> Crate[Int32] { ... } }\`"
run_check_fail "missing generic constructor tutor is not circular" "$FIXTURE_DIR/revise_bad_generic_new_missing.cat" "\`Box\` does not declare a constructor \`new\`"
run_check_fail "unknown shape constructor tutor names spelling and import" "$FIXTURE_DIR/revise_bad_unknown_shape_constructor.cat" "Unknown shape constructor: Pont"
run_check_fail "type parameter annotation tutor names inference" "$FIXTURE_DIR/revise_bad_type_param_annotation.cat" "it cannot be named in a local annotation yet; omit the annotation"
run_check_fail "share static tutor names the shared-function path" "$FIXTURE_DIR/revise_bad_share_static.cat" "a \`static\` stays private to its module"
run_validate_fail "test_frontend/revise_bad_main_return" "$FIXTURE_DIR/revise_bad_main_return" '`main` must take no parameters and return Unit or Int32.'
run_check_fail "test_frontend/revise_bad_double_main.cat" "$FIXTURE_DIR/revise_bad_double_main.cat" 'main.cat must contain exactly one `fn main` declaration.'
run_validate_fail "test_frontend/revise_bad_non_entry_main" "$FIXTURE_DIR/revise_bad_non_entry_main" '`fn main` is only allowed in root main.cat.'
# Validate is check plus a required entry point, MIR gate included:
# the Maybe[Str] temporary-borrow escape only the MIR gate sees is
# CAT0202 in validate exactly as in check/build (it used to exit 0),
# and its named-owner pair validates. Fixtures live with the MIR
# suite that pins the same gate for check/lir/mir-check.
run_validate_fail "validate MIR gate Maybe[Str] temporary escape" "$SCRIPT_DIR/../ir/fixtures/mir-temporary-borrow-maybe-escape.cat" 'error[CAT0202]'
run_validate_pass "validate MIR gate named-owner Maybe pair" "$SCRIPT_DIR/../ir/fixtures/mir-temporary-borrow-maybe-named.cat"
run_check_fail "test_frontend/revise_bad_call_main.cat" "$FIXTURE_DIR/revise_bad_call_main.cat" '`main` is the program entry point and cannot be called like a normal function.'

run_check_pass "test_frontend/revise_builtin_methods.cat" "$FIXTURE_DIR/revise_builtin_methods.cat"
run_check_pass "test_frontend/revise_builtin_method_views.cat" "$FIXTURE_DIR/revise_builtin_method_views.cat"
run_check_fail "test_frontend/revise_bad_builtin_method_receiver.cat" "$FIXTURE_DIR/revise_bad_builtin_method_receiver.cat" "\`clear\` needs a mutable Vec"
run_check_fail "Vec.truncate argument is a USize count" "$FIXTURE_DIR/revise_bad_vec_truncate_unsupported.cat" "expected USize, got Bool"
run_check_fail "Queue.truncate needs a mutable Queue" "$FIXTURE_DIR/revise_bad_queue_truncate_unsupported.cat" "\`truncate\` needs a mutable Queue"
run_check_pass "test_frontend/revise_str_search_methods.cat" "$FIXTURE_DIR/revise_str_search_methods.cat"
run_check_pass "test_frontend/revise_choice_resolution.cat" "$FIXTURE_DIR/revise_choice_resolution.cat"
echo "[hir/golden] test_frontend/revise_choice_resolution.cat"
choice_resolution_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_choice_resolution.cat" | tr -d '\r')"
if ! diff -u "$FIXTURE_DIR/revise_choice_resolution.hir.golden" <(printf '%s\n' "$choice_resolution_hir_output"); then
  echo "Choice-resolution HIR output differs from the golden" >&2
  exit 1
fi
run_check_pass "test_native/revise_if_pick_values.cat" "$SCRIPT_DIR/../codegen/native/fixtures/revise_if_pick_values.cat"
echo "[hir/pass] test_native/revise_if_pick_values.cat"
if ! value_hir_output="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_if_pick_values.cat")" ||
   [[ "$value_hir_output" != *"return if flag : Bool {"* ]] ||
   [[ "$value_hir_output" != *"pick route : Route {"* ]] ||
   [[ "$value_hir_output" != *"val selected: Int32 = if flag : Bool {"* ]]; then
  echo "if/pick value HIR did not show the expected branch expressions and inferred types" >&2
  exit 1
fi
run_check_fail "if value without else" "$FIXTURE_DIR/revise_bad_if_value_missing_else.cat" "'if' as a value requires an 'else' branch."
run_check_fail "incompatible if branch types" "$FIXTURE_DIR/revise_bad_if_value_incompatible.cat" "Incompatible branch types in if expression"
run_check_fail "incompatible pick branch types" "$FIXTURE_DIR/revise_bad_pick_value_incompatible.cat" "Branch type mismatch in pick expression: expected Int32, got Str."
run_check_fail "non-exhaustive pick value" "$FIXTURE_DIR/revise_bad_pick_value_non_exhaustive.cat" "Non-exhaustive pick for choice type 'Route'."
run_check_fail "wildcard must be last in pick value" "$FIXTURE_DIR/revise_bad_pick_value_wildcard_nonfinal.cat" "The '_' catch-all branch must be the last branch in a pick."
run_check_fail "branch after wildcard is unreachable" "$FIXTURE_DIR/revise_bad_pick_value_wildcard_nonfinal.cat" "Unreachable pick branch after the '_' catch-all branch."
run_check_fail "pick value binding name casing" "$FIXTURE_DIR/revise_bad_pick_value_binding_case.cat" "Variable name 'Value' must start with a lowercase letter."
run_hir_fail "if value without else" "$FIXTURE_DIR/revise_bad_if_value_missing_else.cat" "'if' as a value requires an 'else' branch."
run_check_fail "test_frontend/revise_bad_result_choice_resolution.cat" "$FIXTURE_DIR/revise_bad_result_choice_resolution.cat" '`try` requires Result to define Ok(T) and Fail(E) single-payload variants.'
run_check_fail "test_frontend/revise_bad_choice_variant_case.cat" "$FIXTURE_DIR/revise_bad_choice_variant_case.cat" "must start with a lowercase letter"
run_check_fail "test_frontend/revise_bad_choice_case_mismatch.cat" "$FIXTURE_DIR/revise_bad_choice_case_mismatch.cat" "Unknown choice variant 'Circle' for type 'Shape'."
run_check_pass "test_frontend/revise_name_case.cat" "$FIXTURE_DIR/revise_name_case.cat"
run_check_pass "builtin scalar type names accept ASCII case variants" "$FIXTURE_DIR/revise_builtin_type_name_case.cat"
run_check_fail "user-defined Point type remains case-sensitive" "$FIXTURE_DIR/revise_bad_builtin_user_type_case.cat" "Unknown type: point"
run_check_pass "lowercase array constructor is the builtin Array type" "$FIXTURE_DIR/revise_bad_builtin_array_constructor_case.cat"
run_check_pass "lowercase range constructor is the builtin Range type" "$FIXTURE_DIR/revise_bad_builtin_range_constructor_case.cat"
run_check_pass "lowercase vec constructor is the builtin Vec type" "$FIXTURE_DIR/revise_bad_builtin_vec_constructor_case.cat"
run_check_pass "all builtin type and contract names accept any casing" "$FIXTURE_DIR/revise_builtin_type_case_all.cat"
run_check_pass "builtin case native fixture checks" "$SCRIPT_DIR/../codegen/native/fixtures/revise_builtin_case_native.cat"
run_check_fail "user type spelled like a builtin name is rejected" "$FIXTURE_DIR/revise_bad_builtin_name_user_type.cat" "is a built-in type name"
echo "[hir/check] canonical scalar builtin names and aliases"
builtin_type_names_hir_output="$($CLAW_EXE hir "$FIXTURE_DIR/revise_builtin_type_name_case.cat")"
if [[ "$builtin_type_names_hir_output" != *"bool_value: Bool"* ||
      "$builtin_type_names_hir_output" != *"i32: Int32"* ||
      "$builtin_type_names_hir_output" != *"u128: UInt128"* ||
      "$builtin_type_names_hir_output" != *"f128: Float128"* ||
      "$builtin_type_names_hir_output" != *"builtin_aliases(integer: Int64, unsigned: UInt64, real: Float64)"* ]]; then
  echo "builtin scalar annotations or Int/UInt/Float aliases were not rendered with canonical internal spellings" >&2
  echo "$builtin_type_names_hir_output" >&2
  exit 1
fi
run_check_fail "test_frontend/revise_bad_case_type.cat" "$FIXTURE_DIR/revise_bad_case_type.cat" "Type name 'point' must start with an uppercase letter."
run_check_fail "test_frontend/revise_bad_case_function.cat" "$FIXTURE_DIR/revise_bad_case_function.cat" "Function name 'UpperFunction' must start with a lowercase letter."
run_check_fail "test_frontend/revise_bad_case_parameter.cat" "$FIXTURE_DIR/revise_bad_case_parameter.cat" "Parameter name 'UpperParameter' must start with a lowercase letter."
run_check_fail "test_frontend/revise_bad_case_variable.cat" "$FIXTURE_DIR/revise_bad_case_variable.cat" "Variable name 'UpperVariable' must start with a lowercase letter."
run_check_fail "test_frontend/revise_bad_case_field.cat" "$FIXTURE_DIR/revise_bad_case_field.cat" "Field name 'UpperField' must start with a lowercase letter."
run_check_fail "test_frontend/revise_bad_case_custom_variant.cat" "$FIXTURE_DIR/revise_bad_case_custom_variant.cat" "Choice variant 'Ok' must start with a lowercase letter"
run_check_pass "test_frontend/revise_numeric_literals.cat" "$FIXTURE_DIR/revise_numeric_literals.cat"
echo "[hir/golden] test_frontend/revise_numeric_literals.cat"
numeric_literals_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_numeric_literals.cat" | tr -d '\r')"
if ! diff -u "$FIXTURE_DIR/revise_numeric_literals.hir.golden" <(printf '%s\n' "$numeric_literals_hir_output"); then
  echo "numeric-literal HIR output differs from the baseline golden" >&2
  exit 1
fi
run_check_fail "test_frontend/revise_bad_numeric_literal.cat" "$FIXTURE_DIR/revise_bad_numeric_literal.cat" "Integer literal '340282366920938463463374607431768211456' does not fit target type UInt128."
run_check_fail "test_frontend/revise_bad_str_search_argument.cat" "$FIXTURE_DIR/revise_bad_str_search_argument.cat" 'Call argument type mismatch: expected Str, got integer literal'
run_check_fail "test_frontend/revise_bad_str_search_receiver.cat" "$FIXTURE_DIR/revise_bad_str_search_receiver.cat" "error[CAT0103]: Type 'Int32' does not provide method 'starts_with'."

run_check_pass "test_frontend/revise_error_handling.cat" "$FIXTURE_DIR/revise_error_handling.cat"
echo "[hir/pass] test_frontend/revise_error_handling.cat"
revise_try_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_error_handling.cat")"
if [[ "$revise_try_hir_output" != *"val value: Int32 = try step("* ]] ||
   [[ "$revise_try_hir_output" != *"else err"* ]] ||
   [[ "$revise_try_hir_output" != *"return Ok("* ]]; then
  echo "revised error-handling HIR did not reflect the expected try/Result surface" >&2
  exit 1
fi

run_check_pass "test_native/revise_try_contract.cat" "$SCRIPT_DIR/../codegen/native/fixtures/revise_try_contract.cat"
echo "[hir/pass] test_native/revise_try_contract.cat"
try_contract_hir_output="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_try_contract.cat")"
if [[ "$try_contract_hir_output" != *"val inner_result: Result[Int32, String] = try nested() : Result[Result[Int32, String], String]"* ]] ||
   [[ "$try_contract_hir_output" != *"return inner_result : Result[Int32, String]"* ]]; then
  echo "try HIR did not preserve exactly one Result layer" >&2
  exit 1
fi

run_check_pass "try error type through imported item alias" "$FIXTURE_DIR/revise_try_error_alias"
echo "[hir/pass] try error type through imported item alias"
try_alias_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_try_error_alias")"
if [[ "$try_alias_hir_output" != *"val value: Int32 = try produce()"* ]]; then
  echo "try HIR rejected or lost the canonical identity of an imported generic error type" >&2
  exit 1
fi

run_check_fail "test_frontend/revise_bad_try_return.cat" "$FIXTURE_DIR/revise_bad_try_return.cat" '`try` shorthand requires the current function to return Result[T, E].'
run_check_fail "test_frontend/revise_bad_try_var.cat" "$FIXTURE_DIR/revise_bad_try_var.cat" '`try` is only allowed in a `val` initializer.'
run_check_fail "try in return expression" "$FIXTURE_DIR/revise_bad_try_return_expr.cat" 'Expected expression.'
run_check_fail "shorthand try with a different error type" "$FIXTURE_DIR/revise_bad_try_error_type.cat" '`try` shorthand error type mismatch: expected Int32, got String'
run_check_fail "nonterminal try else block" "$FIXTURE_DIR/revise_bad_try_else_nonterminal.cat" '`try ... else` failure block must terminate the current control path.'
run_check_fail "owned Result reuse after try" "$FIXTURE_DIR/revise_bad_try_owned_reuse.cat" 'Use of moved value -> result'
run_check_fail "try error alias with mismatched generic argument" "$FIXTURE_DIR/revise_bad_try_alias_generic_mismatch" '`try` shorthand error type mismatch'
run_check_fail "same nominal spelling in different modules" "$FIXTURE_DIR/revise_bad_try_alias_cross_module" '`try` shorthand error type mismatch'
run_hir_fail "var try initializer" "$FIXTURE_DIR/revise_bad_try_var.cat" '`try` is only allowed in a `val` initializer.'
run_hir_fail "try in return expression" "$FIXTURE_DIR/revise_bad_try_return_expr.cat" 'Expected expression.'
run_hir_fail "shorthand try with a different error type" "$FIXTURE_DIR/revise_bad_try_error_type.cat" '`try` shorthand error type mismatch: expected Int32, got String'
run_hir_fail "nonterminal try else block" "$FIXTURE_DIR/revise_bad_try_else_nonterminal.cat" '`try ... else` failure block must terminate the current control path.'
run_hir_fail "try error alias with mismatched generic argument" "$FIXTURE_DIR/revise_bad_try_alias_generic_mismatch" '`try` shorthand error type mismatch'
run_hir_fail "same nominal spelling in different modules" "$FIXTURE_DIR/revise_bad_try_alias_cross_module" '`try` shorthand error type mismatch'
run_check_fail "test_frontend/revise_bad_unused_result.cat" "$FIXTURE_DIR/revise_bad_unused_result.cat" 'Unused Result['
run_check_fail "test_frontend/revise_bad_unused_maybe.cat" "$FIXTURE_DIR/revise_bad_unused_maybe.cat" 'Unused Maybe['
run_check_pass "test_frontend/revise_ignore_must_use.cat" "$FIXTURE_DIR/revise_ignore_must_use.cat"

run_check_pass "test_frontend/revise_maybe.cat" "$FIXTURE_DIR/revise_maybe.cat"
echo "[hir/pass] test_frontend/revise_maybe.cat"
revise_maybe_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_maybe.cat")"
if [[ "$revise_maybe_hir_output" != *"add_one("* ]] ||
   [[ "$revise_maybe_hir_output" != *"greet("* ]]; then
  echo "revised Maybe HIR did not reflect the Maybe[T] surface" >&2
  exit 1
fi

run_check_pass "test_frontend/revise_anchor.cat" "$FIXTURE_DIR/revise_anchor.cat"
run_check_fail "test_frontend/revise_bad_anchor_view_payload.cat" "$FIXTURE_DIR/revise_bad_anchor_view_payload.cat" '= help: create owned text with `view.to_string()` before anchoring it.'
run_check_fail "test_frontend/revise_bad_anchor_scoped_aggregate.cat" "$FIXTURE_DIR/revise_bad_anchor_scoped_aggregate.cat" '= help: pass an owned value; for text, use `view.to_string()`.'
run_check_fail "test_frontend/revise_bad_anchor_return_local.cat" "$FIXTURE_DIR/revise_bad_anchor_return_local.cat" "Returned ref value must come from one of the function's ref parameters."
run_check_pass "test_frontend/revise_anchor_choice.cat" "$FIXTURE_DIR/revise_anchor_choice.cat"

run_check_pass "test_frontend/revise_span_borrow.cat" "$FIXTURE_DIR/revise_span_borrow.cat"
run_check_fail "test_frontend/revise_bad_vec_index_borrow.cat" "$FIXTURE_DIR/revise_bad_vec_index_borrow.cat" 'Direct element borrows from Vec are forbidden.'
run_check_fail "test_frontend/revise_bad_vec_mutate_while_span.cat" "$FIXTURE_DIR/revise_bad_vec_mutate_while_span.cat" 'Cannot create ref mut view of `data` while `data` is still borrowed.'
# Span reborrow (18 Des 2026): span() from ref mut is the unique mutable
# view and ref mut Span may be created from it; every aliasing direction
# around it stays rejected.
run_check_pass "Span from ref mut reborrows as the unique mutable view" "$FIXTURE_DIR/revise_span_ref_mut_reborrow.cat"
run_check_fail "mutating through a Span from a shared ref stays rejected" \
  "$FIXTURE_DIR/revise_bad_span_shared_mutate.cat" \
  'Cannot mutate `numbers[]` while `numbers` is still borrowed.'
run_check_fail "ref mut Span cannot upgrade a Span from a shared ref" \
  "$FIXTURE_DIR/revise_bad_span_shared_ref_mut_upgrade.cat" \
  'Cannot create ref mut view of `numbers` while `numbers` is still borrowed.'
run_check_fail "owner mutation while a mutable Span is live stays rejected" \
  "$FIXTURE_DIR/revise_bad_span_owner_mutate_while_live.cat" \
  'Cannot mutate `box.values` while `box.values` is still borrowed.'
run_check_fail "a second mutable Span from the same ref mut stays rejected" \
  "$FIXTURE_DIR/revise_bad_span_two_mutable.cat" \
  'Cannot create ref mut view of `box.values` while `box.values` is still borrowed.'
run_check_fail "using the parent ref mut while its Span is live stays rejected" \
  "$FIXTURE_DIR/revise_bad_span_parent_use_while_live.cat" \
  'Cannot create ref mut view of `box.values` while `box.values` is still borrowed.'
# Span borrow kind at boundaries (20 Des 2026): a plain Span[T]
# parameter carries no proof it came from ref mut, and copying it
# into a var (directly or through an if tail) must not launder it
# into a mutable view. Copying a proven mutable Span keeps the proof.
run_check_fail "mutating through a copied plain Span parameter stays rejected" \
  "$FIXTURE_DIR/revise_bad_span_param_copy_mutate.cat" \
  'not proven to be the unique mutable view'
run_check_fail "mutating through an if-copied plain Span parameter stays rejected" \
  "$FIXTURE_DIR/revise_bad_span_param_if_copy_mutate.cat" \
  'not proven to be the unique mutable view'
run_check_pass "copying a proven mutable Span keeps the mutable view" \
  "$FIXTURE_DIR/revise_span_copy_mut_reborrow.cat"

# Span range views (PRD section 22 point 4): span(a, b) traps out of
# range, try_span(a, b) returns Maybe[Span[T]]; the Maybe carrier keeps
# the owner borrowed so resize/escape stay rejected.
run_check_fail "Vec push while a try_span Maybe is live stays rejected" \
  "$FIXTURE_DIR/revise_bad_try_span_push_while_live.cat" \
  'Cannot create ref mut view of `values` while `values` is still borrowed.'
run_check_fail "Vec push inside a try_span pick branch stays rejected" \
  "$FIXTURE_DIR/revise_bad_try_span_pick_push.cat" \
  'Cannot create ref mut view of `values` while `values` is still borrowed.'
run_check_fail "returning a try_span of a local owner stays rejected" \
  "$FIXTURE_DIR/revise_bad_try_span_escape.cat" \
  "Returned ref value must come from one of the function's ref parameters."
run_check_fail "mutating through a span(a, b) from a shared ref stays rejected" \
  "$FIXTURE_DIR/revise_bad_span_range_shared_mutate.cat" \
  'Cannot mutate `numbers[]` while `numbers` is still borrowed.'
run_check_fail "span with one argument stays an arity error" \
  "$FIXTURE_DIR/revise_bad_span_range_arity.cat" \
  "expects 0 arguments, got 1"
run_check_fail "Span.span sub-span stays an unknown method" \
  "$FIXTURE_DIR/revise_bad_span_sub_span.cat" \
  "error[CAT0103]: Type 'Span' does not provide method 'span'."

run_check_pass "test_frontend/revise_field_borrow_paths.cat" "$FIXTURE_DIR/revise_field_borrow_paths.cat"
run_check_fail "test_frontend/revise_bad_field_prefix_borrow.cat" "$FIXTURE_DIR/revise_bad_field_prefix_borrow.cat" 'Cannot create ref mut view of `local.db.port` while `local.db` is still borrowed.'
run_check_fail "test_frontend/revise_bad_field_prefix_mutation.cat" "$FIXTURE_DIR/revise_bad_field_prefix_mutation.cat" 'Cannot create ref mut view of `local.db` while `local.db.host` is still borrowed.'
run_check_pass "test_frontend/revise_param_borrow_paths.cat" "$FIXTURE_DIR/revise_param_borrow_paths.cat"
run_check_fail "owned move of outer value inside loop is rejected on the next iteration" "$FIXTURE_DIR/revise_bad_loop_move_outer.cat" 'Use of possibly moved value -> s'
run_check_fail "owned move of outer value inside scan is rejected on the next iteration" "$FIXTURE_DIR/revise_bad_scan_move_outer.cat" 'Use of possibly moved value -> s'
run_check_fail "conditional owned move inside loop is rejected on the next iteration" "$FIXTURE_DIR/revise_bad_loop_conditional_move.cat" 'Use of possibly moved value -> s'
run_check_fail "plain owner mutation while ref view is live is rejected" "$FIXTURE_DIR/revise_bad_plain_ref_owner_mutation.cat" 'Cannot assign to `x` while `x` is still borrowed'
run_check_fail "plain owner compound mutation while ref view is live is rejected" "$FIXTURE_DIR/revise_bad_plain_ref_owner_compound.cat" 'Cannot assign to `x` while `x` is still borrowed'
run_check_fail "test_frontend/revise_bad_param_prefix_borrow.cat" "$FIXTURE_DIR/revise_bad_param_prefix_borrow.cat" 'Cannot create ref mut view of `cfg.db.port` while `cfg.db` is still borrowed.'
run_check_fail "test_frontend/revise_bad_param_prefix_mutation.cat" "$FIXTURE_DIR/revise_bad_param_prefix_mutation.cat" 'Cannot create ref mut view of `cfg.db` while `cfg.db.host` is still borrowed.'

run_check_fail "test_frontend/revise_bad_shape_ref_field.cat" "$FIXTURE_DIR/revise_bad_shape_ref_field.cat" "cannot store borrowed field 'stored'"
run_check_fail "test_frontend/revise_bad_shape_nested_ref_field.cat" "$FIXTURE_DIR/revise_bad_shape_nested_ref_field.cat" "cannot store borrowed field 'next'"
run_check_fail "test_frontend/revise_bad_shape_scoped_aggregate_field.cat" "$FIXTURE_DIR/revise_bad_shape_scoped_aggregate_field.cat" "cannot store borrowed field 'value'"
run_check_fail "test_frontend/revise_bad_choice_ref_payload.cat" "$FIXTURE_DIR/revise_bad_choice_ref_payload.cat" "Choice 'MaybeRef' cannot store"
run_check_fail "choice Span payload escape is rejected" "$FIXTURE_DIR/revise_bad_choice_span_payload.cat" "Choice 'SpanView' cannot store \`Span[Int32]\`"
run_check_fail "choice Maybe[Span] payload is rejected" "$FIXTURE_DIR/revise_bad_choice_maybe_span_payload.cat" "Choice 'MaybeSpanView' cannot store \`Maybe[Span[Int32]]\`"
run_check_fail "choice second Span payload is rejected" "$FIXTURE_DIR/revise_bad_choice_span_second_payload.cat" "Choice 'TaggedSpanView' cannot store \`Span[Int32]\`"
run_check_fail "choice Maybe[Str] payload is rejected" "$FIXTURE_DIR/revise_bad_choice_maybe_str_payload.cat" "Choice 'MaybeStrView' cannot store \`Maybe[Str]\`"
run_check_fail "bare payload-less case without expected type names its choice" "$FIXTURE_DIR/revise_bad_bare_variant_no_expected.cat" "\`green\` is a case of choice \`Color\`, not a variable"
run_check_fail "bare case declared by two choices is ambiguous without expected type" "$FIXTURE_DIR/revise_bad_bare_variant_ambiguous.cat" "\`none\` is a case of choices \`A\` and \`B\`"
run_check_fail "bare case spelling is case-sensitive" "$FIXTURE_DIR/revise_bad_bare_variant_case_miss.cat" "did you mean \`None\`, a case of choice \`Maybe\`"
run_check_pass "bare case sibling/generic inference" "$FIXTURE_DIR/revise_bare_case_sibling_generic.cat"
run_check_fail "bare case both branches bare stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_sibling_both_bare.cat" "\`green\` is a case of choice \`Color\`, not a variable"
run_check_fail "bare case two sibling choices declare it stays ambiguous" "$FIXTURE_DIR/revise_bad_bare_case_sibling_ambiguous.cat" "\`none\` is a case of choices \`Shape\` and \`Signal\`"
run_check_fail "bare case sibling mismatch names both sides" "$FIXTURE_DIR/revise_bad_bare_case_sibling_mismatch.cat" "but the other branches produce \`Shape\`"
run_check_fail "bare case generic argument without binder stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_generic_no_binder.cat" "error[CAT0116]: \`identity(...)\` is constructed where the expected type is known"
run_check_fail "bare case generic mismatch names both sides" "$FIXTURE_DIR/revise_bad_bare_case_generic_mismatch.cat" "this argument's type is inferred as \`Int32\`"
run_check_fail "bare case generic both arguments bare stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_generic_both_bare.cat" "error[CAT0116]: \`pair(...)\` is constructed where the expected type is known"
run_check_pass "bare case collection sibling inference" "$FIXTURE_DIR/revise_bare_case_collection_sibling.cat"
run_check_fail "bare case collection both elements bare stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_collection_both_bare.cat" "error[CAT0116]: This expression could be constructed as \`Vec[Color]\`"
run_check_fail "bare case collection mismatch names both sides" "$FIXTURE_DIR/revise_bad_bare_case_collection_mismatch.cat" "but the other elements produce \`Shape\`"
run_check_fail "bare case map key not determined by value pool" "$FIXTURE_DIR/revise_bad_bare_case_collection_map_pools.cat" "error[CAT0116]: This expression could be constructed as \`Map[Color, Color]\`"
run_check_pass "bare case pick scrutinee and try operand inference" "$FIXTURE_DIR/revise_bare_case_scrutinee.cat"
run_check_fail "bare case scrutinee ambiguous patterns stay CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_scrutinee_ambiguous.cat" "error[CAT0116]: \`none\` is a case of choices \`Shape\` and \`Signal\`"
run_check_fail "bare case scrutinee without determining pattern stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_scrutinee_no_pattern.cat" "error[CAT0116]: \`green\` is a case of choice \`Color\`, not a variable"
run_check_fail "bare case scrutinee wrong capital names exact spelling CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_scrutinee_wrong_capital.cat" "error[CAT0116]: \`none\` is not a case spelling here; did you mean \`None\`"
run_check_fail "bare case scrutinee mismatch with patterns is CAT0101" "$FIXTURE_DIR/revise_bad_bare_case_scrutinee_mismatch.cat" "error[CAT0101]: \`level(...)\` is a case of choice \`Signal\`, but the pick patterns are cases of choice \`Color\`"
run_check_fail "bare case scrutinee conflicting pattern is CAT0108 naming its choice" "$FIXTURE_DIR/revise_bad_bare_case_scrutinee_pattern_conflict.cat" "error[CAT0108]: Unknown choice variant 'level' for type 'Color'"
run_check_fail "bare case scrutinee undetermined Maybe argument stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_scrutinee_undetermined_maybe.cat" "nothing determines its type argument \`T\`"
run_check_fail "bare case scrutinee undetermined generic argument stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_scrutinee_undetermined_generic.cat" "error[CAT0116]: \`off\` is a case of choice \`Flag\`"
run_check_fail "bare case scrutinee borrowed payload is CAT0114" "$FIXTURE_DIR/revise_bad_bare_case_scrutinee_borrowed_payload.cat" "error[CAT0114]: Type \`Flag[Str]\` cannot store a borrowed view inside its payload"
run_check_fail "bare case try operand undetermined failure type stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_try_undetermined.cat" "nothing determines its type argument \`E\`"
run_check_fail "bare case try operand wrong choice is CAT0101" "$FIXTURE_DIR/revise_bad_bare_case_try_wrong_case.cat" "error[CAT0101]: \`green\` is a case of choice \`Color\`, but \`try\` requires a \`Result[T, E]\` value"
run_check_pass "bare case receiver/closure/is context inference" "$FIXTURE_DIR/revise_bare_case_receiver_closure_is.cat"
run_check_fail "bare case receiver ambiguous stays one CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_receiver_ambiguous.cat" "error[CAT0116]: \`none\` could be a case of \`Shape\` and \`Signal\`"
run_check_fail "bare case receiver undetermined generic stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_receiver_undetermined.cat" "error[CAT0116]: \`off\` is a case of choice \`Flag\`"
run_check_fail "bare case receiver unknown method is CAT0103" "$FIXTURE_DIR/revise_bad_bare_case_receiver_unknown_method.cat" "error[CAT0103]:"
run_check_fail "bare case vec len does not determine element" "$FIXTURE_DIR/revise_bad_bare_case_receiver_vec_len.cat" "error[CAT0116]: \`green\` is a case of choice \`Color\`"
run_check_fail "bare case is ambiguous stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_is_ambiguous.cat" "error[CAT0116]: \`none\` could be a case of \`Shape\` and \`Signal\`"
run_check_fail "bare case is mismatch is CAT0101" "$FIXTURE_DIR/revise_bad_bare_case_is_mismatch.cat" "error[CAT0101]: \`green\` is a case of \`Color\`, but \`is level\` tests a case of \`Signal\`"
run_check_fail "bare case is unknown tag is CAT0103" "$FIXTURE_DIR/revise_bad_bare_case_is_unknown_tag.cat" "error[CAT0103]: Unknown choice variant 'bogus' for type 'Color'"
run_check_fail "bare case closure both returns bare stays one CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_closure_both_bare.cat" "error[CAT0116]:"
run_check_fail "bare case closure sibling mismatch is CAT0101" "$FIXTURE_DIR/revise_bad_bare_case_closure_sibling_mismatch.cat" "error[CAT0101]: \`green\` is a case of choice \`Color\`, but the other branches produce \`fn() -> Shape\`"
run_check_fail "closure return mismatch is CAT0101" "$FIXTURE_DIR/revise_bad_bare_case_closure_return_mismatch.cat" "error[CAT0101]: Closure returns"
run_check_fail "bare case closure without binder stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_closure_no_binder.cat" "error[CAT0116]:"
run_check_fail "bare case comparison ambiguous stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_comparison_ambiguous.cat" "error[CAT0116]: \`none\` could be a case of \`Shape\` and \`Signal\`"
run_check_fail "bare case comparison mismatch is CAT0101" "$FIXTURE_DIR/revise_bad_bare_case_comparison_mismatch.cat" "error[CAT0101]: \`other\` is a case of \`Shape\`, but the expected type here is \`Color\`"
run_check_fail "bare case print ambiguous stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_print_ambiguous.cat" "error[CAT0116]: \`none\` could be a case of \`Shape\` and \`Signal\`"
run_check_fail "bare case condition ambiguous stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_condition_ambiguous.cat" "error[CAT0116]: \`none\` could be a case of \`Shape\` and \`Signal\`"
run_check_fail "bare case binding without context stays one CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_binding_some.cat" "error[CAT0116]:"
run_check_fail "bare case scan vec does not determine element" "$FIXTURE_DIR/revise_bad_bare_case_scan_vec.cat" "error[CAT0116]: \`green\` is a case of choice \`Color\`"
run_check_fail "bare case member ambiguous stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_member_ambiguous.cat" "error[CAT0116]: \`none\` could be a case of \`Shape\` and \`Signal\`"
run_check_fail "bare case borrow ambiguous stays CAT0116" "$FIXTURE_DIR/revise_bad_bare_case_borrow_ambiguous.cat" "error[CAT0116]: \`none\` could be a case of \`Shape\` and \`Signal\`"
run_check_fail "generic choice Span carrier is rejected at the annotation" "$FIXTURE_DIR/revise_bad_choice_carrier_generic_span.cat" "Type \`W[Span[Int32]]\` cannot store a borrowed view inside its payload"
run_check_fail "test_frontend/revise_bad_return_local_ref.cat" "$FIXTURE_DIR/revise_bad_return_local_ref.cat" "Returned ref value must come from one of the function's ref parameters."

run_check_pass "test_frontend/revise_scope_refs.cat" "$FIXTURE_DIR/revise_scope_refs.cat"
echo "[hir/pass] test_frontend/revise_scope_refs.cat"
revise_scope_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_scope_refs.cat")"
if [[ "$revise_scope_hir_output" != *"scope s"* ]] ||
   [[ "$revise_scope_hir_output" != *"val a: ref[s] Str = ref[s] first"* ]]; then
  echo "revised scoped-ref HIR did not reflect the expected scope/ref[s] surface" >&2
  exit 1
fi
run_check_fail "test_frontend/revise_bad_scope_return.cat" "$FIXTURE_DIR/revise_bad_scope_return.cat" 'Scoped ref `ref[s] Str` cannot leave `scope s`.'
run_check_fail "test_frontend/revise_bad_scope_escape_assign.cat" "$FIXTURE_DIR/revise_bad_scope_escape_assign.cat" 'Scoped ref `ref[s] Str` cannot be stored in `saved`.'
run_check_fail "test_frontend/revise_bad_scope_source_lifetime.cat" "$FIXTURE_DIR/revise_bad_scope_source_lifetime.cat" 'Source value for `ref[s] Str` is declared inside `scope s`, so it is destroyed before that scope ends.'

run_check_pass "test_frontend/revise_view_shape_scope.cat" "$FIXTURE_DIR/revise_view_shape_scope.cat"
echo "[hir/pass] test_frontend/revise_view_shape_scope.cat"
revise_view_shape_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_view_shape_scope.cat")"
if [[ "$revise_view_shape_hir_output" != *"hir.view_shape Parser[s]"* ]] ||
   [[ "$revise_view_shape_hir_output" != *"scope s"* ]] ||
   [[ "$revise_view_shape_hir_output" != *"Parser {input: ref[s] source"* ]]; then
  echo "revised view-shape HIR did not reflect the expected scoped aggregate surface" >&2
  exit 1
fi
run_check_fail "test_frontend/revise_bad_view_shape_scope_field.cat" "$FIXTURE_DIR/revise_bad_view_shape_scope_field.cat" "must use the declared scope name 's'"
run_check_fail "test_frontend/revise_bad_view_shape_escape.cat" "$FIXTURE_DIR/revise_bad_view_shape_escape.cat" 'Cannot return value `Parser[s]` because it is only valid inside `scope s`.'

run_check_pass "test_frontend/revise_scoped_type_propagation.cat" "$FIXTURE_DIR/revise_scoped_type_propagation.cat"
run_check_pass "test_frontend/revise_scoped_workspace" "$FIXTURE_DIR/revise_scoped_workspace"
run_check_fail "test_frontend/revise_bad_scoped_signature_mismatch.cat" "$FIXTURE_DIR/revise_bad_scoped_signature_mismatch.cat" "scope name 's' refers to two different scopes here"
run_check_fail "test_frontend/revise_bad_scoped_aggregate_mismatch.cat" "$FIXTURE_DIR/revise_bad_scoped_aggregate_mismatch.cat" "scope name 'shared' refers to two different scopes here"
run_check_fail "test_frontend/revise_bad_scoped_signature_unbound_argument.cat" "$FIXTURE_DIR/revise_bad_scoped_signature_unbound_argument.cat" "must be a value tied to that scope"
run_check_fail "test_frontend/revise_bad_scoped_signature_escape.cat" "$FIXTURE_DIR/revise_bad_scoped_signature_escape.cat" "Return type mismatch in function 'wrong_scope'"
run_check_fail "test_frontend/revise_bad_scoped_signature_short_lifetime.cat" "$FIXTURE_DIR/revise_bad_scoped_signature_short_lifetime.cat" 'is destroyed before that scope ends'
run_check_fail "test_frontend/revise_bad_scoped_signature_owned_parameter.cat" "$FIXTURE_DIR/revise_bad_scoped_signature_owned_parameter.cat" "does not belong to scope 's'"
run_check_fail "test_frontend/revise_bad_scoped_signature_unbound_return.cat" "$FIXTURE_DIR/revise_bad_scoped_signature_unbound_return.cat" "return type uses scope name 's', but no parameter uses that scope name"
run_check_pass "test_frontend/revise_nested_scoped_generic.cat" "$FIXTURE_DIR/revise_nested_scoped_generic.cat"
run_check_pass "test_frontend/revise_nested_scoped_workspace" "$FIXTURE_DIR/revise_nested_scoped_workspace"
run_check_fail "test_frontend/revise_bad_nested_scoped_generic_mismatch.cat" "$FIXTURE_DIR/revise_bad_nested_scoped_generic_mismatch.cat" "scope name 'borrow' refers to two different scopes here"
run_check_fail "test_frontend/revise_bad_nested_scoped_generic_field_mismatch.cat" "$FIXTURE_DIR/revise_bad_nested_scoped_generic_field_mismatch.cat" "Shape literal field type mismatch for 'value': expected Name[outer] (from revise_bad_nested_scoped_generic_field_mismatch), got Name[inner] (from revise_bad_nested_scoped_generic_field_mismatch)"
run_check_fail "test_frontend/revise_bad_nested_scoped_generic_escape.cat" "$FIXTURE_DIR/revise_bad_nested_scoped_generic_escape.cat" "Return type mismatch in function 'leak': expected Box[Name[borrow]] (from revise_bad_nested_scoped_generic_escape), got Box[Name[inner]] (from revise_bad_nested_scoped_generic_escape)"
run_check_fail "test_frontend/revise_bad_nested_scoped_generic_no_expected.cat" "$FIXTURE_DIR/revise_bad_nested_scoped_generic_no_expected.cat" "cannot be built without a type for its type arguments"
run_check_fail "test_frontend/revise_bad_implements_mut_on_val.cat" "$FIXTURE_DIR/revise_bad_implements_mut_on_val.cat" "Method receiver type mismatch: expected ref mut Buffer (from revise_bad_implements_mut_on_val), got Buffer (from revise_bad_implements_mut_on_val)"
run_check_pass "test_native/revise_static.cat" "$SCRIPT_DIR/../codegen/native/fixtures/revise_static.cat"
run_check_fail "test_frontend/revise_bad_static.cat" "$FIXTURE_DIR/revise_bad_static.cat" "error[CAT0002]"
run_check_pass "test_native/revise_contract.cat" "$SCRIPT_DIR/../codegen/native/fixtures/revise_contract.cat"
# Arena final: typed Arena[T]/Id[T], alloc -> Id[T], try_alloc ->
# Maybe[Id[T]], get/get_mut -> direct borrow, try_get/try_get_mut ->
# Result[ref T, ArenaError], reset statement, len USize. The old
# untyped heap surface (alloc -> ref T) is removed; its codegen
# fixtures are updated with the backend, not checked here.
arena_final_dir="$FIXTURE_DIR/arena_final"
run_check_pass "arena_final/basic" "$arena_final_dir/revise_arena_final_basic.cat"
run_check_pass "arena_final/graph" "$arena_final_dir/revise_arena_final_graph.cat"
run_check_pass "arena_final/try_alloc" "$arena_final_dir/revise_arena_final_try_alloc.cat"
run_check_pass "arena_final/try_get" "$arena_final_dir/revise_arena_final_try_get.cat"
run_check_pass "arena_final/try_get_foreign" "$arena_final_dir/revise_arena_final_try_get_foreign.cat"
run_check_pass "arena_final/reset_stale" "$arena_final_dir/revise_arena_final_reset_stale.cat"
run_check_pass "arena_final/wrong_arena" "$arena_final_dir/revise_arena_final_wrong_arena.cat"
run_check_pass "arena_final/owned_payload" "$arena_final_dir/revise_arena_final_owned_payload.cat"
run_check_pass "arena_final/stale_debug_panic" "$arena_final_dir/revise_arena_final_stale_debug_panic.cat"
run_check_pass "arena_final/foreign_debug_panic" "$arena_final_dir/revise_arena_final_foreign_debug_panic.cat"
run_check_pass "arena_final/error_cases" "$arena_final_dir/revise_arena_final_error_cases.cat"
run_check_pass "arena_final/recursive_drop" "$arena_final_dir/revise_arena_final_recursive_drop.cat"
run_check_pass "arena_final/id_collections" "$arena_final_dir/revise_arena_final_id_collections.cat"
run_check_fail "arena_final/error_non_exhaustive" "$arena_final_dir/revise_bad_arena_final_error_non_exhaustive.cat" "Non-exhaustive pick for choice type 'ArenaError'. Missing case: \`OutOfBounds\`"
run_check_fail "arena_final/error_unknown_case" "$arena_final_dir/revise_bad_arena_final_error_unknown_case.cat" "Unknown choice variant 'Stale' for type 'ArenaError'"
run_check_fail "arena_final/error_redeclare" "$arena_final_dir/revise_bad_arena_final_error_redeclare.cat" "'ArenaError' is a built-in type name and cannot be redeclared"
run_check_fail "arena_final/id_vec_mismatch" "$arena_final_dir/revise_bad_arena_final_id_vec_mismatch.cat" "Vec literal elements must have one matching element type; expected Id[Node], got Id[Edge]"
run_check_fail "arena_final/untyped" "$arena_final_dir/revise_bad_arena_final_untyped.cat" "\`Arena\` needs a payload type, for example \`Arena[Node]\`"
run_check_fail "arena_final/alloc_type" "$arena_final_dir/revise_bad_arena_final_alloc_type.cat" "\`alloc\` needs \`Node\`, but got \`Int32\`"
run_check_fail "arena_final/get_type" "$arena_final_dir/revise_bad_arena_final_get_type.cat" "this arena's \`get\` needs \`Id[Node]\`, but got \`Id[Edge]\`"
run_check_fail "arena_final/borrowed_payload" "$arena_final_dir/revise_bad_arena_final_borrowed_payload.cat" "arena payloads must be owned and cannot borrow"
run_check_fail "arena_final/id_construct" "$arena_final_dir/revise_bad_arena_final_id_construct.cat" "\`Id[Node]\` cannot be constructed directly"
run_check_fail "arena_final/id_name" "$arena_final_dir/revise_bad_arena_final_id_name.cat" "'Id' is a built-in type name and cannot be redeclared"
run_check_fail "arena_final/reset_borrowed" "$arena_final_dir/revise_bad_arena_final_reset_borrowed.cat" "still borrowed"
run_check_fail "arena_final/alloc_borrowed" "$arena_final_dir/revise_bad_arena_final_alloc_borrowed.cat" "still borrowed"
run_check_fail "arena_final/get_mut_borrowed" "$arena_final_dir/revise_bad_arena_final_get_mut_borrowed.cat" "still borrowed"
run_check_fail "arena_final/try_get_borrowed" "$arena_final_dir/revise_bad_arena_final_try_get_borrowed.cat" "still borrowed"
run_check_fail "arena_final/try_get_mut_borrowed" "$arena_final_dir/revise_bad_arena_final_try_get_mut_borrowed.cat" "still borrowed"
run_check_fail "arena_final/scalar_write_through_reset" "$arena_final_dir/revise_bad_arena_scalar_write_through_reset.cat" "error[CAT0202]: Cannot create ref mut view of \`arena\` while \`arena\` is still borrowed."
run_check_fail "arena_final/pool_scalar_write_through_reset" "$arena_final_dir/revise_bad_pool_scalar_write_through_reset.cat" "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "arena_final/try_get_mut_scalar_write_through_reset" "$arena_final_dir/revise_bad_try_get_mut_scalar_write_through_reset.cat" "error[CAT0202]: Cannot create ref mut view of \`arena\` while \`arena\` is still borrowed."
# Direct assignment to a get/get_mut/try_get_mut result stays
# rejected (open design conflict); each diagnostic tutors the
# legal form for that payload instead of a bare unsupported target.
run_check_fail "arena_final/get_mut_scalar_assign" "$arena_final_dir/revise_bad_arena_get_mut_scalar_assign.cat" "= help: bind the view first, for example \`val cell = arena.get_mut(id)\`, then write through it with \`cell = value\`."
run_check_fail "arena_final/pool_get_mut_scalar_compound_assign" "$arena_final_dir/revise_bad_pool_get_mut_scalar_compound_assign.cat" "= help: bind the view first, for example \`val cell = pool.get_mut(id)\`, then write through it with \`cell += value\`."
run_check_fail "arena_final/try_get_mut_scalar_assign" "$arena_final_dir/revise_bad_arena_try_get_mut_scalar_assign.cat" "it returns \`Result[ref mut Int32, ArenaError]\`, not the payload"
run_check_fail "arena_final/get_mut_shape_assign" "$arena_final_dir/revise_bad_arena_get_mut_shape_assign.cat" "= help: assign a field instead, for example \`arena.get_mut(id).field = value\`"
run_check_fail "arena_final/get_field_assign" "$arena_final_dir/revise_bad_arena_get_field_assign.cat" "Cannot assign a field through \`get(...)\`: \`get(...)\` returns a read-only \`ref\` view"
# Owned-payload carrier write-through keeps the owner borrowed
# (integration batch 30): `cell = value` over a Maybe/Map payload is a
# use of the carrier, never a rebind kill, so reset/alloc
# before that write conflicts. Pattern/Map.get binding tutors
# name forms that exist at those bindings.
run_check_fail "arena_final/pool_owned_carrier_write_through_reset" "$arena_final_dir/revise_bad_pool_owned_carrier_write_through_reset.cat" "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "arena_final/arena_owned_carrier_write_through_reset" "$arena_final_dir/revise_bad_arena_owned_carrier_write_through_reset.cat" "error[CAT0202]: Cannot create ref mut view of \`arena\` while \`arena\` is still borrowed."
run_check_fail "arena_final/pool_owned_carrier_alloc_borrowed" "$arena_final_dir/revise_bad_pool_owned_carrier_alloc_borrowed.cat" "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "arena_final/pool_pattern_binding_assign" "$arena_final_dir/revise_bad_pool_pattern_binding_assign.cat" "cannot be declared \`var\` or \`ref mut\`"
run_check_fail "arena_final/map_get_binding_assign" "$arena_final_dir/revise_bad_map_get_binding_assign.cat" "pick \`table.get_mut(ref key)\`"
run_check_fail "arena_final/pool_pattern_member_assign" "$arena_final_dir/revise_bad_pool_pattern_member_assign.cat" "cannot be declared"
run_check_fail "arena_final/pool_get_mut_maybe_assign" "$arena_final_dir/revise_bad_pool_get_mut_maybe_assign.cat" "replace the whole payload with \`cell = value\`"
run_check_fail "arena_final/pool_get_mut_map_assign" "$arena_final_dir/revise_bad_pool_get_mut_map_assign.cat" "\`cell.insert(key, value)\` replaces a Map"
run_check_fail "arena_final/discard_try_alloc" "$arena_final_dir/revise_bad_arena_final_discard_try_alloc.cat" "the \`Maybe\` from \`try_alloc\` must be used"
run_check_fail "arena_final/discard_try_get" "$arena_final_dir/revise_bad_arena_final_discard_try_get.cat" "the \`Result\` from \`try_get\` must be used"
run_check_fail "arena_final/immutable_alloc" "$arena_final_dir/revise_bad_arena_final_immutable_alloc.cat" "\`alloc\` needs a mutable arena"
run_check_fail "arena_final/unknown_constructor" "$arena_final_dir/revise_bad_arena_final_unknown_constructor.cat" "has no constructor"
run_check_fail "arena_final/unknown_method" "$arena_final_dir/revise_bad_arena_final_unknown_method.cat" "error[CAT0103]: Type 'Arena' does not provide method 'frobnicate'"
run_check_fail "arena_final/id_order" "$arena_final_dir/revise_bad_arena_final_id_order.cat" "handles support \`==\` and \`!=\` only"
run_check_fail "arena_final/arity" "$arena_final_dir/revise_bad_arena_final_arity.cat" "expects 1 argument, got 0"
run_check_fail "arena_final/float128_payload" "$arena_final_dir/revise_bad_arena_final_float128_payload.cat" "\`Float128\` cannot be an arena payload"
run_check_fail "arena_final/index" "$arena_final_dir/revise_bad_arena_final_index.cat" "indexing \`arena[id]\` is not supported"
# foreign c (PRD section 22.6): signatures only in code, tracked as
# raw-only external contracts; calls confined to raw { } behind a
# safe wrapper. Scalar signatures lower natively; a borrowed
# `raw CStr` parameter from as_c_str() is legal (ratified design decision,
# 2026-12-26), a `raw CStr` return is rejected by name in the
# frontend at the declaration, used or not (admission only sees
# reachable calls), and the as_c_str payload is confined to the
# foreign argument: no store, return, generic, closure capture,
# annotation, discard, or owner mutation while it is live.
foreign_c_dir="$FIXTURE_DIR/foreign_c"
run_check_pass "foreign_c/basic" "$foreign_c_dir/revise_foreign_c_basic.cat"
run_check_pass "foreign_c/cstr_unused_param" "$foreign_c_dir/revise_foreign_c_cstr.cat"
run_check_fail "foreign_c/cstr_unused_return" "$foreign_c_dir/revise_foreign_c_cstr_return.cat" "return type \`raw CStr\` is rejected by name"
run_check_fail "foreign_c/outside_raw" "$foreign_c_dir/revise_foreign_c_outside_raw.cat" "Foreign call 'abs' may only be called inside a \`raw { }\` block"
run_check_fail "foreign_c/wrong_arg" "$foreign_c_dir/revise_foreign_c_wrong_arg.cat" "Call argument type mismatch: expected Int32"
run_check_fail "foreign_c/arity" "$foreign_c_dir/revise_foreign_c_arity.cat" "Call to 'abs' expects 1 argument, got 2"
run_check_fail "foreign_c/body" "$foreign_c_dir/revise_foreign_c_body.cat" "Foreign function 'abs' cannot have a body"
run_check_fail "foreign_c/wrong_language" "$foreign_c_dir/revise_foreign_c_wrong_language.cat" "Only \`foreign c\` is supported"
run_check_fail "foreign_c/unsupported_type" "$foreign_c_dir/revise_foreign_c_unsupported_type.cat" "is not a supported \`foreign c\` type yet"
run_check_fail "foreign_c/small_int" "$foreign_c_dir/revise_foreign_c_small_int.cat" "is not a supported \`foreign c\` type yet"
run_check_fail "foreign_c/duplicate" "$foreign_c_dir/revise_foreign_c_duplicate.cat" "Duplicate declaration: abs"
run_check_fail "foreign_c/share" "$foreign_c_dir/revise_foreign_c_share.cat" "\`share\` cannot be combined with \`foreign c\`"
run_check_fail "foreign_c/empty" "$foreign_c_dir/revise_foreign_c_empty.cat" "must declare at least one function signature"
run_check_fail "foreign_c/raw_outside" "$foreign_c_dir/revise_foreign_c_raw_outside.cat" "\`raw CStr\` may only appear in a \`foreign c\` signature"
run_check_pass "foreign_c/as_c_str" "$foreign_c_dir/revise_foreign_c_as_c_str.cat"
run_check_pass "foreign_c/as_c_str_string" "$foreign_c_dir/revise_foreign_c_as_c_str_string.cat"
run_check_fail "foreign_c/as_c_str_direct_arg" "$foreign_c_dir/revise_foreign_c_as_c_str_direct_arg.cat" "cannot be passed to a Cat function, builtin or storing call"
run_check_fail "foreign_c/as_c_str_store" "$foreign_c_dir/revise_foreign_c_as_c_str_store.cat" "cannot be stored in a collection"
run_check_fail "foreign_c/as_c_str_return" "$foreign_c_dir/revise_foreign_c_as_c_str_return.cat" "cannot be stored in a choice payload"
run_check_fail "foreign_c/as_c_str_mutate_owner" "$foreign_c_dir/revise_foreign_c_as_c_str_mutate_owner.cat" "Cannot assign to \`s\` while \`s\` is still borrowed"
run_check_fail "foreign_c/as_c_str_outside" "$foreign_c_dir/revise_foreign_c_as_c_str_outside.cat" "cannot be passed to a Cat function, builtin or storing call"
run_check_fail "foreign_c/as_c_str_generic" "$foreign_c_dir/revise_foreign_c_as_c_str_generic.cat" "cannot be passed through a generic type parameter"
run_check_fail "foreign_c/as_c_str_closure" "$foreign_c_dir/revise_foreign_c_as_c_str_closure.cat" "cannot be captured by a closure"
run_check_fail "foreign_c/as_c_str_annotate" "$foreign_c_dir/revise_foreign_c_as_c_str_annotate.cat" "\`raw CStr\` may only appear in a \`foreign c\` signature"
run_check_fail "foreign_c/as_c_str_discard" "$foreign_c_dir/revise_foreign_c_as_c_str_discard.cat" "the \`Result\` from \`as_c_str\` must be used"
run_check_fail "foreign_c/bare_cstr_param" "$foreign_c_dir/revise_foreign_c_bare_cstr_param.cat" "must be spelled \`raw CStr\`"
run_check_fail "foreign_c/literal_arg" "$foreign_c_dir/revise_foreign_c_literal_arg.cat" "Cat text does not convert to \`raw CStr\` implicitly"
run_check_fail "foreign_c/string_arg" "$foreign_c_dir/revise_foreign_c_string_arg.cat" "Cat text does not convert to \`raw CStr\` implicitly"
run_check_fail "foreign_c/callback" "$foreign_c_dir/revise_foreign_c_callback.cat" "C callbacks are staged"
run_check_fail "foreign_c/maybe_return" "$foreign_c_dir/revise_foreign_c_maybe_return.cat" "is not a supported \`foreign c\` type yet"
run_check_fail "foreign_c/fn_return" "$foreign_c_dir/revise_foreign_c_fn_return.cat" "is not a supported \`foreign c\` type yet"
run_check_fail "foreign_c/str_arg" "$foreign_c_dir/revise_foreign_c_str_arg.cat" "is not a supported \`foreign c\` type yet"
run_check_fail "foreign_c/variadic" "$foreign_c_dir/revise_foreign_c_variadic.cat" "Variadic parameters"
run_check_fail "foreign_c/owned_cstr" "$foreign_c_dir/revise_foreign_c_owned_cstr.cat" "\`OwnedCStr\` is not a Cat type yet"
run_check_pass "foreign_c/link_keys" "$foreign_c_dir/revise_foreign_c_link_keys"
run_check_fail "foreign_c/link_injection" "$foreign_c_dir/revise_foreign_c_link_injection" "Invalid library name '-lm'"
run_check_fail "foreign_c/link_search_paths" "$foreign_c_dir/revise_foreign_c_link_search_paths" "library search paths are not decided"
# A signature-shaped entry in claw.toml is a generic unknown-key
# config error tutoring `foreign c` in code (no special legacy
# rejection); a normal claw.toml beside foreign c wrappers passes.
run_check_fail "foreign_c/toml_signature_unknown_key" "$foreign_c_dir/revise_foreign_c_toml_signature" "Unknown dependency config key: 'abs'"
run_check_fail "foreign_c/toml_signature_tutor" "$foreign_c_dir/revise_foreign_c_toml_signature" "foreign signatures belong in code, in a \`foreign c { fn name(...) -> Type }\` block"
run_check_pass "foreign_c/workspace_wrappers" "$SCRIPT_DIR/../codegen/native/fixtures/revise_foreign_c_wrappers/main.cat"
# i65 file I/O probe blockers (2026-12-30): byte buffers cannot
# cross the foreign boundary and main takes no program
# arguments. The builtin Drop contract blocker closed at i68:
# the probe shape now checks and drops natively. The reachable
# text wrapper is the native i65-fileio-probe case; see
# docs/changelog/2026-12-30-i65-fileio-probe.md.
run_check_fail "foreign_c/i65_fileio_vec_buffer" "$foreign_c_dir/revise_i65_fileio_vec_buffer.cat" "parameter type 'Vec[UInt8]' is not a supported"
run_check_fail "foreign_c/i65_fileio_span_buffer" "$foreign_c_dir/revise_i65_fileio_span_buffer.cat" "parameter type 'Span[UInt8]' is not a supported"
run_check_pass "foreign_c/i65_fileio_drop_contract" "$foreign_c_dir/revise_i65_fileio_drop_contract.cat"
run_check_fail "foreign_c/i65_fileio_main_args" "$foreign_c_dir/revise_i65_fileio_main_args.cat" "must take no parameters and return Unit or Int32"
# i66 confined byte buffers (2026-12-30): `raw Bytes` /
# `raw MutBytes` from as_bytes()/as_mut_bytes() are confined
# to a matching foreign argument inside raw { } exactly like
# the raw CStr borrow; every store/return/cast/capture/print
# escape and every owner conflict is rejected by name. The
# positive path is the native foreign-c-bytes-native and
# std-fs-fileio-native cases.
run_check_fail "foreign_c/i66_bytes_return" "$foreign_c_dir/revise_i66_bytes_return.cat" "return type \`raw Bytes\` is rejected by name"
run_check_fail "foreign_c/i66_bytes_mut_return" "$foreign_c_dir/revise_i66_bytes_mut_return.cat" "return type \`raw MutBytes\` is rejected by name"
run_check_fail "foreign_c/i66_bytes_bare_param" "$foreign_c_dir/revise_i66_bytes_bare_param.cat" "must be spelled \`raw Bytes\`"
run_check_fail "foreign_c/i66_bytes_annotation" "$foreign_c_dir/revise_i66_bytes_annotation.cat" "may only appear in a \`foreign c\` signature"
run_check_fail "foreign_c/i66_bytes_store_field" "$foreign_c_dir/revise_i66_bytes_store_field.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_return_value" "$foreign_c_dir/revise_i66_bytes_return_value.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_cast_usize" "$foreign_c_dir/revise_i66_bytes_cast_usize.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_cat_arg" "$foreign_c_dir/revise_i66_bytes_cat_arg.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_generic_arg" "$foreign_c_dir/revise_i66_bytes_generic_arg.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_closure_capture" "$foreign_c_dir/revise_i66_bytes_closure_capture.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_print" "$foreign_c_dir/revise_i66_bytes_print.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_fstring" "$foreign_c_dir/revise_i66_bytes_fstring.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_mut_mismatch" "$foreign_c_dir/revise_i66_bytes_mut_mismatch.cat" "expected \`raw MutBytes\`"
run_check_fail "foreign_c/i66_bytes_readonly_mismatch" "$foreign_c_dir/revise_i66_bytes_readonly_mismatch.cat" "expected \`raw Bytes\`"
run_check_fail "foreign_c/i66_bytes_owner_mutate" "$foreign_c_dir/revise_i66_bytes_owner_mutate.cat" "still borrowed"
run_check_fail "foreign_c/i66_bytes_owner_move" "$foreign_c_dir/revise_i66_bytes_owner_move.cat" "borrow"
run_check_fail "foreign_c/i66_mut_bytes_second" "$foreign_c_dir/revise_i66_mut_bytes_second.cat" "borrow"
run_check_fail "foreign_c/i66_mut_bytes_owner_read" "$foreign_c_dir/revise_i66_mut_bytes_owner_read.cat" "borrow"
run_check_fail "foreign_c/i66_bytes_wrong_element" "$foreign_c_dir/revise_i66_bytes_wrong_element.cat" "only on byte storage"
run_check_fail "foreign_c/i66_mut_bytes_span" "$foreign_c_dir/revise_i66_mut_bytes_span.cat" "cannot lend mutable bytes"
run_check_fail "foreign_c/i66_mut_bytes_text" "$foreign_c_dir/revise_i66_mut_bytes_text.cat" "cannot lend mutable bytes"
run_check_fail "foreign_c/i66_bytes_outside_raw" "$foreign_c_dir/revise_i66_bytes_outside_raw.cat" "raw"
run_check_fail "foreign_c/i66_bytes_compare" "$foreign_c_dir/revise_i66_bytes_compare.cat" "confined raw borrow"
run_check_fail "foreign_c/i66_bytes_index" "$foreign_c_dir/revise_i66_bytes_index.cat" "confined raw borrow"
# i67 confined errno: builtin errno() only inside raw { },
# no arguments, never a value, never redefinable (Cat or
# foreign), and a closure body is not a raw region.
run_check_fail "foreign_c/i67_errno_outside_raw" "$foreign_c_dir/revise_i67_errno_outside_raw.cat" "Builtin \`errno()\` may only be called inside a \`raw { }\` block"
run_check_fail "foreign_c/i67_errno_arity" "$foreign_c_dir/revise_i67_errno_arity.cat" "Call to 'errno' expects 0 arguments, got 1"
run_check_fail "foreign_c/i67_errno_redefine" "$foreign_c_dir/revise_i67_errno_redefine.cat" "Duplicate declaration: errno"
run_check_fail "foreign_c/i67_errno_foreign_redefine" "$foreign_c_dir/revise_i67_errno_foreign_redefine.cat" "Duplicate declaration: errno"
run_check_fail "foreign_c/i67_errno_as_value" "$foreign_c_dir/revise_i67_errno_as_value.cat" "\`errno\` is a function, not a value"
run_check_fail "foreign_c/i67_errno_closure" "$foreign_c_dir/revise_i67_errno_closure.cat" "Builtin \`errno()\` may only be called inside a \`raw { }\` block"
# i68 builtin Drop contract: only a normal shape in its
# defining module implements it, `fn drop(self: ref mut)` is
# compiler-called exactly once (never explicitly), a Drop
# value is never plain-copy and never static, and std.fs
# double-close stays unspellable.
run_check_fail "drop/static" "$FIXTURE_DIR/revise_bad_drop_static.cat" "is not a supported static type"
run_check_fail "drop/static_pool" "$FIXTURE_DIR/revise_bad_drop_static_pool.cat" "needs drop"
run_check_fail "drop/static_holder" "$FIXTURE_DIR/revise_bad_drop_static_holder.cat" "is not a supported static type"
run_check_fail "drop/explicit_call" "$FIXTURE_DIR/revise_bad_drop_explicit_call.cat" "cannot be called explicitly"
run_check_fail "drop/explicit_bound" "$FIXTURE_DIR/revise_bad_drop_explicit_bound.cat" "cannot be called explicitly"
run_check_fail "drop/choice" "$FIXTURE_DIR/revise_bad_drop_choice.cat" "Only a shape can implement"
run_check_fail "drop/view_shape" "$FIXTURE_DIR/revise_bad_drop_view_shape.cat" "Only a shape can implement"
run_check_fail "drop/builtin" "$FIXTURE_DIR/revise_bad_drop_builtin.cat" "Only a shape can implement"
run_check_fail "drop/receiver_ref" "$FIXTURE_DIR/revise_bad_drop_receiver_ref.cat" "receiver type does not match contract 'Drop'"
run_check_fail "drop/receiver_consuming" "$FIXTURE_DIR/revise_bad_drop_receiver_consuming.cat" "receiver type does not match contract 'Drop'"
run_check_fail "drop/extra_param" "$FIXTURE_DIR/revise_bad_drop_extra_param.cat" "expected 0 parameters, got 1"
run_check_fail "drop/return" "$FIXTURE_DIR/revise_bad_drop_return.cat" "return type does not match contract 'Drop'"
run_check_fail "drop/missing_method" "$FIXTURE_DIR/revise_bad_drop_missing_method.cat" "missing method 'drop'"
run_check_fail "drop/derive" "$FIXTURE_DIR/revise_bad_drop_derive.cat" "cannot be derived"
run_check_fail "drop/contract_redeclare" "$FIXTURE_DIR/revise_bad_drop_contract_redeclare.cat" "Drop"
run_check_fail "drop/duplicate_impl" "$FIXTURE_DIR/revise_bad_drop_duplicate_impl.cat" "Duplicate method 'Guard.drop'"
run_check_fail "drop/inherent_and_contract" "$FIXTURE_DIR/revise_bad_drop_inherent_and_contract.cat" "Duplicate method 'Guard.drop'"
run_check_fail "drop/whole_self_assign" "$FIXTURE_DIR/revise_bad_drop_whole_self_assign.cat" "cannot be replaced inside its own"
run_check_fail "drop/move_field_out" "$FIXTURE_DIR/revise_bad_drop_move_field_out.cat" "expected Inner"
run_check_fail "drop/copy_out_of_ref" "$FIXTURE_DIR/revise_bad_drop_copy_out_of_ref.cat" "expected Guard"
run_check_fail "drop/use_after_move" "$FIXTURE_DIR/revise_bad_drop_use_after_move.cat" "Use of moved value"
run_check_fail "drop/bound_unsatisfied" "$FIXTURE_DIR/revise_bad_drop_bound_unsatisfied.cat" "does not implement contract 'Drop'"
run_check_fail "drop/double_close" "$FIXTURE_DIR/revise_bad_drop_double_close.cat" "Use of moved value"
run_check_pass "drop/bound_pass" "$FIXTURE_DIR/revise_drop_bound_pass.cat"
run_check_pass "drop/inherent_drop_pass" "$FIXTURE_DIR/revise_drop_inherent_drop_pass.cat"
run_check_pass "pool/basic" "$arena_final_dir/revise_pool_basic.cat"
run_check_pass "pool/field_param" "$arena_final_dir/revise_pool_field_param.cat"
run_check_fail "pool/zero_capacity" "$arena_final_dir/revise_bad_pool_zero_capacity.cat" "Pool capacity must be a positive integer literal"
run_check_fail "pool/missing_capacity" "$arena_final_dir/revise_bad_pool_missing_capacity.cat" "needs a payload type and a compile-time capacity"
run_check_fail "pool/borrowed_payload" "$arena_final_dir/revise_bad_pool_borrowed_payload.cat" "payloads must be owned and cannot borrow"
run_check_fail "pool/alloc_borrowed" "$arena_final_dir/revise_bad_pool_alloc_borrowed.cat" "still borrowed"
run_check_fail "pool/immutable_alloc" "$arena_final_dir/revise_bad_pool_immutable_alloc.cat" "\`alloc\` needs a mutable pool"
# Pool projection places + Vec-element span tutor + chained
# borrow provenance (integration batch 28): mutating a Vec element
# directly names the `.span()` rule and the mutable-span form
# instead of "not `val`" (the owner is `var`); a live borrow
# from a Pool field/Span element or through
# `arena.get(id)[0].get(ref k)` blocks reset; a borrow from an
# owned temporary Vec element stays rejected.
run_check_fail "vec element push names the span rule" \
  "$FIXTURE_DIR/revise_bad_vec_element_push_span_tutor.cat" \
  "cannot borrow a Vec element directly for mutation; Vec elements are borrowed through \`.span()\` first"
run_check_fail "vec element push tutor gives the mutable span form" \
  "$FIXTURE_DIR/revise_bad_vec_element_push_span_tutor.cat" \
  "var elements = owner.span(0, owner.len())"
run_check_fail "vec element pool alloc names the span rule" \
  "$FIXTURE_DIR/revise_bad_vec_element_pool_alloc_span_tutor.cat" \
  "cannot borrow a Vec element directly for mutation"
run_check_fail "vec element set insert names the span rule" \
  "$FIXTURE_DIR/revise_bad_vec_element_set_insert_span_tutor.cat" \
  "cannot borrow a Vec element directly for mutation"
run_check_fail "pool field reset while borrowed is rejected" \
  "$FIXTURE_DIR/revise_bad_pool_field_reset_while_borrowed.cat" \
  "error[CAT0202]"
run_check_fail "pool span element reset while borrowed is rejected" \
  "$FIXTURE_DIR/revise_bad_pool_span_reset_while_borrowed.cat" \
  "error[CAT0202]"
run_check_fail "chained get reset while borrowed is rejected" \
  "$FIXTURE_DIR/revise_bad_chained_get_reset_while_borrowed.cat" \
  "error[CAT0202]"
run_check_fail "temporary vec map get borrow is rejected" \
  "$FIXTURE_DIR/revise_bad_temporary_vec_map_get.cat" \
  "error[CAT0114]: This view refers to a temporary value"
run_check_fail "pool/free" "$arena_final_dir/revise_bad_pool_free.cat" "error[CAT0103]: Type 'Pool' does not provide method 'free'"
run_check_fail "pool/layout_cycle" "$arena_final_dir/revise_bad_pool_layout_cycle.cat" "Owned type layout cycle requires indirection"
# Finite nested generic instantiation is not a layout cycle:
# Wrap[Wrap[T]] expands to a Wrap[T] field and terminates
# (depth 2-4, Vec/Pool payloads, choice payload). The
# expanding definitions Node[T] { next: Node[Vec[T]] } and
# its mutual form have no finite layout and stay named
# CAT0111 at the definition instead of expanding forever.
run_check_pass "nested generic field layout stays accepted" \
  "$FIXTURE_DIR/revise_nested_generic_field_layout.cat"
run_check_fail "expanding generic layout cycle rejected by name" \
  "$FIXTURE_DIR/revise_bad_generic_layout_expanding.cat" \
  "error[CAT0111]: Owned type layout cycle requires indirection: Node[T] -> Node[Vec[T]]"
run_check_fail "mutual expanding generic layout cycle rejected by name" \
  "$FIXTURE_DIR/revise_bad_generic_layout_mutual_expanding.cat" \
  "error[CAT0111]: Owned type layout cycle requires indirection: A[T] -> B[Vec[T]] -> A[Vec[T]]"
run_check_fail "static Pool nested drop payload rejected" \
  "$FIXTURE_DIR/revise_bad_static_pool_nested_drop.cat" \
  "needs drop: payload 'Wrap[Wrap[String]]'"
# Static Pool + take (ratified design decision, 2026-12-21): plain payload
# admitted (drop need follows T), drop payload rejected, direct
# use rejected, take() only on a static with mutating methods.
run_check_pass "pool/static_take" "$arena_final_dir/revise_pool_static_take.cat"
run_check_fail "pool/static_drop_payload" "$arena_final_dir/revise_bad_pool_static_drop_payload.cat" "needs drop: payload 'String'"
run_check_fail "pool/static_direct" "$arena_final_dir/revise_bad_pool_static_direct.cat" "cannot be used directly"
run_check_fail "pool/take_local" "$arena_final_dir/revise_bad_pool_take_local.cat" "is only for a static pool"
run_check_fail "pool/take_scalar" "$arena_final_dir/revise_bad_static_take_scalar.cat" "claims exclusive access"
# Pool[T, N] frontend tracking: HIR carries the type, MIR/LIR carry
# distinct Pool.* builtin tags (native inline lowering executes on
# the default backend, pinned in the direct/default-matrix gates).
count_case
pool_hir="$("$CLAW_EXE" hir "$arena_final_dir/revise_pool_basic.cat")"
if [[ "$pool_hir" != *"var pool: Pool[Node, 4]"* ||
      "$pool_hir" != *"pool.try_get_mut(second : Id[Node]) : Result[ref mut Node, ArenaError]"* ]]; then
  echo "pool HIR did not track Pool[Node, 4] / try_get_mut" >&2
  exit 1
fi
count_case
pool_mir="$("$CLAW_EXE" mir "$arena_final_dir/revise_pool_basic.cat")"
if [[ "$pool_mir" != *"var pool: Pool[revise_pool_basic::Node, 4]"* ||
      "$pool_mir" != *"call pool.alloc"* ||
      "$pool_mir" != *"call pool.try_get_mut"* ||
      "$pool_mir" != *"call pool.reset"* ]]; then
  echo "pool MIR did not track Pool type / method calls" >&2
  exit 1
fi
count_case
pool_lir="$("$CLAW_EXE" lir "$arena_final_dir/revise_pool_basic.cat")"
for pool_tag in Pool.new Pool.alloc Pool.try_alloc Pool.get Pool.get_mut Pool.try_get Pool.try_get_mut Pool.reset Pool.len; do
  if [[ "$pool_lir" != *"hook builtin.$pool_tag"* ]]; then
    echo "pool LIR missing builtin tag $pool_tag" >&2
    exit 1
  fi
done
count_case
static_take_lir="$("$CLAW_EXE" lir "$arena_final_dir/revise_pool_static_take.cat")"
if [[ "$static_take_lir" != *"hook builtin.Pool.take"* ||
      "$static_take_lir" != *"lir.static pool: Pool["* ]]; then
  echo "static take LIR did not track Pool.take / lir.static pool" >&2
  exit 1
fi
# Closure + f-string (PRD section 22 points 10-11): borrow/move
# capture, fn type parameter, Show-checked interpolation without a
# format mini-language. Plain and owned/aggregate borrow
# captures that stay local and owned/aggregate move captures
# execute on the default backend (direct/default-matrix
# gates); escaping borrow closures and owned signatures stay
# staged by name at admission.
closure_fstring_dir="$FIXTURE_DIR/closure_fstring"
run_check_pass "closure/basic" "$closure_fstring_dir/revise_closure_basic.cat"
# Stored closure types: owned `fn(A) -> R` as Vec/Array element,
# Span read, Arena/Pool/Maybe payload checks; native execution
# is pinned by the direct suite's closure-collection case.
run_check_pass "closure/collection" "$closure_fstring_dir/revise_closure_collection.cat"
run_check_pass "fstring/basic" "$closure_fstring_dir/revise_fstring_basic.cat"
run_check_fail "closure/escape_borrowed" "$closure_fstring_dir/revise_bad_closure_escape.cat" "captures by borrow, so it cannot be returned"
run_check_fail "closure/mutate_borrowed" "$closure_fstring_dir/revise_bad_closure_mutate_borrowed.cat" "captures 'total' by borrow, so it cannot assign to it"
# Mutating a borrow capture through a `ref mut self` method, a
# field assignment, or a `ref mut` lend is the same write to the
# capture's storage as assigning to it, and rejects the same way;
# with `move` the capture is the environment slot and persists.
run_check_fail "closure/mutate_borrowed_method" "$closure_fstring_dir/revise_bad_closure_mutate_borrowed_method.cat" "captures 'values' by borrow, so it cannot mutate it"
run_check_fail "closure/mutate_borrowed_field" "$closure_fstring_dir/revise_bad_closure_mutate_borrowed_field.cat" "captures 'counter' by borrow, so it cannot assign to it"
run_check_fail "closure/mutate_borrowed_refmut" "$closure_fstring_dir/revise_bad_closure_mutate_borrowed_refmut.cat" "captures 'values' by borrow, so it cannot assign to it"
run_check_fail "closure/move_reuse" "$closure_fstring_dir/revise_bad_closure_move_reuse.cat" "Use of moved value"
run_check_fail "closure/param_infer" "$closure_fstring_dir/revise_bad_closure_param_infer.cat" "Cannot infer the type of closure parameter 'x'"
run_check_fail "closure/call_arity" "$closure_fstring_dir/revise_bad_closure_call_arity.cat" "expects 1 argument, got 2"
run_check_fail "closure/call_type" "$closure_fstring_dir/revise_bad_closure_call_type.cat" "Argument type mismatch: expected Int32, got Str"
run_check_fail "closure/store_borrowed" "$closure_fstring_dir/revise_bad_closure_store_borrowed.cat" "captures by borrow, so it cannot be stored in field 'f'"
# A closure field called through a temporary receiver checks the
# declared field signature: wrong argument type and arity reject
# instead of typing the call "<unknown>".
run_check_fail "closure/field_bad_arg" "$closure_fstring_dir/revise_closure_field_bad_arg.cat" "Argument type mismatch: expected Int32, got Str"
run_check_fail "closure/field_bad_arity" "$closure_fstring_dir/revise_closure_field_bad_arity.cat" "expects 1 argument, got 2"
run_check_pass "closure/field_share" "$FIXTURE_DIR/revise_closure_field_share"
run_check_fail "closure/field_private" "$FIXTURE_DIR/revise_closure_field_private" "Field 'f' of Holder (from src.holder) is private"
# Closure tail is a return (consume) context, and a closure can be
# called more than once: owned projections and whole captures cannot
# be moved out of the tail, for move and borrow captures alike.
# Parameters are fresh per call but projections still only borrow.
run_check_fail "closure/tail_move_index" "$closure_fstring_dir/revise_bad_closure_tail_move_index.cat" "Indexing borrows the element; it does not move it out."
run_check_fail "closure/tail_borrow_index" "$closure_fstring_dir/revise_bad_closure_tail_borrow_index.cat" "Indexing borrows the element; it does not move it out."
run_check_fail "closure/tail_move_whole" "$closure_fstring_dir/revise_bad_closure_tail_move_whole.cat" "move captured value"
run_check_fail "closure/tail_borrow_whole" "$closure_fstring_dir/revise_bad_closure_tail_borrow_whole.cat" "move captured value"
run_check_fail "closure/tail_move_field" "$closure_fstring_dir/revise_bad_closure_tail_move_field.cat" "Cannot move an owned shape field through projection"
run_check_fail "closure/tail_param_index" "$closure_fstring_dir/revise_bad_closure_tail_param_index.cat" "Indexing borrows the element; it does not move it out."
run_check_fail "closure/tail_param_field" "$closure_fstring_dir/revise_bad_closure_tail_param_field.cat" "Cannot move an owned shape field through projection"
run_check_fail "closure/block_tail_index" "$closure_fstring_dir/revise_bad_closure_block_tail_index.cat" "Indexing borrows the element; it does not move it out."
run_check_pass "closure/tail_owned" "$closure_fstring_dir/revise_closure_tail_owned.cat"
run_check_fail "fstring/format_spec" "$closure_fstring_dir/revise_bad_fstring_format_spec.cat" "no format mini-language"
run_check_fail "fstring/no_show" "$closure_fstring_dir/revise_bad_fstring_no_show.cat" "does not implement \`Show\`"
run_check_fail "fstring/lone_brace" "$closure_fstring_dir/revise_bad_fstring_lone_brace.cat" "Unmatched \`}\` in f-string"
run_check_fail "fstring/empty_expr" "$closure_fstring_dir/revise_bad_fstring_empty_expr.cat" "Empty f-string interpolation"
run_check_fail "fstring/unterminated" "$closure_fstring_dir/revise_bad_fstring_unterminated.cat" "Unterminated f-string"
count_case
closure_hir="$("$CLAW_EXE" hir "$closure_fstring_dir/revise_closure_basic.cat")"
if [[ "$closure_hir" != *"fn(Int32) -> Int32"* ||
      "$closure_hir" != *"captures(factor: Int32)"* ||
      "$closure_hir" != *"move |x: Int32| captures(base: Int32)"* ]]; then
  echo "closure HIR did not track fn type / captures" >&2
  echo "$closure_hir" >&2
  exit 1
fi
count_case
closure_mir="$("$CLAW_EXE" mir "$closure_fstring_dir/revise_closure_basic.cat")"
if [[ "$closure_mir" != *"mir.fn closure#"* ||
      "$closure_mir" != *"[builtin=Closure.call]"* ||
      "$closure_mir" != *"ref mut Int32"* ]]; then
  echo "closure MIR missing outlined body / Closure.call / mutated capture" >&2
  echo "$closure_mir" >&2
  exit 1
fi
count_case
closure_lir="$("$CLAW_EXE" lir "$closure_fstring_dir/revise_closure_basic.cat")"
if [[ "$closure_lir" != *"hook builtin.Closure.create"* ||
      "$closure_lir" != *"hook builtin.Closure.create_move"* ||
      "$closure_lir" != *"hook builtin.Closure.call"* ]]; then
  echo "closure LIR missing Closure.* builtin tags" >&2
  echo "$closure_lir" >&2
  exit 1
fi
count_case
fstring_hir="$("$CLAW_EXE" hir "$closure_fstring_dir/revise_fstring_basic.cat")"
if [[ "$fstring_hir" != *'f"point = {pt : Point}'* ]]; then
  echo "fstring HIR did not track interpolation" >&2
  echo "$fstring_hir" >&2
  exit 1
fi
count_case
fstring_lir="$("$CLAW_EXE" lir "$closure_fstring_dir/revise_fstring_basic.cat")"
if [[ "$fstring_lir" != *"hook builtin.FString.format"* ]]; then
  echo "fstring LIR missing FString.format builtin tag" >&2
  echo "$fstring_lir" >&2
  exit 1
fi
run_check_pass "test_native/revise_operator_overload.cat" "$SCRIPT_DIR/../codegen/native/fixtures/revise_operator_overload.cat"
operator_groups_fixture="$SCRIPT_DIR/../codegen/native/fixtures/revise_operator_groups_ab.cat"
run_check_pass "test_native/revise_operator_groups_ab.cat" "$operator_groups_fixture"
operator_groups_hir="$("$CLAW_EXE" hir "$operator_groups_fixture")"
if [[ "$operator_groups_hir" != *"val arithmetic_precedence: Int32 = (2 + (3 * 4)) : Int32"* ]] ||
   [[ "$operator_groups_hir" != *"val subtraction_left_assoc: Int32 = ((10 - 3) - 2) : Int32"* ]] ||
   [[ "$operator_groups_hir" != *"val logical_precedence: Bool = (true or (false and observe(false : Bool))) : Bool"* ]] ||
   [[ "$operator_groups_hir" != *"val negated: Bool = (not false) : Bool"* ]]; then
  echo "operator A-B HIR did not preserve the approved precedence and associativity" >&2
  exit 1
fi
if [[ "$operator_groups_hir" != *"val comparisons: Bool = ((((((1 + (2 * 3)) == 7) and (2 <= 2)) and (3 > 2)) and (3 >= 3)) and (4 != 5)) : Bool"* ]]; then
  echo "comparison HIR did not place arithmetic before comparison and and" >&2
  exit 1
fi
run_check_fail "test_frontend/revise_bad_operator_comparison_chain.cat" "$FIXTURE_DIR/revise_bad_operator_comparison_chain.cat" "non-associative; combine comparisons with"
run_check_fail "test_frontend/revise_bad_operator_not_operand.cat" "$FIXTURE_DIR/revise_bad_operator_not_operand.cat" "Unary operator 'not' requires Bool"
run_check_fail "test_frontend/revise_bad_operator_logical_operand.cat" "$FIXTURE_DIR/revise_bad_operator_logical_operand.cat" "Logical operator 'and' requires Bool operands"
run_check_fail "test_frontend/revise_bad_operator_modulo_float.cat" "$FIXTURE_DIR/revise_bad_operator_modulo_float.cat" "Modulo operator '%' requires integer operands"
run_check_pass "overflow checked/wrapping/saturating methods (PRD section 22 point 13)" "$FIXTURE_DIR/revise_overflow_checked_methods.cat"
run_check_fail "test_frontend/revise_bad_checked_float_receiver.cat" "$FIXTURE_DIR/revise_bad_checked_float_receiver.cat" "is only available on integer types"
run_check_fail "test_frontend/revise_bad_checked_arg_type.cat" "$FIXTURE_DIR/revise_bad_checked_arg_type.cat" "checked_add"
run_check_fail "test_frontend/revise_bad_operator_compound_uninitialized.cat" "$FIXTURE_DIR/revise_bad_operator_compound_uninitialized.cat" "Use of uninitialized value -> count"
run_check_fail "test_frontend/revise_bad_operator_compound_immutable.cat" "$FIXTURE_DIR/revise_bad_operator_compound_immutable.cat" "Cannot assign to immutable binding: count"
short_circuit_ownership_fixture="$SCRIPT_DIR/../codegen/native/fixtures/revise_operator_short_circuit_ownership.cat"
run_check_pass "test_native/revise_operator_short_circuit_ownership.cat" "$short_circuit_ownership_fixture"
short_circuit_ownership_mir="$("$CLAW_EXE" mir "$short_circuit_ownership_fixture")"
if [[ "$short_circuit_ownership_mir" != *"drop anchor : Anchor[String]"* ]]; then
  echo "short-circuit ownership MIR did not retain the caller's Anchor drop" >&2
  exit 1
fi
run_check_fail "test_frontend/revise_bad_operator_conditional_move.cat" "$FIXTURE_DIR/revise_bad_operator_conditional_move.cat" "may conditionally move owned value"
float_unary_fixture="$SCRIPT_DIR/../codegen/native/fixtures/revise_float64_unary_negation.cat"
run_check_pass "test_native/revise_float64_unary_negation.cat" "$float_unary_fixture"
float_unary_mir="$("$CLAW_EXE" mir "$float_unary_fixture")"
if [[ "$float_unary_mir" != *"neg value : Float64"* ]]; then
  echo "Float64 unary MIR did not retain an explicit unary negation" >&2
  exit 1
fi
run_check_pass "test_native/revise_int32_min_literal.cat" "$SCRIPT_DIR/../codegen/native/fixtures/revise_int32_min_literal.cat"
run_check_fail "test_frontend/revise_bad_numeric_literal_positive_int32_boundary.cat" "$FIXTURE_DIR/revise_bad_numeric_literal_positive_int32_boundary.cat" "does not fit target type Int32"
field_uninitialized_fixture="$FIXTURE_DIR/revise_bad_operator_compound_field_uninitialized.cat"
echo "[check/fail] test_frontend/revise_bad_operator_compound_field_uninitialized.cat"
if field_uninitialized_output="$("$CLAW_EXE" check "$field_uninitialized_fixture" 2>&1)"; then
  echo "expected field compound assignment on uninitialized storage to fail" >&2
  exit 1
fi
field_uninitialized_count="$(grep -Fc "Use of uninitialized value -> meter" <<<"$field_uninitialized_output" || true)"
if [[ "$field_uninitialized_count" != "1" ]]; then
  echo "field compound assignment expected one uninitialized diagnostic, got $field_uninitialized_count" >&2
  echo "$field_uninitialized_output" >&2
  exit 1
fi
run_check_fail "test_frontend/revise_bad_contract.cat" "$FIXTURE_DIR/revise_bad_contract.cat" "receiver type does not match contract"


TEMP_DIR="$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/claw-frontend.XXXXXX" 2>/dev/null || true)"
trap 'if [[ -n "$TEMP_DIR" ]]; then rm -rf -- "$TEMP_DIR"; fi' EXIT

if [[ ! -d "$TEMP_DIR" ]]; then
  printf 'MSYS mktemp returned a missing directory %q; retrying under %q\n' "$TEMP_DIR" "$SCRIPT_DIR" >&2
  TEMP_DIR="$(/usr/bin/mktemp -d "$SCRIPT_DIR/.frontend.XXXXXX")"
fi
if [[ ! -d "$TEMP_DIR" ]]; then
  printf 'frontend test temporary directory does not exist: %q\n' "$TEMP_DIR" >&2
  exit 1
fi

cat > "$TEMP_DIR/legacy_hold.cat" <<'EOF'
fn main() {
    hold value = 1
}
EOF
run_check_fail "legacy hold" "$TEMP_DIR/legacy_hold.cat" "error["

cat > "$TEMP_DIR/legacy_slot.cat" <<'EOF'
fn main() {
    slot value = 1
}
EOF
run_check_fail "legacy slot" "$TEMP_DIR/legacy_slot.cat" "error["

cat > "$TEMP_DIR/legacy_give.cat" <<'EOF'
fn main() -> Int32 {
    give 0
}
EOF
run_check_fail "legacy give" "$TEMP_DIR/legacy_give.cat" "error["

cat > "$TEMP_DIR/legacy_look.cat" <<'EOF'
fn show(text: look Str) {
    println(text)
}

fn main() {}
EOF
run_check_fail "legacy look" "$TEMP_DIR/legacy_look.cat" "error["

cat > "$TEMP_DIR/legacy_edit.cat" <<'EOF'
fn clear(text: edit Str) {
    println(text)
}

fn main() {}
EOF
run_check_fail "legacy edit" "$TEMP_DIR/legacy_edit.cat" "error["

cat > "$TEMP_DIR/legacy_when.cat" <<'EOF'
fn main() {
    when true {
    }
}
EOF
run_check_fail "legacy when" "$TEMP_DIR/legacy_when.cat" "error["

cat > "$TEMP_DIR/legacy_otherwise.cat" <<'EOF'
fn main() {
    if true {
    } otherwise {
    }
}
EOF
run_check_fail "legacy otherwise" "$TEMP_DIR/legacy_otherwise.cat" "error["

cat > "$TEMP_DIR/legacy_realm.cat" <<'EOF'
realm old.main

fn main() {}
EOF
cat > "$TEMP_DIR/cast_as.cat" <<'EOF'
fn main() -> Int32 {
    val y: Float64 = 3.9
    println(y as Int32)
    return 0
}
EOF
run_check_pass "as cast" "$TEMP_DIR/cast_as.cat"
cat > "$TEMP_DIR/cast_bad.cat" <<'EOF'
fn main() -> Int32 {
    val y: Int32 = 3
    println(y as Char)
    return 0
}
EOF
run_check_fail "as cast to Char" "$TEMP_DIR/cast_bad.cat" "casting target must be a numeric type"
run_check_fail "legacy realm" "$TEMP_DIR/legacy_realm.cat" "error["

# Generic application in the current design is bracket form
# (Box[T]). The ratified design decision excepted `of` from legacy removal on
# 2026-12-20: it may still be used with usage adjusted to the
# current design, so this suite no longer pins `of` as rejected;
# the adjusted surface form is an open design decision.
cat > "$TEMP_DIR/generic_bracket.cat" <<'EOF'
choice Box[T] {
    full(T)
}

fn main() {}
EOF
run_check_pass "generic bracket form" "$TEMP_DIR/generic_bracket.cat"

cat > "$TEMP_DIR/legacy_lift.cat" <<'EOF'
choice Result[T, E] {
    Ok(T)
    Fail(E)
}
fn load() -> Result[Int32, String] {
    lift Ok(1) as value fail issue {
        return Fail(issue)
    }
    return Ok(value)
}
fn main() {}
EOF
run_check_fail "legacy lift" "$TEMP_DIR/legacy_lift.cat" "error["

cat > "$TEMP_DIR/legacy_link.cat" <<'EOF'
link core.io
fn main() {}
EOF
run_check_fail "legacy link import" "$TEMP_DIR/legacy_link.cat" "error["
# `Bytes` left this legacy list in i66: it is now the confined
# `raw Bytes` foreign borrow spelling, rejected bare by name
# (foreign_c/i66_bytes_bare_param), not an unknown type.
for legacy_type in Text Rune Byte Bits8 Bits16 Bits32 Bits64 Bits128 ISize; do
  legacy_type_file="$TEMP_DIR/legacy_type_${legacy_type}.cat"
  cat > "$legacy_type_file" <<EOF
fn accepts(value: ${legacy_type}) {}
fn main() {}
EOF
  run_check_fail "legacy type ${legacy_type}" "$legacy_type_file" "Unknown type: ${legacy_type}"
done

run_check_pass "test_frontend/revise_operator_index_compound.cat" \
  "$FIXTURE_DIR/revise_operator_index_compound.cat"
run_check_fail "test_frontend/revise_bad_operator_index_compound_immutable.cat" \
  "$FIXTURE_DIR/revise_bad_operator_index_compound_immutable.cat" \
  "Index assignment requires mutable storage or a ref mut view."
run_check_fail "test_frontend/revise_bad_operator_str_index_literal.cat" \
  "$FIXTURE_DIR/revise_bad_operator_str_index_literal.cat" \
  "Indexed assignment is not supported for Str: text is UTF-8 and cannot be indexed by an integer."
run_check_fail "test_frontend/revise_bad_operator_str_index_owned.cat" \
  "$FIXTURE_DIR/revise_bad_operator_str_index_owned.cat" \
  "Indexed assignment is not supported for Str: text is UTF-8 and cannot be indexed by an integer."
run_check_pass "PRD §11 integer radix, separators, exact suffixes, Int128/UInt128, decimal and tight-range regressions" "$FIXTURE_DIR/revise_integer_radix_literals.cat"
run_check_fail "empty hexadecimal literal" "$FIXTURE_DIR/revise_bad_integer_empty_radix.cat" "Malformed integer literal"
run_check_fail "invalid binary digit" "$FIXTURE_DIR/revise_bad_integer_binary_digit.cat" "Malformed integer literal"
run_check_fail "invalid octal digit" "$FIXTURE_DIR/revise_bad_integer_octal_digit.cat" "Malformed integer literal"
run_check_fail "separator immediately after radix prefix" "$FIXTURE_DIR/revise_bad_integer_radix_separator.cat" "Malformed integer literal"
run_check_fail "repeated decimal separators" "$FIXTURE_DIR/revise_bad_integer_repeated_separator.cat" "Malformed integer literal"
run_check_fail "trailing decimal separator" "$FIXTURE_DIR/revise_bad_integer_trailing_separator.cat" "Malformed integer literal"
run_check_fail "unknown suffix-like radix tail is not accepted" "$FIXTURE_DIR/revise_bad_integer_unknown_suffix.cat" "Malformed integer literal"
run_check_pass "case-insensitive numeric suffixes and hex separator disambiguation" "$SCRIPT_DIR/../codegen/native/fixtures/revise_builtin_type_case.cat"
case_numeric_hir_output="$($CLAW_EXE hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_builtin_type_case.cat")"
if [[ "$case_numeric_hir_output" != *"alias_int: Int64 = 64_iNt : Int64"* ||
      "$case_numeric_hir_output" != *"alias_uint: UInt64 = 99_uInT : UInt64"* ||
      "$case_numeric_hir_output" != *"alias_float: Float64 = 4.5_fLoAt : Float64"* ||
      "$case_numeric_hir_output" != *"contextual_array: Array[Int32, 2]"* ]]; then
  echo "numeric suffixes, aliases, or context-typed Array elements lost canonical internal types" >&2
  echo "$case_numeric_hir_output" >&2
  exit 1
fi
run_check_fail "inferred integer exceeding Int32 default" "$FIXTURE_DIR/revise_bad_integer_inferred_int32_overflow.cat" "does not fit target type Int32"
run_check_fail "positive Int8 radix overflow" "$FIXTURE_DIR/revise_bad_integer_int8_overflow.cat" "does not fit target type Int8"
run_check_fail "negative Int8 radix underflow" "$FIXTURE_DIR/revise_bad_integer_int8_underflow.cat" "does not fit target type Int8"
run_check_fail "inferred integer exceeding Int32 inside pick value" "$FIXTURE_DIR/revise_bad_integer_inferred_pick_overflow.cat" "does not fit target type Int32"
run_check_fail "UInt128 radix overflow" "$FIXTURE_DIR/revise_bad_integer_uint128_overflow.cat" "does not fit target type UInt128"
run_check_fail "inferred integer exceeding Int32 inside if value" "$FIXTURE_DIR/revise_bad_integer_inferred_branch_overflow.cat" "does not fit target type Int32"
run_check_fail "inferred integer exceeding Int32 inside tuple" "$FIXTURE_DIR/revise_bad_integer_inferred_tuple_overflow.cat" "does not fit target type Int32"
run_check_fail "repeated float separators" "$FIXTURE_DIR/revise_bad_float_repeated_separator.cat" "Malformed float literal"
run_check_pass "integer-to-Char accepts scalar boundaries and rejects no valid values" \
  "$FIXTURE_DIR/revise_integer_char_scalar_boundaries.cat"
run_check_fail "typed Char rejects surrogate integer literals" \
  "$FIXTURE_DIR/revise_bad_integer_char_typed_surrogate.cat" \
  "does not fit target type Char."
run_check_fail "_Char suffix rejects surrogate integer literals" \
  "$FIXTURE_DIR/revise_bad_integer_char_suffix_surrogate.cat" \
  "does not fit target type Char."
run_check_fail "static Char rejects surrogate integer initializers" \
  "$FIXTURE_DIR/revise_bad_integer_char_static_surrogate.cat" \
  "does not fit target type Char."
run_check_fail "integer-to-Char rejects values above U+10FFFF" \
  "$FIXTURE_DIR/revise_bad_integer_char_out_of_range.cat" \
  "does not fit target type Char."
run_check_pass "PRD §11 Char Unicode scalars, UTF-8, escapes, and scalar boundaries" \
  "$FIXTURE_DIR/revise_char_literals.cat"
run_check_pass "PRD §12 ordinary string escapes match the Char escape contract" \
  "$FIXTURE_DIR/revise_string_escapes.cat"
run_check_fail "unknown ordinary string escape" \
  "$FIXTURE_DIR/revise_bad_string_unknown_escape.cat" \
  "Unknown escape sequence in string literal."
run_check_fail "empty Unicode ordinary string escape" \
  "$FIXTURE_DIR/revise_bad_string_unicode_empty.cat" \
  "Malformed Unicode escape in string literal."
run_check_fail "malformed Unicode ordinary string escape" \
  "$FIXTURE_DIR/revise_bad_string_unicode_malformed.cat" \
  "Malformed Unicode escape in string literal."
run_check_fail "Unicode ordinary string escape without closing brace" \
  "$FIXTURE_DIR/revise_bad_string_unicode_missing_brace.cat" \
  "Malformed Unicode escape in string literal."
run_check_fail "surrogate ordinary string escape" \
  "$FIXTURE_DIR/revise_bad_string_surrogate.cat" \
  "Unicode escape is not a valid Unicode scalar value."
run_check_fail "ordinary string escape above U+10FFFF" \
  "$FIXTURE_DIR/revise_bad_string_out_of_range.cat" \
  "Unicode escape is not a valid Unicode scalar value."
run_check_fail "terminal backslash in ordinary string" \
  "$FIXTURE_DIR/revise_bad_string_terminal_backslash.cat" \
  "Malformed escape sequence in string literal."
run_check_fail "unterminated ordinary string" \
  "$FIXTURE_DIR/revise_bad_string_unterminated.cat" \
  "Unterminated string literal"
run_check_fail "ordinary string cannot cross a raw newline" \
  "$FIXTURE_DIR/revise_bad_string_raw_newline.cat" \
  "Unterminated string literal"
run_check_fail "empty character literal" \
  "$FIXTURE_DIR/revise_bad_char_empty.cat" \
  "Character literal must contain exactly one Unicode scalar value."
run_check_fail "multiple-scalar character literal" \
  "$FIXTURE_DIR/revise_bad_char_multiple.cat" \
  "Character literal must contain exactly one Unicode scalar value."
run_check_fail "unknown character escape" \
  "$FIXTURE_DIR/revise_bad_char_escape.cat" \
  "Unknown escape sequence in character literal."
run_check_fail "malformed Unicode character escape" \
  "$FIXTURE_DIR/revise_bad_char_unicode_escape.cat" \
  "Malformed Unicode escape in character literal."
run_check_fail "surrogate character escape" \
  "$FIXTURE_DIR/revise_bad_char_surrogate.cat" \
  "Unicode escape is not a valid Unicode scalar value."
run_check_fail "character escape above U+10FFFF" \
  "$FIXTURE_DIR/revise_bad_char_out_of_range.cat" \
  "Unicode escape is not a valid Unicode scalar value."
run_check_fail "unterminated character literal" \
  "$FIXTURE_DIR/revise_bad_char_unterminated.cat" \
  "Unterminated character literal."
while read -r invalid_utf8_case invalid_utf8_hex; do
  char_invalid_utf8="$TEMP_DIR/revise_bad_char_invalid_utf8_${invalid_utf8_case}.cat"
  python3 - "$char_invalid_utf8" "$invalid_utf8_hex" <<'PY'
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
raw_bytes = bytes.fromhex(sys.argv[2])
path.write_bytes(b"fn main() {\n    val bad = '" + raw_bytes + b"'\n}\n")
PY
  run_check_fail "invalid UTF-8 character literal ($invalid_utf8_case)" \
    "$char_invalid_utf8" \
    "Invalid UTF-8 in character literal."
done <<'EOF'
illegal_lead ff
overlong_two_byte c080
overlong_three_byte e08080
truncated_two_byte c2
truncated_three_byte e282
invalid_continuation e228a1
surrogate_encoding eda080
above_unicode_max f4908080
EOF
char_span_output=""
if char_span_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_bad_char_empty.cat" 2>&1)"; then
  echo "empty character literal unexpectedly passed span check" >&2
  exit 1
fi
if [[ "$char_span_output" != *"revise_bad_char_empty.cat:2:15"* ]]; then
  echo "character-literal diagnostic did not preserve its source span:" >&2
  echo "$char_span_output" >&2
  exit 1
fi
string_span_output=""
if string_span_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_bad_string_unknown_escape.cat" 2>&1)"; then
  echo "unknown string escape unexpectedly passed span check" >&2
  exit 1
fi
if [[ "$string_span_output" != *"revise_bad_string_unknown_escape.cat:2:20"* || "$string_span_output" != *"^^^^^^"* ]]; then
  echo "string-literal diagnostic did not preserve its UTF-8 byte span:" >&2
  echo "$string_span_output" >&2
  exit 1
fi
char_hir_output="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_char_literals.cat")"
for expected_char_value in "65 : Char" "233 : Char" "128512 : Char" "1114111 : Char"; do
  if [[ "$char_hir_output" != *"$expected_char_value"* ]]; then
    echo "Char HIR did not preserve scalar value/type '$expected_char_value'" >&2
    echo "$char_hir_output" >&2
    exit 1
  fi
done

run_check_pass "Str Range[Int32] indexing, get Maybe provenance, and UTF-8 boundaries" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_str_range_views.cat"
run_check_fail "String unknown sub-view method gets generic text tutor" \
  "$FIXTURE_DIR/revise_bad_string_subview_method.cat" "take a byte-range view"
run_check_fail "Maybe[Str] from Str.get cannot escape a local receiver" \
  "$FIXTURE_DIR/revise_bad_str_range_local_return.cat" \
  "Returned ref value must come from one of the function's ref parameters."
run_check_pass "fixed Array[Int32,N] inference, annotations, indexing, and scans" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_fixed_array.cat"
run_check_pass "fixed Array[UInt8,N] inferred/typed literals, indexing, and scans" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_fixed_array_uint8.cat"
run_check_pass "fixed-array radix length and valid digit separators" \
  "$FIXTURE_DIR/revise_fixed_array_length_formats.cat"
run_check_fail "repeated separators in fixed-array length" \
  "$FIXTURE_DIR/revise_bad_fixed_array_repeated_separator.cat" \
  "Fixed Array length must be a positive integer literal"
run_check_fail "suffix in fixed-array length remains unsupported" \
  "$FIXTURE_DIR/revise_bad_fixed_array_suffix.cat" \
  "Fixed Array length must be a positive integer literal"
run_check_fail "fixed-array byte-size overflow is rejected during type resolution" \
  "$FIXTURE_DIR/revise_bad_fixed_array_size_overflow.cat" \
  "Fixed Array byte size overflows the target size limit"
run_check_fail "fixed Array[String, N] byte-size overflow uses the real 24-byte element stride" \
  "$FIXTURE_DIR/revise_bad_fixed_array_string_size_overflow.cat" \
  "stores 18446744073709551615 elements of 'String' inline at 24 bytes each"
run_check_fail "fixed Array[Int64, N] byte-size overflow uses the real 8-byte element stride" \
  "$FIXTURE_DIR/revise_bad_fixed_array_int64_size_overflow.cat" \
  "stores 2305843009213693952 elements of 'Int64' inline at 8 bytes each"
run_check_fail "fixed Array[Pair, N] byte-size overflow resolves the shape layout declared later" \
  "$FIXTURE_DIR/revise_bad_fixed_array_shape_size_overflow.cat" \
  "stores 1152921504606846976 elements of 'Pair' inline at 16 bytes each"
run_check_fail "nested fixed Array byte-size overflow uses the inner array stride" \
  "$FIXTURE_DIR/revise_bad_fixed_array_nested_size_overflow.cat" \
  "stores 576460752303423488 elements of 'Array[Int64, 4]' inline at 32 bytes each"
run_check_fail "fixed Array[Maybe[Int64], N] byte-size overflow resolves the choice layout" \
  "$FIXTURE_DIR/revise_bad_fixed_array_maybe_size_overflow.cat" \
  "stores 1152921504606846976 elements of 'Maybe[Int64]' inline at 16 bytes each"
run_check_pass "largest legal fixed Array lengths at the byte-size boundary still check" \
  "$FIXTURE_DIR/revise_fixed_array_size_boundary.cat"
run_check_fail "heterogeneous fixed-array elements" "$FIXTURE_DIR/revise_bad_fixed_array_heterogeneous.cat" \
  "borrowed element type 'Str' cannot be stored"
run_check_fail "fixed-array annotation length mismatch" "$FIXTURE_DIR/revise_bad_fixed_array_length_mismatch.cat" \
  "Array literal has 3 elements, but the expected type is Array[Int32, 2]."
run_check_pass "Unit Array elements check" "$FIXTURE_DIR/revise_fixed_array_unit_element.cat"
run_check_fail "Float128 Array element remains staged" \
  "$FIXTURE_DIR/revise_bad_fixed_array_unsupported_element.cat" \
  "Array element type 'Float128' is staged"
run_check_fail "typed UInt8 fixed-array literal rejects values above 255" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_overflow.cat" \
  "Integer literal '256' does not fit target type UInt8"
run_check_fail "inferred UInt8 fixed-array literal validates unsuffixed values" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_inferred_overflow.cat" \
  "Integer literal '256' does not fit target type UInt8"
run_check_fail "UInt8 fixed-array literal rejects mixed element types" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_mixed.cat" \
  "Fixed Array literal elements must have type UInt8; got Int32"
run_check_fail "UInt8 fixed-array annotation length mismatch" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_length.cat" \
  "Array literal has 3 elements, but the expected type is Array[UInt8, 2]."
run_check_fail "UInt8 fixed-array type length integer overflow" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_length_overflow.cat" \
  "Fixed Array length must be a positive integer literal"
run_check_fail "zero-size and empty UInt8 fixed arrays remain unsupported" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_zero_length.cat" \
  "Fixed Array length must be a positive integer literal"
run_check_fail "zero-size and empty fixed arrays" "$FIXTURE_DIR/revise_bad_fixed_array_zero_length.cat" \
  "Fixed Array length must be a positive integer literal"
run_check_fail "empty inferred fixed-array literal" "$FIXTURE_DIR/revise_bad_fixed_array_empty_literal.cat" \
  "Array literal must contain at least one element"
run_check_fail "signed fixed-array index" "$FIXTURE_DIR/revise_bad_fixed_array_signed_index.cat" \
  "Index expression must have type USize, got Int32"
run_check_fail "negative fixed-array index literal" "$FIXTURE_DIR/revise_bad_fixed_array_negative_index.cat" \
  "Fixed Array index cannot be a negative integer literal."
run_check_pass "nested fixed arrays check (unrestricted element T)" "$FIXTURE_DIR/revise_bad_fixed_array_nested.cat"
run_check_pass "nested UInt8 fixed arrays check" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_nested.cat"
run_check_fail "global fixed arrays remain out of scope" "$FIXTURE_DIR/revise_bad_fixed_array_global.cat" \
  "Global fixed Array values are out of scope"
run_check_fail "global UInt8 fixed arrays remain out of scope" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_global.cat" \
  "Global fixed Array values are out of scope"
run_check_pass "plain indexed assignment mutates local fixed Array[Int32,N] and Array[UInt8,N]" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_fixed_array_index_assignment.cat"
run_check_fail "fixed-array element assignment through val remains rejected" \
  "$FIXTURE_DIR/revise_bad_fixed_array_index_assignment_immutable.cat" \
  'Array element assignment requires mutable storage or a ref mut view'
run_check_fail "fixed-array element assignment through a by-value parameter remains rejected" \
  "$FIXTURE_DIR/revise_bad_fixed_array_index_assignment_parameter.cat" \
  'Array element assignment requires mutable storage or a ref mut view'
run_check_fail "fixed-array assignment still requires a USize index" \
  "$FIXTURE_DIR/revise_bad_fixed_array_index_assignment_index_type.cat" \
  "Index expression must have type USize, got Int32"
run_check_fail "fixed-array assignment rejects a mismatched element value type" \
  "$FIXTURE_DIR/revise_bad_fixed_array_index_assignment_value_type.cat" \
  "Assigned value type mismatch for index access: expected Int32, got UInt8"
run_check_fail "UInt8 indexed assignment rejects out-of-range unsuffixed value" \
  "$FIXTURE_DIR/revise_bad_fixed_array_index_assignment_uint8_overflow.cat" \
  "Integer literal '256' does not fit target type UInt8"
run_check_fail "UInt8 indexed assignment rejects out-of-range suffixed value" \
  "$FIXTURE_DIR/revise_bad_fixed_array_index_assignment_uint8_suffix_overflow.cat" \
  "Integer literal '256' does not fit target type UInt8"
run_check_fail "fixed-array compound assignment requires mutable storage" \
  "$FIXTURE_DIR/revise_bad_fixed_array_element_assignment.cat" \
  "Array element assignment requires mutable storage or a ref mut view"
run_check_fail "UInt8 fixed-array compound assignment requires mutable storage" \
  "$FIXTURE_DIR/revise_bad_fixed_array_uint8_element_assignment.cat" \
  "Array element assignment requires mutable storage or a ref mut view"
run_check_pass "Array/Vec compound indexed assignment checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_array_vec_compound_assign.cat"
run_check_fail "compound assignment on an owned Array element is rejected by name" \
  "$FIXTURE_DIR/revise_bad_array_compound_owned_element.cat" \
  "Compound assignment '+=' requires a numeric target"
run_check_fail "compound assignment on a Char Array element is rejected by name" \
  "$FIXTURE_DIR/revise_bad_array_compound_char_element.cat" \
  "Compound assignment '+=' on Char is not supported"
run_check_fail "compound assignment through a shared ref Array is rejected" \
  "$FIXTURE_DIR/revise_bad_array_compound_shared_ref.cat" \
  "Array element assignment requires mutable storage or a ref mut view"
run_check_fail "compound assignment while the Array is borrowed is rejected" \
  "$FIXTURE_DIR/revise_bad_array_compound_borrowed.cat" \
  "Cannot mutate \`values[]\` while \`values\` is still borrowed"
run_check_fail "compound assignment reads an uninitialized Array" \
  "$FIXTURE_DIR/revise_bad_array_compound_uninitialized.cat" \
  "Use of uninitialized value -> values"

run_check_pass "fixed Array[Int32,5] aggregate return and parameter" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_fixed_array_large.cat"


run_check_pass "Str/String aliases and owned/borrowed native acceptance" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_string_owner.cat"
run_check_pass "branch-local Str borrow ends before owner move" \
  "$FIXTURE_DIR/revise_str_branch_local_borrow.cat"
run_check_fail "local String owner cannot escape through Str return" \
  "$FIXTURE_DIR/revise_bad_str_local_return.cat" \
  "= help: return a view derived from a ref parameter"
run_check_fail "normal shapes cannot store borrowed Str fields" \
  "$FIXTURE_DIR/revise_bad_str_borrowed_field.cat" \
  '= help: use `String` for owned text'
run_check_fail "generic Result cannot store a borrowed Str payload" \
  "$FIXTURE_DIR/revise_bad_str_result_payload.cat" \
  "= help:"
run_check_fail "generic Vec cannot store borrowed Str" \
  "$FIXTURE_DIR/revise_bad_str_generic_storage.cat" \
  "= help:"
run_check_fail "generic normal shape cannot store borrowed Str" \
  "$FIXTURE_DIR/revise_bad_str_generic_shape_storage.cat" \
  "= help:"
run_check_fail "owner cannot be moved while its Str view is live" \
  "$FIXTURE_DIR/revise_bad_str_owner_move.cat" \
  "= help: end the view's scope before moving or replacing its owner."
run_check_fail "view cannot be assigned outside the owner's scope" \
  "$FIXTURE_DIR/revise_bad_str_view_escape.cat" \
  '= help:'
run_check_fail "owner cannot be shadowed while its Str view is live" \
  "$FIXTURE_DIR/revise_bad_str_owner_shadow.cat" \
  '= help:'
run_check_fail "Str literal does not implicitly allocate an owned String" \
  "$FIXTURE_DIR/revise_bad_string_implicit_copy.cat" \
  '= help: use `str.to_string()` when an owned copy is required.'
run_check_pass "Vec[String] checks (unrestricted element T)" \
  "$FIXTURE_DIR/revise_bad_string_container_storage.cat"
run_check_pass "Queue[String] checks (unrestricted element T)" \
  "$FIXTURE_DIR/revise_bad_string_queue_storage.cat"
run_check_fail "copied Str alias keeps the original String borrowed" \
  "$FIXTURE_DIR/revise_bad_str_view_alias_move.cat" \
  '= help:'
run_check_fail "borrow remains live across branch merge" \
  "$FIXTURE_DIR/revise_bad_str_branch_owner_move.cat" \
  '= help:'
run_check_fail "Maybe[Str] cannot return a view of a local owner" \
  "$FIXTURE_DIR/revise_bad_str_maybe_return.cat" \
  "= help:"
run_check_fail "String.from rejects an unratified integer source by name" \
  "$FIXTURE_DIR/revise_bad_string_from_non_str.cat" \
  'no such source is ratified yet, so it does not accept `integer literal`'
run_check_fail "mixed static and parameter Str returns retain caller borrow" \
  "$FIXTURE_DIR/revise_bad_string_mixed_static_borrow_return.cat" \
  '= help:'
run_check_fail "owned choice payload cannot be picked from a projection" \
  "$FIXTURE_DIR/revise_bad_str_owned_choice_projection.cat" \
  '= help:'

# Maturity (15 Des 2026): surfaces that used to pass check and then
# fail, or silently misbehave, in a backend are rejected in sema with
# a source span.
run_check_fail "scan over Maybe is not a supported iterable" \
  "$FIXTURE_DIR/revise_bad_maturity_scan_maybe.cat" \
  "scan iterable type 'Maybe[Int32]' is not a supported iterable"
run_check_fail "Bool ordering comparison is not supported" \
  "$FIXTURE_DIR/revise_bad_maturity_bool_ordering.cat" \
  "Comparison '<' on type 'Bool' is not supported"
run_check_fail "String equality comparison is not supported" \
  "$FIXTURE_DIR/revise_bad_maturity_string_equality.cat" \
  "Comparison '==' on type 'String' is not supported"
run_check_fail "Char arithmetic is not supported" \
  "$FIXTURE_DIR/revise_bad_maturity_char_arithmetic.cat" \
  "Arithmetic operator '+' on Char is not supported"
run_check_pass "Unit binding is a stored value" \
  "$FIXTURE_DIR/scalar_final/revise_unit_binding.cat"
run_check_fail "Span equality comparison is not supported" \
  "$FIXTURE_DIR/revise_bad_maturity_span_equality.cat" \
  "Comparison '==' on type 'Span[Int32]' is not supported"
run_check_fail "Span of a local array cannot escape by return" \
  "$FIXTURE_DIR/revise_bad_maturity_span_escape.cat" \
  "Returned ref value must come from one of the function's ref parameters"
run_check_fail "static String is not a supported static type" \
  "$FIXTURE_DIR/revise_bad_maturity_static_string.cat" \
  "is not a supported static type"

# Semantic audit (18 Des 2026): duplicate/unknown/builtin implements
# surfaces used to pass check and fail in a backend (or be silently
# shadowed); Char.from requires UInt32 (PRD section 20).
run_check_fail "duplicate method definition is rejected" \
  "$FIXTURE_DIR/revise_bad_duplicate_method.cat" \
  "Duplicate method 'S.get'"
run_check_fail "duplicate contract method is rejected" \
  "$FIXTURE_DIR/revise_bad_duplicate_contract_method.cat" \
  "Duplicate method 'get' in contract 'C'"
run_check_fail "implements for unknown type is rejected" \
  "$FIXTURE_DIR/revise_bad_implements_unknown.cat" \
  "Unknown type 'Nope' in implements declaration"
run_check_fail "implements for built-in type is rejected" \
  "$FIXTURE_DIR/revise_bad_implements_builtin.cat" \
  "Cannot implement methods for built-in type 'String'"
run_check_fail "Char.from requires UInt32" \
  "$FIXTURE_DIR/revise_bad_char_from_arg.cat" \
  "Char.from(n) requires UInt32"
run_check_pass "test_native/revise_float_nan_cast_char_from.cat" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_float_nan_cast_char_from.cat"

# Semantic audit jalur D (18 Des 2026): picking/trying an owned payload
# out of a borrowed Result/Maybe/choice double-freed at runtime; a Unit
# tuple element bypassed the stored-Unit rule; nested field assignment
# silently lost the write on the legacy path; rebinding a ref mut view
# stored through the old borrow. All are spanned semantic errors now,
# while a field and method sharing a name resolve by context.
# Pick-ref owned payload (25 Des 2026): a pick over a borrowed
# scrutinee no longer moves the payload out -- an owned-containing
# payload binds as a read-only `ref payload` view of the owner's
# slot (plain payloads copy, wildcard drops nothing), so the two
# pick forms below pass and only `try` over a borrowed owned
# payload stays rejected. Moving, returning, storing, or mutating
# through the binding, lending it as `ref mut`, mutating the owner
# while the binding is live (including writing through the
# scrutinee itself), escaping it from a local owner, and a
# non-exhaustive borrowed pick all stay rejected with a tutor.
run_check_pass "pick owned payload from borrowed Result binds ref payload" \
  "$FIXTURE_DIR/revise_pick_ref_owned_payload.cat"
run_check_pass "pick value owned payload from borrowed Maybe binds ref payload" \
  "$FIXTURE_DIR/revise_pick_ref_owned_payload_expr.cat"
run_check_fail "pick ref binding cannot move out as owned" \
  "$FIXTURE_DIR/revise_bad_pick_ref_move_out.cat" \
  "expected String, got ref String"
run_check_fail "pick ref binding cannot return as owned" \
  "$FIXTURE_DIR/revise_bad_pick_ref_return_owned.cat" \
  "expected String, got ref String"
run_check_fail "pick ref binding cannot store as owned" \
  "$FIXTURE_DIR/revise_bad_pick_ref_store_owned.cat" \
  "\`push\` needs \`String\`, but got \`ref String\`"
run_check_fail "pick ref binding cannot mutate through the binding" \
  "$FIXTURE_DIR/revise_bad_pick_ref_mutate_binding.cat" \
  "not a read-only \`ref\`"
run_check_fail "pick ref binding cannot lend as ref mut" \
  "$FIXTURE_DIR/revise_bad_pick_ref_lend_ref_mut.cat" \
  "expected ref mut Vec[String], got ref Vec[String]"
run_check_fail "pick ref binding guards the owner against replacement" \
  "$FIXTURE_DIR/revise_bad_pick_ref_mutate_owner.cat" \
  "Cannot assign to \`key\` while \`key\` is still borrowed"
run_check_fail "pick ref binding guards against write-through scrutinee" \
  "$FIXTURE_DIR/revise_bad_pick_ref_write_through.cat" \
  "Cannot mutate \`self.key\` while \`self.key\` is still borrowed"
run_check_fail "pick ref binding cannot escape a local owner" \
  "$FIXTURE_DIR/revise_bad_pick_ref_escape_local.cat" \
  "Returned ref value must come from one of the function's ref parameters"
run_check_fail "pick ref non-exhaustive names the missing case" \
  "$FIXTURE_DIR/revise_bad_pick_ref_non_exhaustive.cat" \
  "Non-exhaustive pick for choice type 'Key'. Missing case: \`empty\`"
run_check_fail "try owned payload from borrowed Result is rejected" \
  "$FIXTURE_DIR/revise_bad_try_borrowed_owned_payload.cat" \
  "Cannot \`try\` an owned payload out of a borrowed"
run_check_pass "Unit tuple element is a stored value" \
  "$FIXTURE_DIR/scalar_final/revise_unit_tuple_element.cat"
run_check_pass "nested field assignment stores through the place" \
  "$FIXTURE_DIR/revise_nested_field_assignment.cat"
run_check_fail "rebinding a ref mut view is rejected" \
  "$FIXTURE_DIR/revise_bad_ref_mut_rebind.cat" \
  "Cannot rebind \`ref mut\` view binding"
run_check_pass "test_native/revise_method_field_same_name.cat" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_method_field_same_name.cat"

# Hardening (17 Des 2026): parser recovery must make progress; these
# inputs used to hang `claw check` forever (fuzz seed 20261217).
run_check_fail "parser recovery: fn inside block does not hang" \
  "$FIXTURE_DIR/revise_bad_parser_recovery_fn_in_block.cat" \
  "Expected expression."
run_check_fail "parser recovery: choice as expression does not hang" \
  "$FIXTURE_DIR/revise_bad_parser_recovery_choice_expr.cat" \
  "Expected expression."
# Bughunt2 (17 Des 2026): deep nesting used to segfault the compiler
# (unary chain ~4003, call nesting ~1758); depth guard must diagnose.
run_check_fail "parser depth guard: deep unary nesting does not crash" \
  "$FIXTURE_DIR/revise_bad_deep_nesting.cat" \
  "Source nesting is too deep"

string_escape_output=""
if string_escape_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_bad_str_owner_move.cat" 2>&1)"; then
  echo "owner-move diagnostic unexpectedly passed" >&2
  exit 1
fi
if [[ "$string_escape_output" != *"revise_bad_str_owner_move.cat:4:17"* ]]; then
  echo "owner-move diagnostic did not retain its source span:" >&2
  echo "$string_escape_output" >&2
  exit 1
fi

if command -v script >/dev/null 2>&1; then
  case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) string_expect_ansi_color=0 ;;
    *) string_expect_ansi_color=1 ;;
  esac
  string_diag_command="\"$CLAW_EXE\" check \"$FIXTURE_DIR/revise_bad_str_owner_move.cat\""
  string_color_output="$(TERM=xterm script -q -c "$string_diag_command" /dev/null 2>&1 || true)"
  if [[ "$string_expect_ansi_color" -eq 1 ]]; then
    if [[ "$string_color_output" != *$'\033[1;31merror'* || "$string_color_output" != *$'\033[36m = help:'* ]]; then
      echo "String diagnostics were not colored on a supported POSIX terminal:" >&2
      echo "$string_color_output" >&2
      exit 1
    fi
  elif printf '%s' "$string_color_output" | grep -Eq $'\033\\[[0-9;]*m'; then
    echo "String diagnostics emitted ANSI color despite the Windows plain-text policy:" >&2
    echo "$string_color_output" >&2
    exit 1
  fi
  string_no_color_output="$(NO_COLOR=1 TERM=xterm script -q -c "$string_diag_command" /dev/null 2>&1 || true)"
  if printf '%s' "$string_no_color_output" | grep -Eq $'\033\\[[0-9;]*m'; then
    echo "NO_COLOR did not disable ANSI color SGR in diagnostics" >&2
    exit 1
  fi
fi

# --- Sema/diagnostic maturity: builtin type names, main signature,
# --- true/false/_ names, pick binding patterns, unratified builtins,
# --- ref mut scalar, ownership/borrow tutor messages.
for builtin_shape in arena bool int32 maybe result span str string vec; do
  run_check_fail "shape named after built-in type ($builtin_shape) is rejected" \
    "$FIXTURE_DIR/revise_bad_shape_${builtin_shape}_name.cat" \
    "is a built-in type name and cannot be redeclared as a shape"
done
run_check_fail "choice named after built-in type is rejected" \
  "$FIXTURE_DIR/revise_bad_choice_string_name.cat" \
  "'String' is a built-in type name and cannot be redeclared as a choice"
run_check_fail "main with a parameter is rejected by check" \
  "$FIXTURE_DIR/revise_bad_main_parameter.cat" \
  "\`main\` must take no parameters and return Unit or Int32"
run_check_fail "main returning String is rejected by check" \
  "$FIXTURE_DIR/revise_bad_main_return_string.cat" \
  "\`main\` must take no parameters and return Unit or Int32"
run_check_fail "main returning Bool is rejected by check" \
  "$FIXTURE_DIR/revise_bad_main_return_bool.cat" \
  "\`main\` must take no parameters and return Unit or Int32"
run_check_pass "main returning Int32 passes check" \
  "$FIXTURE_DIR/revise_main_return_int32.cat"
for reserved_name in binding_true binding_false parameter_true field_true variant_true scan_true pick_binding_true; do
  run_check_fail "true/false cannot be used as a name ($reserved_name)" \
    "$FIXTURE_DIR/revise_bad_${reserved_name}.cat" \
    "is a Bool literal and cannot be used as a name"
done
run_check_fail "discard pattern _ cannot be read" \
  "$FIXTURE_DIR/revise_bad_underscore_read.cat" \
  "'_' does not bind a value and cannot be read"
run_check_pass "discard pattern _ binds nothing and may repeat" \
  "$FIXTURE_DIR/revise_underscore_discard.cat"
run_check_pass "pick binding pattern over Int32" \
  "$FIXTURE_DIR/revise_pick_binding_int.cat"
run_check_pass "pick binding pattern moves an owned String" \
  "$FIXTURE_DIR/revise_pick_binding_string.cat"
run_check_pass "pick binding pattern over a shape" \
  "$FIXTURE_DIR/revise_pick_binding_shape.cat"
run_check_pass "pick binding pattern over a tuple" \
  "$FIXTURE_DIR/revise_pick_binding_tuple.cat"
run_check_pass "pick binding pattern as a value" \
  "$FIXTURE_DIR/revise_pick_binding_value.cat"
run_check_fail "pick variant pattern over Int32 names the mismatch" \
  "$FIXTURE_DIR/revise_bad_pick_variant_on_int.cat" \
  "is a choice variant pattern, but the picked value has type Int32, whose variants are not visible here"
run_check_fail "pick branch after a binding branch is unreachable" \
  "$FIXTURE_DIR/revise_bad_pick_binding_unreachable.cat" \
  "Unreachable pick branch after an irrefutable binding"
run_check_fail "pick binding pattern over a temporary asks for a local" \
  "$FIXTURE_DIR/revise_bad_pick_binding_temporary.cat" \
  "bind the picked value to a local first"
run_check_fail "unknown Str method gets the generic text tutor" \
  "$FIXTURE_DIR/revise_bad_str_unknown_method.cat" \
  "help: text is UTF-8 and a byte position is not a character position"
run_check_pass "Str/String chars_count checks beside byte len" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_str_chars_count_native.cat"
run_check_fail "stdlib char_count twin is gone, chars_count is the one way" \
  "$FIXTURE_DIR/revise_bad_std_char_count_removed.cat" \
  "does not share item 'char_count'"
run_check_fail "stdlib chars_count function twin is gone, method is the one way" \
  "$FIXTURE_DIR/revise_bad_std_chars_count_function_removed.cat" \
  "does not share item 'chars_count'"
run_check_fail "removed String.has_capacity tutors capacity()/len()" \
  "$FIXTURE_DIR/revise_bad_string_has_capacity.cat" \
  "there is no \`has_capacity\`"
run_check_fail "removed Vec.has_capacity tutors capacity()/len()" \
  "$FIXTURE_DIR/revise_bad_vec_has_capacity.cat" \
  "there is no \`has_capacity\`"
run_check_fail "unknown Span method gets the generic span tutor" \
  "$FIXTURE_DIR/revise_bad_span_unknown_method.cat" \
  "take a sub-span from the owning collection"
# Diagnostic taxonomy: an unknown method/member on a fully visible
# type is CAT0103, not the CAT0110 visibility/share family (which
# stays for a non-shared method/field across a module boundary,
# pinned above).
run_check_fail "unknown Str method is CAT0103" \
  "$FIXTURE_DIR/revise_bad_str_unknown_method.cat" \
  "error[CAT0103]: Type 'Str' does not provide method 'frobnicate'"
run_check_fail "unknown Vec method is CAT0103" \
  "$FIXTURE_DIR/revise_bad_vec_unknown_method.cat" \
  "error[CAT0103]: Type 'Vec' does not provide method 'frobnicate'"
run_check_fail "unknown method on a local shape is CAT0103" \
  "$FIXTURE_DIR/revise_bad_shape_unknown_method.cat" \
  "error[CAT0103]: Type 'Point' does not provide method 'frobnicate'"
run_check_fail "unknown Str member read is CAT0103" \
  "$FIXTURE_DIR/revise_bad_str_unknown_member.cat" \
  "error[CAT0103]: Type 'Str' does not expose fields."
# Collections: vec[...] over plain scalar elements is implemented; staged
# set/map literals and registered-but-unlowered collection methods
# are rejected by name in check, never left to fail in a backend.
# Vec/Set/Map have no constructor names: an unknown associated name
# gets the generic builtin-type diagnostic tutoring the literal.
run_check_pass "vec literal plain slice checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_vec_literal.cat"
run_check_fail "empty vec literal without context asks for annotation" \
  "$FIXTURE_DIR/revise_bad_vec_empty_no_context.cat" \
  "Empty \`vec[]\` needs a type from context"
run_check_fail "heterogeneous vec literal is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_heterogeneous.cat" \
  "Vec literal elements must have one matching element type"
run_check_pass "vec plain scalar elements check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_vec_plain_scalars.cat"
# Legacy-retirement Fase 1: the two named backend divergences
# (Span[Float64] indexing, Vec.len on a parameter) check clean in
# sema for every parameter form; unused helpers using them are
# ordinary CAT0301 dead code, not an admission rejection.
run_check_pass "borrowed nested field reads check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_borrowed_nested_field.cat"
run_check_pass "span float64 index and vec len parameter forms check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_span_float64_vec_len_param.cat"
count_case
echo "[check/warning] unused span/vec parameter helpers are dead code"
dead_span_vec_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_dead_span_vec_param.cat" 2>&1)" || {
  echo "dead span/vec fixture unexpectedly failed check:\n$dead_span_vec_output" >&2; exit 1; }
for expect in \
  "warning[CAT0301]: unused private function 'unused_span_first'" \
  "warning[CAT0301]: unused private function 'unused_vec_len'"; do
  if [[ "$dead_span_vec_output" != *"$expect"* ]]; then
    echo "dead span/vec fixture missing expected diagnostic: $expect\n$dead_span_vec_output" >&2
    exit 1
  fi
done
run_check_fail "borrowed vec element type is rejected by name" \
  "$FIXTURE_DIR/revise_bad_vec_element_staged.cat" \
  "borrowed element type 'Str' cannot be stored"
run_check_fail "staged Vec type element is rejected by name" \
  "$FIXTURE_DIR/revise_bad_vec_type_element_staged.cat" \
  "Vec element type 'Float128' is staged"
run_check_fail "borrowed Span Vec element is rejected by name" \
  "$FIXTURE_DIR/revise_bad_vec_owned_element.cat" \
  "cannot store a borrowed view inside its payload"
run_check_fail "staged Span Float128 element is rejected by name" \
  "$FIXTURE_DIR/revise_bad_span_element_staged.cat" \
  "Span element type 'Float128' is staged"
run_check_fail "nested Float128 Vec element is rejected by name" \
  "$FIXTURE_DIR/revise_bad_vec_nested_element_staged.cat" \
  "element type 'Float128' is staged"
run_check_fail "printing a Vec aggregate is rejected in check" \
  "$FIXTURE_DIR/revise_bad_vec_print.cat" \
  "cannot print value of type Vec[Int32]"
run_check_fail "reassigning a Vec while scanning it is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_scan_reassign.cat" \
  "still borrowed"
run_check_fail "replace on an Array while scanning it is rejected" \
  "$FIXTURE_DIR/revise_bad_array_scan_replace.cat" \
  "still borrowed"
run_check_fail "index store on an Array while scanning it is rejected" \
  "$FIXTURE_DIR/revise_bad_array_scan_index_store.cat" \
  "still borrowed"
run_check_pass "mutating Array/Vec after a scan (incl. stop) checks" \
  "$FIXTURE_DIR/revise_scan_mutate_after.cat"
run_check_fail "replace on the owner while scanning ref Array is rejected" \
  "$FIXTURE_DIR/revise_bad_scan_ref_array_replace.cat" \
  "still borrowed"
run_check_fail "push on the owner while scanning ref Vec is rejected" \
  "$FIXTURE_DIR/revise_bad_scan_ref_vec_push.cat" \
  "still borrowed"
run_check_fail "push on the owner while scanning an inline Span is rejected" \
  "$FIXTURE_DIR/revise_bad_scan_ref_span_push.cat" \
  "still borrowed"
run_check_fail "replace on the field while scanning ref field is rejected" \
  "$FIXTURE_DIR/revise_bad_scan_ref_field_replace.cat" \
  "still borrowed"
run_check_pass "scan ref: read owner, mutate other field, mutate after stop" \
  "$FIXTURE_DIR/revise_scan_ref_other_field.cat"
run_check_pass "Array index store via ref mut param, field, val view" \
  "$FIXTURE_DIR/revise_array_index_store_ref_mut.cat"
# Return ref mut aliasing probe (21 Des 2026): a function cannot
# return a ref mut view of its parameter (two live exclusive views
# of one owner), and the sanctioned mutable Span return keeps the
# owner exclusively borrowed against a second Span.
run_check_fail "returning a ref mut view of a parameter is rejected" \
  "$FIXTURE_DIR/revise_bad_return_ref_mut_alias.cat" \
  'error[CAT0114]: Safe functions cannot return ref mut views.'
run_check_fail "a second returned mutable Span aliasing the first is rejected" \
  "$FIXTURE_DIR/revise_bad_span_return_alias.cat" \
  'Cannot create ref mut view of `values` while `values` is still borrowed.'
run_check_fail "Array index store through a ref param is rejected" \
  "$FIXTURE_DIR/revise_bad_array_index_store_ref_param.cat" \
  "Array element assignment requires mutable storage or a ref mut view"
run_check_fail "Array index store on a val owner is rejected" \
  "$FIXTURE_DIR/revise_bad_array_index_store_val.cat" \
  "Array element assignment requires mutable storage or a ref mut view"
run_check_fail "Array index store via ref mut param during scan is rejected" \
  "$FIXTURE_DIR/revise_bad_array_index_store_scan_ref_mut_param.cat" \
  "still borrowed"
# Set/Map/Queue frontend surface (ratified design decision, 2026-12-24):
# insertion-ordered Set/Map behind Hash+Equal keys, minimal
# methods, FIFO Queue from Queue[T].default() (literal staged).
# Storage lowering stays staged at backend admission; check,
# HIR, MIR and LIR track the exact builtin tags.
run_check_pass "Set/Map/Queue literals, methods, scan and key contracts check" \
  "$FIXTURE_DIR/revise_smq_set_map_queue.cat"
run_check_pass "manual Hash/Equal implementations are honoured" \
  "$FIXTURE_DIR/revise_smq_manual_hash_equal.cat"
run_check_pass "derived Hash/Equal crosses a module boundary with its shape" \
  "$FIXTURE_DIR/revise_smq_cross_module_key"
run_check_pass "manual Hash/Equal crosses a module boundary with its shape" \
  "$FIXTURE_DIR/revise_smq_cross_module_manual_key"
run_check_pass "Map.get over nested container values and lowercase hash/equal check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_smq_audit_native.cat"
run_check_pass "set literal checks" \
  "$FIXTURE_DIR/revise_bad_set_literal_staged.cat"
run_check_pass "map literal checks" \
  "$FIXTURE_DIR/revise_bad_map_literal_staged.cat"
run_check_pass "Map.len checks" \
  "$FIXTURE_DIR/revise_bad_map_len_staged.cat"
run_check_pass "Set.insert checks" \
  "$FIXTURE_DIR/revise_set_map_bad_set_insert_staged.cat"
run_check_pass "Map.get borrow checks" \
  "$FIXTURE_DIR/revise_set_map_bad_map_get_staged.cat"
run_check_pass "Set scan checks" \
  "$FIXTURE_DIR/revise_set_map_bad_set_scan_staged.cat"
count_case
smq_mir="$("$CLAW_EXE" mir "$FIXTURE_DIR/revise_smq_set_map_queue.cat")"
count_case
smq_lir="$("$CLAW_EXE" lir "$FIXTURE_DIR/revise_smq_set_map_queue.cat")"
for smq_tag in Set.literal Map.literal Set.insert Set.contains \
    Set.remove Map.insert Map.get Map.contains Map.remove \
    Queue.push Queue.pop Set.len Set.is_empty Map.len \
    Map.is_empty Queue.len Queue.is_empty Set.default \
    Map.default Queue.default Hash.hash Equal.equal; do
  if [[ "$smq_mir" != *"$smq_tag"* ]]; then
    echo "Set/Map/Queue MIR missing tag $smq_tag" >&2
    exit 1
  fi
  if [[ "$smq_lir" != *"hook builtin.$smq_tag"* ]]; then
    echo "Set/Map/Queue LIR missing builtin tag $smq_tag" >&2
    exit 1
  fi
done
run_check_fail "staged Queue literal is rejected by name" \
  "$FIXTURE_DIR/revise_smq_bad_queue_literal.cat" \
  "Collection literal \`queue(...)\` is staged"
run_check_fail "Queue.new names Queue[T].default()" \
  "$FIXTURE_DIR/revise_bad_queue_new_staged.cat" \
  "is not a constructor: construct an empty queue with \`Queue[T].default()\`"
run_check_fail "Set.new names the set literal and default()" \
  "$FIXTURE_DIR/revise_smq_bad_set_new.cat" \
  "is not a constructor: construct one with the \`set(...)\` literal"
run_check_fail "unknown Vec associated name gets the generic literal tutor" \
  "$FIXTURE_DIR/revise_bad_vec_unknown_constructor.cat" \
  "construct one with the \`vec[...]\` literal"
run_check_fail "Queue.clear needs a mutable Queue" \
  "$FIXTURE_DIR/revise_bad_queue_clear_staged.cat" \
  "\`clear\` needs a mutable Queue"
# Capacity family (D5 ratified 2027-01-01): clear/reserve/
# try_reserve/shrink_to_fit on Vec/Set/Map/Queue plus Vec/Queue
# truncate check end to end; Map/Set truncate tutors remove/
# clear, try_reserve is must-use, and a live borrow blocks
# clear through the ordinary exclusive receiver.
run_check_pass "collection capacity family checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_collection_capacity_native.cat"
run_check_fail "Map.truncate tutors remove/clear" \
  "$FIXTURE_DIR/revise_bad_map_truncate.cat" \
  "a \`Map\` has no \`truncate\`"
run_check_fail "unused try_reserve result is rejected" \
  "$FIXTURE_DIR/revise_bad_try_reserve_unused.cat" \
  "the \`Maybe\` from \`try_reserve\` must be used"
run_check_fail "clear while a span is live is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_clear_span_live.cat" \
  "still borrowed"
run_check_fail "clear while a scan borrow is live is rejected" \
  "$FIXTURE_DIR/revise_bad_set_clear_scan_live.cat" \
  "still borrowed"
count_case
capacity_hir="$("$CLAW_EXE" hir "$SCRIPT_DIR/../codegen/native/fixtures/revise_collection_capacity_native.cat")"
for capacity_method in clear truncate reserve try_reserve shrink_to_fit; do
  if [[ "$capacity_hir" != *"$capacity_method"* ]]; then
    echo "capacity HIR did not track $capacity_method" >&2
    exit 1
  fi
done
count_case
capacity_mir="$("$CLAW_EXE" mir "$SCRIPT_DIR/../codegen/native/fixtures/revise_collection_capacity_native.cat")"
for capacity_call in guards.clear tail.truncate nums.reserve nums.try_reserve nums.shrink_to_fit queue.clear seen.clear table.reserve; do
  if [[ "$capacity_mir" != *"call $capacity_call"* ]]; then
    echo "capacity MIR did not track call $capacity_call" >&2
    exit 1
  fi
done
count_case
capacity_lir="$("$CLAW_EXE" lir "$SCRIPT_DIR/../codegen/native/fixtures/revise_collection_capacity_native.cat")"
for capacity_tag in Vec.clear Vec.truncate Vec.reserve Vec.try_reserve Vec.shrink_to_fit Set.clear Set.reserve Set.shrink_to_fit Map.clear Map.reserve Map.try_reserve Map.shrink_to_fit Queue.clear Queue.truncate Queue.reserve Queue.try_reserve Queue.shrink_to_fit; do
  if [[ "$capacity_lir" != *"hook builtin.$capacity_tag"* ]]; then
    echo "capacity LIR missing builtin tag $capacity_tag" >&2
    exit 1
  fi
done
run_check_fail "Set.capacity removed from planned surface, tutors len()" \
  "$FIXTURE_DIR/revise_smq_bad_set_capacity.cat" \
  "hash-table capacity is internal"
run_check_fail "tuple key tutor wraps in a user shape, never derives on Tuple" \
  "$FIXTURE_DIR/revise_smq_bad_tuple_key.cat" \
  "wrap the value in your own shape with \`@derive(Hash, Equal)\`"
run_check_fail "Float set element has no Hash/Equal by design" \
  "$FIXTURE_DIR/revise_smq_bad_float_set.cat" \
  "does not implement \`Hash\` and \`Equal\`"
run_check_fail "Float map key has no Hash/Equal by design" \
  "$FIXTURE_DIR/revise_smq_bad_float_map_key.cat" \
  "cannot be used as a Map key"
run_check_pass "Unit Hash+Equal builtin: Set[Unit]/Map[Unit, V]/derive/direct/bound check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_smq_unit_hash_equal.cat"
run_check_pass "Queue[Unit] and Map value Unit check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_smq_unit_elements.cat"
run_check_fail "key shape without Hash/Equal is gated at construction" \
  "$FIXTURE_DIR/revise_smq_bad_key_no_hash_equal.cat" \
  "add \`@derive(Hash, Equal)\` to 'Point'"
run_check_fail "derive Hash/Equal on a choice is rejected by name" \
  "$FIXTURE_DIR/revise_smq_bad_derive_choice_hash.cat" \
  "\`@derive(Hash)\` on choice 'Signal' is rejected by design"
run_check_fail "derive Hash/Equal checks every field" \
  "$FIXTURE_DIR/revise_smq_bad_derive_float_field.cat" \
  "Cannot derive 'Hash' for 'Reading': field 'value' has type 'Float64'"
run_check_fail "Map.insert result is must-use" \
  "$FIXTURE_DIR/revise_smq_bad_map_insert_must_use.cat" \
  "the \`Maybe\` from \`insert\` must be used"
run_check_fail "Queue.pop result is must-use" \
  "$FIXTURE_DIR/revise_smq_bad_queue_pop_must_use.cat" \
  "the \`Maybe\` from \`pop\` must be used"
run_check_fail "mutating a Set during its scan is rejected" \
  "$FIXTURE_DIR/revise_smq_bad_scan_mutate_owner.cat" \
  "still borrowed"
run_check_fail "mutating a Map while a get borrow is live is rejected" \
  "$FIXTURE_DIR/revise_smq_bad_get_borrow_mutate.cat" \
  "still borrowed"
run_check_fail "contains takes a ref argument" \
  "$FIXTURE_DIR/revise_smq_bad_contains_by_value.cat" \
  "\`contains\` takes the key as \`ref Int32\`"
run_check_fail "set literal elements share one type" \
  "$FIXTURE_DIR/revise_smq_bad_set_element_mismatch.cat" \
  "Set literal elements must have type String; got integer literal"
run_check_fail "map literal values share one type" \
  "$FIXTURE_DIR/revise_smq_bad_map_value_mismatch.cat" \
  "Map literal values must have type String; got integer literal"
run_check_fail "empty set literal needs context" \
  "$FIXTURE_DIR/revise_smq_bad_empty_set_no_context.cat" \
  "Empty \`set()\` needs a type from context"
run_check_fail "Float hash call names the design exclusion" \
  "$FIXTURE_DIR/revise_smq_bad_float_hash_call.cat" \
  "does not implement contract 'Hash'"
run_check_fail "generic key needs Hash/Equal bounds" \
  "$FIXTURE_DIR/revise_smq_bad_generic_key_unbounded.cat" \
  "add the bound to the enclosing declaration"
run_check_fail "insert on a val Set names the mutable receiver" \
  "$FIXTURE_DIR/revise_smq_bad_insert_on_val.cat" \
  "\`insert\` needs a mutable Set"
run_check_fail "Hash contract cannot be redeclared" \
  "$FIXTURE_DIR/revise_smq_bad_redeclare_hash.cat" \
  "'Hash' is a builtin stdlib contract and cannot be redeclared"
run_check_fail "derive plus manual Hash overlaps" \
  "$FIXTURE_DIR/revise_smq_bad_overlap_derive_manual_hash.cat" \
  "Overlapping implementations of contract 'Hash' for type 'Point'"
run_check_fail "Set type as a value names the literal and default()" \
  "$FIXTURE_DIR/revise_set_map_bad_set_type_as_value.cat" \
  "is a type, not a value; construct one with the \`set(...)\` literal"
run_check_fail "Map type as a value names the literal and default()" \
  "$FIXTURE_DIR/revise_set_map_bad_map_type_as_value.cat" \
  "is a type, not a value; construct one with the \`map{...}\` literal"
run_check_fail "Set method as a value is rejected" \
  "$FIXTURE_DIR/revise_set_map_bad_set_member_staged.cat" \
  "\`insert\` is a method of \`Set[Int32]\`, not a value"
run_check_fail "Map index access tutors get" \
  "$FIXTURE_DIR/revise_set_map_bad_map_index_staged.cat" \
  "a \`Map\` is not indexed; read with \`values.get(ref key)\`"
run_check_fail "Set membership operator tutors contains" \
  "$FIXTURE_DIR/revise_set_map_bad_set_in_staged.cat" \
  "test membership with \`values.contains(ref value)\`"
run_check_fail "Queue type as a value names default() and push" \
  "$FIXTURE_DIR/revise_set_map_bad_queue_type_as_value.cat" \
  "construct an empty queue with \`Queue[Int32].default()\`"
# QUEUE+SCAN/BORROW slice: Queue literal stays staged by name with
# the default()+push tutor; scan over Set/Map/Queue borrows the
# owner (ref item/entry), so mutating/moving it mid-scan, or
# inserting while a Map.get ref is live, is a borrow conflict.
# The scan/get/pop cases need the frontend slice's Set/Map/Queue
# surface (scan whitelist, methods) merged to reach ownership.
run_check_fail "staged queue literal names default()+push" \
  "$FIXTURE_DIR/revise_bad_queue_literal_staged.cat" \
  "Collection literal \`queue[...]\` is not supported yet"
run_check_fail "reassigning a Set while scanning it is rejected" \
  "$FIXTURE_DIR/revise_bad_set_scan_reassign_owner.cat" \
  "still borrowed"
run_check_fail "moving a Map while scanning it is rejected" \
  "$FIXTURE_DIR/revise_bad_map_scan_move_owner.cat" \
  "still borrowed"
run_check_fail "push on a Queue while scanning it is rejected" \
  "$FIXTURE_DIR/revise_bad_queue_scan_push_owner.cat" \
  "still borrowed"
run_check_fail "insert while a Map.get ref is live is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_insert_owner.cat" \
  "still borrowed"
# Map.get_mut (ratified design decision, 2026-12-26): get_mut(ref K) ->
# Maybe[ref mut V] on a ref mut receiver, key read-only, Set
# stays without get_mut. The exclusive borrow blocks
# insert/remove/move/reassign, a second get_mut, and a live
# get in either order; direct assignment through the call
# result stays rejected by name tutoring the pick form.
run_check_pass "Map.get_mut scalar/owned/carrier/choice/Pool/generic/method/return/closure checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_map_get_mut_native.cat"
run_check_pass "Map.get_mut crosses a module boundary with its shape" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_map_get_mut_workspace"
count_case
map_get_mut_mir="$("$CLAW_EXE" mir "$SCRIPT_DIR/../codegen/native/fixtures/revise_map_get_mut_native.cat")"
count_case
map_get_mut_lir="$("$CLAW_EXE" lir "$SCRIPT_DIR/../codegen/native/fixtures/revise_map_get_mut_native.cat")"
if [[ "$map_get_mut_mir" != *"Map.get_mut"* ]]; then
  echo "Map.get_mut MIR missing tag Map.get_mut" >&2
  exit 1
fi
if [[ "$map_get_mut_lir" != *"hook builtin.Map.get_mut"* ]]; then
  echo "Map.get_mut LIR missing builtin tag Map.get_mut" >&2
  exit 1
fi
run_check_fail "insert while a Map.get_mut borrow is live is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_insert_owner.cat" \
  "error[CAT0202]"
run_check_fail "remove while a Map.get_mut borrow is live is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_remove_owner.cat" \
  "error[CAT0202]"
run_check_fail "moving a Map while a get_mut borrow is live is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_move_owner.cat" \
  "error[CAT0201]: Cannot move"
run_check_fail "reassigning a Map while a get_mut borrow is live is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_reassign_owner.cat" \
  "error[CAT0201]"
run_check_fail "two live Map.get_mut borrows alias and are rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_second_get_mut.cat" \
  "error[CAT0202]"
run_check_fail "get_mut while a get borrow is live is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_then_get_mut.cat" \
  "error[CAT0202]"
run_check_fail "get while a get_mut borrow is live is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_then_get.cat" \
  "error[CAT0202]"
run_check_fail "insert inside the get_mut pick branch is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_insert_in_pick.cat" \
  "error[CAT0202]"
run_check_fail "get_mut on a val Map names the mutable receiver" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_on_val.cat" \
  "\`get_mut\` needs a mutable Map"
run_check_fail "get_mut on a ref Map parameter names the mutable receiver" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_on_ref_param.cat" \
  "\`get_mut\` needs a mutable Map"
run_check_fail "Set.get_mut names the key-hash reason and remove+insert" \
  "$FIXTURE_DIR/revise_bad_set_get_mut.cat" \
  "a \`Set\` has no \`get_mut\`"
run_check_fail "direct assignment to a get_mut result tutors the pick form" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_direct_assign.cat" \
  "Cannot assign directly to the result of \`get_mut(...)\`"
run_check_fail "direct assignment to a get result tutors get_mut" \
  "$FIXTURE_DIR/revise_bad_map_get_direct_assign.cat" \
  "pick table.get_mut(ref key)"
run_check_fail "field assignment through a get_mut result tutors the pick form" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_field_assign.cat" \
  "Cannot assign a field through \`get_mut(...)\`"
run_check_fail "get_mut with an owned key names the ref key form" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_owned_key.cat" \
  "\`get_mut\` takes the key as \`ref String\`"
run_check_fail "get_mut with a ref mut key names the read-only key" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_ref_mut_key.cat" \
  "not \`ref mut\`"
run_check_fail "get with an owned key names the ref key form" \
  "$FIXTURE_DIR/revise_bad_map_get_owned_key.cat" \
  "\`get\` takes the key as \`ref Int32\`"
run_check_fail "get_mut arity is exact" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_arity.cat" \
  "error[CAT0104]"
run_check_fail "get_mut result is must-use" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_must_use.cat" \
  "the \`Maybe\` from \`get_mut\` must be used"
run_check_fail "get_mut on a temporary Map is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_temporary.cat" \
  "error[CAT"
run_check_fail "returning a get_mut borrow of a local Map is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_return_local.cat" \
  "error[CAT"
run_check_fail "generic get_mut key needs Hash/Equal bounds" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_generic_unbounded.cat" \
  "error[CAT"
run_check_fail "storing a closure capturing a get_mut cell escapes and is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_mut_closure_store.cat" \
  "error[CAT0202]: This closure escapes its owner: it holds a view of"
run_check_fail "storing a closure capturing a get cell escapes and is rejected" \
  "$FIXTURE_DIR/revise_bad_map_get_closure_store.cat" \
  "error[CAT0202]: This closure escapes its owner: it holds a view of"
run_check_pass "Queue default/push/pop, scan, scan temporary checks" \
  "$FIXTURE_DIR/revise_queue_pop_scan_temporary.cat"
# Vec growth (ratified 2026-12-19): push/try_push/pop check; a live
# span, including one reborrowed from the same ref mut, blocks them
# through the ordinary exclusive borrow.
run_check_pass "vec push/pop/try_push growth checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_vec_push_pop.cat"
run_check_fail "push while a span is live is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_push_while_span.cat" \
  "still borrowed"
# Span[fn] over a Vec[fn] of non-capturing closures borrows
# the owner exactly like Span[Int32] (integration batch 28): the fn
# payload's empty capture set must not prove no owner. Every
# derivation path (direct, try_span, merge, helper, field,
# alias, rebind, call argument, closure capture) and the
# sibling fn-payload carriers (ref Vec[fn], ref fn, Map.get
# ref fn, Arena.get ref fn) reject owner mutation while the
# view is live; the legal pair mutates only after last use.
run_check_fail "push while a Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_push_while_live.cat" \
  "error[CAT0202]"
run_check_fail "push while a try_span Maybe[Span[fn]] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_try_span_fn_push_while_live.cat" \
  "error[CAT0202]"
run_check_fail "push either owner while a merged Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_merge_push.cat" \
  "error[CAT0202]"
run_check_fail "push while a returned Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_helper_push.cat" \
  "error[CAT0202]"
run_check_fail "push a Vec[fn] field while its Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_field_push.cat" \
  "error[CAT0202]"
run_check_fail "push while a Span[fn] alias is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_alias_push.cat" \
  "error[CAT0202]"
run_check_fail "push the new owner while a rebound Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_rebind_push.cat" \
  "error[CAT0202]"
run_check_fail "Span[fn] argument plus ref mut owner argument is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_arg_refmut.cat" \
  "error[CAT0202]"
run_check_fail "push while a closure capturing a Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_closure_capture_span_fn_push.cat" \
  "error[CAT0202]"
run_check_fail "element assign while an Array Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_array_assign.cat" \
  "error[CAT0202]"
run_check_fail "moving a Vec[fn] owner while its Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_move_owner.cat" \
  "still borrowed"
run_check_fail "push while a ref Vec[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_ref_vec_fn_push.cat" \
  "error[CAT0202]"
run_check_fail "rebinding a closure slot while a ref fn is live is rejected" \
  "$FIXTURE_DIR/revise_bad_ref_fn_rebind_while_live.cat" \
  "still borrowed"
run_check_fail "insert while a Map.get ref fn is live is rejected" \
  "$FIXTURE_DIR/revise_bad_map_fn_get_insert.cat" \
  "error[CAT0202]"
run_check_fail "arena reset while an Arena.get ref fn is live is rejected" \
  "$FIXTURE_DIR/revise_bad_arena_fn_get_reset.cat" \
  "error[CAT0202]"
run_check_fail "push while a ranged Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_range_push.cat" \
  "error[CAT0202]"
run_check_fail "push while a Span[Maybe[fn]] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_maybe_fn_push.cat" \
  "error[CAT0202]"
run_check_fail "push a Vec[fn] owner while scanning it is rejected" \
  "$FIXTURE_DIR/revise_bad_scan_fn_push_owner.cat" \
  "error[CAT0202]"
run_check_fail "replace while a Span[fn] over plain closures is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_replace.cat" \
  "error[CAT0202]"
run_check_fail "helper ref mut push while a Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_helper_refmut_push.cat" \
  "error[CAT0202]"
run_check_fail "push owner while scanning a Span[fn] binding is rejected" \
  "$FIXTURE_DIR/revise_bad_scan_span_fn_push_owner.cat" \
  "error[CAT0202]"
run_check_fail "push scalar-capture closure while a Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_push_scalar_capture.cat" \
  "error[CAT0202]"
run_check_fail "push fn variable while a Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_push_fn_variable.cat" \
  "error[CAT0202]"
run_check_fail "push env closure after plain first element while a Span[fn] is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_fn_push_env_closure.cat" \
  "error[CAT0202]"
run_check_pass "Span[fn] and fn-payload carriers mutate after last use" \
  "$FIXTURE_DIR/revise_span_fn_borrow.cat"
run_check_fail "pop while a span is live is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_pop_while_span.cat" \
  "still borrowed"
run_check_fail "try_push while a span is live is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_try_push_while_span.cat" \
  "still borrowed"
run_check_fail "push while a span reborrowed from the same ref mut is live is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_push_span_reborrow_ref_mut.cat" \
  "still borrowed"
run_check_fail "push through a ref mut alias while its span is live is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_push_span_reborrow_local_ref_mut.cat" \
  "still borrowed"
run_check_fail "push on an immutable Vec binding is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_push_immutable.cat" \
  "\`push\` needs a mutable Vec"
run_check_fail "push through a read-only ref Vec is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_push_shared_ref.cat" \
  "not a read-only \`ref\`"
run_check_fail "push on a temporary Vec is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_push_temporary.cat" \
  "not a temporary Vec"
run_check_fail "unused pop result is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_pop_unused.cat" \
  "the \`Maybe\` from \`pop\` must be used"
run_check_fail "unused try_push result is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_try_push_unused.cat" \
  "the \`Maybe\` from \`try_push\` must be used"
run_check_fail "push with the wrong element type is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_push_wrong_type.cat" \
  "\`push\` needs \`Int32\`"
run_check_fail "Vec.clear needs a mutable Vec" \
  "$FIXTURE_DIR/revise_bad_vec_mutation_staged.cat" \
  "\`clear\` needs a mutable Vec"
run_check_fail "replacing a Vec while a returned span is live is rejected" \
  "$FIXTURE_DIR/revise_bad_vec_span_return_reassign.cat" \
  "still borrowed"
run_check_pass "span returned from a ref Vec parameter checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_vec_span_return.cat"
run_check_pass "ref Array returned from a ref parameter checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_ref_array_return.cat"
run_check_fail "returning a ref Array of a local is rejected" \
  "$FIXTURE_DIR/revise_bad_ref_array_return_local.cat" \
  "must come from one of the function's ref parameters"
run_check_fail "mutating an owner while a returned ref Array is live is rejected" \
  "$FIXTURE_DIR/revise_bad_ref_array_return_mutate_owner.cat" \
  "still borrowed"
run_check_fail "replacing an owner while a returned ref Array is live is rejected" \
  "$FIXTURE_DIR/revise_bad_ref_array_return_reassign_owner.cat" \
  "still borrowed"
run_check_fail "mutating a receiver while its method-returned view is live is rejected" \
  "$FIXTURE_DIR/revise_bad_method_view_mutate_owner.cat" \
  "still borrowed"
run_check_fail "mutating an argument owner while a method-returned view is live is rejected" \
  "$FIXTURE_DIR/revise_bad_method_view_arg_mutate_owner.cat" \
  "still borrowed"
# Span range + unrestricted collection elements (ratified design decision 2026-12-19,
# PRD section 22 points 4-5), frontend tracking slice: span(a, b) /
# try_span(a, b) / replace and Array[T, N]/Vec[T]/Span[T]/Set[T]/
# Map[K, V] with drop elements check and track through HIR/MIR/LIR.
# Native lowering: Array[T, N]/Vec[T]/Span[T] owned elements
# (drop glue, store/replace/scan) and Array.len/is_empty lower
# on the default backend, Vec[Pool[T, N]] elements included
# (pinned in the default-matrix gate).
# Borrow
# specification is dataflow; the lexical checker is scaffolding
# that rejects a superset.
run_check_pass "span(a, b)/try_span/replace and drop-element collections check" \
  "$FIXTURE_DIR/revise_span_range_frontend.cat"
run_check_fail "span(a, b) bound type is checked" \
  "$FIXTURE_DIR/revise_bad_span_range_arg_type.cat" \
  "expected USize, got Bool"
run_check_fail "unused try_span result is rejected" \
  "$FIXTURE_DIR/revise_bad_try_span_unused.cat" \
  "the \`Maybe\` from \`try_span\` must be used"
run_check_fail "push while a bounded span is live is rejected" \
  "$FIXTURE_DIR/revise_bad_span_range_push_while_live.cat" \
  "still borrowed"
run_check_fail "replace on an immutable Array is rejected" \
  "$FIXTURE_DIR/revise_bad_replace_immutable.cat" \
  "\`replace\` needs a mutable Array"
run_check_pass "replace on a var plain-element Array checks" \
  "$FIXTURE_DIR/revise_replace_array_var.cat"
run_check_fail "replace on a val plain-element Array is rejected" \
  "$FIXTURE_DIR/revise_bad_replace_array_val.cat" \
  "\`replace\` needs a mutable Array"
run_check_fail "replace on a ref plain-element Array is rejected" \
  "$FIXTURE_DIR/revise_bad_replace_array_ref.cat" \
  "not a read-only \`ref\`"
run_check_fail "replace value type is checked" \
  "$FIXTURE_DIR/revise_bad_replace_value_type.cat" \
  "\`replace\` needs \`String\`"
run_check_fail "indexing does not move an owned element out" \
  "$FIXTURE_DIR/revise_bad_index_move_owned.cat" \
  "Indexing borrows the element; it does not move it out"
run_check_fail "borrowed Array element is rejected" \
  "$FIXTURE_DIR/revise_bad_array_borrowed_element.cat" \
  "cannot store a borrowed view inside its payload"
run_check_pass "Array len/is_empty receivers check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_array_len_is_empty.cat"
run_check_pass "owned Array elements check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_array_owned_elements.cat"
run_check_pass "owned Vec elements check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_vec_owned_elements.cat"
run_check_pass "owned Span elements check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_span_owned_elements.cat"
run_check_fail "Array len arity is checked" \
  "$FIXTURE_DIR/revise_bad_array_len_arity.cat" \
  "Call to 'values.len' expects 0 arguments, got 1"
run_check_fail "Array is_empty arity is checked" \
  "$FIXTURE_DIR/revise_bad_array_is_empty_arity.cat" \
  "Call to 'values.is_empty' expects 0 arguments, got 1"
count_case
span_range_hir="$("$CLAW_EXE" hir "$FIXTURE_DIR/revise_span_range_frontend.cat")"
if [[ "$span_range_hir" != *"Array[String, 2]"* ||
      "$span_range_hir" != *"Span[String]"* ||
      "$span_range_hir" != *"try_span"* ||
      "$span_range_hir" != *"replace"* ]]; then
  echo "span-range HIR did not track Array[String, 2] / Span[String] / try_span / replace" >&2
  exit 1
fi
count_case
span_range_mir="$("$CLAW_EXE" mir "$FIXTURE_DIR/revise_span_range_frontend.cat")"
if [[ "$span_range_mir" != *"call names.span"* ||
      "$span_range_mir" != *"call names.try_span"* ||
      "$span_range_mir" != *"call names.replace"* ||
      "$span_range_mir" != *"call words.replace"* ]]; then
  echo "span-range MIR did not track span/try_span/replace calls" >&2
  exit 1
fi
count_case
span_range_lir="$("$CLAW_EXE" lir "$FIXTURE_DIR/revise_span_range_frontend.cat")"
for span_tag in Array.span Array.try_span Array.replace Vec.span Vec.try_span Vec.replace; do
  if [[ "$span_range_lir" != *"hook builtin.$span_tag"* ]]; then
    echo "span-range LIR missing builtin tag $span_tag" >&2
    exit 1
  fi
done
if [[ "$span_range_lir" != *"bounds"* ]]; then
  echo "span-range LIR missing bounds-check requirement" >&2
  exit 1
fi
# (The staged Vec.clear/reserve/shrink_to_fit rejections are
# gone with D5; the val-receiver tutor above pins the live
# surface's mutable-receiver rule.)
run_check_fail "empty pick statement is rejected" \
  "$FIXTURE_DIR/revise_bad_pick_empty.cat" \
  "A \`pick\` needs at least one branch"
run_check_fail "empty pick value is rejected" \
  "$FIXTURE_DIR/revise_bad_pick_value_empty.cat" \
  "A \`pick\` needs at least one branch"
run_check_pass "nested pick patterns" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_pick_nested_patterns.cat"
run_check_fail "nested pick non-exhaustive names the missing case" \
  "$FIXTURE_DIR/revise_bad_pick_nested_non_exhaustive.cat" \
  "Non-exhaustive pick for choice type 'Result'. Missing case: \`Ok(None)\`"
run_check_fail "nested pick unreachable branch is rejected" \
  "$FIXTURE_DIR/revise_bad_pick_nested_unreachable.cat" \
  "Unreachable pick branch: \`Ok(Some(_))\` is already covered"
run_check_fail "nested pick unknown variant is rejected" \
  "$FIXTURE_DIR/revise_bad_pick_nested_unknown_variant.cat" \
  "Unknown choice variant 'Smoe' for type 'Maybe'"
run_check_fail "nested pick arity is rejected" \
  "$FIXTURE_DIR/revise_bad_pick_nested_arity.cat" \
  "Pattern 'Some' expects 1 payload pattern, got 2"
run_check_fail "nested pick duplicate binding is rejected" \
  "$FIXTURE_DIR/revise_bad_pick_nested_duplicate_binding.cat" \
  "Duplicate pick binding: extra"
run_check_fail "nested variant pattern on a plain payload is rejected" \
  "$FIXTURE_DIR/revise_bad_pick_nested_variant_on_plain.cat" \
  "Pattern 'Some(...)' is a choice variant pattern, but this position has type Int32"
run_check_fail "nested tuple pattern on a plain payload is rejected" \
  "$FIXTURE_DIR/revise_bad_pick_nested_tuple_on_plain.cat" \
  "Tuple pick pattern at value payload requires a tuple value, got Int32"
run_check_fail "pick guard is rejected by name" \
  "$FIXTURE_DIR/revise_bad_pick_guard.cat" \
  "Pick guards are not part of Cat"
run_check_fail "pick or-pattern is rejected by name" \
  "$FIXTURE_DIR/revise_bad_pick_or_pattern.cat" \
  "Or-patterns are not part of Cat"
run_check_pass "nested owned payload from a borrowed pick binds ref payload" \
  "$FIXTURE_DIR/revise_pick_ref_nested_owned_payload.cat"
run_check_fail "literal pick pattern is rejected by name" \
  "$FIXTURE_DIR/revise_bad_pick_literal_pattern.cat" \
  "Literal patterns are not supported yet"
run_check_fail "reserved vec parameter name is rejected" \
  "$FIXTURE_DIR/revise_bad_reserved_vec_param.cat" \
  "'vec' is a reserved collection literal word"
run_check_fail "reserved set function name is rejected" \
  "$FIXTURE_DIR/revise_bad_reserved_set_function.cat" \
  "'set' is a reserved collection literal word"
run_check_fail "reserved map binding name is rejected" \
  "$FIXTURE_DIR/revise_bad_reserved_map_binding.cat" \
  "'map' is a reserved collection literal word"
run_check_pass "empty block headers and shape literal in call argument" \
  "$FIXTURE_DIR/revise_empty_block_headers.cat"
run_check_pass "ref mut scalar local borrow and write-through" \
  "$FIXTURE_DIR/revise_ref_mut_scalar_local.cat"
# Write-through carrier borrow (21 Des 2026): `a = 5` / `a += 1`
# through a `ref mut` scalar carrier writes to the borrowed storage
# and keeps the borrow live; it must not release the lexical token
# the way rebinding a read-only `ref` carrier does. Reborrowing a
# local carrier for one call is nested under its own borrow.
run_check_fail "second ref mut after scalar write-through stays rejected" \
  "$FIXTURE_DIR/revise_bad_ref_mut_scalar_write_through_alias.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`x\` while \`x\` is still borrowed."
run_check_fail "second ref mut after scalar compound write-through stays rejected" \
  "$FIXTURE_DIR/revise_bad_ref_mut_scalar_compound_alias.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`x\` while \`x\` is still borrowed."
run_check_fail "second ref mut of a field after carrier write-through stays rejected" \
  "$FIXTURE_DIR/revise_bad_ref_mut_scalar_field_alias.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`holder.count\` while \`holder.count\` is still borrowed."
run_check_pass "reborrowing a local ref mut carrier for one call" \
  "$FIXTURE_DIR/revise_ref_mut_carrier_reborrow.cat"
run_check_pass "rebinding a read-only ref carrier releases the old owner" \
  "$FIXTURE_DIR/revise_ref_rebind_release.cat"
run_check_fail "two sibling reborrows of one ref mut carrier stay rejected" \
  "$FIXTURE_DIR/revise_bad_ref_mut_sibling_reborrow.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`x\` while \`x\` is still borrowed."
run_check_fail "writing through a parent carrier while its reborrow is live stays rejected" \
  "$FIXTURE_DIR/revise_bad_ref_mut_parent_write_while_reborrow.cat" \
  "error[CAT0202]: Cannot mutate \`x\` while \`x\` is still borrowed."
run_check_fail "ref mut of an immutable scalar names the reason" \
  "$FIXTURE_DIR/revise_bad_ref_mut_immutable.cat" \
  "Cannot create \`ref mut\` borrow of 'x' because 'x' is immutable"
run_check_fail "borrow of a temporary names the fix" \
  "$FIXTURE_DIR/revise_bad_borrow_temporary.cat" \
  "bind the value to a local variable first, then borrow that variable"
run_check_fail "assign to immutable binding hints var" \
  "$FIXTURE_DIR/revise_bad_assign_immutable_hint.cat" \
  "= help: declare it with \`var\`"
run_check_fail "member assign on immutable owner hints var" \
  "$FIXTURE_DIR/revise_bad_member_assign_immutable_hint.cat" \
  "= help: declare the owner with \`var\`"
run_check_fail "discarded owned temporary hints explicit drop" \
  "$FIXTURE_DIR/revise_bad_discarded_owned_temporary_hint.cat" \
  "= help: bind it to a name"

# Keputusan final 2026-12-19 poin 7-9: annotation @, payload choice
# posisional, bitwise + `is`.
run_check_pass "builtin annotations constructor and test" \
  "$FIXTURE_DIR/revise_annotation_builtins.cat"
run_check_warning_code "deprecated call warns" \
  "$FIXTURE_DIR/revise_annotation_deprecated.cat" \
  "CAT0118" "is deprecated"
run_check_warning_code "compat since ok and deprecated fields warn" \
  "$FIXTURE_DIR/revise_compat_since_deprecated.cat" \
  "CAT0118" "use 'fresh' instead"
run_check_fail "compat since newer than edition is CAT0120" \
  "$FIXTURE_DIR/revise_bad_compat_since_future.cat" \
  "error[CAT0120]: 'future' is not available until version 0.5.0"
run_check_fail "compat removed API is CAT0121" \
  "$FIXTURE_DIR/revise_bad_compat_removed.cat" \
  "error[CAT0121]: 'gone' was deprecated in 0.3.0 and removed in 0.4.0"
run_check_fail "compat unknown annotation field is rejected" \
  "$FIXTURE_DIR/revise_bad_compat_field.cat" \
  "Unknown field 'bogus' in '@since(...)'"
run_check_fail "compat bad version is rejected" \
  "$FIXTURE_DIR/revise_bad_compat_version.cat" \
  "Field 'version' of '@since' must be a version like"
run_check_fail "compat deprecation window is one release" \
  "$FIXTURE_DIR/revise_bad_compat_one_release.cat" \
  "deprecation lasts exactly one"
run_check_warning_code "compat deprecated shape warns" \
  "$FIXTURE_DIR/revise_compat_shape_deprecated.cat" \
  "CAT0118" "use 'NewPoint' instead"
run_check_fail "compat since shape newer than edition is CAT0120" \
  "$FIXTURE_DIR/revise_bad_compat_shape_since.cat" \
  "error[CAT0120]: 'Future' is not available until version 0.9.0"
run_check_fail "unknown annotation is an error" \
  "$FIXTURE_DIR/revise_bad_annotation_unknown.cat" \
  "Unknown annotation '@sparkle'"
run_check_fail "annotation without @ names the fix" \
  "$FIXTURE_DIR/revise_bad_annotation_no_at.cat" \
  "Annotations start with '@'"
run_check_fail "constructor on fn is rejected" \
  "$FIXTURE_DIR/revise_bad_annotation_wrong_target.cat" \
  "cannot be used on a fn"
run_check_fail "annotation arguments are rejected" \
  "$FIXTURE_DIR/revise_bad_annotation_arguments.cat" \
  "takes no arguments"
run_check_pass "test signature unit form" \
  "$FIXTURE_DIR/revise_test_signature_ok.cat"
run_check_fail "test function with parameters is rejected" \
  "$FIXTURE_DIR/revise_bad_test_signature_param.cat" \
  "cannot take parameters"
run_check_fail "test function returning a value is rejected" \
  "$FIXTURE_DIR/revise_bad_test_signature_return.cat" \
  "cannot return 'Int32'"
run_check_fail "test function returning Bool is rejected" \
  "$FIXTURE_DIR/revise_bad_test_signature_bool.cat" \
  "cannot return 'Bool'"
run_check_fail "generic test function is rejected" \
  "$FIXTURE_DIR/revise_bad_test_signature_generic.cat" \
  "cannot be generic"
run_check_fail "test annotation on main is rejected" \
  "$FIXTURE_DIR/revise_bad_test_signature_main.cat" \
  "cannot be used on 'main'"
run_check_pass "positional choice payload" \
  "$FIXTURE_DIR/revise_choice_positional_payload.cat"
run_check_fail "named choice payload declaration is rejected" \
  "$FIXTURE_DIR/revise_bad_choice_named_payload_decl.cat" \
  "Choice payloads are positional"
run_check_fail "named choice payload pattern is rejected" \
  "$FIXTURE_DIR/revise_bad_choice_named_payload_pattern.cat" \
  "Choice payload patterns are positional"
run_check_fail "named choice payload construction is rejected" \
  "$FIXTURE_DIR/revise_bad_choice_named_payload_construct.cat" \
  "Named arguments are not part of Cat"
run_check_pass "bitwise operators and precedence" \
  "$FIXTURE_DIR/revise_bitwise_operators.cat"
run_check_pass "shift-left overflow is tracked" \
  "$FIXTURE_DIR/revise_shift_left_overflow.cat"
count_case
shift_left_mir="$("$CLAW_EXE" mir "$FIXTURE_DIR/revise_shift_left_overflow.cat")"
if [[ "$shift_left_mir" != *"shift_left"* || "$shift_left_mir" != *"[overflow-check]"* ]]; then
  echo "shift-left MIR did not track shift_left / overflow-check" >&2
  exit 1
fi
count_case
shift_left_lir="$("$CLAW_EXE" lir "$FIXTURE_DIR/revise_shift_left_overflow.cat")"
if [[ "$shift_left_lir" != *"shift_left"* || "$shift_left_lir" != *"[overflow-check]"* ]]; then
  echo "shift-left LIR did not track shift_left / overflow-check" >&2
  exit 1
fi
run_check_fail "bitwise on float is rejected" \
  "$FIXTURE_DIR/revise_bad_bitwise_float.cat" \
  "requires integer operands of the same type"
run_check_fail "bitwise on Bool is rejected" \
  "$FIXTURE_DIR/revise_bad_bitwise_bool.cat" \
  "requires integer operands of the same type"
run_check_fail "bitwise mixed widths are rejected" \
  "$FIXTURE_DIR/revise_bad_bitwise_mixed_width.cat" \
  "requires integer operands of the same type"
run_check_pass "is operator tests choice variant" \
  "$FIXTURE_DIR/revise_is_operator.cat"
run_check_fail "is on non-choice is rejected" \
  "$FIXTURE_DIR/revise_bad_is_non_choice.cat" \
  "only tests a choice variant"
run_check_fail "is unknown variant is rejected" \
  "$FIXTURE_DIR/revise_bad_is_unknown_variant.cat" \
  "Unknown choice variant 'square'"
run_check_fail "is binding form is rejected" \
  "$FIXTURE_DIR/revise_bad_is_binding.cat" \
  "does not bind payload values"

# PRD section 22 points 1-3 (keputusan desain final teratifikasi, 19 Dec 2026):
# generic functions with `with T: Contract` bounds checked at the
# definition, generic implements with the orphan rule and no
# specialization, builtin Show/Default with `@derive`, and
# auto-derived Send/Sync. Frontend tracking is complete through
# HIR/MIR/LIR; native monomorphization slices 1-2 (generic
# free functions and generic methods at concrete type
# arguments/receivers, owned/aggregate included), builtin
# scalar/text Show/Default, and `@derive(Show)` in
# construction form (format decided 2026-12-23) execute on
# the default backend (default-matrix gate).
generic_dir="$FIXTURE_DIR/generic_contracts"
run_check_pass "generic fn bounds inference explicit expected" "$generic_dir/generic_fn_show.cat"
run_check_pass "generic identity Str exact inferred explicit annotated carriers" "$generic_dir/generic_str_identity.cat"
run_check_fail "generic Str mismatch String rejected" "$generic_dir/bad_generic_str_mismatch.cat" "Call argument type mismatch: expected String, got Str"
run_check_pass "generic method admission fixture frontend complete" "$generic_dir/admission_generic_method.cat"
run_check_pass "generic implements contract and inherent" "$generic_dir/generic_implements.cat"
run_check_pass "closure mentioning a type parameter frontend complete" "$generic_dir/closure_type_param.cat"
run_check_pass "orphan rule local contract builtin type" "$generic_dir/orphan_local_contract.cat"
run_check_pass "derive Show Default shape generic, Show choice" "$generic_dir/derive_show_default.cat"
run_check_fail "derive Default choice rejected unused" "$generic_dir/bad_derive_default_choice.cat" "\`@derive(Default)\` on choice 'Color' is rejected by design"
run_check_pass "derive Show construction form nested generic" "$generic_dir/derive_show_format.cat"
run_check_pass "Anchor Show construction form" "$generic_dir/anchor_show.cat"
run_check_fail "Id Arena Pool Show rejected, tutor get element" "$generic_dir/bad_id_arena_pool_show.cat" "show that element"
run_check_fail "Arena Show f-string rejected, tutor get element" "$generic_dir/bad_arena_show_fstring.cat" "show that element"
run_check_fail "Pool Show derive field rejected, tutor get element" "$generic_dir/bad_pool_show_derive_field.cat" "show that element"
run_check_fail "Id Show bound rejected, tutor get element" "$generic_dir/bad_id_show_bound.cat" "show that element"
# Set/Map/Queue Show is staged (no decided text form), so every
# position that requires Show rejects in `claw check` with
# CAT0109 and the scan/len tutor -- never a backend admission
# rejection at build time. The legal neighbours (len/scan,
# empty Default, Vec/Maybe/derived Show) stay legal.
for smq_show_fixture in bad_set_map_queue_show.cat \
    bad_set_map_queue_show_fstring.cat \
    bad_set_map_queue_show_derive_field.cat \
    bad_set_map_queue_show_bound.cat \
    bad_set_map_queue_show_nested.cat \
    bad_set_map_queue_show_workspace; do
  count_case
  echo "[check/fail] Set/Map/Queue Show rejected in check: $smq_show_fixture"
  if smq_show_output="$("$CLAW_EXE" check "$generic_dir/$smq_show_fixture" 2>&1)"; then
    echo "Set/Map/Queue Show fixture $smq_show_fixture unexpectedly passed check" >&2
    exit 1
  fi
  for smq_expect in "error[CAT0109]" "scan" "len()"; do
    if [[ "$smq_show_output" != *"$smq_expect"* ]]; then
      echo "Set/Map/Queue Show fixture $smq_show_fixture missing '$smq_expect':\n$smq_show_output" >&2
      exit 1
    fi
  done
  if [[ "$smq_show_output" == *"admission"* || \
        "$smq_show_output" == *"native backend"* || \
        "$smq_show_output" == *"subset"* ]]; then
    echo "Set/Map/Queue Show fixture $smq_show_fixture leaked a backend admission diagnostic:\n$smq_show_output" >&2
    exit 1
  fi
done
run_check_pass "Set/Map/Queue len scan Default and Vec Maybe Show stay legal" "$generic_dir/set_map_queue_no_show_valid.cat"
run_check_pass "Send Sync auto-derived bounds" "$generic_dir/send_sync_bounds.cat"
run_check_pass "generic operator through bound" "$generic_dir/generic_operator.cat"
run_check_fail "bound inside brackets generic parse error" "$generic_dir/bad_bound_in_brackets.cat" "Expected ']' after type parameters"
run_check_fail "bound unknown parameter rejected" "$generic_dir/bad_bound_unknown_param.cat" "names type parameter 'U'"
run_check_fail "bound unknown contract rejected" "$generic_dir/bad_bound_unknown_contract.cat" "Unknown contract 'Sparkle'"
run_check_fail "duplicate bound rejected" "$generic_dir/bad_bound_duplicate.cat" "Duplicate bound 'T: Show'"
run_check_fail "bound method missing rejected" "$generic_dir/bad_bound_method_missing.cat" "has no method 'describe'"
run_check_fail "bound field access rejected" "$generic_dir/bad_bound_field_access.cat" "only offers what its bounds promise"
run_check_fail "call bound unsatisfied rejected" "$generic_dir/bad_call_bound_unsatisfied.cat" "does not implement contract 'Show'"
run_check_fail "explicit type args arity rejected" "$generic_dir/bad_explicit_type_args_arity.cat" "expects 1 type argument(s), got 2"
run_check_fail "type args on plain fn rejected" "$generic_dir/bad_type_args_on_plain_fn.cat" "is not generic, so it takes no type arguments"
run_check_fail "cannot infer rejected" "$generic_dir/bad_cannot_infer.cat" "Cannot infer type parameter 'T'"
run_check_fail "infer conflict rejected" "$generic_dir/bad_infer_conflict.cat" "is inferred as both"
run_check_fail "generic method rejected" "$generic_dir/bad_generic_method.cat" "Generic methods are not supported yet"
run_check_fail "generic main rejected" "$generic_dir/bad_generic_main.cat" "cannot be generic"
run_check_fail "orphan foreign foreign rejected" "$generic_dir/bad_orphan_foreign_foreign.cat" "Orphan implementation"
run_check_fail "overlap generic concrete rejected" "$generic_dir/bad_overlap_generic_concrete.cat" "Overlapping implementations of contract 'Show'"
run_check_fail "overlap derive manual rejected" "$generic_dir/bad_overlap_derive_manual.cat" "Overlapping implementations of contract 'Show'"
run_check_fail "manual Send rejected" "$generic_dir/bad_manual_send.cat" "cannot be implemented by hand"
run_check_fail "derive Send rejected" "$generic_dir/bad_derive_send.cat" "is not allowed"
run_check_fail "derive user contract rejected" "$generic_dir/bad_derive_user_contract.cat" "cannot be derived"
run_check_fail "derive field not Show rejected" "$generic_dir/bad_derive_field_not_show.cat" "does not implement 'Show'"
run_check_fail "redeclare Show rejected" "$generic_dir/bad_redeclare_show.cat" "builtin stdlib contract"
run_check_fail "default missing rejected" "$generic_dir/bad_default_missing.cat" "does not implement contract 'Default'"
run_check_fail "default unbounded param rejected" "$generic_dir/bad_default_unbounded_param.cat" "does not implement contract 'Default'"
run_check_fail "show missing rejected" "$generic_dir/bad_show_missing.cat" "does not implement contract 'Show'"
run_check_fail "Send bound unsatisfied rejected" "$generic_dir/bad_send_unsatisfied.cat" "does not implement contract 'Send'"
count_case
generic_hir="$("$CLAW_EXE" hir "$generic_dir/generic_fn_show.cat")"
if [[ "$generic_hir" != *"hir.fn show_it[T]"* ||
      "$generic_hir" != *"with T: Show"* ||
      "$generic_hir" != *"show_it[Int32]"* ]]; then
  echo "generic HIR did not track type parameters, bounds, instantiation" >&2
  exit 1
fi
count_case
derive_hir="$("$CLAW_EXE" hir "$generic_dir/derive_show_default.cat")"
if [[ "$derive_hir" != *"hir.annotation @derive(Show, Default)"* ||
      "$derive_hir" != *"hir.facts Point derive=[Show, Default] send=true sync=true"* ||
      "$derive_hir" != *"hir.facts Box derive=[Show, Default] send=if T: Send sync=if T: Sync"* ||
      "$derive_hir" != *"Box[Int32].default()"* ]]; then
  echo "derive HIR did not track derive facts / default call" >&2
  exit 1
fi
count_case
generic_mir="$("$CLAW_EXE" mir "$generic_dir/generic_fn_show.cat")"
if [[ "$generic_mir" != *"mir.fn show_it[T]"* ||
      "$generic_mir" != *"with T: Show"* ||
      "$generic_mir" != *"call show_it[Int32]"* ||
      "$generic_mir" != *"[builtin=Generic.call]"* ||
      "$generic_mir" != *"[builtin=Show.show]"* ||
      "$generic_mir" != *"[builtin=Default.default]"* ]]; then
  echo "generic MIR did not track template, instantiation, tags" >&2
  exit 1
fi
count_case
generic_lir="$("$CLAW_EXE" lir "$generic_dir/generic_implements.cat")"
if [[ "$generic_lir" != *"lir.fn Box.describe[T]"* ||
      "$generic_lir" != *"with T: Show"* ||
      "$generic_lir" != *"[contract=Describe]"* ||
      "$generic_lir" != *"hook builtin.Generic.method"* ||
      "$generic_lir" != *"hook builtin.Generic.call"* ]]; then
  echo "generic LIR did not track generic implements / tags" >&2
  exit 1
fi
count_case
derive_mir="$("$CLAW_EXE" mir "$generic_dir/derive_show_default.cat")"
if [[ "$derive_mir" != *"facts derive=[Show, Default] send=true sync=true"* ||
      "$derive_mir" != *"facts derive=[Show, Default] send=if T: Send sync=if T: Sync"* ]]; then
  echo "derive MIR did not track contract facts" >&2
  exit 1
fi
count_case

# Scalar final (PRD section 22 points 12-13): Char scalar, String
# UTF-8 without integer indexing, Unit as a full value, overflow
# panic in every mode with checked_*/wrapping_*/saturating_*.
scalar_final_dir="$FIXTURE_DIR/scalar_final"
run_check_pass "scalar_final/unit_value" "$scalar_final_dir/revise_unit_value.cat"
run_check_pass "scalar_final/char_string_scalar" "$scalar_final_dir/revise_char_string_scalar.cat"
run_check_pass "scalar_final/overflow_methods" "$scalar_final_dir/revise_overflow_methods.cat"
run_check_fail "scalar_final/str_integer_index" "$scalar_final_dir/revise_bad_str_integer_index.cat" "cannot be indexed by an integer: text is UTF-8"
run_check_fail "scalar_final/string_integer_index" "$scalar_final_dir/revise_bad_string_integer_index.cat" "cannot be indexed by an integer: text is UTF-8"
run_check_fail "scalar_final/checked_float" "$scalar_final_dir/revise_bad_checked_float.cat" "is only available on integer types"
run_check_fail "scalar_final/checked_char" "$scalar_final_dir/revise_bad_checked_char.cat" "is only available on integer types"
run_check_fail "scalar_final/checked_bool" "$scalar_final_dir/revise_bad_checked_bool.cat" "is only available on integer types"
run_check_fail "scalar_final/checked_arg_type" "$scalar_final_dir/revise_bad_checked_arg_type.cat" "Int32"
run_check_fail "scalar_final/checked_arity" "$scalar_final_dir/revise_bad_checked_arity.cat" "expects 1 argument, got 2"
run_check_fail "scalar_final/checked_neg_arg" "$scalar_final_dir/revise_bad_checked_neg_arg.cat" "expects 0 arguments, got 1"
run_check_fail "scalar_final/checked_discard" "$scalar_final_dir/revise_bad_checked_discard.cat" "the \`Maybe\` from \`checked_add\` must be used"
run_check_fail "scalar_final/unit_print" "$scalar_final_dir/revise_bad_unit_print.cat" "Unit"
run_check_fail "scalar_final/unit_arithmetic" "$scalar_final_dir/revise_bad_unit_arithmetic.cat" "Incompatible arithmetic operands: Unit and Unit"
run_check_fail "scalar_final/unit_order" "$scalar_final_dir/revise_bad_unit_order.cat" "Bool, Str and Unit support == and != only"
# Frontend tracking: HIR carries Unit/checked types, MIR/LIR carry
# the overflow-check tag and Int32.checked_add builtin tag.
count_case
scalar_hir="$("$CLAW_EXE" hir "$scalar_final_dir/revise_overflow_methods.cat")"
if [[ "$scalar_hir" != *"checked_add"* || "$scalar_hir" != *"Maybe[Int32]"* ]]; then
  echo "scalar HIR did not track checked_add / Maybe[Int32]" >&2
  exit 1
fi
count_case
scalar_mir="$("$CLAW_EXE" mir "$scalar_final_dir/revise_overflow_methods.cat")"
if [[ "$scalar_mir" != *"call max32.checked_add"* || "$scalar_mir" != *"[overflow-check]"* ]]; then
  echo "scalar MIR did not track checked_add / overflow-check" >&2
  exit 1
fi
count_case
scalar_lir="$("$CLAW_EXE" lir "$scalar_final_dir/revise_overflow_methods.cat")"
if [[ "$scalar_lir" != *"hook builtin.Int32.checked_add"* || "$scalar_lir" != *"[overflow-check]"* ]]; then
  echo "scalar LIR did not track Int32.checked_add / overflow-check" >&2
  exit 1
fi
count_case
unit_hir="$("$CLAW_EXE" hir "$scalar_final_dir/revise_unit_value.cat")"
if [[ "$unit_hir" != *"Unit"* ]]; then
  echo "unit HIR did not track Unit values" >&2
  exit 1
fi

# Legacy seal (2026-12-21): scan over a Str borrows the owner,
# Self/Fn/Tuple internal names are sealed, the dead `fail`
# keyword is an ordinary identifier, and near-miss methods
# point at the supported form.
run_check_fail "reassigning a String while scanning its as_str view is rejected" \
  "$FIXTURE_DIR/revise_bad_scan_str_reassign_owner.cat" \
  "still borrowed"
run_check_fail "moving a String while scanning its as_str view is rejected" \
  "$FIXTURE_DIR/revise_bad_scan_str_move_owner.cat" \
  "still borrowed"
run_check_pass "scan Str: read owner, replace after stop, literal/temporary owners" \
  "$FIXTURE_DIR/revise_scan_str_owner_after.cat"
run_check_fail "Self outside contract/implements is rejected by name" \
  "$FIXTURE_DIR/revise_bad_self_outside_contract.cat" \
  "only available inside a contract or an implements block"
run_check_fail "bare Fn type is rejected with the fn(A) -> R hint" \
  "$FIXTURE_DIR/revise_bad_bare_fn_type.cat" \
  "is not a type you can write"
run_check_fail "bare Tuple type is rejected with the (A, B) hint" \
  "$FIXTURE_DIR/revise_bad_bare_tuple_type.cat" \
  "is not a type you can write"
run_check_pass "fail is an ordinary identifier" \
  "$FIXTURE_DIR/revise_fail_identifier.cat"
# Body-less/share seal (2026-12-21): body-less declarations exist
# only as contract methods and foreign c signatures; share on an
# implements/contract block had no effect and is rejected by name.
run_check_fail "function without a body is rejected by name" \
  "$FIXTURE_DIR/revise_bad_fn_without_body.cat" \
  "Function 'ghost' has no body"
run_check_fail "implements method without a body is rejected by name" \
  "$FIXTURE_DIR/revise_bad_implements_method_without_body.cat" \
  "Function 'poke' has no body"
run_check_fail "contract method with a body is rejected by name" \
  "$FIXTURE_DIR/revise_bad_contract_method_body.cat" \
  "Contract method 'value' cannot have a body"
run_check_fail "share implements is rejected by name" \
  "$FIXTURE_DIR/revise_bad_share_implements.cat" \
  "\`share\` cannot be used on an \`implements\` block"
run_check_pass "share contract declaration is accepted" \
  "$FIXTURE_DIR/revise_share_contract.cat"
run_check_fail "String.starts_with points at as_str() first" \
  "$FIXTURE_DIR/revise_bad_string_starts_with.cat" \
  "text.as_str().starts_with"
run_check_fail "String.contains points at as_str() first" \
  "$FIXTURE_DIR/revise_bad_string_contains.cat" \
  "text.as_str().contains"
run_check_fail "String.get points at as_str() first" \
  "$FIXTURE_DIR/revise_bad_string_get.cat" \
  "text.as_str().get"
run_check_pass "Str search through as_str() checks" \
  "$FIXTURE_DIR/revise_string_as_str_search.cat"
# Str/String conversion pair (ratified design decision, 2026-12-23): as_str
# borrows without allocating (identity on a Str, bound to the
# same source), to_string copies into an owned String.
# String.from is staged for a future non-Str source (ratified design decision,
# 2026-12-23, resolving the overlap): a Str argument is
# tutored to to_string(), and no non-Str source is ratified
# yet, so Char/Span[UInt8]/String/arity forms are rejected
# by name too. String.to_string is not a second spelling of
# clone().
run_check_pass "Str.as_str identity and Str.to_string owned copy check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_str_string_conversion.cat"
run_check_pass "cross-module Str.to_string/as_str check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_str_string_workspace/main.cat"
run_check_fail "replacing an owner while its Str.as_str identity view is live is rejected" \
  "$FIXTURE_DIR/revise_bad_str_as_str_replace_owner.cat" \
  "still borrowed"
run_check_fail "moving an owner while its Str.as_str identity view is live is rejected" \
  "$FIXTURE_DIR/revise_bad_str_as_str_move_owner.cat" \
  "still borrowed"
run_check_fail "Str.as_str identity view cannot escape a local owner" \
  "$FIXTURE_DIR/revise_bad_str_as_str_local_return.cat" \
  "must come from one of the function's ref parameters"
run_check_fail "String.to_string points at clone()" \
  "$FIXTURE_DIR/revise_bad_string_to_string.cat" \
  "copy it with \`text.clone()\`"
run_check_fail "Str.to_string arity is checked" \
  "$FIXTURE_DIR/revise_bad_str_to_string_arity.cat" \
  "expects 0 arguments, got 1"
run_check_fail "Vec unknown sub-view method gets generic span tutor" \
  "$FIXTURE_DIR/revise_bad_vec_subview_method.cat" \
  "values.try_span(start, end)"
run_check_fail "String.from(Str literal) points at to_string()" \
  "$FIXTURE_DIR/revise_bad_string_from_str_literal.cat" \
  '`String.from` does not take a `Str` source'
run_check_fail "String.from(Str view) points at to_string()" \
  "$FIXTURE_DIR/revise_bad_string_from_str_view.cat" \
  'write `value.to_string()`'
run_check_fail "string.from lowercase is the same staged rejection" \
  "$FIXTURE_DIR/revise_bad_string_from_lowercase.cat" \
  '`String.from` does not take a `Str` source'
run_check_fail "String.from(Char) is staged, not silently accepted" \
  "$FIXTURE_DIR/revise_bad_string_from_char.cat" \
  'no such source is ratified yet, so it does not accept `Char`'
run_check_fail "String.from(Span[UInt8]) is closed, tutors text_from_utf8" \
  "$FIXTURE_DIR/revise_bad_string_from_byte_span.cat" \
  'byte-to-text decoding is `text_from_utf8`'
run_check_fail "String.from(String) points at clone()" \
  "$FIXTURE_DIR/revise_bad_string_from_string.cat" \
  'copy an owned `String` with `value.clone()`'
run_check_fail "String.from() arity names the staged status" \
  "$FIXTURE_DIR/revise_bad_string_from_arity.cat" \
  '`String.from` is staged for a future non-`Str` source'
run_check_pass "bundled std.string builder and chars check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_string_builder_native.cat"
run_check_fail "missing stdlib module names the searched stdlib" \
  "$FIXTURE_DIR/revise_bad_std_missing_module.cat" \
  "Unable to resolve standard library module 'std.no_such_module'"
run_check_fail "missing stdlib item uses the shared-surface diagnostic" \
  "$FIXTURE_DIR/revise_bad_std_missing_item.cat" \
  "does not share item 'NoSuchBuilder'"
run_check_pass "std package gate binds like a library package" \
  "$FIXTURE_DIR/revise_std_package_gate.cat"
run_check_pass "x.to[T]() safe integer conversion checks" \
  "$FIXTURE_DIR/revise_to_conversion.cat"
run_check_fail "to[Char]() points at Char.from" \
  "$FIXTURE_DIR/revise_bad_to_char.cat" \
  "reached only through"
run_check_fail "to[T]() on a float receiver is rejected by name" \
  "$FIXTURE_DIR/revise_bad_to_float.cat" \
  "needs an integer receiver"
run_check_fail "discarded to[T]() Maybe is must-use" \
  "$FIXTURE_DIR/revise_bad_to_discard.cat" \
  "must be used; handle \`None\` for a value outside"
run_check_pass "Unit collection elements check" \
  "$FIXTURE_DIR/revise_unit_collections.cat"
# Cast-target seal (2026-12-22, inventory probe P10): the parser
# kept only the bare target name, so `value as ref Int64` and
# `value as Int64[Int32]` checked as plain casts.
run_check_fail "cast to a ref view is rejected by name" \
  "$FIXTURE_DIR/revise_bad_cast_ref_target.cat" \
  "casting target must be a numeric type, got ref Int64"
run_check_fail "cast to a ref mut view is rejected by name" \
  "$FIXTURE_DIR/revise_bad_cast_ref_mut_target.cat" \
  "casting target must be a numeric type, got ref mut Float64"
run_check_fail "cast to a scoped ref view is rejected by name" \
  "$FIXTURE_DIR/revise_bad_cast_scoped_ref_target.cat" \
  "casting target must be a numeric type, got ref[s] Int64"
run_check_fail "cast target type arguments are rejected by name" \
  "$FIXTURE_DIR/revise_bad_cast_generic_target.cat" \
  "casting target must be a numeric type, got Int64[Int32]"

# Auto-deref (2026-12-22): no `*` operator, plain scalars read
# through `ref`/`ref mut`, owned aggregates never copy out.
run_check_pass "auto-deref plain scalar through ref and ref mut" \
  "$FIXTURE_DIR/revise_auto_deref.cat"
run_check_fail "star deref is rejected with the auto-deref tutor" \
  "$FIXTURE_DIR/revise_bad_star_deref.cat" \
  "Cat has no \`*\` deref operator"
run_check_fail "owned field does not copy out through a ref" \
  "$FIXTURE_DIR/revise_bad_owned_copy_through_ref.cat" \
  "expected String, got ref String"

# Dataflow borrow last-use release (2026-12-22): a borrow ends
# at the carrier's last use, not at lexical scope end. The
# guards stay rejected: use after owner mutation, closure
# capture, and an outer carrier reused by the next iteration.
run_check_pass "borrow ends at last use (owner mutate, span push, loop, branch)" \
  "$FIXTURE_DIR/revise_borrow_last_use.cat"
run_check_fail "borrow used after owner mutation stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_use_after_owner_mutate.cat" \
  "error[CAT0201]: Cannot assign to \`x\` while \`x\` is still borrowed."
run_check_fail "closure-captured carrier never releases early" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_capture_mutate.cat" \
  "error[CAT0202]: Cannot change \`x\` while a closure that borrows it is still alive."
run_check_fail "outer carrier reused by next loop iteration stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_loop_outer_carrier.cat" \
  "error[CAT0201]: Cannot assign to \`x\` while \`x\` is still borrowed."

# Rebind kills the previous borrow (2026-12-22): uses after
# `view = data.span()` read the new view, so a push between
# the old view's last read and the rebind checks and runs.
# The guards stay rejected: old view read after the push,
# conditional (branch-join) rebind, outer carrier in a loop,
# closure capture, live pick/try/alias borrows, a shadowed
# same-name rebind, and a rebind whose right-hand side reads
# the old view.
run_check_pass "carrier rebind kills previous borrow (span push, ref, branch, loop-local)" \
  "$FIXTURE_DIR/revise_borrow_reassign_kill.cat"
run_check_fail "old view read after push before rebind stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_use_after_push_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "conditional rebind does not kill at the branch join" \
  "$FIXTURE_DIR/revise_bad_borrow_conditional_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "conditional outer carrier rebind inside loop stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_loop_outer_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "closure-captured carrier rebind stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_capture_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "live pick branch borrow blocks push before copy rebind" \
  "$FIXTURE_DIR/revise_bad_borrow_pick_live_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "try-inherited borrow token blocks reset before copy rebind" \
  "$FIXTURE_DIR/revise_bad_borrow_try_inherit_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`arena\` while \`arena\` is still borrowed."
run_check_fail "shadowed same-name rebind does not kill outer carrier" \
  "$FIXTURE_DIR/revise_bad_borrow_shadow_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "live alias view blocks push before rebind" \
  "$FIXTURE_DIR/revise_bad_borrow_alias_live_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "rebind reading the old view keeps it live until the rebind" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_old_reassign.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."

# Rebind on every path (2026-12-23): the kill proof follows
# the structured flow, so rebinds in both `if` branches,
# every `pick` branch, a loop/scan body, or one branch while
# the other returns/stops/never reads the carrier again all
# release the old borrow before an owner mutation. The
# guards stay rejected: a branch read before its rebind, a
# right-hand side reading the old view, closure capture, a
# pick branch that skips the rebind, a swapped-branch read
# after the join, a loop read before its rebind, a live
# alias, a conditional loop whose rebind may never run
# before a read after it, a non-rebinding branch that
# reads the old view before returning, and rebinds inside
# a short-circuit right operand that may never evaluate.
run_check_pass "carrier rebind on every branch path kills previous borrow" \
  "$FIXTURE_DIR/revise_borrow_rebind_flow.cat"
run_check_pass "carrier rebind through loop and scan flow kills previous borrow" \
  "$FIXTURE_DIR/revise_borrow_rebind_loop_flow.cat"
run_check_fail "branch read before its rebind stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_branch_use_before_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "branch rebind reading the old view stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_branch_rhs_old_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "closure capture blocks both-branch rebind release" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_both_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "pick branch skipping the rebind stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_pick_partial_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "swapped-branch read after the join stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_swapped_use_after_join.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "loop read before its rebind stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_loop_use_before_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "live alias blocks both-branch rebind release" \
  "$FIXTURE_DIR/revise_bad_borrow_alias_both_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "conditional loop rebind before read after loop stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_loop_conditional_rebind_use_after.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "non-rebinding branch reading old view before return stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_other_branch_use_return.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "short-circuit right operand rebind may never run" \
  "$FIXTURE_DIR/revise_bad_borrow_short_circuit_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "live alias blocks merged-carrier rebind release" \
  "$FIXTURE_DIR/revise_bad_borrow_merge_alias_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."

# Carrier rebind nested inside a must-enter Array scan body
# (both branches, pick branches, inner loop/scan, stop/skip/
# return after rebind) kills the old borrow on every path to
# the read after the scan; the MIR gate must agree. A skip or
# stop path that reaches that read without rebinding stays
# rejected. A `ref mut` -> `ref` downgrade temporary nested in
# another call is legal (the result borrow exists only after
# the inner call returns); a downgrade under an already-live
# shared view, or followed by a `ref mut` argument of the same
# owner, stays rejected.
run_check_pass "carrier rebind nested in must-enter scan body" \
  "$FIXTURE_DIR/revise_borrow_scan_rebind_nested.cat"
run_check_fail "scan skip before rebind stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_scan_skip_before_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "scan stop before rebind stays rejected" \
  "$FIXTURE_DIR/revise_bad_borrow_scan_stop_before_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_pass "downgrade temporary nested in another call" \
  "$FIXTURE_DIR/revise_downgrade_temporary_nested.cat"
run_check_fail "downgrade under live shared argument stays rejected" \
  "$FIXTURE_DIR/revise_bad_downgrade_under_live_shared.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`other\` while \`other\` is still borrowed."
run_check_fail "downgrade under live alias stays rejected" \
  "$FIXTURE_DIR/revise_bad_downgrade_live_alias.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`other\` while \`other\` is still borrowed."
run_check_fail "downgrade then ref mut argument stays rejected" \
  "$FIXTURE_DIR/revise_bad_downgrade_then_mut_arg.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`other\` while \`other\` is still borrowed."
run_check_pass "downgrade temporary indexed in larger expression" \
  "$FIXTURE_DIR/revise_downgrade_temporary_index.cat"
run_check_fail "two downgrade temporaries in one call stay rejected" \
  "$FIXTURE_DIR/revise_bad_downgrade_pair_temporary.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`other\` while \`other\` is still borrowed."

# Residual borrow false-rejects (24 Des 2026): a `ref mut`
# method receiver is reserved while its arguments evaluate
# (two-phase borrow), a borrow-carrier temporary forwards its
# named owner's borrow through a by-value carrier parameter, a
# carrier recreated inside a loop releases through the flow
# proof in check as in the MIR gate, and a scan over a
# non-empty vec/string literal must-enters like an Array or
# range literal. Every dangerous pair stays rejected: a live
# Span or explicit ref alias across the call, moving the
# receiver root in an argument, a self-capturing closure
# stored into its own Vec, a carrier borrowing from a
# temporary owner or escaping a local one, mutating under a
# live forwarded carrier, calling a loop-recreated closure
# after its owner's iteration, a loop-condition carrier use,
# and a conditional or empty-literal scan rebind/assign.
run_check_pass "two-phase ref mut receiver borrow" \
  "$FIXTURE_DIR/revise_borrow_two_phase_receiver.cat"
run_check_fail "live Span across two-phase push stays rejected" \
  "$FIXTURE_DIR/revise_bad_two_phase_live_span.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`v\` while \`v\` is still borrowed."
run_check_fail "moving receiver root in argument stays rejected" \
  "$FIXTURE_DIR/revise_bad_two_phase_move_receiver.cat" \
  "error[CAT0201]: Use of moved value -> bag."
run_check_fail "self-capturing closure push stays rejected" \
  "$FIXTURE_DIR/revise_bad_two_phase_self_capture_push.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored in a Vec with \`push(...)\`"
run_check_fail "explicit ref argument aliasing receiver stays rejected" \
  "$FIXTURE_DIR/revise_bad_two_phase_ref_arg_alias.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`bag\` while \`bag.name\` is still borrowed."
run_check_pass "borrow-carrier temporary as by-value argument" \
  "$FIXTURE_DIR/revise_borrow_carrier_temporary_arg.cat"
run_check_fail "carrier temporary from temporary owner stays rejected" \
  "$FIXTURE_DIR/revise_bad_carrier_temporary_temp_owner.cat" \
  "error[CAT0114]: This view refers to a temporary value that is about to be destroyed."
run_check_fail "mutating under forwarded carrier stays rejected" \
  "$FIXTURE_DIR/revise_bad_carrier_temporary_mutate_after.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`h.values\` while \`h.values\` is still borrowed"
run_check_fail "returning forwarded carrier of local stays rejected" \
  "$FIXTURE_DIR/revise_bad_carrier_temporary_escape.cat" \
  "error[CAT0114]: Returned ref value must come from one of the function's ref parameters."
run_check_fail "ref mut alias of carrier temporary owner stays rejected" \
  "$FIXTURE_DIR/revise_bad_carrier_temporary_mut_alias.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`h\` while \`h.value\` is still borrowed"
run_check_pass "loop-recreated closure and carrier release" \
  "$FIXTURE_DIR/revise_borrow_loop_recreate_closure.cat"
run_check_fail "loop-recreated closure called after loop stays rejected" \
  "$FIXTURE_DIR/revise_bad_loop_recreate_closure_use_after.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "conditional loop recreate read after stays rejected" \
  "$FIXTURE_DIR/revise_bad_loop_recreate_closure_conditional.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "loop-condition carrier mutate stays rejected" \
  "$FIXTURE_DIR/revise_bad_loop_condition_carrier_mutate.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."
run_check_fail "mutate before recreated closure last call stays rejected" \
  "$FIXTURE_DIR/revise_bad_loop_closure_use_after_mutate.cat" \
  "error[CAT0202]: Cannot change \`text\` while a closure that borrows it is still alive."
run_check_pass "scan over non-empty vec/string literal must-enters" \
  "$FIXTURE_DIR/revise_borrow_scan_literal_must_enter.cat"
run_check_fail "scan over empty string literal does not definite-assign" \
  "$FIXTURE_DIR/revise_bad_scan_empty_string_assign.cat" \
  "error[CAT0200]: Use of possibly uninitialized value -> text."
run_check_fail "conditional rebind in literal scan stays rejected" \
  "$FIXTURE_DIR/revise_bad_scan_literal_conditional_rebind.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`data\` while \`data\` is still borrowed."

# False-reject audit fixes (23 Des 2026): a vec literal element
# starting with a builtin-named variable is not type arguments;
# a scan over a provably non-empty range literal must-enters
# (definite assignment and carrier-rebind kill, like Array),
# while a maybe-empty range proves nothing; a borrow-capture
# closure releases its capture borrow at the closure binding's
# last use, but a live later call or an escaping store stays
# rejected; field access through a `ref T` call result checks.
run_check_pass "vec literal builtin-named element before member call" \
  "$FIXTURE_DIR/revise_vec_literal_builtin_named_element.cat"
run_check_pass "scan range literal must-enter definite assignment and rebind" \
  "$FIXTURE_DIR/revise_scan_range_must_enter.cat"
run_check_fail "scan maybe-empty range does not definite-assign" \
  "$FIXTURE_DIR/revise_bad_scan_range_maybe_empty.cat" \
  "Use of possibly uninitialized value -> text"
run_check_pass "closure capture borrow ends at closure last use" \
  "$FIXTURE_DIR/revise_closure_capture_last_use.cat"
run_check_fail "closure returned through parameter rejected at check" \
  "$FIXTURE_DIR/revise_closure_capture_returned_check.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure capture owner mutate before last call stays rejected" \
  "$FIXTURE_DIR/revise_bad_closure_capture_live_use.cat" \
  "error[CAT0202]: Cannot change \`factor\` while a closure that borrows it is still alive."
run_check_fail "escaped closure capture store rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_capture_escape.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored in a choice payload"
run_check_pass "field access through ref aggregate call result" \
  "$FIXTURE_DIR/revise_ref_aggregate_field_temp.cat"

# Check/build parity for closure escape and static take
# (audit 2026-12-23): six patterns passed `check` and were
# rejected only at build (MIR drop-while-borrowed /
# borrowed-again). Direct stores among them (Maybe/Array/
# choice payload, push, returned container) now reject even
# earlier, at the store itself (sema CAT0114, 24 Des 2026);
# the outer-assignment and generic-identity routes keep the
# ownership CAT0202. A borrow-capture closure assigned to a
# binding outside its owner's scope is an escape however it
# is wrapped (plain, Maybe, Array, choice payload, generic
# identity, a storing push), returning it in a container is
# the same escape, a second live static `take()` handle
# borrows the pool again, and a view handed back from a
# closure call guards its argument's owner. The legal pairs
# (local borrow closure, call-only parameter, stored `move`
# closure, one take handle, closure-call view used before
# the owner changes) stay accepted.
run_check_pass "closure escape legal pairs stay accepted" \
  "$FIXTURE_DIR/revise_closure_escape_local_pairs.cat"
run_check_fail "closure escape to outer variable rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_outer_assign.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through Maybe to outer variable rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_maybe_outer.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through Array to outer variable rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_array_outer.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through choice payload to outer variable rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_choice_outer.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through generic identity to outer variable rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_generic_outer.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through generic identity return rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_generic_return.cat" \
  "error[CAT0202]: This closure escapes its owner: it holds a view of a source the compiler cannot prove which parameter it borrows from"
run_check_fail "closure escape through returned container rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_return_container.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through push to outer Vec rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_push_outer.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape from branch-local owner rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_if_branch.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "second live static take handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_take_twice_live.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "closure-call view owner replacement rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_call_borrow_conflict.cat" \
  "Cannot assign to \`text\` while \`text\` is still borrowed."

# Check/build parity residuals (25 Des 2026): a store in a
# constant-dead branch is no escape (check and admission
# prune the same literal edge), while the live conditional
# store and the ref-mut container helper store reject
# CAT0202 at check. A downgraded static Pool claim guards
# its root through the return equation, local, forwarded,
# and imported, so a second live claim rejects CAT0202 at
# check instead of panicking at runtime; one claim, a
# temporary carrier argument, and local closure assign /
# if-merge pairs stay accepted.
run_check_pass "closure param store in constant-dead branch stays accepted" \
  "$FIXTURE_DIR/revise_closure_param_escape_dead_branch.cat"
run_check_fail "closure param conditional store rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_cond_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through ref mut Vec parameter rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_refmut_vec_param.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_pass "one forwarded static Pool claim stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_legal.cat"
run_check_fail "second live static Pool claim rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_twice.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_twice::pool\` while \`revise_bad_static_claim_twice::pool\` is still borrowed."
run_check_fail "direct take while static Pool claim live rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_then_take.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_then_take::pool\` while \`revise_bad_static_claim_then_take::pool\` is still borrowed."
run_check_pass "one imported static Pool claim stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_imported/main.cat"
run_check_fail "second live imported static Pool claim rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_pass "one static Pool claim through a forwarding closure stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_closure_legal.cat"
run_check_fail "second live static Pool claim through a forwarding closure rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_closure.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_closure::pool\` while \`revise_bad_static_claim_closure::pool\` is still borrowed."
# Batch integrasi 32 irisan P1 (26 Des 2026): mutating an owner in
# any branch of a value a live carrier is written through
# (reset/alloc/helper/loop, Arena, a fresh binding, a
# later argument) and mutating a destination place's
# owner across its value (Vec push reallocating under
# the element address) reject CAT0202 at check; the
# exact legal pairs and a provably dead branch stay
# accepted. A static claim propagates through nested
# makers, triple nesting, generic/parameter forwarders,
# a parameter maker rechecked at the call site, fields,
# and merges, so a second live claim rejects CAT0202
# instead of panicking after check/build passed.
run_check_fail "owner reset in value branch under write-through carrier rejected at check" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_reset_if.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "owner alloc in value branch under write-through carrier rejected at check" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_alloc_helper_loop.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "helper owner mutation in value branch rejected at check" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_helper.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "loop owner mutation in value branch rejected at check" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_loop.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "arena reset in value branch under carrier rejected at check" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_arena_reset.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`arena\` while \`arena\` is still borrowed."
run_check_fail "owner reset in fresh binding value under live carrier rejected at check" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_binding_new.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "owner reset in later argument under carrier argument rejected at check" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_argument.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`pool\` while \`pool\` is still borrowed."
run_check_fail "destination owner push across assignment value rejected at check" \
  "$FIXTURE_DIR/revise_bad_borrow_rhs_destination_push.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`bags\` while the assignment to \`bags[].value\` is still evaluating its value."
run_check_pass "value-branch legal pairs stay accepted" \
  "$FIXTURE_DIR/revise_borrow_rhs_legal.cat"
run_check_pass "provably dead value branch owner mutation stays accepted" \
  "$FIXTURE_DIR/revise_borrow_rhs_dead_branch_legal.cat"
run_check_fail "second live claim through nested maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_nested_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_nested_maker::pool\` while \`revise_bad_static_claim_nested_maker::pool\` is still borrowed."
run_check_fail "second live claim through local maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_local_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_local_maker::pool\` while \`revise_bad_static_claim_local_maker::pool\` is still borrowed."
run_check_fail "second live claim through two grabbers rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_two_grabbers.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_two_grabbers::pool\` while \`revise_bad_static_claim_two_grabbers::pool\` is still borrowed."
run_check_fail "second live claim through triple nesting rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_triple_nested.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_triple_nested::pool\` while \`revise_bad_static_claim_triple_nested::pool\` is still borrowed."
run_check_fail "second live claim through generic identity rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_identity.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_generic_identity::pool\` while \`revise_bad_static_claim_generic_identity::pool\` is still borrowed."
run_check_fail "second live claim through generic maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_generic_maker::pool\` while \`revise_bad_static_claim_generic_maker::pool\` is still borrowed."
run_check_fail "second live claim through parameter forwarder rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_forwarder.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_forwarder::pool\` while \`revise_bad_static_claim_param_forwarder::pool\` is still borrowed."
run_check_fail "second live claim through parameter maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_maker::pool\` while \`revise_bad_static_claim_param_maker::pool\` is still borrowed."
run_check_fail "second live claim through field holder rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_field_holder.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_field_holder::pool\` while \`revise_bad_static_claim_field_holder::pool\` is still borrowed."
run_check_fail "second live claim through field store rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_field_store.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_field_store::pool\` while \`revise_bad_static_claim_field_store::pool\` is still borrowed."
run_check_fail "second live claim through merge maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_merge_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_merge_maker::pool\` while \`revise_bad_static_claim_merge_maker::pool\` is still borrowed."
# Batch integrasi 32 irisan claim-import (26 Des 2026): the nested
# static-claim summary and claim effects travel in every
# exported signature, so an imported maker (generic,
# field, parameter, method, module-qualified, contract,
# bound dispatch, re-export) stamps its claim root at the
# importer exactly as a local maker does. A second live
# claim rejects CAT0202 at check instead of panicking
# after check/validate/build passed; one claim stays
# accepted.
run_check_fail "two live claims through imported maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_maker/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through imported generic maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_generic_maker/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through imported generic identity rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_generic_identity/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through imported field holder rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_field_holder/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "field claim path survives imported identity rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_field_identity/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through imported parameter forwarder rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_param_pass/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through imported parameter maker wrap rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_param_wrap/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through triple-nested imported makers rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_triple/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through imported method maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_method_maker/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through module-qualified imported maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_module_qualified/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "imported callee claiming twice through parameter rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_run_twice/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through imported contract implementation rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_contract_concrete/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "bound dispatch maker in defining module rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_bound_dispatch/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "local generic over imported contract maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_contract_generic/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "two live claims through re-exported maker rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_reexport/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.inner::pool\` while \`src.inner::pool\` is still borrowed."
run_check_fail "imported callee claiming under live caller claim rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_run_once_live/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_pass "one claim through imported maker stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_imported_maker_legal/main.cat"
run_check_pass "one claim through nested maker stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_nested_legal.cat"
# Batch integrasi 34 irisan claim-ekstraksi (26 Des 2026): the
# element claim summary rides the container summary through
# every extraction (span/index, pop, get/get_mut/try_get,
# pick payload, scan item, replace/remove, try, parameter
# and maker/generic/closure-returned containers, stores by
# push/alloc/insert), so a second live claim through an
# extracted closure rejects CAT0202 at check instead of
# passing check/build and panicking `already taken`.
run_check_fail "second live claim through span index rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_span.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_span::pool\` while \`revise_bad_static_claim_extract_span::pool\` is still borrowed."
run_check_fail "second live claim through array span index rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_array_span.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_array_span::pool\` while \`revise_bad_static_claim_extract_array_span::pool\` is still borrowed."
run_check_fail "second live claim through Maybe pick payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_maybe_pick.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_maybe_pick::pool\` while \`revise_bad_static_claim_extract_maybe_pick::pool\` is still borrowed."
run_check_fail "second live claim through Result pick payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_result_pick.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_result_pick::pool\` while \`revise_bad_static_claim_extract_result_pick::pool\` is still borrowed."
run_check_fail "second live claim through choice pick payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_choice_pick.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_choice_pick::pool\` while \`revise_bad_static_claim_extract_choice_pick::pool\` is still borrowed."
run_check_fail "second live claim through Vec pop payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_vec_pop.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_vec_pop::pool\` while \`revise_bad_static_claim_extract_vec_pop::pool\` is still borrowed."
run_check_fail "second live claim through Queue pop payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_queue_pop.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_queue_pop::pool\` while \`revise_bad_static_claim_extract_queue_pop::pool\` is still borrowed."
run_check_fail "second live claim through Map get payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_map_get.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_map_get::pool\` while \`revise_bad_static_claim_extract_map_get::pool\` is still borrowed."
run_check_fail "second live claim through Map get_mut payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_map_get_mut.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_map_get_mut::pool\` while \`revise_bad_static_claim_extract_map_get_mut::pool\` is still borrowed."
run_check_fail "second live claim through Pool payload get rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_pool_get.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_pool_get::pool\` while \`revise_bad_static_claim_extract_pool_get::pool\` is still borrowed."
run_check_fail "second live claim through Arena payload get_mut rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_arena_get_mut.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_arena_get_mut::pool\` while \`revise_bad_static_claim_extract_arena_get_mut::pool\` is still borrowed."
run_check_fail "second live claim through Pool try_get payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_pool_try_get.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_pool_try_get::pool\` while \`revise_bad_static_claim_extract_pool_try_get::pool\` is still borrowed."
run_check_fail "second live claim through scan Vec item rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_scan_vec.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_scan_vec::pool\` while \`revise_bad_static_claim_extract_scan_vec::pool\` is still borrowed."
run_check_fail "second live claim through scan Map entry rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_scan_map.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_scan_map::pool\` while \`revise_bad_static_claim_extract_scan_map::pool\` is still borrowed."
run_check_fail "second live claim through parameter span rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_param_span.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_param_span::pool\` while \`revise_bad_static_claim_extract_param_span::pool\` is still borrowed."
run_check_fail "second live claim through parameter Maybe rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_param_maybe.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_param_maybe::pool\` while \`revise_bad_static_claim_extract_param_maybe::pool\` is still borrowed."
run_check_fail "second live claim through parameter Queue pop rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_param_queue.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_param_queue::pool\` while \`revise_bad_static_claim_extract_param_queue::pool\` is still borrowed."
run_check_fail "second live claim through maker-returned Queue rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_maker_queue.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_maker_queue::pool\` while \`revise_bad_static_claim_extract_maker_queue::pool\` is still borrowed."
run_check_fail "second live claim through generic maker container rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_generic_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_generic_maker::pool\` while \`revise_bad_static_claim_extract_generic_maker::pool\` is still borrowed."
run_check_fail "second live claim through holder Vec push rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_holder_vec_push.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_holder_vec_push::pool\` while \`revise_bad_static_claim_extract_holder_vec_push::pool\` is still borrowed."
run_check_fail "second live claim through replace old element rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_replace.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_replace::pool\` while \`revise_bad_static_claim_extract_replace::pool\` is still borrowed."
run_check_fail "second live claim through Map remove payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_map_remove.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_map_remove::pool\` while \`revise_bad_static_claim_extract_map_remove::pool\` is still borrowed."
run_check_fail "second live claim through try payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_try.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_try::pool\` while \`revise_bad_static_claim_extract_try::pool\` is still borrowed."
run_check_fail "second live claim through pick expression payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_pick_expr.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_pick_expr::pool\` while \`revise_bad_static_claim_extract_pick_expr::pool\` is still borrowed."
run_check_fail "second live claim through closure-returned container rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_closure_container.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_closure_container::pool\` while \`revise_bad_static_claim_extract_closure_container::pool\` is still borrowed."
run_check_fail "second live claim through helper-stored Vec rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_helper_store.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_helper_store::pool\` while \`revise_bad_static_claim_extract_helper_store::pool\` is still borrowed."
run_check_fail "second live claim through maker-param-stored Vec rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_extract_maker_param_store.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_extract_maker_param_store::pool\` while \`revise_bad_static_claim_extract_maker_param_store::pool\` is still borrowed."
run_check_fail "second live claim through imported Queue pop rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_queue_extract/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "second live claim through imported Vec span rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_vec_span_extract/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "second live claim through imported Maybe pick rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_maybe_extract/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "second live claim through imported Map get rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_map_extract/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "second live claim through imported holder Vec span rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_holder_extract/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_pass "one extracted claim per container stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_extract_legal.cat"
run_check_fail "claim through plain fn parameter beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_direct.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_direct::pool\` while \`revise_bad_static_claim_param_direct::pool\` is still borrowed."
run_check_fail "claim through maker fn parameter beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_maker_handle.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_maker_handle::pool\` while \`revise_bad_static_claim_param_maker_handle::pool\` is still borrowed."
run_check_fail "claim through generic fn parameter beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_generic.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_generic::pool\` while \`revise_bad_static_claim_param_generic::pool\` is still borrowed."
run_check_fail "claim through holder field beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_field.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_field::pool\` while \`revise_bad_static_claim_param_field::pool\` is still borrowed."
run_check_fail "claim through Vec parameter beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_container.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_container::pool\` while \`revise_bad_static_claim_param_container::pool\` is still borrowed."
run_check_fail "claim through stored fn parameter beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_store.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_store::pool\` while \`revise_bad_static_claim_param_store::pool\` is still borrowed."
run_check_fail "claim forwarded through fn parameter beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_forward.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_forward::pool\` while \`revise_bad_static_claim_param_forward::pool\` is still borrowed."
run_check_fail "direct take beside handle parameter rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_direct_take.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_direct_take::pool\` while \`revise_bad_static_claim_param_direct_take::pool\` is still borrowed."
run_check_fail "bound dispatch claim beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_bound_dispatch.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_bound_dispatch::pool\` while \`revise_bad_static_claim_param_bound_dispatch::pool\` is still borrowed."
run_check_fail "returned fn parameter claim beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_return.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_param_return::pool\` while \`pool\` is still borrowed."
run_check_fail "closure claim beside held handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_held_closure_call.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_held_closure_call::pool\` while \`pool\` is still borrowed."
run_check_fail "imported fn parameter claim beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_param_share/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_pass "one claim through plain fn parameter beside different Pool stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_param_legal.cat"
run_check_pass "imported fn parameter claim beside different Pool stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_param_share_legal/main.cat"
run_check_fail "imported container claim beside reader shape holding same Pool rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_reader_shape/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_pass "imported container claim beside reader shape holding different Pool stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_imported_reader_shape_legal/main.cat"
run_check_fail "scalar-returning claimer in shape beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_scalar_claimer_shape.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_scalar_claimer_shape::pool\` while \`revise_bad_static_claim_scalar_claimer_shape::pool\` is still borrowed."
run_check_pass "scalar-returning claimer beside different Pool stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_scalar_claimer_legal.cat"
run_check_fail "imported scalar-returning claimer in shape beside same-Pool handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_scalar_claimer_shape/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "imported holder shape closure owner changed before call rejected at check" \
  "$FIXTURE_DIR/revise_bad_provenance_imported_holder_shape/main.cat" \
  "error[CAT0202]: Cannot change \`text\` while a closure that borrows it is still alive."
run_check_pass "imported holder shape closure borrowing different owner stays accepted" \
  "$FIXTURE_DIR/revise_provenance_imported_holder_shape_legal/main.cat"
run_check_fail "write through ref mut capture alias rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_refmut_alias_write.cat" \
  "error[CAT0114]: Closure assigns through captured 'r'"
run_check_fail "write through nested-closure ref mut return rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_refmut_nested_return_write.cat" \
  "error[CAT0114]: Closure assigns through captured 'r'"
run_check_fail "write through ref mut capture via helper rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_refmut_helper_write.cat" \
  "error[CAT0114]: Closure assigns through captured 'text'"
run_check_pass "ref mut capture alias read and owned copy write stay accepted" \
  "$FIXTURE_DIR/revise_closure_refmut_alias_read_legal.cat"
run_check_fail "closure handing claimer to invoking helper beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_apply_claimer_closure.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_apply_claimer_closure::pool\` while \`revise_bad_static_claim_apply_claimer_closure::pool\` is still borrowed."
run_check_fail "closure parameter dispatch of claimer beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_closure_param_dispatch.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_closure_param_dispatch::pool\` while \`revise_bad_static_claim_closure_param_dispatch::pool\` is still borrowed."
run_check_fail "bound dispatch scalar claimer beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_bound_dispatch_scalar.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_bound_dispatch_scalar::pool\` while \`revise_bad_static_claim_bound_dispatch_scalar::pool\` is still borrowed."
run_check_fail "higher-order apply of claimer beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_higher_order_apply.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_higher_order_apply::pool\` while \`revise_bad_static_claim_higher_order_apply::pool\` is still borrowed."
run_check_pass "apply of claimer beside different Pool stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_apply_legal.cat"
run_check_fail "imported helper invoking claimer inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_apply/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "imported maker returning apply closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_make_apply/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "imported bound dispatch scalar claimer beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_bound_dispatch_scalar/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "stored dispatch closure called with claimer from closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_stored_dispatch_local.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_stored_dispatch_local::pool\` while \`revise_bad_static_claim_stored_dispatch_local::pool\` is still borrowed."
run_check_fail "field dispatch closure called with claimer from closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_stored_dispatch_field.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_stored_dispatch_field::pool\` while \`revise_bad_static_claim_stored_dispatch_field::pool\` is still borrowed."
run_check_fail "Vec dispatch closure called with claimer from closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_stored_dispatch_vec.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_stored_dispatch_vec::pool\` while \`revise_bad_static_claim_stored_dispatch_vec::pool\` is still borrowed."
run_check_fail "generic invoking helper with claimer inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_apply_closure.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_generic_apply_closure::pool\` while \`revise_bad_static_claim_generic_apply_closure::pool\` is still borrowed."
run_check_fail "maker capturing dispatch closure handed claimer beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_maker_capture_dispatch.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_maker_capture_dispatch::pool\` while \`revise_bad_static_claim_maker_capture_dispatch::pool\` is still borrowed."
run_check_fail "imported maker capturing dispatch closure handed claimer beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_maker_capture_dispatch/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_pass "stored dispatch shapes beside different Pool stay accepted" \
  "$FIXTURE_DIR/revise_static_claim_stored_dispatch_legal.cat"
run_check_fail "dispatch+claimer helper inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_dispatch_param_helper.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_dispatch_param_helper::pool\` while \`revise_bad_static_claim_dispatch_param_helper::pool\` is still borrowed."
run_check_fail "stored forwarder dispatch+claimer inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_stored_forwarder.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_stored_forwarder::pool\` while \`revise_bad_static_claim_stored_forwarder::pool\` is still borrowed."
run_check_fail "bound dispatch returning dispatch closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_bound_returns_dispatch.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_bound_returns_dispatch::pool\` while \`revise_bad_static_claim_bound_returns_dispatch::pool\` is still borrowed."
run_check_fail "bound dispatch returning holder dispatch beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_bound_returns_holder_dispatch.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_bound_returns_holder_dispatch::pool\` while \`revise_bad_static_claim_bound_returns_holder_dispatch::pool\` is still borrowed."
run_check_fail "17-deep nested closure claim beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_deep_nested_closure.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_deep_nested_closure::pool\` while \`revise_bad_static_claim_deep_nested_closure::pool\` is still borrowed."
run_check_fail "imported maker returning dispatch closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_maker_dispatch/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "imported dispatch+claimer helper inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_call_with/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_pass "dispatch composition shapes beside different Pool stay accepted" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_static_claim_dispatch_composition_legal_native.cat"
run_check_fail "branch-return maker claim beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_branch_return_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_branch_return_maker::pool\` while \`revise_bad_static_claim_branch_return_maker::pool\` is still borrowed."
run_check_fail "pick-return maker claim beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_pick_return_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_pick_return_maker::pool\` while \`revise_bad_static_claim_pick_return_maker::pool\` is still borrowed."
run_check_fail "helper-of-helper dispatch+claimer inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_helper_of_helper.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_helper_of_helper::pool\` while \`revise_bad_static_claim_helper_of_helper::pool\` is still borrowed."
run_check_fail "merge dispatch maker claim beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_merge_dispatch_maker.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_merge_dispatch_maker::pool\` while \`revise_bad_static_claim_merge_dispatch_maker::pool\` is still borrowed."
run_check_fail "imported helper-of-helper dispatch+claimer inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_helper_of_helper/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_fail "tuple dispatch closure field stays staged by name" \
  "$FIXTURE_DIR/revise_bad_tuple_dispatch_closure.cat" \
  "CAT0111"
run_check_pass "branch-return and helper-of-helper legal pairs stay accepted" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_static_claim_branch_return_legal_native.cat"
run_check_fail "70-deep nested closure claim beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_deep_unknown.cat" \
  "error[CAT0202]"
run_check_pass "70-deep nested closure claim with no live handle stays accepted" \
  "$FIXTURE_DIR/revise_static_claim_deep_unknown_legal.cat"
run_check_pass "20-deep partial invocation beside live handle stays accepted" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_claim_depth_partial_legal_native.cat"
run_check_fail "maker closure returning dispatch beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_maker_closure_dispatch.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_maker_closure_dispatch::pool\` while \`revise_bad_static_claim_maker_closure_dispatch::pool\` is still borrowed."
run_check_fail "method helper-of-helper dispatch+claimer inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_method_helper_dispatch.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`revise_bad_static_claim_method_helper_dispatch::pool\` while \`revise_bad_static_claim_method_helper_dispatch::pool\` is still borrowed."
run_check_fail "imported method helper-of-helper dispatch+claimer inside closure beside live handle rejected at check" \
  "$FIXTURE_DIR/revise_bad_static_claim_imported_method_helper/main.cat" \
  "error[CAT0202]: Cannot create ref mut view of \`src.lib::pool\` while \`src.lib::pool\` is still borrowed."
run_check_pass "maker closure and method helper legal pairs stay accepted" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_static_claim_maker_method_legal_native.cat"

run_check_pass "temporary carrier by-value argument stays accepted" \
  "$FIXTURE_DIR/revise_borrow_carrier_temporary_argument.cat"
run_check_pass "local closure assign and if-merge pairs stay accepted" \
  "$FIXTURE_DIR/revise_closure_local_assign_merge_pairs.cat"

# Same-scope store escape (24 Des 2026): pushing or allocating
# a borrow-capture closure into a Vec/Arena in the owner's own
# scope used to pass `check` and reject only at native
# admission, unnamed by any CAT code. The store itself is the
# escape (the `fn` type does not distinguish borrow from move
# captures), so sema rejects it CAT0114 like a field store;
# `move` stores and a call-only parameter stay accepted.
run_check_fail "closure escape through same-scope Vec push rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_vec_store_same_scope.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through same-scope Arena alloc rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_arena_store_same_scope.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through binding push rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_binding_push.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through choice payload rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_choice_payload.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through Vec literal rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_vec_literal.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_fail "closure escape through Array literal rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_array_literal.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored"
run_check_pass "move closure stores and call-only borrow parameter stay accepted" \
  "$FIXTURE_DIR/revise_closure_store_move_local_pairs.cat"

# Param-escape summary (24 Des 2026): a borrow-capture closure
# passed to a parameter that stores/returns/forwards-to-storage
# it used to pass `check` and reject only at native admission
# (CAT0202). The whole-program MIR summary now rejects it at
# `check` with the same CAT0202 span and tutor help, for a free
# parameter, a method parameter, a generic parameter, a
# generic-impl method parameter, a forwarding chain, and a
# `share` function in another module. The legal pairs
# (call-only, forwarded call-only, recursive call-only, `ref`
# lend, bound-contract call-only, `move`/non-capturing into a
# storing parameter) stay accepted.
run_check_fail "closure escape through storing parameter rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_param_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through storing method parameter rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_method_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through generic parameter rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_generic_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through generic method parameter rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_generic_method_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through forwarding parameter rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_forward_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through share storing function rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_share_store" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_pass "closure param-escape legal pairs stay accepted" \
  "$FIXTURE_DIR/revise_closure_param_escape_legal_pairs.cat"

# Instantiation-sensitive bound dispatch (24 Des 2026): the
# summary now resolves a bound-contract dispatch per concrete
# instantiation, so a storing implementation reached only
# through `fn run_bound[T](...) with T: Runner` rejects at
# `check` (CAT0202) -- directly, through a nested generic,
# through a generic-impl implementation, for a creation inside
# the template, and across modules in both `share` directions.
# The legal pairs above keep the call-only instantiation (with
# a storing implementation present) accepted.
run_check_fail "closure escape through bound dispatch to storing impl rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through nested bound dispatch rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_nested_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through bound dispatch to generic impl rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_generic_impl_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure created in template escaping through bound rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_create_in_template.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through share bound template to local impl rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_share_store" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through share bound impl rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_share_impl" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
# Contract identity in MIR is the defining module, not the import
# alias spelling: bound dispatch through `Runner as Handler`
# resolves the same implementation in the escape summary and in
# monomorphization, in both directions, for a generic contract,
# and between same-spelled contracts of two modules.
run_check_fail "closure escape through aliased bound contract rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_alias_store" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through alias bound to share impl rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_alias_impl" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through aliased generic bound contract rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_alias_generic" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through same-name aliased bound contract rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_alias_same_name" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure escape through aliased bound to generic impl rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_alias_generic_impl" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_pass "aliased bound dispatch call-only and move pairs check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_bound_alias_workspace"
# Ambiguous/abstract bound dispatch (25 Des 2026): a dispatch
# that names no single implementation is judged against every
# implementation that could be selected -- proven escape only
# when all of them store, optimistic when one only calls (the
# MIR unit tests pin the ambiguous/abstract/no-candidate shapes
# directly). At source level, same-tailed `Stash` shapes in two
# modules under one contract: both storing rejects at `check`,
# left call-only with a `move` into the storing right stays
# accepted, as does a dead `share` template whose creation
# dispatches through the bound with a storing implementation
# present but never instantiated.
run_check_fail "closure escape through same-tail bound impls rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_bound_same_tail_store" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_pass "same-tail bound dispatch call-only and move pairs check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_bound_same_tail_workspace"
run_check_pass "abstract bound dispatch legal pairs and dead template check" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_bound_abstract_workspace"
# Per-literal precision (25 Des 2026): two closure literals in
# the same function/generic/bound dispatch, one borrow-capture
# literal that only gets called and one `move` literal that
# gets stored, neither poison nor launder each other -- through
# one rebound slot in either order, an alias kept across the
# rebind, both-branch/pick rebinds, a loop recreating the slot,
# deferred/annotated slots, forwarding, recursion, a
# two-parameter callee, bound dispatch, and `share` callees.
# The dangerous mirrors keep the exact diagnostic of storing
# the borrow literal directly: CAT0114 for a direct
# push/index-assign/return/if-expression merge, CAT0202 for an
# escape through a parameter, alias, loop back edge, generic
# instantiation, `share`, or same-tailed bound implementation.
run_check_pass "closure per-literal precision pairs check" \
  "$FIXTURE_DIR/revise_closure_literal_precision_pairs.cat"
run_check_pass "closure per-literal precision share pairs check" \
  "$FIXTURE_DIR/revise_closure_literal_share_pairs"
run_check_fail "closure literal rebound to borrow then stored rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_rebind_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure literal one branch keeps borrow then push rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_one_branch_push.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored in a Vec with \`push(...)\`"
run_check_fail "closure literal alias stored after rebind rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_alias_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure literal loop second iteration store rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_loop_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure literal generic creator both instantiations rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_generic_both.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure literal share store swapped rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_share_store" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure literal same-tail bound store rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_bound_same_tail" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "closure literal rebound to borrow then index-assigned rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_index_assign.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored where it may outlive the captured variables"
run_check_fail "closure literal if-expression mixed push rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_ifexpr_mixed_push.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored in a Vec with \`push(...)\`"
run_check_fail "closure literal rebound to borrow then returned rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_literal_return_rebind.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be returned"

# Definite assignment (ratified design decision, 2026-12-22): uninitialized `var`
# is legal, assignment must dominate every read on every path,
# literal branches/loops that must enter initialize for real,
# and a never-assigned declaration warns.
run_check_pass "definite assignment across branches, loops, scan, pick" \
  "$FIXTURE_DIR/revise_uninit_definite_assignment.cat"
run_check_fail "reading an uninitialized var is an error" \
  "$FIXTURE_DIR/revise_bad_uninit_use.cat" \
  "Use of uninitialized value -> value"
run_check_fail "assigned on one branch only is possibly uninitialized" \
  "$FIXTURE_DIR/revise_bad_uninit_maybe_branch.cat" \
  "Use of possibly uninitialized value -> value"
run_check_fail "loop body reading before its assignment is uninitialized" \
  "$FIXTURE_DIR/revise_bad_uninit_loop_use.cat" \
  "Use of uninitialized value -> value"
uninit_never_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_uninit_never_assigned.cat" 2>&1)"
if [[ "$uninit_never_output" != *"warning[CAT0301]: variable 'value' is declared without an initializer and is never assigned"* ]]; then
  echo "never-assigned uninitialized var did not warn as expected" >&2
  echo "$uninit_never_output" >&2
  exit 1
fi
echo "[check/pass] never-assigned uninitialized var warns"
count_case

# Deferred `val` (ratified design decision, 2026-12-22): exactly one assignment on
# every path, then immutable; views acquire their borrow on
# that assignment.
run_check_pass "deferred val assigned exactly once on every path" \
  "$FIXTURE_DIR/revise_uninit_val_definite.cat"
run_check_fail "deferred val assigned twice is an error" \
  "$FIXTURE_DIR/revise_bad_uninit_val_twice.cat" \
  "already initialized"
run_check_fail "deferred val assigned on one branch then again may be twice" \
  "$FIXTURE_DIR/revise_bad_uninit_val_maybe_assign.cat" \
  "may already be initialized"
run_check_fail "deferred val in a conditional loop may stay uninitialized" \
  "$FIXTURE_DIR/revise_bad_uninit_val_loop.cat" \
  "Use of possibly uninitialized value -> value"
run_check_fail "deferred val assigned in a maybe-empty scan may be twice" \
  "$FIXTURE_DIR/revise_bad_uninit_val_scan.cat" \
  "may already be initialized"
run_check_fail "deferred val cannot be reassigned after a move" \
  "$FIXTURE_DIR/revise_bad_uninit_val_after_move.cat" \
  "already initialized"
run_check_fail "reading a deferred val before assignment is an error" \
  "$FIXTURE_DIR/revise_bad_uninit_val_use.cat" \
  "Use of uninitialized value -> value"
run_check_fail "compound assignment cannot initialize a deferred val" \
  "$FIXTURE_DIR/revise_bad_uninit_val_compound.cat" \
  "Cannot assign to immutable binding: value"
# Short-circuit definite assignment (2026-12-23 audit): an
# assignment in the right operand of `and`/`or` is conditional,
# because that operand may never evaluate. Reading the binding
# after the operator is possibly-uninitialized for `var`,
# deferred `val`, and owned values alike, and assigning a
# deferred `val` again after the operator may be its second
# assignment. The legal shapes (assigned before, in the left
# operand, behind a literal left operand, on both sides, read
# only inside the right operand, overwritten after, owned
# conditional drop) run in the native fixture
# revise_uninit_short_circuit_native.cat.
run_check_fail "assigned only in short-circuit and right operand is possibly uninitialized" \
  "$FIXTURE_DIR/revise_bad_uninit_short_circuit_and.cat" \
  "error[CAT0200]: Use of possibly uninitialized value -> value"
run_check_fail "assigned only in short-circuit or right operand is possibly uninitialized" \
  "$FIXTURE_DIR/revise_bad_uninit_short_circuit_or.cat" \
  "error[CAT0200]: Use of possibly uninitialized value -> value"
run_check_fail "deferred val assigned only in short-circuit right operand is possibly uninitialized" \
  "$FIXTURE_DIR/revise_bad_uninit_val_short_circuit.cat" \
  "error[CAT0200]: Use of possibly uninitialized value -> value"
run_check_fail "owned value assigned only in short-circuit right operand is possibly uninitialized" \
  "$FIXTURE_DIR/revise_bad_uninit_short_circuit_owned.cat" \
  "error[CAT0200]: Use of possibly uninitialized value -> text"
run_check_fail "deferred val assigned in short-circuit right operand then again may be twice" \
  "$FIXTURE_DIR/revise_bad_uninit_val_short_circuit_reassign.cat" \
  "may already be initialized"
uninit_val_never_output="$("$CLAW_EXE" check "$FIXTURE_DIR/revise_uninit_val_never_assigned.cat" 2>&1)"
if [[ "$uninit_val_never_output" != *"warning[CAT0301]: variable 'value' is declared without an initializer and is never assigned"* ]]; then
  echo "never-assigned deferred val did not warn as expected" >&2
  echo "$uninit_val_never_output" >&2
  exit 1
fi
echo "[check/pass] never-assigned deferred val warns"
count_case

# Field setter through a borrowed owner (owned String/Vec/fn
# field through ref mut parameter and ref mut self) and
# plain copy-out (scalar widths, Bool, Char, Unit, plain
# shape/Array/Tuple/Maybe/choice; swap; owner mutated after
# the copy). Wrong-type stores keep the declared-type tutor,
# a live field borrow still conflicts, and owned values or
# owned aggregates never copy out through a borrow.
run_check_pass "owned field setter through ref mut owner" \
  "$FIXTURE_DIR/revise_field_setter_ref_mut.cat"
run_check_pass "plain copy-out is not a borrow carrier" \
  "$FIXTURE_DIR/revise_plain_copy_out.cat"
run_check_fail "field setter through ref mut wrong type keeps tutor" \
  "$FIXTURE_DIR/revise_bad_field_setter_ref_mut_type.cat" \
  "error[CAT0101]: Assigned value type mismatch for member access: expected String, got integer literal"
run_check_fail "field setter through ref mut conflicts with live field borrow" \
  "$FIXTURE_DIR/revise_bad_field_setter_borrow_conflict.cat" \
  "error[CAT0202]"
run_check_fail "owned value does not copy out through a borrow" \
  "$FIXTURE_DIR/revise_bad_copy_out_owned.cat" \
  "error[CAT0101]: Initializer type mismatch for 'copy': expected String, got ref String"
run_check_fail "owned aggregate does not copy out through a borrow" \
  "$FIXTURE_DIR/revise_bad_copy_out_owned_aggregate.cat" \
  "error[CAT0101]: Initializer type mismatch for 'copy': expected Holder"
run_check_fail "owned pointee does not copy out in swap form" \
  "$FIXTURE_DIR/revise_bad_ref_mut_owned_copy.cat" \
  "error[CAT0101]: Cannot copy owned \`String\` out of a borrow into 'a'"
run_check_fail "borrow-capture closure does not write through ref mut" \
  "$FIXTURE_DIR/revise_bad_ref_mut_borrow_closure.cat" \
  "error[CAT0114]: This closure captures by borrow, so it cannot be stored where it may outlive the captured variables"
run_check_fail "field setter through shared ref owner" \
  "$FIXTURE_DIR/revise_bad_field_setter_ref.cat" \
  "error[CAT0112]: Member assignment requires mutable storage or a ref mut view"

# Check/build parity (integration batch 29): a recursive storing
# helper is the same CAT0202 param-escape as a direct store
# (the recursive call-only pair executes in the native
# closure-signature fixture); text `+` is one root CAT0101
# tutoring the f-string owned String form, with no
# provenance cascade; pick over a temporary owned payload
# (call and Map.remove forms) is the named CAT0201 staged
# boundary in check and validate alike, tutoring a local.
run_check_fail "closure escape through recursive storing helper rejected at check" \
  "$FIXTURE_DIR/revise_bad_closure_escape_recursive_helper_store.cat" \
  "error[CAT0202]: This borrow-capture closure escapes its owner"
run_check_fail "text plus does not join, f-string tutor" \
  "$FIXTURE_DIR/revise_bad_text_plus_join.cat" \
  "error[CAT0101]: Operator '+' does not join text in Cat"
run_check_fail "pick over call temporary owned payload asks for a local" \
  "$FIXTURE_DIR/revise_bad_pick_temporary_owned_payload.cat" \
  "error[CAT0201]: Cannot pick an owned choice payload from a temporary"
run_validate_fail "pick over Map.remove temporary owned payload asks for a local" \
  "$FIXTURE_DIR/revise_bad_pick_remove_temporary_owned_payload.cat" \
  "error[CAT0201]: Cannot pick an owned choice payload from a temporary"
# Integration batch 29 closure/carrier/borrow + audit P2: transient
# borrow-capture carrier closures and container/pick forms
# are legal; mutating the owner while the closure, its
# copy, its container, or its stored payload is still live
# stays CAT0202/CAT0201. Writable Span[fn] element
# replacement is native (run_llvm_direct_tests.py); push
# under the live span and shared/plain replacement stay
# rejected. Field assignment through an index is native;
# val/shared/read-only-span roots keep CAT0112/CAT0202.
run_check_pass "borrow closure carrier transient last use" \
  "$FIXTURE_DIR/revise_borrow_closure_carrier_transient.cat"
run_check_pass "borrow closure carrier containers last use" \
  "$FIXTURE_DIR/revise_borrow_closure_carrier_containers.cat"
run_check_pass "borrow closure carrier pick expression call" \
  "$FIXTURE_DIR/revise_borrow_closure_carrier_pick_expr.cat"
run_check_fail "borrow closure carrier mutate between calls" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_mutate_between_calls.cat" \
  "error[CAT0202]"
run_check_fail "borrow closure carrier copy still live" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_copy_live.cat" \
  "error[CAT0202]"
run_check_fail "borrow closure carrier loop mutate before next call" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_loop_mutate.cat" \
  "error[CAT0202]"
run_check_fail "borrow closure carrier branch mutate before call" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_branch_mutate.cat" \
  "error[CAT0202]"
run_check_fail "borrow closure carrier result mutate before use" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_result_mutate.cat" \
  "error[CAT0201]"
run_check_fail "borrow closure carrier stored through parameter" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_store_param.cat" \
  "error[CAT0202]"
run_check_fail "borrow closure carrier pick payload stored outward" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_pick_store_outer.cat" \
  "error[CAT0202]"
run_check_fail "borrow closure carrier pick expression payload stored outward" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_pick_expr_store_outer.cat" \
  "error[CAT0202]"
run_check_fail "borrow closure carrier scan mutate captured owner" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_scan_mutate.cat" \
  "error[CAT0202]"
run_check_fail "borrow closure carrier container copy still live" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_carrier_container_copy_live.cat" \
  "error[CAT0202]"
# Integrasi33 residual: storing into an existing container
# releases the source at the container's last use (native
# fixture); mutate then call again, branch-join call,
# outer-container call, extracted call, and storing
# through a Span/ref mut alias of a parameter container
# stay CAT0202.
run_check_fail "closure container push mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_container_push_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure container helper mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_container_helper_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure container field mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_container_field_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure container branch mutate then join call" \
  "$FIXTURE_DIR/revise_bad_closure_container_branch_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure container outer mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_container_outer_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure container extract mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_container_extract_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure container alias span mutate" \
  "$FIXTURE_DIR/revise_bad_closure_container_alias_span_mutate.cat" \
  "error[CAT0202]"
run_check_fail "closure container alias ref mut mutate" \
  "$FIXTURE_DIR/revise_bad_closure_container_alias_refmut_mutate.cat" \
  "error[CAT0202]"
# Integrasi34 residual: a ref/ref mut alias of a closure
# container (field, alias of alias, rebind, branch, helper
# ref argument, plain closure beside a ref mut argument)
# releases the captured source at the alias's/call's last
# use, exact native; mutate-then-call through the alias
# and extraction/store successors stay CAT0202.
run_check_pass "closure container alias last use" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_container_alias_native.cat"
run_check_fail "closure container alias mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_container_alias_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure container ref arg store mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_container_ref_arg_store_mutate.cat" \
  "error[CAT0202]"
run_check_fail "closure apply store mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_apply_store_mutate.cat" \
  "error[CAT0202]"
run_check_fail "closure apply bag store mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_apply_bag_store_mutate.cat" \
  "error[CAT0202]"
run_check_fail "closure param store successor mutate" \
  "$FIXTURE_DIR/revise_bad_closure_param_store_successor.cat" \
  "error[CAT0202]"
# Integrasi35 residual: store through a successor alias
# guards the ultimate container (native fixture);
# mutate-then-call and a parameter-rooted alias stay
# CAT0202. Anchor[fn() -> ref Pool] is an owned payload
# (native fixture) with extraction claiming exactly
# once. A closure is never a Set/Map key by design
# (ratified 2026-12-27): Set[fn]/Map[fn, V] reject
# CAT0109 with the explicit-identity tutor, and the
# wrapper/id-key form is exact (native fixture).
# Maker+result tuple/shape transfers together
# (native fixture); mutate-then-call, destructuring the
# pair apart, and mutating before a destructured
# closure call stay CAT0202.
run_check_pass "closure successor alias last use" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_successor_alias_native.cat"
run_check_fail "closure successor alias mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_successor_alias_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure successor alias param root" \
  "$FIXTURE_DIR/revise_bad_closure_successor_alias_param.cat" \
  "error[CAT0202]"
run_check_pass "anchor fn ref payload" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_anchor_fn_ref_native.cat"
run_check_fail "anchor fn ref claim twice" \
  "$FIXTURE_DIR/revise_bad_anchor_fn_ref_claim_twice.cat" \
  "error[CAT0202]"
run_check_fail "set fn key never by design" \
  "$FIXTURE_DIR/revise_bad_set_fn_key.cat" \
  "a closure is never a key by design"
run_check_fail "map fn key never by design" \
  "$FIXTURE_DIR/revise_bad_map_fn_key.cat" \
  "a closure is never a key by design"
run_check_fail "generic fn key bound never by design" \
  "$FIXTURE_DIR/revise_bad_generic_fn_key_bound.cat" \
  "a closure is never a key by design"
run_check_fail "shape derive fn field key never by design" \
  "$FIXTURE_DIR/revise_bad_shape_derive_fn_field_key.cat" \
  "a closure is never a key by design"
run_check_pass "closure identity wrapper" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_identity_wrapper_native.cat"
run_check_pass "closure maker tuple together" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_maker_tuple_native.cat"
run_check_fail "closure maker tuple mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_maker_tuple_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure maker tuple destructure consume maker" \
  "$FIXTURE_DIR/revise_bad_closure_maker_tuple_destructure.cat" \
  "error[CAT0202]"
run_check_fail "tuple destructure mutate then call" \
  "$FIXTURE_DIR/revise_bad_tuple_destructure_mutate_call.cat" \
  "error[CAT0202]"
# Integrasi36 false-reject: successor alias from a
# call (closure identity, Pool/Arena get_mut, writable
# Span over either) releases at last use (native
# fixture); mutate-then-call and a parameter-rooted
# call alias stay CAT0202. A plain maker move while
# its result lives retargets the guard (native
# fixture); mutate-then-call, consuming the moved
# maker, and moving into a narrower scope stay
# CAT0202. Destructuring two proven-independent
# closures (literal, call, forwarding, closure maker)
# adopts each guard (native fixture); mutate-then-call
# stays CAT0202. An unproven pair destructures under
# a sibling guard since integrasi37 (below).
run_check_pass "closure successor call span" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_successor_call_span_native.cat"
run_check_fail "closure successor call alias mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_successor_call_alias_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure successor span mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_successor_span_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure successor call alias param root" \
  "$FIXTURE_DIR/revise_bad_closure_successor_call_alias_param.cat" \
  "error[CAT0202]"
run_check_pass "closure maker plain move" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_closure_maker_move_native.cat"
run_check_fail "closure maker move mutate then call" \
  "$FIXTURE_DIR/revise_bad_closure_maker_move_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "closure maker move consume" \
  "$FIXTURE_DIR/revise_bad_closure_maker_move_consume.cat" \
  "error[CAT0202]"
run_check_fail "closure maker move inner scope" \
  "$FIXTURE_DIR/revise_bad_closure_maker_move_inner_scope.cat" \
  "error[CAT0202]"
run_check_pass "tuple destructure independent" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_destructure_independent_native.cat"
run_check_fail "tuple destructure independent mutate then call" \
  "$FIXTURE_DIR/revise_bad_tuple_destructure_independent_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "tuple destructure param pair consume sibling" \
  "$FIXTURE_DIR/revise_bad_tuple_destructure_param_pair.cat" \
  "error[CAT0202]"
run_check_fail "tuple destructure branch mixed consume sibling" \
  "$FIXTURE_DIR/revise_bad_tuple_destructure_branch_mixed.cat" \
  "error[CAT0202]"
# Integrasi37 false-reject: an unproven closure tuple
# (parameter pair, contract maker pair, local
# maker/result pair, branch-mixed pair) destructures
# under a sibling guard and calls exact (native
# fixture, plus the imported maker/Span workspace);
# discarding an element beside an extracted closure
# stays CAT0202. A plain Span returned from a call is
# proven writable from the callee body (local, generic,
# forwarding, closure, method, branch, Maybe forwarder;
# native fixture); a shared-source Span, a contract
# dispatch Span, and mutate-then-call through the
# ultimate container stay CAT0202.
run_check_pass "tuple destructure unproven pair" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_tuple_destructure_unproven_native.cat"
run_check_pass "span call writable" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_span_call_writable_native.cat"
run_check_pass "imported pair span workspace" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_imported_pair_span_workspace/main.cat"
run_check_fail "tuple destructure discard element" \
  "$FIXTURE_DIR/revise_bad_tuple_destructure_discard_element.cat" \
  "error[CAT0202]"
run_check_fail "span call shared replace" \
  "$FIXTURE_DIR/revise_bad_span_call_shared_replace.cat" \
  "error[CAT0202]"
run_check_fail "span call mutate then call" \
  "$FIXTURE_DIR/revise_bad_span_call_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "span contract replace" \
  "$FIXTURE_DIR/revise_bad_span_contract_replace.cat" \
  "error[CAT0202]"
# Integrasi38 false-reject: a destructured unproven
# pair stores its elements into local containers
# sequentially (two Vecs, one shared Vec, Arena alloc,
# Anchor sibling) with the sibling guard retargeted to
# the container, reassembles into a returned
# tuple/shape, and `return None` beside `Some(f)` is
# proven (native fixture); dropping the container
# before the sibling's call, an inner-scope container,
# and returning one element alone stay CAT0202.
run_check_pass "pair sequential store" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_pair_sequential_store_native.cat"
run_check_fail "pair store drop container" \
  "$FIXTURE_DIR/revise_bad_pair_store_drop_container.cat" \
  "error[CAT0202]"
run_check_fail "pair store inner scope" \
  "$FIXTURE_DIR/revise_bad_pair_store_inner_scope.cat" \
  "error[CAT0202]"
run_check_fail "pair reassemble return single" \
  "$FIXTURE_DIR/revise_bad_pair_reassemble_return_single.cat" \
  "error[CAT0202]"
# Integrasi40 false-reject: a guarded sibling wraps
# into an aggregate binding, stores into a parameter
# or inner-scope container or a bound `try_push`
# result, a view-capture owner stores into a
# container, and a tuple carrier's guard ends at its
# last projection call (native fixture); consuming
# the adopting aggregate/element, popping the
# parameter container, returning/storing out the
# sibling, calling it after the inner drop, dropping
# the view owner's container, consuming the
# handed-back element, and mutating before the tuple
# call stay CAT0202.
run_check_pass "pair wrap store" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_pair_wrap_store_native.cat"
run_check_fail "pair wrap consume holder" \
  "$FIXTURE_DIR/revise_bad_pair_wrap_consume_holder.cat" \
  "error[CAT0202]"
run_check_fail "pair wrap pick consume" \
  "$FIXTURE_DIR/revise_bad_pair_wrap_pick_consume.cat" \
  "error[CAT0202]"
run_check_fail "pair param pop" \
  "$FIXTURE_DIR/revise_bad_pair_param_pop.cat" \
  "error[CAT0202]"
run_check_fail "pair param return sibling" \
  "$FIXTURE_DIR/revise_bad_pair_param_return_sibling.cat" \
  "error[CAT0202]"
run_check_fail "pair inner store out" \
  "$FIXTURE_DIR/revise_bad_pair_inner_store_out.cat" \
  "error[CAT0202]"
run_check_fail "view capture drop container" \
  "$FIXTURE_DIR/revise_bad_view_capture_drop_container.cat" \
  "error[CAT0202]"
run_check_fail "pair try push consume back" \
  "$FIXTURE_DIR/revise_bad_pair_try_push_consume_back.cat" \
  "error[CAT0202]"
run_check_fail "tuple carrier mutate call" \
  "$FIXTURE_DIR/revise_bad_tuple_carrier_mutate_call.cat" \
  "error[CAT0202]"
run_check_fail "pair wrap inner after" \
  "$FIXTURE_DIR/revise_bad_pair_wrap_inner_after.cat" \
  "error[CAT0202]"
run_check_fail "vec ref pool payload" \
  "$FIXTURE_DIR/revise_bad_vec_ref_pool_payload.cat" \
  "error[CAT0114]"
run_check_fail "fn return upgrade ref to ref mut" \
  "$FIXTURE_DIR/revise_bad_fn_return_upgrade.cat" \
  "error[CAT0101]"
run_check_fail "vec fn container invariant" \
  "$FIXTURE_DIR/revise_bad_vec_fn_container_invariant.cat" \
  "error[CAT0101]"
run_check_fail "borrow closure ref mut carrier alias mutate" \
  "$FIXTURE_DIR/revise_bad_borrow_closure_refmut_alias_mutate.cat" \
  "error[CAT0202]: Cannot change \`text\` while a closure that borrows it is still alive."
run_check_fail "span fn push under writable span" \
  "$FIXTURE_DIR/revise_bad_span_fn_push_under_writable.cat" \
  "error[CAT0202]"
run_check_fail "span fn shared replace" \
  "$FIXTURE_DIR/revise_bad_span_fn_shared_replace.cat" \
  "error[CAT0202]"
run_check_fail "span fn plain parameter replace" \
  "$FIXTURE_DIR/revise_bad_span_fn_plain_param_replace.cat" \
  "error[CAT0112]: Index assignment requires mutable storage or a ref mut view"
run_check_fail "index field assignment val owner" \
  "$FIXTURE_DIR/revise_bad_index_field_assignment_val.cat" \
  "error[CAT0112]: Member assignment requires mutable storage or a ref mut view"
run_check_fail "index field assignment shared owner" \
  "$FIXTURE_DIR/revise_bad_index_field_assignment_shared.cat" \
  "error[CAT0112]: Member assignment requires mutable storage or a ref mut view"
run_check_fail "index field assignment read-only span" \
  "$FIXTURE_DIR/revise_bad_index_field_assignment_readonly_span.cat" \
  "error[CAT0202]"

# Integrasi40 Span contract (ratified 2026-12-27,
# option A): `-> ref mut Span[T]` is spelled only on
# a contract method and spelled back in every
# implementation, which must prove every return path
# derives from a unique `ref mut` source (native +
# workspace fixtures above the line); a shared,
# mixed, or plain-parameter derivation, a missing
# spelling on either side, and the spelling on a
# free function or inherent method are rejected
# tutored, and owner mutation, two live views, a
# shared read after a dispatch store, and
# mutate-then-call through the container stay
# CAT0202. The plain contract dispatch above
# ("span contract replace") stays CAT0202.
run_check_pass "span contract writable" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_span_contract_writable_native.cat"
run_check_pass "span contract workspace" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_span_contract_workspace/main.cat"
run_check_fail "span contract shared impl" \
  "$FIXTURE_DIR/revise_bad_span_contract_shared_impl.cat" \
  "error[CAT0109]: Implementation of contract 'Viewer' method 'view' does not prove"
run_check_fail "span contract mixed impl" \
  "$FIXTURE_DIR/revise_bad_span_contract_mixed_impl.cat" \
  "error[CAT0109]: Implementation of contract 'Viewer' method 'view' does not prove"
run_check_fail "span contract plain param impl" \
  "$FIXTURE_DIR/revise_bad_span_contract_plain_param_impl.cat" \
  "error[CAT0109]: Implementation of contract 'Viewer' method 'view' does not prove"
run_check_fail "span contract impl plain" \
  "$FIXTURE_DIR/revise_bad_span_contract_impl_plain.cat" \
  "error[CAT0109]: Method 'view' return type does not match contract 'Viewer': expected ref mut Span[Int32], got Span[Int32]."
run_check_fail "span contract impl spelling" \
  "$FIXTURE_DIR/revise_bad_span_contract_impl_spelling.cat" \
  "contract-only spelling: add it to the method in contract 'Viewer'"
run_check_fail "span contract fn spelling" \
  "$FIXTURE_DIR/revise_bad_span_contract_fn_spelling.cat" \
  "error[CAT0114]: Safe functions cannot return ref mut views."
run_check_fail "span contract inherent spelling" \
  "$FIXTURE_DIR/revise_bad_span_contract_inherent_spelling.cat" \
  "error[CAT0114]: Safe functions cannot return ref mut views."
run_check_fail "span contract owner mutate" \
  "$FIXTURE_DIR/revise_bad_span_contract_owner_mutate.cat" \
  "error[CAT0202]"
run_check_fail "span contract two views" \
  "$FIXTURE_DIR/revise_bad_span_contract_two_views.cat" \
  "error[CAT0202]"
run_check_fail "span contract generic two views" \
  "$FIXTURE_DIR/revise_bad_span_contract_generic_two_views.cat" \
  "error[CAT0202]"
run_check_fail "span contract shared store" \
  "$FIXTURE_DIR/revise_bad_span_contract_shared_store.cat" \
  "error[CAT0202]"
run_check_fail "span contract mutate then call" \
  "$FIXTURE_DIR/revise_bad_span_contract_mutate_call.cat" \
  "error[CAT0202]"
# Integrasi41 audit: the writable-Span proof walk
# enters statement `if`/`pick` expression branches
# and restores scope-shadowed bindings, so a shared
# derivation returned or assigned there breaks the
# contract proof (CAT0109) instead of storing
# through a shared Span under generic dispatch; a
# helper storing through a local Span binding is a
# store into the caller's container, so the
# provenance and static-claim guards stay CAT0202
# instead of a use-after-free / `already taken`
# panic. The legal pairs run exact in the native
# fixture below.
run_check_pass "span branch proof legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_span_branch_proof_legal_native.cat"
run_check_fail "span contract stmt branch impl" \
  "$FIXTURE_DIR/revise_bad_span_contract_stmt_branch_impl.cat" \
  "error[CAT0109]: Implementation of contract 'Viewer' method 'view' does not prove"
run_check_fail "span contract pick branch impl" \
  "$FIXTURE_DIR/revise_bad_span_contract_pick_branch_impl.cat" \
  "error[CAT0109]: Implementation of contract 'Viewer' method 'view' does not prove"
run_check_fail "span contract scope shadow impl" \
  "$FIXTURE_DIR/revise_bad_span_contract_scope_shadow_impl.cat" \
  "error[CAT0109]: Implementation of contract 'Viewer' method 'view' does not prove"
run_check_fail "span fn helper span store" \
  "$FIXTURE_DIR/revise_bad_span_fn_helper_span_store.cat" \
  "error[CAT0202]"
run_check_fail "static claim helper span store" \
  "$FIXTURE_DIR/revise_bad_static_claim_helper_span_store.cat" \
  "error[CAT0202]"

# Integrasi42 audit: store summaries name the exact
# place and the generic value -- a method Span-field
# store, a bound-dispatch store (claim and
# provenance twins), a generic-typed assign store,
# and a generic maker container all keep their
# guards CAT0202 instead of an `already taken`
# panic / stale read beside a live handle. The
# legal pairs run exact in the native fixture.
run_check_pass "dispatch store legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_dispatch_store_legal_native.cat"
run_check_fail "static claim method span field store" \
  "$FIXTURE_DIR/revise_bad_static_claim_method_span_field_store.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic dispatch store" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_dispatch_store.cat" \
  "error[CAT0202]"
run_check_fail "span fn generic dispatch store" \
  "$FIXTURE_DIR/revise_bad_span_fn_generic_dispatch_store.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic assign store" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_assign_store.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic maker container" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_maker_container.cat" \
  "error[CAT0202]"

# Integrasi41 false-reject: builtin view derivation,
# reads, and extraction over a method's own
# closure-carrying field are exact (native fixture);
# changing the owner under a live own-field Span,
# storing a self-capturing closure through the Span
# then changing the captured field, changing the Map
# under a live get_mut view, popping then changing
# the captured owner, and two
# live writable views stay CAT0202.
run_check_pass "own field builtin" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_own_field_builtin_native.cat"
run_check_fail "own field span owner mutate" \
  "$FIXTURE_DIR/revise_bad_own_field_span_owner_mutate.cat" \
  "error[CAT0202]"
run_check_fail "own field span store mutate" \
  "$FIXTURE_DIR/revise_bad_own_field_span_store_mutate.cat" \
  "error[CAT0202]"
run_check_fail "own field pop mutate" \
  "$FIXTURE_DIR/revise_bad_own_field_pop_mutate.cat" \
  "error[CAT0202]"
run_check_fail "own field get mut store mutate" \
  "$FIXTURE_DIR/revise_bad_own_field_get_mut_store_mutate.cat" \
  "error[CAT0202]"
run_check_fail "own field span two views" \
  "$FIXTURE_DIR/revise_bad_own_field_span_two_views.cat" \
  "error[CAT0202]"

# Integrasi42 false-reject: a `ref mut` alias to an
# fn-carrying field (Span store, push/pop, assign),
# get_mut payload assign, and sibling Map.insert /
# replace with a bound old element are exact (native
# fixture); sibling-field mutation under a live
# alias, two writable views, consuming the old
# element or popping the container before the
# sibling's last call, an unbound insert, and owner
# mutation under a get_mut slot stay CAT0202.
run_check_pass "alias bound store" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_alias_bound_store_native.cat"
run_check_pass "self store provenance" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_self_store_provenance_native.cat"
# Integrasi43 false-reject: own-field reset, dispatch
# chain forwarding, call-then-push, Map-literal wrap,
# and 70-deep partial claim are exact (native
# fixture); calling the stored closure after sibling
# growth, a storing dispatch chain, a duplicate-key
# Map wrap, and a full 70-deep claim stay CAT0202.
run_check_pass "i43 false reject" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i43_false_reject_native.cat"
run_check_fail "i43 call then push call" \
  "$FIXTURE_DIR/revise_bad_i43_call_then_push_call.cat" \
  "error[CAT0202]"
run_check_fail "i43 dispatch chain store" \
  "$FIXTURE_DIR/revise_bad_i43_dispatch_chain_store.cat" \
  "error[CAT0202]"
run_check_fail "i43 map wrap dup" \
  "$FIXTURE_DIR/revise_bad_i43_map_wrap_dup.cat" \
  "error[CAT0202]"
run_check_fail "i43 claim depth full" \
  "$FIXTURE_DIR/revise_bad_i43_claim_depth_full.cat" \
  "error[CAT0202]"
# Integrasi44 false-reject: sibling assign into a
# known-harmless element/field/Span place, proven
# keeping helper store (plain/generic/forwarding),
# self-store through local assign/push/Span alias/
# reassigned Span and arm Span/get_mut store with
# call-then-grow, and a claimer dropped uncalled or
# called after the handle's last use are exact
# (native fixture); an unknown old element, a
# dropping helper, a caller pop, a claimer called
# beside the handle, and growth before the stored
# closure's last call stay CAT0202.
run_check_pass "i44 false reject" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i44_false_reject_native.cat"
run_check_fail "i44 assign param" \
  "$FIXTURE_DIR/revise_bad_i44_assign_param.cat" \
  "error[CAT0202]"
run_check_fail "i44 assign then pop" \
  "$FIXTURE_DIR/revise_bad_i44_assign_then_pop.cat" \
  "error[CAT0202]"
run_check_fail "i44 helper pop" \
  "$FIXTURE_DIR/revise_bad_i44_helper_pop.cat" \
  "error[CAT0202]"
run_check_fail "i44 helper caller pop" \
  "$FIXTURE_DIR/revise_bad_i44_helper_caller_pop.cat" \
  "error[CAT0202]"
run_check_fail "i44 claimer call beside handle" \
  "$FIXTURE_DIR/revise_bad_i44_claimer_call_beside_handle.cat" \
  "error[CAT0202]"
run_check_fail "i44 span store call after grow" \
  "$FIXTURE_DIR/revise_bad_i44_span_store_call_after_grow.cat" \
  "error[CAT0202]"
# Integrasi45 false-reject: a second guarded sibling
# assign into a disjoint known-harmless field/element/
# Span place is exact (native fixture); overwriting
# the same place or repeating the assigns in a loop
# stays CAT0202.
run_check_pass "i45 false reject" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i45_false_reject_native.cat"
run_check_fail "i45 assign same place" \
  "$FIXTURE_DIR/revise_bad_i45_assign_same_place.cat" \
  "error[CAT0202]"
run_check_fail "i45 assign loop" \
  "$FIXTURE_DIR/revise_bad_i45_assign_loop.cat" \
  "error[CAT0202]"
# Integrasi46 audit: a self-store through a generic
# keeping helper (push and Arena alloc) is
# exact like the plain form (native fixture); a generic
# helper that grows the sibling before the stored
# closure's last call, or growing it in the caller
# first, stays CAT0202.
run_check_pass "i46 generic self store" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i46_generic_self_store_native.cat"
run_check_fail "i46 generic self store grow call" \
  "$FIXTURE_DIR/revise_bad_i46_generic_self_store_grow_call.cat" \
  "error[CAT0202]"
run_check_fail "i46 generic self store grow first" \
  "$FIXTURE_DIR/revise_bad_i46_generic_self_store_grow_first.cat" \
  "error[CAT0202]"
# Integrasi47 residual: a self-store through a
# forwarding keeping helper (plain and generic) and a
# guarded sibling assign into a known-harmless slot
# reached through Arena/Pool try_get_mut, Map get_mut
# (literal and insert), and a push/try_push-created
# Vec element are exact (native fixture); an unknown
# old element, reset/pop before the carrier's last
# call, and growth before the stored closure's last
# call stay CAT0202.
run_check_pass "i47 residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i47_residual_native.cat"
run_check_fail "i47 forward self store grow call" \
  "$FIXTURE_DIR/revise_bad_i47_forward_self_store_grow_call.cat" \
  "error[CAT0202]"
run_check_fail "i47 forward self store grow first" \
  "$FIXTURE_DIR/revise_bad_i47_forward_self_store_grow_first.cat" \
  "error[CAT0202]"
run_check_fail "i47 assign arena unknown" \
  "$FIXTURE_DIR/revise_bad_i47_assign_arena_unknown.cat" \
  "error[CAT0202]"
run_check_fail "i47 assign map unknown" \
  "$FIXTURE_DIR/revise_bad_i47_assign_map_unknown.cat" \
  "error[CAT0202]"
run_check_fail "i47 assign push unknown" \
  "$FIXTURE_DIR/revise_bad_i47_assign_push_unknown.cat" \
  "error[CAT0202]"
run_check_fail "i47 assign arena reset" \
  "$FIXTURE_DIR/revise_bad_i47_assign_arena_reset.cat" \
  "error[CAT0202]"
run_check_fail "i47 assign push pop" \
  "$FIXTURE_DIR/revise_bad_i47_assign_push_pop.cat" \
  "error[CAT0202]"
# Integrasi48 residual: a guarded sibling assign
# wrapped in an aggregate literal (Vec/Map/shape/
# Some/Anchor) into a wholly known-harmless slot,
# a harmless push onto a partly-known Vec at its
# known length index, a literal-index element that
# survives an unknown push, a literal replace index,
# a moved container / harmless binding element, and
# an annotated Anchor tuple payload are exact
# (native fixture); an unknown old element/field,
# the unknown old index, pop before the carrier
# last call, and a second aggregate assign into the
# same slot stay CAT0202, and a generic foreign c
# signature is CAT0002.
run_check_pass "i48 residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i48_residual_native.cat"
run_check_fail "i48 assign vec old unknown elem" \
  "$FIXTURE_DIR/revise_bad_i48_assign_vec_old_unknown_elem.cat" \
  "error[CAT0202]"
run_check_fail "i48 assign shape old unknown field" \
  "$FIXTURE_DIR/revise_bad_i48_assign_shape_old_unknown_field.cat" \
  "error[CAT0202]"
run_check_fail "i48 assign push onto unknown old index" \
  "$FIXTURE_DIR/revise_bad_i48_assign_push_onto_unknown_old_index.cat" \
  "error[CAT0202]"
run_check_fail "i48 assign aggregate pop" \
  "$FIXTURE_DIR/revise_bad_i48_assign_aggregate_pop.cat" \
  "error[CAT0202]"
run_check_fail "i48 assign aggregate second" \
  "$FIXTURE_DIR/revise_bad_i48_assign_aggregate_second.cat" \
  "error[CAT0202]"
run_check_fail "i48 foreign generic" \
  "$FIXTURE_DIR/revise_bad_i48_foreign_generic.cat" \
  "error[CAT0002]"
# Integrasi47 audit: a self-store guard escapes the
# storing frame with its root -- growing the sibling
# inside `arm` (Vec and Map forms, branch-return
# included) or through a `ref mut` parameter, growing
# it at the caller of a builder that armed through a
# method, and growing it after a whole-root move into
# a fresh binding all stay CAT0202. The legal pairs
# (call-then-grow, whole-field replacement kill,
# move/builder/Map exact forms) run in the native
# fixture.
run_check_pass "i47 self store legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i47_self_store_legal_native.cat"
run_check_fail "i47 self store arm grow" \
  "$FIXTURE_DIR/revise_bad_i47_self_store_arm_grow.cat" \
  "error[CAT0202]"
run_check_fail "i47 self store map arm grow" \
  "$FIXTURE_DIR/revise_bad_i47_self_store_map_arm_grow.cat" \
  "error[CAT0202]"
run_check_fail "i47 self store arm branch return" \
  "$FIXTURE_DIR/revise_bad_i47_self_store_arm_branch_return.cat" \
  "error[CAT0202]"
run_check_fail "i47 self store param grow" \
  "$FIXTURE_DIR/revise_bad_i47_self_store_param_grow.cat" \
  "error[CAT0202]"
run_check_fail "i47 self store return arm grow" \
  "$FIXTURE_DIR/revise_bad_i47_self_store_return_arm_grow.cat" \
  "error[CAT0202]"
run_check_fail "i47 self store move grow" \
  "$FIXTURE_DIR/revise_bad_i47_self_store_move_grow.cat" \
  "error[CAT0202]"
run_check_fail "i47 self store arm elem mutate" \
  "$FIXTURE_DIR/revise_bad_i47_self_store_arm_elem_mutate.cat" \
  "error[CAT0202]"
run_check_fail "i47 self store arm replace sibling" \
  "$FIXTURE_DIR/revise_bad_i47_self_store_arm_replace_sibling.cat" \
  "error[CAT0202]"
# Integrasi48 audit: `try_alloc` growth after a
# guarded sibling assign is exact like `alloc`/
# `push`/`try_push` (native fixture: Arena, Pool,
# full Pool, field receiver), but the growth does
# not release the stored-element guard: reset
# after it before the carrier's last call stays
# CAT0202.
run_check_pass "i48 assign try alloc" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i48_assign_try_alloc_native.cat"
run_check_fail "i48 assign try alloc arena reset" \
  "$FIXTURE_DIR/revise_bad_i48_assign_try_alloc_arena_reset.cat" \
  "error[CAT0202]"
run_check_fail "i48 assign try alloc pool reset" \
  "$FIXTURE_DIR/revise_bad_i48_assign_try_alloc_pool_reset.cat" \
  "error[CAT0202]"
# Integrasi49 residual/audit: a storing builtin
# with an fn-deep argument through an Arena/Pool
# slot carrier (push/replace/insert, guarded
# sibling push) is exact like the Map get_mut form
# (native fixture), but the carrier borrow still
# freezes the arena itself, changing the sibling
# source before the carrier's last call stays
# CAT0202, and popping/replacing the guarded
# sibling through the storing carrier (Map and
# Arena forms) stays CAT0202 exactly as the direct
# container form.
run_check_pass "i49 carrier store" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i49_carrier_store_native.cat"
run_check_fail "i49 carrier push arena mutate" \
  "$FIXTURE_DIR/revise_bad_i49_carrier_push_arena_mutate.cat" \
  "error[CAT0202]"
run_check_fail "i49 carrier push sibling grow" \
  "$FIXTURE_DIR/revise_bad_i49_carrier_push_sibling_grow.cat" \
  "error[CAT0202]"
run_check_fail "i49 carrier pop sibling" \
  "$FIXTURE_DIR/revise_bad_i49_carrier_pop_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i49 carrier replace sibling" \
  "$FIXTURE_DIR/revise_bad_i49_carrier_replace_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i49 arena carrier pop sibling" \
  "$FIXTURE_DIR/revise_bad_i49_arena_carrier_pop_sibling.cat" \
  "error[CAT0202]"
# Integrasi50 audit: a place rooted at an Arena/Pool
# slot carrier (g.fs.push/span, bound field alias,
# nested/Queue/Map field) is exact like the Map
# get_mut and direct forms (native fixture), but
# popping or assigning over the guarded sibling
# through the field, resetting the arena under a
# live field Span, and resetting it after a field
# sibling push before the carrier's last call stay
# CAT0202.
run_check_pass "i50 carrier field" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i50_carrier_field_native.cat"
run_check_fail "i50 carrier field pop sibling" \
  "$FIXTURE_DIR/revise_bad_i50_carrier_field_pop_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i50 carrier field assign sibling" \
  "$FIXTURE_DIR/revise_bad_i50_carrier_field_assign_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i50 carrier field span reset" \
  "$FIXTURE_DIR/revise_bad_i50_carrier_field_span_reset.cat" \
  "error[CAT0202]"
run_check_fail "i50 carrier field push sibling reset" \
  "$FIXTURE_DIR/revise_bad_i50_carrier_field_push_sibling_reset.cat" \
  "error[CAT0202]"
run_check_fail "i50 map carrier field assign sibling" \
  "$FIXTURE_DIR/revise_bad_i50_map_carrier_field_assign_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i50 arena carrier whole assign sibling" \
  "$FIXTURE_DIR/revise_bad_i50_arena_carrier_whole_assign_sibling.cat" \
  "error[CAT0202]"
# Integrasi51 audit: scanning a carrier field and a
# sibling assign into a wrapper field are exact
# (native fixture); assigning over the guarded
# sibling in an Array field (element/whole
# field/whole slot, Pool/Map carriers, helper),
# mutating the iterable inside the scan body, and
# assigning over a wrapper-field sibling stay
# CAT0202.
run_check_pass "i51 carrier scan wrapper" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i51_carrier_scan_wrapper_native.cat"
run_check_fail "i51 array field assign over sibling" \
  "$FIXTURE_DIR/revise_bad_i51_array_field_assign_over_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i51 array field whole assign sibling" \
  "$FIXTURE_DIR/revise_bad_i51_array_field_whole_assign_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i51 array carrier whole assign sibling" \
  "$FIXTURE_DIR/revise_bad_i51_array_carrier_whole_assign_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i51 pool array field assign over sibling" \
  "$FIXTURE_DIR/revise_bad_i51_pool_array_field_assign_over_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i51 map array field assign over sibling" \
  "$FIXTURE_DIR/revise_bad_i51_map_array_field_assign_over_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i51 array field helper overwrite sibling" \
  "$FIXTURE_DIR/revise_bad_i51_array_field_helper_overwrite_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i51 scan field pop sibling" \
  "$FIXTURE_DIR/revise_bad_i51_scan_field_pop_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i51 scan field push" \
  "$FIXTURE_DIR/revise_bad_i51_scan_field_push.cat" \
  "error[CAT0202]"
run_check_fail "i51 wrapper field assign over sibling" \
  "$FIXTURE_DIR/revise_bad_i51_wrapper_field_assign_over_sibling.cat" \
  "error[CAT0202]"
# Integrasi52 audit: a guarded sibling nested in
# an aggregate literal argument of a keeping store
# (alloc/push/insert/replace/try_push of a shape
# wrapping it, a proven helper/method store of
# the aggregate or wrapping it inside) is exact
# like the plain store (native fixture); popping,
# assigning over, removing, or resetting the
# stored sibling before the carrier's last call
# stays CAT0202.
run_check_pass "i52 aggregate store sibling" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i52_aggregate_store_sibling_native.cat"
run_check_fail "i52 push shape pop sibling" \
  "$FIXTURE_DIR/revise_bad_i52_push_shape_pop_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i52 push shape assign over sibling" \
  "$FIXTURE_DIR/revise_bad_i52_push_shape_assign_over_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i52 alloc aggregate reset sibling" \
  "$FIXTURE_DIR/revise_bad_i52_alloc_aggregate_reset_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i52 insert shape remove sibling" \
  "$FIXTURE_DIR/revise_bad_i52_insert_shape_remove_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i52 helper take bag pop sibling" \
  "$FIXTURE_DIR/revise_bad_i52_helper_take_bag_pop_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i52 helper wrap pop sibling" \
  "$FIXTURE_DIR/revise_bad_i52_helper_wrap_pop_sibling.cat" \
  "error[CAT0202]"
run_check_fail "i52 method store pop sibling" \
  "$FIXTURE_DIR/revise_bad_i52_method_store_pop_sibling.cat" \
  "error[CAT0202]"
# Integrasi42 audit2: self-store provenance compositions
# (method arm, direct sibling mutation, free helper,
# self-referential return, local escape through a
# parameter, generic dispatch arm) stay CAT0202.
run_check_fail "self store arm go" \
  "$FIXTURE_DIR/revise_bad_self_store_arm_go.cat" \
  "error[CAT0202]"
run_check_fail "self store arm mutate" \
  "$FIXTURE_DIR/revise_bad_self_store_arm_mutate.cat" \
  "error[CAT0202]"
run_check_fail "self store helper" \
  "$FIXTURE_DIR/revise_bad_self_store_helper.cat" \
  "error[CAT0202]"
run_check_fail "self store return go" \
  "$FIXTURE_DIR/revise_bad_self_store_return_go.cat" \
  "error[CAT0202]"
run_check_fail "self store escape param" \
  "$FIXTURE_DIR/revise_bad_self_store_escape_param.cat" \
  "error[CAT0202]"
run_check_fail "self store dispatch go" \
  "$FIXTURE_DIR/revise_bad_self_store_dispatch_go.cat" \
  "error[CAT0202]"
# Integrasi43 audit: store summaries through
# carriers and forwarded dispatch name the ultimate
# place -- a self-storing arm through a helper /
# method / nested generic around bound dispatch, a
# dispatch-created claimer, a get_mut payload
# assign (claim and provenance twins), and Span
# parameter / Span contract stores stay CAT0202.
# The legal pairs run exact in the native fixture.
run_check_pass "store carrier dispatch legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_store_carrier_dispatch_legal_native.cat"
run_check_fail "self store dispatch wrapper go" \
  "$FIXTURE_DIR/revise_bad_self_store_dispatch_wrapper_go.cat" \
  "error[CAT0202]"
run_check_fail "self store dispatch method go" \
  "$FIXTURE_DIR/revise_bad_self_store_dispatch_method_go.cat" \
  "error[CAT0202]"
run_check_fail "self store dispatch nested go" \
  "$FIXTURE_DIR/revise_bad_self_store_dispatch_nested_go.cat" \
  "error[CAT0202]"
run_check_fail "static claim dispatch arm store" \
  "$FIXTURE_DIR/revise_bad_static_claim_dispatch_arm_store.cat" \
  "error[CAT0202]"
run_check_fail "static claim dispatch wrapper store" \
  "$FIXTURE_DIR/revise_bad_static_claim_dispatch_wrapper_store.cat" \
  "error[CAT0202]"
run_check_fail "static claim get mut assign store" \
  "$FIXTURE_DIR/revise_bad_static_claim_get_mut_assign_store.cat" \
  "error[CAT0202]"
run_check_fail "span fn get mut assign store" \
  "$FIXTURE_DIR/revise_bad_span_fn_get_mut_assign_store.cat" \
  "error[CAT0202]"
run_check_fail "static claim span param store" \
  "$FIXTURE_DIR/revise_bad_static_claim_span_param_store.cat" \
  "error[CAT0202]"
run_check_fail "static claim span contract store" \
  "$FIXTURE_DIR/revise_bad_static_claim_span_contract_store.cat" \
  "error[CAT0202]"
run_check_fail "self store dispatch workspace" \
  "$FIXTURE_DIR/revise_bad_self_store_dispatch_workspace" \
  "error[CAT0202]"
run_check_pass "dispatch store workspace legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_dispatch_store_workspace"
# Integrasi44 audit: implicit invocations claim
# through their implementation -- Set/Map Hash and
# Equal, f-string and derived/Vec Show, operator
# add/equal/compare, Set literal construction, and
# helper/closure/generic forwarding of those sites
# stay CAT0202 beside a live handle. The legal
# pairs run exact in the native fixture.
run_check_pass "implicit dispatch claim legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_implicit_dispatch_claim_legal_native.cat"
run_check_fail "static claim hash insert" \
  "$FIXTURE_DIR/revise_bad_static_claim_hash_insert.cat" \
  "error[CAT0202]"
run_check_fail "static claim hash map get" \
  "$FIXTURE_DIR/revise_bad_static_claim_hash_map_get.cat" \
  "error[CAT0202]"
run_check_fail "static claim equal insert" \
  "$FIXTURE_DIR/revise_bad_static_claim_equal_insert.cat" \
  "error[CAT0202]"
run_check_fail "static claim show fstring" \
  "$FIXTURE_DIR/revise_bad_static_claim_show_fstring.cat" \
  "error[CAT0202]"
run_check_fail "static claim add operator" \
  "$FIXTURE_DIR/revise_bad_static_claim_add_operator.cat" \
  "error[CAT0202]"
run_check_fail "static claim equal operator" \
  "$FIXTURE_DIR/revise_bad_static_claim_equal_operator.cat" \
  "error[CAT0202]"
run_check_fail "static claim compare operator" \
  "$FIXTURE_DIR/revise_bad_static_claim_compare_operator.cat" \
  "error[CAT0202]"
run_check_fail "static claim derive show" \
  "$FIXTURE_DIR/revise_bad_static_claim_derive_show.cat" \
  "error[CAT0202]"
run_check_fail "static claim derive hash" \
  "$FIXTURE_DIR/revise_bad_static_claim_derive_hash.cat" \
  "error[CAT0202]"
run_check_fail "static claim set literal" \
  "$FIXTURE_DIR/revise_bad_static_claim_set_literal.cat" \
  "error[CAT0202]"
run_check_fail "static claim helper insert" \
  "$FIXTURE_DIR/revise_bad_static_claim_helper_insert.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic show" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_show.cat" \
  "error[CAT0202]"
run_check_fail "static claim closure insert" \
  "$FIXTURE_DIR/revise_bad_static_claim_closure_insert.cat" \
  "error[CAT0202]"
run_check_fail "static claim vec show" \
  "$FIXTURE_DIR/revise_bad_static_claim_vec_show.cat" \
  "error[CAT0202]"
# Integrasi45 audit: synthesized Default claims
# through its implementation -- derived field,
# bound generic, Array element, helper/closure
# forwarding, generic Array instantiation, and
# imported derived Default stay CAT0202 beside a
# live claim. The legal pairs run exact in the
# native fixture.
run_check_pass "default dispatch claim legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_default_dispatch_claim_legal_native.cat"
run_check_fail "static claim derive default" \
  "$FIXTURE_DIR/revise_bad_static_claim_derive_default.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic default" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_default.cat" \
  "error[CAT0202]"
run_check_fail "static claim array default" \
  "$FIXTURE_DIR/revise_bad_static_claim_array_default.cat" \
  "error[CAT0202]"
run_check_fail "static claim helper default" \
  "$FIXTURE_DIR/revise_bad_static_claim_helper_default.cat" \
  "error[CAT0202]"
run_check_fail "static claim closure default" \
  "$FIXTURE_DIR/revise_bad_static_claim_closure_default.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic array default" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_array_default.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic shape default" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_shape_default.cat" \
  "error[CAT0202]"
run_check_fail "static claim default workspace" \
  "$FIXTURE_DIR/revise_bad_static_claim_default_workspace" \
  "error[CAT0202]"
# Integrasi45 audit (Koda integrasi40 residual):
# claim through two helper layers / outer-then-
# inner / generic fn parameter over a shared ref
# Holder, twice while both live, stays CAT0202.
# The legal once pairs run exact in the native
# fixture.
run_check_pass "nested claim legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_nested_claim_legal_native.cat"
run_check_fail "static claim nested helper" \
  "$FIXTURE_DIR/revise_bad_static_claim_nested_helper.cat" \
  "error[CAT0202]"
run_check_fail "static claim outer then inner" \
  "$FIXTURE_DIR/revise_bad_static_claim_outer_then_inner.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic fn param" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_fn_param.cat" \
  "error[CAT0202]"
# Koda release-alpha: the same accessor handed over
# as a literal, two generic layers over it, generic
# then direct, and the plain helper form all stay
# CAT0202; the legal once pair runs exact above.
run_check_fail "static claim generic fn param literal" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_fn_param_literal.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic fn param literal two layer" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_fn_param_literal_two_layer.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic fn param literal then direct" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_fn_param_literal_then_direct.cat" \
  "error[CAT0202]"
run_check_fail "static claim plain fn param literal" \
  "$FIXTURE_DIR/revise_bad_static_claim_plain_fn_param_literal.cat" \
  "error[CAT0202]"
# Integrasi51 residual (Koda g1/g7/g11): a generic
# accessor returning its extractor's claiming
# closure or Holder, called twice while both claims
# live, and a static claim in a scan/loop body that
# may run again all stay CAT0202; the legal once
# pairs run exact in the native fixture.
run_check_pass "accessor claim legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_accessor_claim_legal_native.cat"
run_check_fail "static claim generic accessor fn" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_accessor_fn.cat" \
  "error[CAT0202]"
run_check_fail "static claim generic accessor holder" \
  "$FIXTURE_DIR/revise_bad_static_claim_generic_accessor_holder.cat" \
  "error[CAT0202]"
run_check_fail "static claim plain accessor fn" \
  "$FIXTURE_DIR/revise_bad_static_claim_plain_accessor_fn.cat" \
  "error[CAT0202]"
run_check_fail "static claim scan repeat" \
  "$FIXTURE_DIR/revise_bad_static_claim_scan_repeat.cat" \
  "error[CAT0202]"
run_check_fail "static claim loop repeat" \
  "$FIXTURE_DIR/revise_bad_static_claim_loop_repeat.cat" \
  "error[CAT0202]"
# Integrasi52 residual: an extractor parameter
# returning the claiming closure, repeated in a loop
# or scan, and a proven one-element scan defeated by
# alias/helper/field mutation stay CAT0202 (exactly
# one each); a reset or nested-loop once-guard and a
# flag loop with a skip before the assignment stay
# CAT0202; the legal guard/field/index/pop/extractor
# pairs run exact in the native fixture.
run_check_pass "i52 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i52_residual_legal_native.cat"
run_check_fail "static claim extractor loop" \
  "$FIXTURE_DIR/revise_bad_static_claim_extractor_loop.cat" \
  "error[CAT0202]"
run_check_fail "static claim extractor scan" \
  "$FIXTURE_DIR/revise_bad_static_claim_extractor_scan.cat" \
  "error[CAT0202]"
run_check_fail "static claim alias push scan" \
  "$FIXTURE_DIR/revise_bad_static_claim_alias_push_scan.cat" \
  "error[CAT0202]"
run_check_fail "static claim helper alias scan" \
  "$FIXTURE_DIR/revise_bad_static_claim_helper_alias_scan.cat" \
  "error[CAT0202]"
run_check_fail "static claim field alias scan" \
  "$FIXTURE_DIR/revise_bad_static_claim_field_alias_scan.cat" \
  "error[CAT0202]"
run_check_fail "static claim guard reset" \
  "$FIXTURE_DIR/revise_bad_static_claim_guard_reset.cat" \
  "error[CAT0202]"
run_check_fail "static claim guard nested loop" \
  "$FIXTURE_DIR/revise_bad_static_claim_guard_nested_loop.cat" \
  "error[CAT0202]"
run_check_fail "static claim loop flag skip" \
  "$FIXTURE_DIR/revise_bad_static_claim_loop_flag_skip.cat" \
  "error[CAT0202]"
run_check_fail "static claim nested literal scan" \
  "$FIXTURE_DIR/revise_bad_static_claim_nested_literal_scan.cat" \
  "error[CAT0202]"
run_check_fail "static claim extractor field loop" \
  "$FIXTURE_DIR/revise_bad_static_claim_extractor_field_loop.cat" \
  "error[CAT0202]"
run_check_fail "static claim extractor vec loop" \
  "$FIXTURE_DIR/revise_bad_static_claim_extractor_vec_loop.cat" \
  "error[CAT0202]"
run_check_fail "static claim ref extractor loop" \
  "$FIXTURE_DIR/revise_bad_static_claim_ref_extractor_loop.cat" \
  "error[CAT0202]"
# Integrasi53 audit: else-branch, inverted-flag,
# conjunction, disjunction-else, `!=`, flag-loop,
# and guard-stop once-guard neighbours claim exactly
# once (native fixture); the disjunction-then,
# conjunction-else, inverted-reset, and
# conjunction guard-stop forms can claim again and
# stay CAT0202 (exactly one each).
run_check_pass "i53 guard legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i53_guard_legal_native.cat"
run_check_fail "static claim guard or then" \
  "$FIXTURE_DIR/revise_bad_static_claim_guard_or_then.cat" \
  "error[CAT0202]"
run_check_fail "static claim guard and else" \
  "$FIXTURE_DIR/revise_bad_static_claim_guard_and_else.cat" \
  "error[CAT0202]"
run_check_fail "static claim guard inverted reset" \
  "$FIXTURE_DIR/revise_bad_static_claim_guard_inverted_reset.cat" \
  "error[CAT0202]"
run_check_fail "static claim guard stop and" \
  "$FIXTURE_DIR/revise_bad_static_claim_guard_stop_and.cat" \
  "error[CAT0202]"
# Integrasi53 residual: counter once-guards and a
# one-iteration counter loop claim exactly once; a
# reset, skip-before-step, nested-loop, or
# two-value counter stays CAT0202; an owned-field
# tuple spelled in a container/shape/choice is
# exact (the legal native fixture) and mutating the
# scanned tuple container stays CAT0202; a
# bound-result store kept by a push argument, field
# assign, or aggregate binding is exact, while
# consuming the handed-back element through a call
# argument, popping it, or assigning over it before
# the carrier's last call stays CAT0202.
run_check_pass "i53 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i53_residual_legal_native.cat"
run_check_fail "static claim counter reset" \
  "$FIXTURE_DIR/revise_bad_static_claim_counter_reset.cat" \
  "error[CAT0202]"
run_check_fail "static claim counter skip" \
  "$FIXTURE_DIR/revise_bad_static_claim_counter_skip.cat" \
  "error[CAT0202]"
run_check_fail "static claim counter nested loop" \
  "$FIXTURE_DIR/revise_bad_static_claim_counter_nested_loop.cat" \
  "error[CAT0202]"
run_check_fail "static claim counter two values" \
  "$FIXTURE_DIR/revise_bad_static_claim_counter_two_values.cat" \
  "error[CAT0202]"
run_check_fail "static claim loop counter skip" \
  "$FIXTURE_DIR/revise_bad_static_claim_loop_counter_skip.cat" \
  "error[CAT0202]"
run_check_fail "static claim loop counter two" \
  "$FIXTURE_DIR/revise_bad_static_claim_loop_counter_two.cat" \
  "error[CAT0202]"
run_check_fail "i53 unbound replace arg" \
  "$FIXTURE_DIR/revise_bad_i53_unbound_replace_arg.cat" \
  "error[CAT0202]"
run_check_fail "i53 push replace pop old" \
  "$FIXTURE_DIR/revise_bad_i53_push_replace_pop_old.cat" \
  "error[CAT0202]"
run_check_fail "i53 field assign replace over" \
  "$FIXTURE_DIR/revise_bad_i53_field_assign_replace_over.cat" \
  "error[CAT0202]"
run_check_fail "i53 tuple scan mutate" \
  "$FIXTURE_DIR/revise_bad_i53_tuple_scan_mutate.cat" \
  "error[CAT0202]"
# Integrasi54 residual: a bound-result store whose
# result an if/pick branch tail value hands to a
# keeping place (bind, assign, place assign, push
# argument, pick branch, nested aggregate,
# try_push/insert branch tail) is exact, while
# popping or assigning over the handed-back
# element, popping the container, a non-tail or
# condition store, or a keeping place that drops
# inside a loop before the carrier's last call
# stays CAT0202.
run_check_pass "i54 branch bound store legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i54_branch_bound_store_native.cat"
run_check_fail "i54 branch pop old" \
  "$FIXTURE_DIR/revise_bad_i54_branch_pop_old.cat" \
  "error[CAT0202]"
run_check_fail "i54 branch assign over old" \
  "$FIXTURE_DIR/revise_bad_i54_branch_assign_over_old.cat" \
  "error[CAT0202]"
run_check_fail "i54 branch pop container" \
  "$FIXTURE_DIR/revise_bad_i54_branch_pop_container.cat" \
  "error[CAT0202]"
run_check_fail "i54 branch nontail store" \
  "$FIXTURE_DIR/revise_bad_i54_branch_nontail_store.cat" \
  "error[CAT0202]"
run_check_fail "i54 branch condition store" \
  "$FIXTURE_DIR/revise_bad_i54_branch_condition_store.cat" \
  "error[CAT0202]"
run_check_fail "i54 branch loop drop" \
  "$FIXTURE_DIR/revise_bad_i54_branch_loop_drop.cat" \
  "error[CAT0202]"
# Integrasi55 residual: assigning the owner again
# after a sibling store reinitializes the moved slot
# (the buffer lives in the maker environment), so
# iteration-local bound-result stores in a loop, a
# once-guard, and a scan body are exact while the
# carrier reads after the reassign, while popping
# or assigning over the container or the
# handed-back element, or a second replace over
# the stored sibling, before the carrier's last
# call stays CAT0202.
run_check_pass "i55 loop bound store legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i55_loop_bound_store_native.cat"
run_check_fail "i55 loop pop container" \
  "$FIXTURE_DIR/revise_bad_i55_loop_pop_container.cat" \
  "error[CAT0202]"
run_check_fail "i55 loop assign over old" \
  "$FIXTURE_DIR/revise_bad_i55_loop_assign_over_old.cat" \
  "error[CAT0202]"
run_check_fail "i55 loop second replace" \
  "$FIXTURE_DIR/revise_bad_i55_loop_second_replace.cat" \
  "error[CAT0202]"
run_check_fail "i55 loop pop old" \
  "$FIXTURE_DIR/revise_bad_i55_loop_pop_old.cat" \
  "error[CAT0202]"
run_check_fail "i55 loop assign container elem" \
  "$FIXTURE_DIR/revise_bad_i55_loop_assign_container_elem.cat" \
  "error[CAT0202]"
# Integrasi55 audit: a second bound-result store
# into a container an earlier sibling store froze
# is exact when its handed-back element lands in a
# keeping place; popping or assigning over that
# element, popping the container, a consuming
# result, or an argument that mutates the
# container first stays CAT0202.
run_check_pass "i55 second bound store legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i55_second_bound_store_native.cat"
run_check_fail "i55 second pop old2" \
  "$FIXTURE_DIR/revise_bad_i55_second_pop_old2.cat" \
  "error[CAT0202]"
run_check_fail "i55 second assign over old2" \
  "$FIXTURE_DIR/revise_bad_i55_second_assign_over_old2.cat" \
  "error[CAT0202]"
run_check_fail "i55 second pop container" \
  "$FIXTURE_DIR/revise_bad_i55_second_pop_container.cat" \
  "error[CAT0202]"
run_check_fail "i55 second unbound" \
  "$FIXTURE_DIR/revise_bad_i55_second_unbound.cat" \
  "error[CAT0202]"
run_check_fail "i55 second arg smash" \
  "$FIXTURE_DIR/revise_bad_i55_second_arg_smash.cat" \
  "error[CAT0202]"
# Integrasi56 residual: a bound-result store in only
# one branch whose other branch keeps the guarded
# sibling in the handed-back value itself is exact
# in every keeping context (bind, assign, place
# assign, push argument, pick branch, nested
# aggregate, try_push/insert branch tail, nested
# branch, else-branch store, aggregate wrap, pure
# branch literal, owner reassign after the branch
# store, loop reassign); popping or assigning over
# the handed-back element or the container, a
# consuming else branch, a non-tail literal, or
# popping the keeping container before the
# carrier's last call stays CAT0202.
run_check_pass "i56 branch literal store legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i56_branch_literal_store_native.cat"
run_check_fail "i56 branch pop old" \
  "$FIXTURE_DIR/revise_bad_i56_branch_pop_old.cat" \
  "error[CAT0202]"
run_check_fail "i56 branch assign over old" \
  "$FIXTURE_DIR/revise_bad_i56_branch_assign_over_old.cat" \
  "error[CAT0202]"
run_check_fail "i56 branch pop container" \
  "$FIXTURE_DIR/revise_bad_i56_branch_pop_container.cat" \
  "error[CAT0202]"
run_check_fail "i56 branch else consume" \
  "$FIXTURE_DIR/revise_bad_i56_branch_else_consume.cat" \
  "error[CAT0202]"
run_check_fail "i56 branch nontail literal" \
  "$FIXTURE_DIR/revise_bad_i56_branch_nontail_literal.cat" \
  "error[CAT0202]"
run_check_fail "i56 branch push pop" \
  "$FIXTURE_DIR/revise_bad_i56_branch_push_pop.cat" \
  "error[CAT0202]"
# Integrasi56 audit: a bound-result store kept by
# a proven helper store argument or nested in
# another keeping bound-result store's value
# argument is exact; popping or assigning over
# either keeping place or the container, an
# unproven/conditional helper, a keeping place
# dropping in an inner scope, or a consuming
# nested result stays CAT0202.
run_check_pass "i56 helper nested bound store legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i56_helper_nested_bound_store_native.cat"
run_check_fail "i56 helper pop olds" \
  "$FIXTURE_DIR/revise_bad_i56_helper_pop_olds.cat" \
  "error[CAT0202]"
run_check_fail "i56 helper pop bags" \
  "$FIXTURE_DIR/revise_bad_i56_helper_pop_bags.cat" \
  "error[CAT0202]"
run_check_fail "i56 helper drop" \
  "$FIXTURE_DIR/revise_bad_i56_helper_drop.cat" \
  "error[CAT0202]"
run_check_fail "i56 helper conditional" \
  "$FIXTURE_DIR/revise_bad_i56_helper_conditional.cat" \
  "error[CAT0202]"
run_check_fail "i56 helper inner scope" \
  "$FIXTURE_DIR/revise_bad_i56_helper_inner_scope.cat" \
  "error[CAT0202]"
run_check_fail "i56 helper assign olds" \
  "$FIXTURE_DIR/revise_bad_i56_helper_assign_olds.cat" \
  "error[CAT0202]"
run_check_fail "i56 nested pop bags" \
  "$FIXTURE_DIR/revise_bad_i56_nested_pop_bags.cat" \
  "error[CAT0202]"
run_check_fail "i56 nested pop old" \
  "$FIXTURE_DIR/revise_bad_i56_nested_pop_old.cat" \
  "error[CAT0202]"
run_check_fail "i56 nested unbound" \
  "$FIXTURE_DIR/revise_bad_i56_nested_unbound.cat" \
  "error[CAT0202]"
run_check_fail "i56 nested assign elem" \
  "$FIXTURE_DIR/revise_bad_i56_nested_assign_elem.cat" \
  "error[CAT0202]"
# Integrasi57 residual: a bound-result store in a
# return value (direct, branch, pick arm, nested
# aggregate, Vec/Some wrap, early return, second
# store, implicit tail) and a
# carrier assigned in a branch whose maker a
# keeping store in the same branch lands in an
# outer container (push, bound store, pick arm,
# one branch, nested branch, outer-var wrap,
# helper stash, loop, rebind inside) are exact;
# a carrier travelling in the returned value, a
# consuming return branch, popping the keeping
# container, an inner-scope or dropped maker, or
# returning the carrier stays exactly one CAT0202.
run_check_pass "i57 return carrier assign legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i57_return_carrier_assign_native.cat"
run_check_fail "i57 return pair carrier" \
  "$FIXTURE_DIR/revise_bad_i57_return_pair_carrier.cat" \
  "error[CAT0202]"
run_check_fail "i57 return branch consume" \
  "$FIXTURE_DIR/revise_bad_i57_return_branch_consume.cat" \
  "error[CAT0202]"
run_check_fail "i57 return pop container" \
  "$FIXTURE_DIR/revise_bad_i57_return_pop_container.cat" \
  "error[CAT0202]"
run_check_fail "i57 carrier inner container" \
  "$FIXTURE_DIR/revise_bad_i57_carrier_inner_container.cat" \
  "error[CAT0202]"
run_check_fail "i57 carrier maker dropped" \
  "$FIXTURE_DIR/revise_bad_i57_carrier_maker_dropped.cat" \
  "error[CAT0202]"
run_check_fail "i57 carrier pop outer" \
  "$FIXTURE_DIR/revise_bad_i57_carrier_pop_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 carrier returned" \
  "$FIXTURE_DIR/revise_bad_i57_carrier_returned.cat" \
  "error[CAT0202]"
run_check_fail "i57 carrier assign over outer" \
  "$FIXTURE_DIR/revise_bad_i57_carrier_assign_over_outer.cat" \
  "error[CAT0202]"
# Integrasi57 audit: a bound-result store nested
# in another keeping bound-result store whose
# container differs from the inner container
# guards every intermediate container on the
# nesting chain, and a proven helper that stores
# two arguments is exact; popping, assigning
# over, removing from, or dropping any keeping
# place or intermediate container before the
# carrier's last call stays CAT0202.
run_check_pass "i57 nested diff helper two legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i57_nested_diff_helper_two_native.cat"
run_check_fail "i57 nd pop outer" \
  "$FIXTURE_DIR/revise_bad_i57_nd_pop_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd assign outer" \
  "$FIXTURE_DIR/revise_bad_i57_nd_assign_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd assign outer elem" \
  "$FIXTURE_DIR/revise_bad_i57_nd_assign_outer_elem.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd push pop outer" \
  "$FIXTURE_DIR/revise_bad_i57_nd_push_pop_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd helper pop outer" \
  "$FIXTURE_DIR/revise_bad_i57_nd_helper_pop_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd branch pop outer" \
  "$FIXTURE_DIR/revise_bad_i57_nd_branch_pop_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd triple pop mid" \
  "$FIXTURE_DIR/revise_bad_i57_nd_triple_pop_mid.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd triple pop outer" \
  "$FIXTURE_DIR/revise_bad_i57_nd_triple_pop_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd map remove" \
  "$FIXTURE_DIR/revise_bad_i57_nd_map_remove.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd array assign elem" \
  "$FIXTURE_DIR/revise_bad_i57_nd_array_assign_elem.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd try push pop" \
  "$FIXTURE_DIR/revise_bad_i57_nd_try_push_pop.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd drop outer" \
  "$FIXTURE_DIR/revise_bad_i57_nd_drop_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 nd inner scope outer" \
  "$FIXTURE_DIR/revise_bad_i57_nd_inner_scope_outer.cat" \
  "error[CAT0202]"
run_check_fail "i57 helper two pop olds" \
  "$FIXTURE_DIR/revise_bad_i57_helper_two_pop_olds.cat" \
  "error[CAT0202]"
run_check_fail "i57 helper two pop bags" \
  "$FIXTURE_DIR/revise_bad_i57_helper_two_pop_bags.cat" \
  "error[CAT0202]"
# Integrasi58 audit: a discard binding is not a
# keeping place. Discarding a second store's
# handed-back element from any intermediate
# container (bind/push/carrier-assign/return
# keeping contexts, Map/Array/triple/branch-wrap
# forms) or discarding a plain aggregate/maker
# holding the guarded sibling drops it before
# the carrier's last call: exactly one CAT0202
# each. The first-store discard and the discard
# after the carrier's last call stay exact in
# the legal fixture.
run_check_pass "i58 discard legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i58_discard_legal_native.cat"
run_check_fail "i58 nd discard outer" \
  "$FIXTURE_DIR/revise_bad_i58_nd_discard_outer.cat" \
  "error[CAT0202]"
run_check_fail "i58 nd discard map outer" \
  "$FIXTURE_DIR/revise_bad_i58_nd_discard_map_outer.cat" \
  "error[CAT0202]"
run_check_fail "i58 nd discard array outer" \
  "$FIXTURE_DIR/revise_bad_i58_nd_discard_array_outer.cat" \
  "error[CAT0202]"
run_check_fail "i58 nd discard triple mid" \
  "$FIXTURE_DIR/revise_bad_i58_nd_discard_triple_mid.cat" \
  "error[CAT0202]"
run_check_fail "i58 nd discard push kept" \
  "$FIXTURE_DIR/revise_bad_i58_nd_discard_push_kept.cat" \
  "error[CAT0202]"
run_check_fail "i58 nd discard branch wrap" \
  "$FIXTURE_DIR/revise_bad_i58_nd_discard_branch_wrap.cat" \
  "error[CAT0202]"
run_check_fail "i58 carrier nested discard outer" \
  "$FIXTURE_DIR/revise_bad_i58_carrier_nested_discard_outer.cat" \
  "error[CAT0202]"
run_check_fail "i58 return nested discard outer" \
  "$FIXTURE_DIR/revise_bad_i58_return_nested_discard_outer.cat" \
  "error[CAT0202]"
run_check_fail "i58 plain discard bag" \
  "$FIXTURE_DIR/revise_bad_i58_plain_discard_bag.cat" \
  "error[CAT0202]"
run_check_fail "i58 plain discard maker" \
  "$FIXTURE_DIR/revise_bad_i58_plain_discard_maker.cat" \
  "error[CAT0202]"
run_check_fail "i58 generic drain outer" \
  "$FIXTURE_DIR/revise_bad_i58_generic_drain_outer.cat" \
  "error[CAT0202]"
run_check_fail "i58 generic assign outer" \
  "$FIXTURE_DIR/revise_bad_i58_generic_assign_outer.cat" \
  "error[CAT0202]"
run_check_fail "i58 generic overwrite outer" \
  "$FIXTURE_DIR/revise_bad_i58_generic_overwrite_outer.cat" \
  "error[CAT0202]"
run_check_fail "i58 share generic overwrite outer" \
  "$FIXTURE_DIR/revise_bad_i58_share_generic_overwrite_workspace" \
  "error[CAT0202]"
# Integrasi59 audit: a helper view derived from
# a frozen place (Map `get_mut` slot, Vec `span`
# view, Arena `get_mut` cell, and copies or
# forwards of those views) assigns over the
# guarded element exactly as the direct form
# does: exactly one CAT0202 each, plain and
# generic alike. Reading, rebinding, scalar
# assigns, and assigning after the carrier's
# last call stay exact in the legal fixture.
run_check_pass "i59 derived view legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i59_derived_view_legal_native.cat"
run_check_fail "i59 getmut map generic outer" \
  "$FIXTURE_DIR/revise_bad_i59_getmut_map_generic_outer.cat" \
  "error[CAT0202]"
run_check_fail "i59 getmut map plain outer" \
  "$FIXTURE_DIR/revise_bad_i59_getmut_map_plain_outer.cat" \
  "error[CAT0202]"
run_check_fail "i59 span assign generic outer" \
  "$FIXTURE_DIR/revise_bad_i59_span_assign_generic_outer.cat" \
  "error[CAT0202]"
run_check_fail "i59 span assign plain outer" \
  "$FIXTURE_DIR/revise_bad_i59_span_assign_plain_outer.cat" \
  "error[CAT0202]"
run_check_fail "i59 getmut alias assign" \
  "$FIXTURE_DIR/revise_bad_i59_getmut_alias_assign.cat" \
  "error[CAT0202]"
run_check_fail "i59 getmut forward drop" \
  "$FIXTURE_DIR/revise_bad_i59_getmut_forward_drop.cat" \
  "error[CAT0202]"
run_check_fail "i59 span alias bind" \
  "$FIXTURE_DIR/revise_bad_i59_span_alias_bind.cat" \
  "error[CAT0202]"
run_check_fail "i59 getmut slot field pop" \
  "$FIXTURE_DIR/revise_bad_i59_getmut_slot_field_pop.cat" \
  "error[CAT0202]"
run_check_fail "i59 span field holder" \
  "$FIXTURE_DIR/revise_bad_i59_span_field_holder.cat" \
  "error[CAT0202]"
run_check_fail "i59 getmut pick expr" \
  "$FIXTURE_DIR/revise_bad_i59_getmut_pick_expr.cat" \
  "error[CAT0202]"
run_check_fail "i59 getmut arena intermediate" \
  "$FIXTURE_DIR/revise_bad_i59_getmut_arena_intermediate.cat" \
  "error[CAT0202]"
run_check_fail "i59 span branch assign" \
  "$FIXTURE_DIR/revise_bad_i59_span_branch_assign.cat" \
  "error[CAT0202]"
# Integrasi59 residual: a Maybe bound-result
# store in a return value and a proven helper
# store returning a value are exact in the legal
# fixture; returning the store beside the carrier
# or after stashing it, removing before the
# carrier's last call (the bound extraction kept
# intact is exact since integrasi60; discarding
# that extraction stays rejected), discarding a
# try_push
# result (which may hand the element itself back)
# while the carrier lives, and a returning helper
# that pops/assigns over/returns before storing
# stay exactly one CAT0202 each.
run_check_pass "i59 maybe return helper ret legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i59_maybe_return_helper_ret_native.cat"
run_check_fail "i59 maybe return insert pair carrier" \
  "$FIXTURE_DIR/revise_bad_i59_maybe_return_insert_pair_carrier.cat" \
  "error[CAT0202]"
run_check_fail "i59 maybe return insert carrier stashed" \
  "$FIXTURE_DIR/revise_bad_i59_maybe_return_insert_carrier_stashed.cat" \
  "error[CAT0202]"
run_check_fail_once_cat0202 "i59 maybe bound insert remove discard" \
  "$FIXTURE_DIR/revise_bad_i59_maybe_bound_insert_remove.cat"
run_check_fail "i59 maybe discard try push bag" \
  "$FIXTURE_DIR/revise_bad_i59_maybe_discard_try_push_bag.cat" \
  "error[CAT0202]"
run_check_fail "i59 maybe discard try push maker" \
  "$FIXTURE_DIR/revise_bad_i59_maybe_discard_try_push_maker.cat" \
  "error[CAT0202]"
run_check_fail "i59 maybe discard try push branch" \
  "$FIXTURE_DIR/revise_bad_i59_maybe_discard_try_push_branch.cat" \
  "error[CAT0202]"
run_check_fail "i59 helper ret pop olds" \
  "$FIXTURE_DIR/revise_bad_i59_helper_ret_pop_olds.cat" \
  "error[CAT0202]"
run_check_fail "i59 helper ret early return" \
  "$FIXTURE_DIR/revise_bad_i59_helper_ret_early_return.cat" \
  "error[CAT0202]"
run_check_fail "i59 helper ret pop discard" \
  "$FIXTURE_DIR/revise_bad_i59_helper_ret_pop_discard.cat" \
  "error[CAT0202]"
run_check_fail "i59 helper ret assign over" \
  "$FIXTURE_DIR/revise_bad_i59_helper_ret_assign_over.cat" \
  "error[CAT0202]"
# Integrasi60 residual: a direct maker stored by a
# proven helper while the carrier lives, a bound
# extraction kept intact (direct, through a helper,
# into a holder place), a helper branch/pick store
# beside compute/f-string/println side expressions,
# a helper returning its own bound-result store
# (kept, returned, or held in a parameter place),
# and a consuming insert/replace are exact in the
# legal fixture. Dropping or conditionally storing
# the maker, discarding/consuming the extraction or
# the handed-back element, storing on one branch
# only, returning before the store, mutating the
# container through a compute call, discarding a
# second insert's old element, and consuming a
# try_push result through a helper argument stay
# exactly one CAT0202 each.
run_check_pass "i60 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i60_residual_native.cat"
run_check_fail_once_cat0202 "i60 direct maker drop helper" \
  "$FIXTURE_DIR/revise_bad_i60_direct_maker_drop_helper.cat"
run_check_fail_once_cat0202 "i60 direct maker conditional helper" \
  "$FIXTURE_DIR/revise_bad_i60_direct_maker_conditional_helper.cat"
run_check_fail_once_cat0202 "i60 bound extraction consume" \
  "$FIXTURE_DIR/revise_bad_i60_bound_extraction_consume.cat"
run_check_fail_once_cat0202 "i60 extraction helper discard" \
  "$FIXTURE_DIR/revise_bad_i60_extraction_helper_discard.cat"
run_check_fail_once_cat0202 "i60 helper branch one side" \
  "$FIXTURE_DIR/revise_bad_i60_helper_branch_one_side.cat"
run_check_fail_once_cat0202 "i60 helper early return" \
  "$FIXTURE_DIR/revise_bad_i60_helper_early_return.cat"
run_check_fail_once_cat0202 "i60 helper compute mut" \
  "$FIXTURE_DIR/revise_bad_i60_helper_compute_mut.cat"
run_check_fail_once_cat0202 "i60 helper try discard" \
  "$FIXTURE_DIR/revise_bad_i60_helper_try_discard.cat"
run_check_fail_once_cat0202 "i60 helper try consume maker" \
  "$FIXTURE_DIR/revise_bad_i60_helper_try_consume_maker.cat"
run_check_fail_once_cat0202 "i60 helper insert second discard" \
  "$FIXTURE_DIR/revise_bad_i60_helper_insert_second_discard.cat"
run_check_fail_once_cat0202 "i60 consume try push maker helper arg" \
  "$FIXTURE_DIR/revise_bad_i60_consume_try_push_maker_helper_arg.cat"
# Integrasi61 residual: dropping or reassigning a
# container after a bound extraction that provably
# emptied it (direct, helper, Map/Queue, branch
# tail, into a holder), a helper store inside an
# exactly-once loop/scan (including returning a
# try_push result), a local closure-variable or
# user-method compute call beside the store, a
# move-capture maker literal stored directly or by
# a proven helper (try_push/insert result kept),
# and assigning over a bound insert/replace result
# whose old element is proven harmless are exact
# in the legal fixture. A container still holding
# the guarded element, consuming the keeping place,
# a conditional loop or parameter scan, a method
# or closure parameter reaching the container, a
# conditional or discarded maker literal, dropping
# the maker container before a derived carrier,
# assigning over a try_push or guarded old result,
# an inner-scope extraction pick, and a discarded
# try_push in a scan stay exactly one CAT0202
# each; a temporary pick scrutinee reports exactly
# one CAT0201 tutor diagnostic.
run_check_pass "i61 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i61_residual_native.cat"
run_check_fail_once_cat0202 "i61 container still guarded" \
  "$FIXTURE_DIR/revise_bad_i61_container_still_guarded.cat"
run_check_fail_once_cat0202 "i61 consume keeping after drop" \
  "$FIXTURE_DIR/revise_bad_i61_consume_keeping_after_drop.cat"
run_check_fail_once_cat0202 "i61 helper loop conditional" \
  "$FIXTURE_DIR/revise_bad_i61_helper_loop_conditional.cat"
# Integrasi63 residual: the parameter scan above
# is exact when the call site proves the scanned
# place nonempty (here the owned literal), so
# this fixture passes now; the empty and
# unproven forms stay exactly one CAT0202 in
# the i63 block below.
run_check_pass "i61 helper scan param nonempty" \
  "$FIXTURE_DIR/revise_bad_i61_helper_scan_param.cat"
run_check_fail_once_cat0202 "i61 helper method holder alias" \
  "$FIXTURE_DIR/revise_bad_i61_helper_method_holder_alias.cat"
run_check_fail_once_cat0202 "i61 helper closure param" \
  "$FIXTURE_DIR/revise_bad_i61_helper_closure_param.cat"
run_check_fail_once_cat0202 "i61 maker literal conditional" \
  "$FIXTURE_DIR/revise_bad_i61_maker_literal_conditional.cat"
run_check_fail_once_cat0202 "i61 maker literal try discard" \
  "$FIXTURE_DIR/revise_bad_i61_maker_literal_try_discard.cat"
run_check_fail_once_cat0202 "i61 maker literal drop container" \
  "$FIXTURE_DIR/revise_bad_i61_maker_literal_drop_container.cat"
run_check_fail_once_cat0202 "i61 assign over try result" \
  "$FIXTURE_DIR/revise_bad_i61_assign_over_try_result.cat"
run_check_fail_once_cat0202 "i61 assign over old guarded" \
  "$FIXTURE_DIR/revise_bad_i61_assign_over_old_guarded.cat"
run_check_fail_once_cat0202 "i61 inner scope extraction pick" \
  "$FIXTURE_DIR/revise_bad_i61_inner_scope_extraction_pick.cat"
run_check_fail_once_cat0202 "i61 discard try scan" \
  "$FIXTURE_DIR/revise_bad_i61_discard_try_scan.cat"
run_check_fail_once_cat0201 "i61 pick scrutinee pop" \
  "$FIXTURE_DIR/revise_bad_i61_pick_scrutinee_pop.cat"
run_check_fail_once_cat0201 "i61 pick wildcard try scan" \
  "$FIXTURE_DIR/revise_bad_i61_pick_wildcard_try_scan.cat"
# Integrasi62 residual: a field container's exact
# count (emptying extraction then reassign/scope
# drop, disjoint field assign, harmless bound
# insert/replace in a field), a helper store in a
# loop/scan with a skip before the store, a scan
# over an Array parameter or a counted local/field
# place, a closure capturing a parameter beside
# the store, and a shadowing disjoint view in a
# helper are exact in the legal fixture. A field
# container still holding the guarded element,
# consuming the keeping place, dropping a root
# whose other field still guards, a second field
# insert's guarded old element, a scan skip on the
# last element, a scan over a Vec parameter, a
# closure calling a captured fn parameter, a bound
# try_span view assigned through in a helper, and
# a shadowing derived view stay exactly one
# CAT0202 each.
run_check_pass "i62 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i62_residual_native.cat"
run_check_fail_once_cat0202 "i62 field still guarded" \
  "$FIXTURE_DIR/revise_bad_i62_field_still_guarded.cat"
run_check_fail_once_cat0202 "i62 field consume keeping" \
  "$FIXTURE_DIR/revise_bad_i62_field_consume_keeping.cat"
run_check_fail_once_cat0202 "i62 field other guarded drop" \
  "$FIXTURE_DIR/revise_bad_i62_field_other_guarded_drop.cat"
run_check_fail_once_cat0202 "i62 field insert second" \
  "$FIXTURE_DIR/revise_bad_i62_field_insert_second.cat"
run_check_fail_once_cat0202 "i62 scan skip last" \
  "$FIXTURE_DIR/revise_bad_i62_scan_skip_last.cat"
run_check_fail_once_cat0202 "i62 scan param vec" \
  "$FIXTURE_DIR/revise_bad_i62_scan_param_vec.cat"
run_check_fail_once_cat0202 "i62 closure capture fn param" \
  "$FIXTURE_DIR/revise_bad_i62_closure_capture_fn_param.cat"
run_check_fail_once_cat0202 "i62 try span bound" \
  "$FIXTURE_DIR/revise_bad_i62_try_span_bound.cat"
run_check_fail_once_cat0202 "i62 shadow derived" \
  "$FIXTURE_DIR/revise_bad_i62_shadow_derived.cat"
# Integrasi60 audit: a helper view that arrives
# wrapped or computed (an `if` / `pick`
# expression span, a bound `get_mut` /
# `try_get_mut` wrapper kept for a later `pick`
# or forwarded to a dropping helper, a
# closure-returned span) assigns over the
# guarded element exactly as the direct derived
# view does: exactly one CAT0202 each, plain and
# generic alike. Reading, wrapper rebinding, and
# assigning after the carrier's last call stay
# exact in the legal fixture.
run_check_pass "i60 wrapped view legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i60_wrapped_view_legal_native.cat"
run_check_fail "i60 if span assign" \
  "$FIXTURE_DIR/revise_bad_i60_if_span_assign.cat" \
  "error[CAT0202]"
run_check_fail "i60 if span generic" \
  "$FIXTURE_DIR/revise_bad_i60_if_span_generic.cat" \
  "error[CAT0202]"
run_check_fail "i60 pick expr span" \
  "$FIXTURE_DIR/revise_bad_i60_pick_expr_span.cat" \
  "error[CAT0202]"
run_check_fail "i60 bound getmut pick" \
  "$FIXTURE_DIR/revise_bad_i60_bound_getmut_pick.cat" \
  "error[CAT0202]"
run_check_fail "i60 bound getmut generic" \
  "$FIXTURE_DIR/revise_bad_i60_bound_getmut_generic.cat" \
  "error[CAT0202]"
run_check_fail "i60 bound getmut alias" \
  "$FIXTURE_DIR/revise_bad_i60_bound_getmut_alias.cat" \
  "error[CAT0202]"
run_check_fail "i60 bound trygetmut arena" \
  "$FIXTURE_DIR/revise_bad_i60_bound_trygetmut_arena.cat" \
  "error[CAT0202]"
run_check_fail "i60 bound trygetmut pool" \
  "$FIXTURE_DIR/revise_bad_i60_bound_trygetmut_pool.cat" \
  "error[CAT0202]"
run_check_fail "i60 if getmut pick" \
  "$FIXTURE_DIR/revise_bad_i60_if_getmut_pick.cat" \
  "error[CAT0202]"
run_check_fail "i60 closure ret span" \
  "$FIXTURE_DIR/revise_bad_i60_closure_ret_span.cat" \
  "error[CAT0202]"
run_check_fail "i60 wrapper forward" \
  "$FIXTURE_DIR/revise_bad_i60_wrapper_forward.cat" \
  "error[CAT0202]"
run_check_fail "i60 bound wrapper forward" \
  "$FIXTURE_DIR/revise_bad_i60_bound_wrapper_forward.cat" \
  "error[CAT0202]"
# Integrasi61 audit: a helper view returned by a
# closure block body (a `return` tail, a local
# binding handed back, a branch return, plain,
# generic, parameterized, immediate, and
# branch-defined forms), handed back by an alias
# copy of a view closure, or picked from a
# `try_span` wrapper and rebound assigns over
# the guarded element exactly as the direct
# derived view does: exactly one CAT0202 each.
# Reading with the carrier live and assigning
# after its last call stay exact in the legal
# fixture.
run_check_pass "i61 block view legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i61_block_view_legal_native.cat"
run_check_fail_once_cat0202 "i61 closure block return span" \
  "$FIXTURE_DIR/revise_bad_i61_closure_block_return_span.cat"
run_check_fail_once_cat0202 "i61 closure block bind return span" \
  "$FIXTURE_DIR/revise_bad_i61_closure_block_bind_return_span.cat"
run_check_fail_once_cat0202 "i61 closure branch return span" \
  "$FIXTURE_DIR/revise_bad_i61_closure_branch_return_span.cat"
run_check_fail_once_cat0202 "i61 closure block return generic" \
  "$FIXTURE_DIR/revise_bad_i61_closure_block_return_generic.cat"
run_check_fail_once_cat0202 "i61 closure alias span" \
  "$FIXTURE_DIR/revise_bad_i61_closure_alias_span.cat"
run_check_fail_once_cat0202 "i61 closure param block return" \
  "$FIXTURE_DIR/revise_bad_i61_closure_param_block_return.cat"
run_check_fail_once_cat0202 "i61 closure immediate block return" \
  "$FIXTURE_DIR/revise_bad_i61_closure_immediate_block_return.cat"
run_check_fail_once_cat0202 "i61 branch closure block return" \
  "$FIXTURE_DIR/revise_bad_i61_branch_closure_block_return.cat"
run_check_fail_once_cat0202 "i61 try span pick rebind" \
  "$FIXTURE_DIR/revise_bad_i61_try_span_pick_rebind.cat"
run_check_fail_once_cat0202 "i61 try span generic pick" \
  "$FIXTURE_DIR/revise_bad_i61_try_span_generic_pick.cat"
run_check_fail_once_cat0202 "i61 closure ret try span" \
  "$FIXTURE_DIR/revise_bad_i61_closure_ret_try_span.cat"
# Integrasi62 audit: a helper that also stores
# another element beside the guarded value: a
# bound insert/replace of the other element
# hands back an old element that may be the
# guarded one (already stored, or the value
# just stored and replaced back out), and a
# growth store of it breaks the exact count.
# Assigning over that old element, or dropping
# the container after a pop the count claimed
# emptied it, is exactly one CAT0202 each;
# keeping it intact with the carrier live and
# assigning after its last call stay exact in
# the legal fixture.
run_check_pass "i62 other store legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i62_other_store_legal_native.cat"
run_check_fail_once_cat0202 "i62 replace other after" \
  "$FIXTURE_DIR/revise_bad_i62_replace_other_after.cat"
run_check_fail_once_cat0202 "i62 insert other same key" \
  "$FIXTURE_DIR/revise_bad_i62_insert_other_same_key.cat"
run_check_fail_once_cat0202 "i62 replace other before holder" \
  "$FIXTURE_DIR/revise_bad_i62_replace_other_before_holder.cat"
run_check_fail_once_cat0202 "i62 insert other before holder" \
  "$FIXTURE_DIR/revise_bad_i62_insert_other_before_holder.cat"
run_check_fail_once_cat0202 "i62 push other after count" \
  "$FIXTURE_DIR/revise_bad_i62_push_other_after_count.cat"
run_check_fail_once_cat0202 "i62 forward replace other" \
  "$FIXTURE_DIR/revise_bad_i62_forward_replace_other.cat"
run_check_fail_once_cat0202 "i62 loop replace other" \
  "$FIXTURE_DIR/revise_bad_i62_loop_replace_other.cat"
run_check_fail_once_cat0202 "i62 scan replace other" \
  "$FIXTURE_DIR/revise_bad_i62_scan_replace_other.cat"
run_check_fail_once_cat0202 "i62 method replace other" \
  "$FIXTURE_DIR/revise_bad_i62_method_replace_other.cat"
run_check_fail_once_cat0202 "i62 extraction push other count" \
  "$FIXTURE_DIR/revise_bad_i62_extraction_push_other_count.cat"
# Integrasi63 residual: a helper store in a scan
# over a `ref Vec` parameter place is exact when
# the call site proves the place nonempty, and a
# bound `try_span` wrapper from an if-tail, a
# local closure, or a forwarded wrapper assigned
# through in a helper reports exactly one
# CAT0202. An empty or unproven scan place, a
# skip that may skip every element, a place
# emptied or drained before the scan or by
# another argument, a forwarded empty place, and
# an other-element push breaking the count stay
# exactly one CAT0202 each.
run_check_pass "i63 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i63_residual_native.cat"
run_check_pass "i63 try span closure legal" \
  "$FIXTURE_DIR/revise_i63_try_span_closure_legal.cat"
run_check_fail_once_cat0202 "i63 scan param empty" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_empty.cat"
run_check_fail_once_cat0202 "i63 scan param unknown" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_unknown.cat"
run_check_fail_once_cat0202 "i63 scan param skip" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_skip.cat"
run_check_fail_once_cat0202 "i63 scan param assign empty" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_assign_empty.cat"
run_check_fail_once_cat0202 "i63 scan param drain before" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_drain_before.cat"
run_check_fail_once_cat0202 "i63 scan param pop before" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_pop_before.cat"
run_check_fail_once_cat0202 "i63 scan param drain arg" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_drain_arg.cat"
run_check_fail_once_cat0202 "i63 scan param forward empty" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_forward_empty.cat"
run_check_fail_once_cat0202 "i63 scan param cleared" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_cleared.cat"
run_check_fail_once_cat0202 "i63 scan param other push" \
  "$FIXTURE_DIR/revise_bad_i63_scan_param_other_push.cat"
run_check_fail_once_cat0202 "i63 try span forward drop" \
  "$FIXTURE_DIR/revise_bad_i63_try_span_forward_drop.cat"
run_check_fail_once_cat0202 "i63 try span forward bound" \
  "$FIXTURE_DIR/revise_bad_i63_try_span_forward_bound.cat"
run_check_fail_once_cat0202 "i63 try span iftail" \
  "$FIXTURE_DIR/revise_bad_i63_try_span_iftail.cat"
run_check_fail_once_cat0202 "i63 try span closure block" \
  "$FIXTURE_DIR/revise_bad_i63_try_span_closure_block.cat"
run_check_fail_once_cat0202 "i63 try span closure expr" \
  "$FIXTURE_DIR/revise_bad_i63_try_span_closure_expr.cat"
# Integrasi64 residual: a side scan beside an
# unconditional helper store, a push before the
# scan, disagreeing branch counts, a scan over
# `xs.span()` or a local alias of a parameter
# place at a nonempty call site, and nested
# shape field assignment are exact; the empty,
# cleared, popped, capture-beside-store, and
# store-only-in-scan neighbours stay exactly
# one CAT0202, and a skip after the store
# reports the body CAT0201 alone.
run_check_pass "i64 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i64_residual_native.cat"
run_check_fail_once_cat0202 "i64 scan span empty" \
  "$FIXTURE_DIR/revise_bad_i64_scan_span_empty.cat"
run_check_fail_once_cat0202 "i64 alias move empty" \
  "$FIXTURE_DIR/revise_bad_i64_alias_move_empty.cat"
run_check_fail_once_cat0202 "i64 alias chain empty" \
  "$FIXTURE_DIR/revise_bad_i64_alias_chain_empty.cat"
run_check_fail_once_cat0202 "i64 alias span empty" \
  "$FIXTURE_DIR/revise_bad_i64_alias_span_empty.cat"
run_check_fail_once_cat0202 "i64 alias cleared" \
  "$FIXTURE_DIR/revise_bad_i64_alias_cleared.cat"
run_check_fail_once_cat0202 "i64 push pop before" \
  "$FIXTURE_DIR/revise_bad_i64_push_pop_before.cat"
run_check_fail_once_cat0202 "i64 capture beside store" \
  "$FIXTURE_DIR/revise_bad_i64_capture_beside_store.cat"
run_check_fail_once_cat0202 "i64 side scan store only" \
  "$FIXTURE_DIR/revise_bad_i64_side_scan_store_only.cat"
run_check_fail_once_cat0201 "i64 skip after store" \
  "$FIXTURE_DIR/revise_bad_i64_skip_after_store.cat"
# Integrasi65 residual: a side scan over the
# proven target itself, a scan over a call
# result whose return count is proven, a
# forwarded parameter place, helper- and
# closure-returned views, a shared borrow of
# the target in a side call, and nested tuple
# projection assignment are exact; the
# maybe-empty, empty-view, popped-return, and
# store-in-scan-target neighbours stay exactly
# one CAT0202, the helper-after-caller capture
# and skip report the body diagnostic alone,
# and a nested tuple store on a `val` root
# stays CAT0112.
run_check_pass "i65 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i65_residual_native.cat"
run_check_fail_once_cat0202 "i65 call maybe empty" \
  "$FIXTURE_DIR/revise_bad_i65_call_maybe_empty.cat"
run_check_fail_once_cat0202 "i65 helper span empty" \
  "$FIXTURE_DIR/revise_bad_i65_helper_span_empty.cat"
run_check_fail_once_cat0202 "i65 closure view empty" \
  "$FIXTURE_DIR/revise_bad_i65_closure_view_empty.cat"
run_check_fail_once_cat0202 "i65 capture helper after" \
  "$FIXTURE_DIR/revise_bad_i65_capture_helper_after.cat"
run_check_fail_once_cat0201 "i65 skip helper after" \
  "$FIXTURE_DIR/revise_bad_i65_skip_helper_after.cat"
run_check_fail_once_cat0202 "i65 store in scan target" \
  "$FIXTURE_DIR/revise_bad_i65_store_in_scan_target.cat"
run_check_fail_once_cat0202 "i65 ret popped" \
  "$FIXTURE_DIR/revise_bad_i65_ret_popped.cat"
run_check_fail "i65 nested tuple val" \
  "$FIXTURE_DIR/revise_bad_i65_nested_tuple_val.cat" \
  "error[CAT0112]"
run_check_fail "set brace literal tutor names set paren form" \
  "$FIXTURE_DIR/revise_bad_set_brace_literal_tutor.cat" \
  "write \`set(1, 2)\` for a Set"
run_check_fail "alias sibling mutate" \
  "$FIXTURE_DIR/revise_bad_alias_sibling_mutate.cat" \
  "error[CAT0202]"
run_check_fail "alias span two views" \
  "$FIXTURE_DIR/revise_bad_alias_span_two_views.cat" \
  "error[CAT0202]"
run_check_fail "insert consume old" \
  "$FIXTURE_DIR/revise_bad_insert_consume_old.cat" \
  "error[CAT0202]"
run_check_fail_once_cat0201 "insert unbound sibling" \
  "$FIXTURE_DIR/revise_bad_insert_unbound_sibling.cat"
run_check_fail "replace param pop" \
  "$FIXTURE_DIR/revise_bad_replace_param_pop.cat" \
  "error[CAT0202]"
run_check_fail "get mut assign owner mutate" \
  "$FIXTURE_DIR/revise_bad_get_mut_assign_owner_mutate.cat" \
  "error[CAT0202]"

# Integrasi69 residual: indirect whole-value
# replacement inside `drop` through a helper,
# method, transitive or generic helper, alias,
# closure, unknown callee, or imported helper
# is exactly one CAT0109; a bound extraction
# whose container is reassigned while the
# carrier lives is exactly one CAT0202 per
# guarded element (the keeping place's drop
# is the same danger), and the legal sentinel
# / field-replace / emptied-extraction forms
# stay exact.
run_check_pass "i69 residual legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i69_residual_native.cat"
run_check_fail_once_cat0109 "i69 drop helper replace" \
  "$FIXTURE_DIR/revise_bad_i69_drop_helper_replace.cat"
run_check_fail_once_cat0109 "i69 drop method replace" \
  "$FIXTURE_DIR/revise_bad_i69_drop_method_replace.cat"
run_check_fail_once_cat0109 "i69 drop transitive replace" \
  "$FIXTURE_DIR/revise_bad_i69_drop_transitive_replace.cat"
run_check_fail_once_cat0109 "i69 drop alias assign" \
  "$FIXTURE_DIR/revise_bad_i69_drop_alias_assign.cat"
run_check_fail_once_cat0109 "i69 drop alias helper" \
  "$FIXTURE_DIR/revise_bad_i69_drop_alias_helper.cat"
run_check_fail_once_cat0109 "i69 drop generic replace" \
  "$FIXTURE_DIR/revise_bad_i69_drop_generic_replace.cat"
run_check_fail_once_cat0109 "i69 drop conditional replace" \
  "$FIXTURE_DIR/revise_bad_i69_drop_conditional_replace.cat"
run_check_fail_once_cat0109 "i69 drop recursive replace" \
  "$FIXTURE_DIR/revise_bad_i69_drop_recursive_replace.cat"
run_check_fail_once_cat0109 "i69 drop closure replace" \
  "$FIXTURE_DIR/revise_bad_i69_drop_closure_replace.cat"
run_check_fail_once_cat0109 "i69 drop unknown apply" \
  "$FIXTURE_DIR/revise_bad_i69_drop_unknown_apply.cat"
run_check_fail_once_cat0109 "i69 drop imported replace" \
  "$FIXTURE_DIR/revise_bad_i69_drop_imported_replace"
run_check_pass "i69 drop shadow alias legal" \
  "$FIXTURE_DIR/revise_i69_drop_shadow_alias_legal.cat"
run_check_fail_once_cat0109 "i69 drop if alias" \
  "$FIXTURE_DIR/revise_bad_i69_drop_if_alias.cat"
run_check_fail_once_cat0109 "i69 drop bound dispatch" \
  "$FIXTURE_DIR/revise_bad_i69_drop_bound_dispatch.cat"
run_check_fail_once_cat0202 "i69 extraction reassign pick" \
  "$FIXTURE_DIR/revise_bad_i69_extraction_reassign_pick.cat"
run_check_fail_once_cat0202 "i69 extraction reassign scope" \
  "$FIXTURE_DIR/revise_bad_i69_extraction_reassign_scope.cat"
run_check_fail_once_cat0202 "i69 extraction scope reassign" \
  "$FIXTURE_DIR/revise_bad_i69_extraction_scope_reassign.cat"
run_check_fail_once_cat0202 "i69 extraction reassign assign over" \
  "$FIXTURE_DIR/revise_bad_i69_extraction_reassign_assign_over.cat"
run_check_fail_once_cat0202 "i69 extraction field reassign" \
  "$FIXTURE_DIR/revise_bad_i69_extraction_field_reassign.cat"
run_check_fail_once_cat0202 "i69 extraction reassign consume" \
  "$FIXTURE_DIR/revise_bad_i69_extraction_reassign_consume.cat"
run_check_fail_once_cat0202 "i69 extraction reassign clear" \
  "$FIXTURE_DIR/revise_bad_i69_extraction_reassign_clear.cat"
run_check_fail_count_cat0202 "i69 extraction two makers" \
  "$FIXTURE_DIR/revise_bad_i69_extraction_two_makers.cat" 2

# std.io buffered streams (i70): the concrete reader/writer
# handles check, and copying one (use of moved value) or
# reaching its private descriptor field is rejected by name.
run_check_pass "std.io buffered native fixture checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_io_buffered_native.cat"
# std.path + std.fs scalar operations + std.process
# current_dir/exit (i72): the new module and surface check.
run_check_pass "std.path/fs/process native fixture checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_path_fs_process_native.cat"
# std.fs directory listing + metadata (i74): the surface
# checks, and DirEntry/Metadata fields stay private.
run_check_pass "std.fs read_dir/metadata native fixture checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_fs_readdir_metadata_native.cat"
# std parity fixture (fs/io/process, one contract on
# Linux and Windows) checks.
run_check_pass "std parity native fixture checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_parity_native.cat"
# Windows foreign + std.fs parity residual fixtures check.
run_check_pass "windows foreign fixture checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_windows_foreign/main.cat"
run_check_pass "std.fs windows parity fixture checks" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_fs_windows_parity_native.cat"
run_check_fail "std.fs DirEntry private field" \
  "$FIXTURE_DIR/revise_bad_std_fs_dir_entry_field.cat" \
  "Field 'entry_name' of DirEntry (from std.fs) is private"
run_check_fail "std.fs Metadata private field" \
  "$FIXTURE_DIR/revise_bad_std_fs_metadata_field.cat" \
  "Field 'meta_size' of Metadata (from std.fs) is private"
run_check_fail "std.io buffered reader copy" \
  "$FIXTURE_DIR/revise_bad_std_io_buffered_reader_copy.cat" \
  "Use of moved value"
run_check_fail "std.io buffered writer copy" \
  "$FIXTURE_DIR/revise_bad_std_io_buffered_writer_copy.cat" \
  "Use of moved value"
run_check_fail "std.io buffered reader private field" \
  "$FIXTURE_DIR/revise_bad_std_io_buffered_reader_field.cat" \
  "Field 'fd' of BufferedReader (from std.io) is private"
run_check_fail "std.io buffered writer private field" \
  "$FIXTURE_DIR/revise_bad_std_io_buffered_writer_field.cat" \
  "Field 'fd' of BufferedWriter (from std.io) is private"
# Integrasi70: cross-module may-replace summaries.
# An imported helper whose proven summary does not
# name the whole-value parameter (generic touch,
# per-parameter mark, import/local/module alias,
# transitive forwarding, imported generic method,
# concrete field sentinel) is legal in `drop` exact;
# an imported helper that replaces whole -- directly,
# transitively, through aliases, module-qualified,
# as a later parameter, through an imported method,
# or by forwarding to an unknown `fn`-valued callee
# -- is exactly one CAT0109. A shadowed or
# reassigned callable never borrows a safe summary.
run_check_pass "i70 drop imported legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i70_drop_imported_legal"
run_check_pass "i70 drop fn alias legal" \
  "$FIXTURE_DIR/revise_i70_drop_fn_alias_legal.cat"
run_check_pass "i70 drop stdlib legal" \
  "$FIXTURE_DIR/revise_i70_drop_stdlib_legal.cat"
run_check_fail_once_cat0109 "i70 drop transitive imported replace" \
  "$FIXTURE_DIR/revise_bad_i70_drop_transitive_imported_replace"
run_check_fail_once_cat0109 "i70 drop alias imported replace" \
  "$FIXTURE_DIR/revise_bad_i70_drop_alias_imported_replace"
run_check_fail_once_cat0109 "i70 drop module imported replace" \
  "$FIXTURE_DIR/revise_bad_i70_drop_module_imported_replace"
run_check_fail_once_cat0109 "i70 drop second param imported replace" \
  "$FIXTURE_DIR/revise_bad_i70_drop_second_param_imported_replace"
run_check_fail_once_cat0109 "i70 drop imported apply unknown" \
  "$FIXTURE_DIR/revise_bad_i70_drop_imported_apply_unknown"
run_check_fail_once_cat0109 "i70 drop imported method replace" \
  "$FIXTURE_DIR/revise_bad_i70_drop_imported_method_replace"
run_check_fail_once_cat0109 "i70 drop shadow fn replace" \
  "$FIXTURE_DIR/revise_bad_i70_drop_shadow_fn_replace.cat"
run_check_fail_once_cat0109 "i70 drop closure reassign replace" \
  "$FIXTURE_DIR/revise_bad_i70_drop_closure_reassign_replace.cat"
run_check_fail_once_cat0109 "i70 drop operator replace" \
  "$FIXTURE_DIR/revise_bad_i70_drop_operator_replace.cat"

echo "[frontend/pass] $FRONTEND_CASES counted cases"
