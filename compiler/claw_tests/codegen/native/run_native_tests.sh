#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CLAW_DIR="$(cd -- "$SCRIPT_DIR/../../../.." && pwd)"
FRONTEND_FIXTURE_DIR="$SCRIPT_DIR/../../semantic/fixtures"
NATIVE_FIXTURE_DIR="$SCRIPT_DIR/fixtures"

if [[ -z "${CLAW_EXE:-}" ]]; then
  if [[ -x "$CLAW_DIR/build/claw" ]]; then
    CLAW_EXE="$CLAW_DIR/build/claw"
  elif [[ -x "$CLAW_DIR/build-ucrt64-clang/claw.exe" ]]; then
    CLAW_EXE="$CLAW_DIR/build-ucrt64-clang/claw.exe"
  else
    CLAW_EXE="$CLAW_DIR/build-ucrt64-clang/claw-codex.exe"
  fi
fi

# Keep tools in the active MSYS2 installation. A different installation can
# resolve the same /tmp path to a different Windows directory.
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*) export PATH="/ucrt64/bin:/usr/bin:$PATH" ;;
esac

if [[ ! -x "$CLAW_EXE" ]]; then
  echo "missing compiler executable: $CLAW_EXE" >&2
  exit 1
fi

CLAW_EXE_DIR="$(cd -- "$(dirname -- "$CLAW_EXE")" && pwd)"
CLAW_EXE="$CLAW_EXE_DIR/$(basename -- "$CLAW_EXE")"

ARTIFACT_DIR="$SCRIPT_DIR/artifacts"
mkdir -p "$ARTIFACT_DIR"
# Stale inspection .ll files from earlier runs must not mask a
# build writing a sibling .ll (builds write none; see below).
rm -f "$ARTIFACT_DIR"/*.ll
CWD_TEST_DIR="$(/usr/bin/mktemp -d "${TMPDIR:-/tmp}/claw-native-cwd.XXXXXX")"
trap 'rm -rf -- "$CWD_TEST_DIR"' EXIT

# Non-sanitizer relinks link program IR from `claw llvm` against
# runtime-ir.ll (the IR runtime text), never the retired C runtime.
# Sanitizer relinks must not do that: a bare -fsanitize over the
# separate program/runtime IR instruments no memory access (no
# function carries sanitize_address; measured 25 Dec 2026). They go
# through sanitizer_relink below: the claw-runtime-ir helper merges
# program+runtime into one marked whole-program module
# (--whole-program-sanitizer) and clang relinks that one module at
# -O0 with the site's own -fsanitize set. CLAW_RUNTIME_IR overrides
# the runtime text with a pre-generated .ll file or a helper path;
# the sanitizer helper itself is the non-.ll override or the helper
# beside claw. A missing helper is a hard failure: relink coverage
# must not silently drop or silently go uninstrumented.
if [[ -n "${CLAW_RUNTIME_IR:-}" && "$CLAW_RUNTIME_IR" == *.ll ]]; then
  RUNTIME_IR="$CLAW_RUNTIME_IR"
  [[ -f "$RUNTIME_IR" ]] || { echo "CLAW_RUNTIME_IR is not a file: $RUNTIME_IR" >&2; exit 1; }
else
  runtime_ir_helper="${CLAW_RUNTIME_IR:-$CLAW_EXE_DIR/claw-runtime-ir}"
  [[ -x "$runtime_ir_helper" ]] || runtime_ir_helper="$CLAW_EXE_DIR/claw-runtime-ir.exe"
  if [[ ! -x "$runtime_ir_helper" ]]; then
    echo "claw-runtime-ir helper missing beside claw: $CLAW_EXE_DIR (set CLAW_RUNTIME_IR)" >&2
    exit 1
  fi
  RUNTIME_IR="$CWD_TEST_DIR/runtime-ir.ll"
  "$runtime_ir_helper" "$RUNTIME_IR" || { echo "claw-runtime-ir failed to write $RUNTIME_IR" >&2; exit 1; }
  [[ -s "$RUNTIME_IR" ]] || { echo "claw-runtime-ir wrote an empty $RUNTIME_IR" >&2; exit 1; }
fi

if [[ -n "${CLAW_RUNTIME_IR:-}" && "$CLAW_RUNTIME_IR" != *.ll ]]; then
  RUNTIME_IR_HELPER="$CLAW_RUNTIME_IR"
elif [[ -x "$CLAW_EXE_DIR/claw-runtime-ir" ]]; then
  RUNTIME_IR_HELPER="$CLAW_EXE_DIR/claw-runtime-ir"
elif [[ -x "$CLAW_EXE_DIR/claw-runtime-ir.exe" ]]; then
  RUNTIME_IR_HELPER="$CLAW_EXE_DIR/claw-runtime-ir.exe"
else
  RUNTIME_IR_HELPER=""
fi
# sanitizer_relink <program.ll> <output> [clang flags...]
# Combined whole-program module at -O0; see header comment. The
# site's -fsanitize set is preserved verbatim by the caller.
sanitizer_relink() {
  local program_ll="$1" output="$2"; shift 2
  if [[ -z "$RUNTIME_IR_HELPER" || ! -x "$RUNTIME_IR_HELPER" ]]; then
    echo "claw-runtime-ir helper required for combined sanitizer relink (CLAW_RUNTIME_IR=.ll alone cannot merge/mark the module): set CLAW_RUNTIME_IR to the helper path" >&2
    return 1
  fi
  local combined="$CWD_TEST_DIR/combined-$(basename -- "$output").ll"
  if ! "$RUNTIME_IR_HELPER" --whole-program-sanitizer "$program_ll" "$combined"; then
    echo "claw-runtime-ir --whole-program-sanitizer failed for $program_ll" >&2
    return 1
  fi
  "$SANITIZER_CLANG" -Wno-override-module "$@" -fno-omit-frame-pointer -O0 -g "$combined" -o "$output"
}

# Relink clang must parse LLVM 23 IR, so candidates are probed with
# current-dialect IR (nuw GEP), not a C hello-world: an older clang
# links the C probe but cannot parse the program/runtime IR. The
# first `clang` on PATH may also lack a working sanitizer runtime
# (compiler-only install without compiler-rt) while a versioned clang
# beside it works. CLAW_SANITIZER_CLANG pins one candidate; a pinned
# candidate that fails the probe fails the relinks below honestly.
probe_ir_clang() {
  local candidate="$1"; shift
  printf 'define i32 @main() {\n  %%p = alloca i32\n  %%q = getelementptr inbounds nuw i32, ptr %%p, i32 0\n  store i32 0, ptr %%q\n  ret i32 0\n}\n' | \
    "$candidate" "$@" -x ir - -o "$CWD_TEST_DIR/clang_ir_probe" >/dev/null 2>&1 && \
    "$CWD_TEST_DIR/clang_ir_probe" >/dev/null 2>&1
}
SANITIZER_CLANG="${CLAW_SANITIZER_CLANG:-}"
RELINK_CLANG="${CLAW_SANITIZER_CLANG:-}"
if [[ -z "$SANITIZER_CLANG" ]]; then
  for candidate in clang-23 clang-22 clang-21 clang-20 clang-19 clang-18 clang-17 clang-16 clang-15 clang-14 clang; do
    command -v "$candidate" >/dev/null 2>&1 || continue
    if [[ -z "$RELINK_CLANG" ]] && probe_ir_clang "$candidate"; then
      RELINK_CLANG="$candidate"
    fi
    if probe_ir_clang "$candidate" -fsanitize=address,undefined,leak; then
      SANITIZER_CLANG="$candidate"
      RELINK_CLANG="$candidate"
      break
    fi
  done
fi
# Fall back to plain `clang` so the existing mandatory/skip
# diagnostics below stay in charge when no candidate qualifies.
SANITIZER_CLANG="${SANITIZER_CLANG:-clang}"
RELINK_CLANG="${RELINK_CLANG:-$SANITIZER_CLANG}"
if [[ ! -d "$CWD_TEST_DIR" ]]; then
  printf 'native test temporary directory does not exist: %q\n' "$CWD_TEST_DIR" >&2
  exit 1
fi

normalize_stdout() {
  "$1" | tr -d '\r'
}

# Builds write the executable and its .cat.o only: no sibling .ll
# may appear. IR inspection is explicit `claw llvm <input>`; the
# sites below that grep IR generate it that way into the artifacts
# directory (cleared of stale .ll files at startup).
expect_no_sibling_ll() {
  local exe_path="$1"
  local ll_path="${exe_path%.exe}.ll"

  if [[ -e "$ll_path" ]]; then
    echo "build wrote a sibling .ll artifact: $ll_path" >&2
    exit 1
  fi
  if [[ ! -f "${exe_path}.cat.o" ]]; then
    echo "expected .cat.o object next to built executable: ${exe_path}.cat.o" >&2
    exit 1
  fi
}

single_output="$ARTIFACT_DIR/revise_single_file.exe"
implicit_return_output="$ARTIFACT_DIR/revise_implicit_return.exe"
discarded_anchor_output="$ARTIFACT_DIR/revise_discarded_anchor_temporary.exe"
discarded_binary_anchor_output="$ARTIFACT_DIR/revise_discarded_binary_anchor_temporary.exe"
tuples_output="$ARTIFACT_DIR/revise_tuples.exe"
tuple_destructuring_output="$ARTIFACT_DIR/revise_tuple_destructuring.exe"
tuple_nested_destructuring_output="$ARTIFACT_DIR/revise_tuple_nested_destructuring.exe"
tuple_owned_output="$ARTIFACT_DIR/revise_tuple_owned_destructuring.exe"
tuple_pick_output="$ARTIFACT_DIR/revise_tuple_pick.exe"
pick_nested_output="$ARTIFACT_DIR/revise_pick_nested_patterns.exe"
range_output="$ARTIFACT_DIR/revise_int32_range.exe"
char_range_output="$ARTIFACT_DIR/revise_char_range.exe"
uint8_range_output="$ARTIFACT_DIR/revise_uint8_range.exe"
int8_range_output="$ARTIFACT_DIR/revise_int8_range.exe"
int16_range_output="$ARTIFACT_DIR/revise_int16_range.exe"
wide_range_output="$ARTIFACT_DIR/revise_wide_integer_ranges.exe"
int128_range_output="$ARTIFACT_DIR/revise_int128_uint128_ranges.exe"
wide_range_tuple_output="$ARTIFACT_DIR/revise_wide_range_tuple_layout.exe"
wide_unsigned_print_output="$ARTIFACT_DIR/revise_wide_unsigned_print.exe"
print_wide_integers_output="$ARTIFACT_DIR/revise_print_wide_integers.exe"
int8_print_output="$ARTIFACT_DIR/revise_int8_print.exe"
int16_print_output="$ARTIFACT_DIR/revise_int16_print.exe"
uint8_print_output="$ARTIFACT_DIR/revise_uint8_print.exe"
range_scan_output="$ARTIFACT_DIR/revise_int32_range_scan.exe"
range_scan_shadow_output="$ARTIFACT_DIR/revise_int32_range_scan_shadowing.exe"
local_shadowing_output="$ARTIFACT_DIR/revise_local_shadowing_binding_identity.exe"
builtin_receiver_shadowing_output="$ARTIFACT_DIR/revise_builtin_member_receiver_shadowing.exe"
str_bounds_shadowing_output="$ARTIFACT_DIR/revise_str_bounds_shadowing.exe"
try_result_shadowing_output="$ARTIFACT_DIR/revise_try_result_shadowing.exe"
pick_payload_shadowing_output="$ARTIFACT_DIR/revise_pick_payload_shadowing.exe"
pick_anchor_payload_shadowing_output="$ARTIFACT_DIR/revise_pick_anchor_payload_shadowing.exe"
range_reject_output="$ARTIFACT_DIR/revise_int32_range_reject.exe"
indexed_scan_reject_output="$ARTIFACT_DIR/revise_indexed_scan_reject.exe"
numeric_literals_output="$ARTIFACT_DIR/revise_numeric_literals.exe"
radix_literals_output="$ARTIFACT_DIR/revise_integer_radix_literals.exe"
builtin_type_case_output="$ARTIFACT_DIR/revise_builtin_type_case.exe"
builtin_case_native_output="$ARTIFACT_DIR/revise_builtin_case_native.exe"
choice_resolution_output="$ARTIFACT_DIR/revise_choice_resolution.exe"
workspace_output="$ARTIFACT_DIR/revise_workspace.exe"
same_name_cross_module_output="$ARTIFACT_DIR/revise_same_name_cross_module.exe"
cross_module_methods_output="$ARTIFACT_DIR/revise_cross_module_methods.exe"
cross_module_borrow_precision_output="$ARTIFACT_DIR/revise_cross_module_borrow_precision.exe"
borrow_carrier_returns_output="$ARTIFACT_DIR/revise_borrow_carrier_returns.exe"
borrow_carrier_merge_none_output="$ARTIFACT_DIR/revise_borrow_carrier_merge_none.exe"
borrow_carrier_merge_call_candidate_output="$ARTIFACT_DIR/revise_borrow_carrier_merge_call_candidate.exe"
borrow_carrier_merge_mayset_output="$ARTIFACT_DIR/revise_borrow_carrier_merge_mayset.exe"
borrow_return_merge_mayset_output="$ARTIFACT_DIR/revise_borrow_return_merge_mayset.exe"
borrow_return_merge_workspace_output="$ARTIFACT_DIR/revise_borrow_return_merge_workspace.exe"
borrow_return_contract_subset_output="$ARTIFACT_DIR/revise_borrow_return_contract_subset.exe"
borrow_return_contract_subset_workspace_output="$ARTIFACT_DIR/revise_borrow_return_contract_subset_workspace.exe"
borrow_carrier_merge_audit_legal_output="$ARTIFACT_DIR/revise_borrow_carrier_merge_audit_legal.exe"
borrow_carrier_rebind_payloadless_output="$ARTIFACT_DIR/revise_borrow_carrier_rebind_payloadless.exe"
borrow_carrier_rebind_call_candidates_output="$ARTIFACT_DIR/revise_borrow_carrier_rebind_call_candidates.exe"
borrow_carrier_rebind_default_stamp_output="$ARTIFACT_DIR/revise_borrow_carrier_rebind_default_stamp.exe"
borrow_carrier_stamp_provenance_output="$ARTIFACT_DIR/revise_borrow_carrier_stamp_provenance.exe"
cross_module_contracts_output="$ARTIFACT_DIR/revise_cross_module_contracts.exe"
cross_module_fields_output="$ARTIFACT_DIR/revise_cross_module_fields.exe"
maybe_output="$ARTIFACT_DIR/revise_maybe.exe"
exit_code_output="$ARTIFACT_DIR/revise_exit_code.exe"
scope_output="$ARTIFACT_DIR/revise_scope_refs.exe"
anchor_output="$ARTIFACT_DIR/revise_anchor.exe"
anchor_choice_output="$ARTIFACT_DIR/revise_anchor_choice.exe"
view_shape_output="$ARTIFACT_DIR/revise_view_shape_scope.exe"
scoped_type_output="$ARTIFACT_DIR/revise_scoped_type_propagation.exe"
scoped_workspace_output="$ARTIFACT_DIR/revise_scoped_workspace.exe"
nested_scoped_output="$ARTIFACT_DIR/revise_nested_scoped_generic.exe"
nested_scoped_workspace_output="$ARTIFACT_DIR/revise_nested_scoped_workspace.exe"
short_circuit_ownership_output="$ARTIFACT_DIR/revise_operator_short_circuit_ownership.exe"
float_unary_output="$ARTIFACT_DIR/revise_float64_unary_negation.exe"
int32_min_output="$ARTIFACT_DIR/revise_int32_min_literal.exe"

rm -f "$single_output" "${single_output%.exe}.ll" \
      "$implicit_return_output" "${implicit_return_output%.exe}.ll" \
      "$discarded_anchor_output" "${discarded_anchor_output%.exe}.ll" \
      "$discarded_binary_anchor_output" "${discarded_binary_anchor_output%.exe}.ll" \
      "$tuples_output" "${tuples_output%.exe}.ll" \
      "$tuple_destructuring_output" "${tuple_destructuring_output%.exe}.ll" \
      "$tuple_owned_output" "${tuple_owned_output%.exe}.ll" \
      "$tuple_pick_output" "${tuple_pick_output%.exe}.ll" \
      "$range_output" "${range_output%.exe}.ll" \
      "$char_range_output" "${char_range_output%.exe}.ll" \
      "$uint8_range_output" "${uint8_range_output%.exe}.ll" \
      "$int8_range_output" "${int8_range_output%.exe}.ll" \
      "$int128_range_output" "${int128_range_output%.exe}.ll" \
      "$wide_range_tuple_output" "${wide_range_tuple_output%.exe}.ll" \
      "$wide_unsigned_print_output" "${wide_unsigned_print_output%.exe}.ll" \
      "$print_wide_integers_output" "${print_wide_integers_output%.exe}.ll" \
      "$int8_print_output" "${int8_print_output%.exe}.ll" \
      "$uint8_print_output" "${uint8_print_output%.exe}.ll" \
      "$range_scan_output" "${range_scan_output%.exe}.ll" \
      "$range_scan_shadow_output" "${range_scan_shadow_output%.exe}.ll" \
      "$local_shadowing_output" "${local_shadowing_output%.exe}.ll" \
      "$builtin_receiver_shadowing_output" "${builtin_receiver_shadowing_output%.exe}.ll" \
      "$str_bounds_shadowing_output" "${str_bounds_shadowing_output%.exe}.ll" \
      "$try_result_shadowing_output" "${try_result_shadowing_output%.exe}.ll" \
      "$pick_payload_shadowing_output" "${pick_payload_shadowing_output%.exe}.ll" \
      "$pick_anchor_payload_shadowing_output" "${pick_anchor_payload_shadowing_output%.exe}.ll" \
      "$range_reject_output" "${range_reject_output%.exe}.ll" \
      "$indexed_scan_reject_output" "${indexed_scan_reject_output%.exe}.ll" \
      "$numeric_literals_output" "${numeric_literals_output%.exe}.ll" \
      "$radix_literals_output" "${radix_literals_output%.exe}.ll" \
      "$builtin_type_case_output" "${builtin_type_case_output%.exe}.ll" \
      "$choice_resolution_output" "${choice_resolution_output%.exe}.ll" \
      "$workspace_output" "${workspace_output%.exe}.ll" \
      "$maybe_output" "${maybe_output%.exe}.ll" \
      "$exit_code_output" "${exit_code_output%.exe}.ll" \
      "$scope_output" "${scope_output%.exe}.ll" \
      "$anchor_output" "${anchor_output%.exe}.ll" \
      "$anchor_choice_output" "${anchor_choice_output%.exe}.ll" \
      "$view_shape_output" "${view_shape_output%.exe}.ll" \
      "$scoped_type_output" "${scoped_type_output%.exe}.ll" \
      "$scoped_workspace_output" "${scoped_workspace_output%.exe}.ll" \
      "$nested_scoped_output" "${nested_scoped_output%.exe}.ll" \
      "$nested_scoped_workspace_output" "${nested_scoped_workspace_output%.exe}.ll" \
      "$short_circuit_ownership_output" "${short_circuit_ownership_output%.exe}.ll" \
      "$float_unary_output" "${float_unary_output%.exe}.ll" \
      "$int32_min_output" "${int32_min_output%.exe}.ll"

echo "[build/pass] test_native/revise_single_file.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_single_file.cat" "$single_output" >/dev/null
expect_no_sibling_ll "$single_output"
single_stdout="$(normalize_stdout "$single_output")"
if [[ "$single_stdout" != "3" ]]; then
  echo "revised single-file native build produced unexpected output: $single_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_implicit_return.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_implicit_return.cat" "$implicit_return_output" >/dev/null
expect_no_sibling_ll "$implicit_return_output"
implicit_return_stdout="$(normalize_stdout "$implicit_return_output")"
if [[ "$implicit_return_stdout" != "42" ]]; then
  echo "implicit-return native build produced unexpected output: $implicit_return_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_discarded_anchor_temporary.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_discarded_anchor_temporary.cat" "$discarded_anchor_output" >/dev/null
expect_no_sibling_ll "$discarded_anchor_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_discarded_anchor_temporary.cat" > "${discarded_anchor_output%.exe}.ll"
discarded_anchor_stdout="$(normalize_stdout "$discarded_anchor_output")"
expected_discarded_anchor_stdout=$'payload-once\nfinished'
if [[ "$discarded_anchor_stdout" != "$expected_discarded_anchor_stdout" ]]; then
  echo "discarded Anchor temporary output was unexpected: $discarded_anchor_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_discarded_binary_anchor_temporary.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_discarded_binary_anchor_temporary.cat" "$discarded_binary_anchor_output" >/dev/null
expect_no_sibling_ll "$discarded_binary_anchor_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_discarded_binary_anchor_temporary.cat" > "${discarded_binary_anchor_output%.exe}.ll"
discarded_binary_anchor_stdout="$(normalize_stdout "$discarded_binary_anchor_output")"
expected_discarded_binary_anchor_stdout=$'left-once\nright-once\nmethod-once\nif-once\npick-once\nfinished'
if [[ "$discarded_binary_anchor_stdout" != "$expected_discarded_binary_anchor_stdout" ]]; then
  echo "discarded BinaryExpr Anchor output was unexpected: $discarded_binary_anchor_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_tuples.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_tuples.cat" "$tuples_output" >/dev/null
expect_no_sibling_ll "$tuples_output"
tuples_stdout="$(normalize_stdout "$tuples_output")"
expected_tuples_stdout=$'42\n42\n42\n42\n42\n42\n42\nfloat-ok'
if [[ "$tuples_stdout" != "$expected_tuples_stdout" ]]; then
  echo "tuple native output was unexpected:" >&2
  printf '%s\n' "$tuples_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_tuple_destructuring.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_tuple_destructuring.cat" "$tuple_destructuring_output" >/dev/null
expect_no_sibling_ll "$tuple_destructuring_output"
tuple_destructuring_stdout="$(normalize_stdout "$tuple_destructuring_output")"
expected_tuple_destructuring_stdout=$'1\n2\n3\n5\n6\n6\n7\n7'
if [[ "$tuple_destructuring_stdout" != "$expected_tuple_destructuring_stdout" ]]; then
  echo "tuple destructuring native output was unexpected:" >&2
  printf '%s\n' "$tuple_destructuring_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_tuple_nested_destructuring.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_tuple_nested_destructuring.cat" "$tuple_nested_destructuring_output" >/dev/null
expect_no_sibling_ll "$tuple_nested_destructuring_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_tuple_nested_destructuring.cat" > "${tuple_nested_destructuring_output%.exe}.ll"
tuple_nested_destructuring_stdout="$(normalize_stdout "$tuple_nested_destructuring_output")"
expected_tuple_nested_destructuring_stdout=$'nested-factory\n1\n2\n3\n6\n5\n6\n7\n6\n8\n9\n8\n2\n3\n4\n2\n1'
if [[ "$tuple_nested_destructuring_stdout" != "$expected_tuple_nested_destructuring_stdout" ]]; then
  echo "nested tuple destructuring native output was unexpected:" >&2
  printf '%s\n' "$tuple_nested_destructuring_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_tuple_owned_destructuring.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_tuple_owned_destructuring.cat" "$tuple_owned_output" >/dev/null
expect_no_sibling_ll "$tuple_owned_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_tuple_owned_destructuring.cat" > "${tuple_owned_output%.exe}.ll"
tuple_owned_stdout="$(normalize_stdout "$tuple_owned_output")"
expected_tuple_owned_stdout=$'factory\n11\n22\nafter-multi-wildcard\nfactory\n11\n22\n11\n22\nfactory\n11\n22\n22\n22\nfactory\n11\n22\n11\n0\n31\n32\n32\n41\n42\n43\nfactory\n11\n22\n22'
if [[ "$tuple_owned_stdout" != "$expected_tuple_owned_stdout" ]]; then
  echo "owned tuple destructuring native output was unexpected:" >&2
  printf '%s\n' "$tuple_owned_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_tuple_pick.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_tuple_pick.cat" "$tuple_pick_output" >/dev/null
expect_no_sibling_ll "$tuple_pick_output"
tuple_pick_stdout="$(normalize_stdout "$tuple_pick_output")"
expected_tuple_pick_stdout=$'selector-once\n18\nselector-once\n19\n0\n7'
if [[ "$tuple_pick_stdout" != "$expected_tuple_pick_stdout" ]]; then
  echo "tuple pick native output was unexpected:" >&2
  printf '%s\n' "$tuple_pick_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_pick_nested_patterns.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_pick_nested_patterns.cat" "$pick_nested_output" >/dev/null
expect_no_sibling_ll "$pick_nested_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_pick_nested_patterns.cat" > "${pick_nested_output%.exe}.ll"
pick_nested_stdout="$(normalize_stdout "$pick_nested_output")"
expected_pick_nested_stdout=$'1\n100\n3\n4\n7\n7\n30\n6\n33\n44\n0\n42\n1\n2\nowned\nnone\nfailed\n1\n3\n8\n5\nscrutinee-once\n41\n66\n77\n55'
if [[ "$pick_nested_stdout" != "$expected_pick_nested_stdout" ]]; then
  echo "nested pick patterns native output was unexpected:" >&2
  printf '%s\n' "$pick_nested_stdout" >&2
  exit 1
fi
# Leak/double-drop proof for nested owned payloads (moved, discarded
# through nested wildcards, and dropped through the catch-all).
pick_nested_sanitized="$CWD_TEST_DIR/revise_pick_nested_patterns_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/pick_nested_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] nested pick owned payload cleanup"
  sanitizer_relink "${pick_nested_output%.exe}.ll" "$pick_nested_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$pick_nested_sanitized" > "$CWD_TEST_DIR/revise_pick_nested_patterns_sanitized.out"
  pick_nested_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_pick_nested_patterns_sanitized.out")"
  if [[ "$pick_nested_sanitized_stdout" != "$pick_nested_stdout" ]]; then
    echo "sanitized nested pick output was unexpected:" >&2
    printf '%s\n' "$pick_nested_sanitized_stdout" >&2
    exit 1
  fi
elif [[ "${OS:-}" == "Windows_NT" || "${OSTYPE:-}" == msys* || "${OSTYPE:-}" == cygwin* ]]; then
  echo "[asan/ubsan/lsan/skip] sanitizer runtimes are unavailable on Windows"
else
  echo "sanitizer runtimes are required for nested pick patterns on this platform" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_int32_range.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int32_range.cat" "$range_output" >/dev/null
expect_no_sibling_ll "$range_output"
range_stdout="$(normalize_stdout "$range_output")"
expected_range_stdout=$'10\n1\n1\n1\n1\nstart\nend\n0\n1\n1\n0\n1\n1\n0\n0\n0\n0\n1\n1\n1\n0\n1'
if [[ "$range_stdout" != "$expected_range_stdout" ]]; then
  echo "Int32 range native output was unexpected:" >&2
  printf '%s\n' "$range_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_uint8_range.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_uint8_range.cat" "$uint8_range_output" >/dev/null
expect_no_sibling_ll "$uint8_range_output"
uint8_range_ll="${uint8_range_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_uint8_range.cat" > "$uint8_range_ll"
if ! grep -q 'icmp uge i8' "$uint8_range_ll" ||
   ! grep -q 'icmp ult i8' "$uint8_range_ll" ||
   ! grep -q 'icmp ule i8' "$uint8_range_ll" ||
   ! grep -q 'add i8' "$uint8_range_ll" ||
   ! grep -q 'add i64' "$uint8_range_ll"; then
  echo "UInt8 range LLVM IR omitted unsigned bounds or USize index advancement" >&2
  exit 1
fi
uint8_range_stdout="$(timeout 10s "$uint8_range_output" | tr -d '\r')"
expected_uint8_range_stdout=$'1\n1\n0\n0\n1\n0\n1\n0\n0\nmembership-start\nmembership-end\n1\n1\n2\n3\n254\n254\n0\n255\n1\n7\nscan-start\nscan-end\n254\n255\n255\n0\n255\n256'
if [[ "$uint8_range_stdout" != "$expected_uint8_range_stdout" ]]; then
  echo "UInt8 range native output was unexpected:" >&2
  printf '%s\n' "$uint8_range_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_int8_range.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int8_range.cat" "$int8_range_output" >/dev/null
expect_no_sibling_ll "$int8_range_output"
int8_range_ll="${int8_range_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_int8_range.cat" > "$int8_range_ll"
if ! grep -q 'icmp sge i8' "$int8_range_ll" ||
   ! grep -q 'icmp slt i8' "$int8_range_ll" ||
   ! grep -q 'icmp sle i8' "$int8_range_ll" ||
   ! grep -q 'icmp eq i8' "$int8_range_ll" ||
   ! grep -q 'add i8' "$int8_range_ll" ||
   ! grep -q 'add i64' "$int8_range_ll" ||
   grep -Eq 'icmp (uge|ult|ule) i8' "$int8_range_ll"; then
  echo "Int8 range LLVM IR omitted signed bounds, safe narrow iteration, or USize index advancement" >&2
  exit 1
fi
int8_range_stdout="$(timeout 10s "$int8_range_output" | tr -d '\r')"
expected_int8_range_stdout=$'1\n0\n1\n1\n1\n1\n0\n-2\nordinary-negative\n-1\n0\nordinary-zero\n1\nordinary-positive\n4\n-1\n0\nindex-zero-value\n0\n1\nindex-one-value\n1\n2\nindex-two-value\nempty-exclusive\nempty-reversed\nequal-inclusive\nequal-item\nstart-once\nend-once\n1\n-128\nminimum-edge\n127\nmaximum-edge\n256'
if [[ "$int8_range_stdout" != "$expected_int8_range_stdout" ]]; then
  echo "Int8 range native output was unexpected:" >&2
  printf '%s\n' "$int8_range_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_int16_range.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int16_range.cat" "$int16_range_output" >/dev/null
expect_no_sibling_ll "$int16_range_output"
int16_range_ll="${int16_range_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_int16_range.cat" > "$int16_range_ll"
if ! grep -q 'icmp sge i16' "$int16_range_ll" ||
   ! grep -q 'icmp slt i16' "$int16_range_ll" ||
   ! grep -q 'icmp sle i16' "$int16_range_ll" ||
   ! grep -q 'icmp eq i16' "$int16_range_ll" ||
   ! grep -q 'add i16' "$int16_range_ll" ||
   ! grep -q 'add i64' "$int16_range_ll" ||
   grep -Eq 'icmp (uge|ult|ule) i16' "$int16_range_ll"; then
  echo "Int16 range LLVM IR omitted signed comparisons, narrow terminal protection, or USize index advancement" >&2
  exit 1
fi
int16_range_stdout="$(timeout 20s "$int16_range_output" | tr -d '\r')"
expected_int16_range_stdout=$'1\n1\n1\n0\n0\n-2\n-1\n0\n1\n2\n5\n-1\n0\n0\n1\n1\n2\nempty-exclusive\nempty-reversed\nequal-inclusive\nequal-item\nstart-once\nend-once\n1\n-32768\n32767\n65536\n-32768\n0\n0\n32768\n32767\n65535\n65536'
if [[ "$int16_range_stdout" != "$expected_int16_range_stdout" ]]; then
  echo "Int16 range native output was unexpected:" >&2
  printf '%s\n' "$int16_range_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_wide_integer_ranges.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_wide_integer_ranges.cat" "$wide_range_output" >/dev/null
expect_no_sibling_ll "$wide_range_output"
wide_range_ll="${wide_range_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_wide_integer_ranges.cat" > "$wide_range_ll"
if ! grep -q 'icmp sge i64' "$wide_range_ll" ||
   ! grep -q 'icmp uge i16' "$wide_range_ll" ||
   ! grep -q 'icmp uge i32' "$wide_range_ll" ||
   ! grep -q 'icmp uge i64' "$wide_range_ll" ||
   ! grep -q 'icmp ult i16' "$wide_range_ll" ||
   ! grep -q 'icmp ult i32' "$wide_range_ll" ||
   ! grep -q 'icmp ult i64' "$wide_range_ll" ||
   ! grep -q 'add i16' "$wide_range_ll" ||
   ! grep -q 'add i32' "$wide_range_ll" ||
   ! grep -q 'add i64' "$wide_range_ll"; then
  echo "wide integer Range LLVM IR omitted signed/unsigned comparisons or width-specific scan increments" >&2
  exit 1
fi
wide_range_stdout="$(timeout 30s "$wide_range_output" | tr -d '\r')"
expected_wide_range_stdout=$'1\n1\n0\n1\n0\n1\n0\n1\n0\n1\n0\n1\n2\n1\n1\n2\n1\n1\n2\n1\n1\n2\n1\n1\n2\n1'
if [[ "$wide_range_stdout" != "$expected_wide_range_stdout" ]]; then
  echo "wide integer Range native output was unexpected:" >&2
  printf '%s\n' "$wide_range_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_int128_uint128_ranges.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int128_uint128_ranges.cat" "$int128_range_output" >/dev/null
expect_no_sibling_ll "$int128_range_output"
int128_range_ll="${int128_range_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_int128_uint128_ranges.cat" > "$int128_range_ll"
if ! grep -q 'icmp sge i128' "$int128_range_ll" ||
   ! grep -q 'icmp slt i128' "$int128_range_ll" ||
   ! grep -q 'icmp sle i128' "$int128_range_ll" ||
   ! grep -q 'icmp uge i128' "$int128_range_ll" ||
   ! grep -q 'icmp ult i128' "$int128_range_ll" ||
   ! grep -q 'icmp ule i128' "$int128_range_ll" ||
   ! grep -q 'icmp eq i128' "$int128_range_ll" ||
   ! grep -q 'add i128' "$int128_range_ll" ||
   ! grep -Fq '%signed_high.addr = alloca { i128, i128, i1 }, align 16' "$int128_range_ll" ||
   ! grep -Fq '%unsigned_high.addr = alloca { i128, i128, i1 }, align 16' "$int128_range_ll" ||
   ! grep -Fq '%nested_signed.addr = alloca { { i128, i128, i1 }, i32 }, align 16' "$int128_range_ll" ||
   ! grep -Fq '%nested_unsigned.addr = alloca { { i128, i128, i1 }, i32 }, align 16' "$int128_range_ll"; then
  echo "128-bit Range LLVM IR omitted signed/unsigned predicates, guarded i128 iteration, or natural 16-byte alignment" >&2
  exit 1
fi
int128_range_stdout="$(timeout 30s "$int128_range_output" | tr -d '\r')"
expected_int128_range_stdout=$'1\n1\n0\n0\n1\n1\n1\n0\n1\n0\n1\n1\n0\n0\n1\n1\n1\n0\n1\n0\n1\n1\n0\n1\n41\n1\n42\n2\n1\n2\n1\n2\n1\n2\n1\n2'
if [[ "$int128_range_stdout" != "$expected_int128_range_stdout" ]]; then
  echo "Int128/UInt128 range native output was unexpected:" >&2
  printf '%s\n' "$int128_range_stdout" >&2
  exit 1
fi

assert_stored_range_layout() {
  local binding="$1"
  local width="$2"
  local alignment="$3"
  local aggregate="{ i${width}, i${width}, i1 }"
  if ! grep -Fq "%${binding}.addr = alloca ${aggregate}, align ${alignment}" "$wide_range_ll" ||
     ! grep -Eq "store \\{ i${width}, i${width}, i1 \\} %t[0-9]+, ptr %${binding}\\.addr, align ${alignment}" "$wide_range_ll"; then
    echo "stored Range[${binding}] did not use aggregate fields {T, T, i1} with natural align ${alignment}" >&2
    exit 1
  fi
}
assert_stored_range_layout signed 64 8
assert_stored_range_layout unsigned16 16 2
assert_stored_range_layout unsigned32 32 4
assert_stored_range_layout unsigned64 64 8
assert_stored_range_layout usize 64 8
wide_range_tuple_ll="${wide_range_tuple_output%.exe}.ll"
echo "[build/pass] test_native/revise_wide_range_tuple_layout.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_wide_range_tuple_layout.cat" "$wide_range_tuple_output" >/dev/null
expect_no_sibling_ll "$wide_range_tuple_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_wide_range_tuple_layout.cat" > "$wide_range_tuple_ll"
assert_stored_nested_range_layout() {
  local binding="$1"
  local aggregate="$2"
  local alignment="$3"
  if ! grep -Fq "%${binding}.addr = alloca ${aggregate}, align ${alignment}" "$wide_range_tuple_ll" ||
     ! grep -F "store ${aggregate} " "$wide_range_tuple_ll" | grep -Fq "ptr %${binding}.addr, align ${alignment}"; then
    echo "stored nested Range tuple ${binding} did not preserve the aggregate fields, computed size/padding, and natural align ${alignment}" >&2
    exit 1
  fi
}
assert_stored_nested_range_layout nested_u16 '{ { i16, i16, i1 }, i32 }' 4
assert_stored_nested_range_layout nested_u64 '{ { i64, i64, i1 }, i16 }' 8
wide_range_tuple_stdout="$CWD_TEST_DIR/revise_wide_range_tuple_layout.stdout"
wide_range_tuple_expected="$CWD_TEST_DIR/revise_wide_range_tuple_layout.expected"
printf '5\n7\n' > "$wide_range_tuple_expected"
normalize_stdout "$wide_range_tuple_output" > "$wide_range_tuple_stdout"
if ! cmp -s "$wide_range_tuple_expected" "$wide_range_tuple_stdout"; then
  echo "nested Range tuple field extraction did not match its exact expected output" >&2
  od -An -tx1c "$wide_range_tuple_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_wide_unsigned_print.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_wide_unsigned_print.cat" "$wide_unsigned_print_output" >/dev/null
expect_no_sibling_ll "$wide_unsigned_print_output"
wide_unsigned_print_stdout="$CWD_TEST_DIR/revise_wide_unsigned_print.stdout"
wide_unsigned_print_expected="$CWD_TEST_DIR/revise_wide_unsigned_print.expected"
printf '32768|65535\n2147483648|4294967295\n9223372036854775808|18446744073709551615\n9223372036854775808|18446744073709551615\n-9223372036854775807|9223372036854775807\n' > "$wide_unsigned_print_expected"
normalize_stdout "$wide_unsigned_print_output" > "$wide_unsigned_print_stdout"
if ! cmp -s "$wide_unsigned_print_expected" "$wide_unsigned_print_stdout"; then
  echo "wide unsigned and signed Int64 print output did not match the exact boundary bytes" >&2
  od -An -tx1c "$wide_unsigned_print_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_print_wide_integers.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_print_wide_integers.cat" "$print_wide_integers_output" >/dev/null
expect_no_sibling_ll "$print_wide_integers_output"
print_wide_integers_stdout="$CWD_TEST_DIR/revise_print_wide_integers.stdout"
print_wide_integers_expected="$CWD_TEST_DIR/revise_print_wide_integers.expected"
printf -- '-12345678901234567890|170141183460469231731687303715884105727\n0|340282366920938463463374607431768211455\n-1\n170141183460469231731687303715884105728\n' > "$print_wide_integers_expected"
normalize_stdout "$print_wide_integers_output" > "$print_wide_integers_stdout"
if ! cmp -s "$print_wide_integers_expected" "$print_wide_integers_stdout"; then
  echo "Int128/UInt128 print native output did not match the exact boundary bytes" >&2
  od -An -tx1c "$print_wide_integers_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_uint8_print.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_uint8_print.cat" "$uint8_print_output" >/dev/null
expect_no_sibling_ll "$uint8_print_output"
uint8_print_stdout="$CWD_TEST_DIR/revise_uint8_print.stdout"
uint8_print_expected="$CWD_TEST_DIR/revise_uint8_print.expected"
printf '254255' > "$uint8_print_expected"
normalize_stdout "$uint8_print_output" > "$uint8_print_stdout"
if ! cmp -s "$uint8_print_expected" "$uint8_print_stdout"; then
  echo "UInt8 print native output did not match the exact no-newline bytes '254255'" >&2
  od -An -tx1c "$uint8_print_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_int8_print.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int8_print.cat" "$int8_print_output" >/dev/null
expect_no_sibling_ll "$int8_print_output"
int8_print_stdout="$CWD_TEST_DIR/revise_int8_print.stdout"
int8_print_expected="$CWD_TEST_DIR/revise_int8_print.expected"
printf '%s\n' '-128,-1,0,127' > "$int8_print_expected"
normalize_stdout "$int8_print_output" > "$int8_print_stdout"
if ! cmp -s "$int8_print_expected" "$int8_print_stdout"; then
  echo "Int8 print/println output did not match the exact signed edge bytes" >&2
  od -An -tx1c "$int8_print_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_int16_print.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int16_print.cat" "$int16_print_output" >/dev/null
expect_no_sibling_ll "$int16_print_output"
int16_print_stdout="$CWD_TEST_DIR/revise_int16_print.stdout"
int16_print_expected="$CWD_TEST_DIR/revise_int16_print.expected"
printf '%s\n' '-32768' '-1' '0' '1' '32767' > "$int16_print_expected"
normalize_stdout "$int16_print_output" > "$int16_print_stdout"
if ! cmp -s "$int16_print_expected" "$int16_print_stdout"; then
  echo "Int16 println native output did not match the exact signed boundary bytes" >&2
  od -An -tx1c "$int16_print_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_char_range.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_char_range.cat" "$char_range_output" >/dev/null
expect_no_sibling_ll "$char_range_output"
char_range_ll="${char_range_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_char_range.cat" > "$char_range_ll"
if ! grep -q '55295' "$char_range_ll" || ! grep -q 'i32 57344' "$char_range_ll" || ! grep -q 'add i64' "$char_range_ll"; then
  echo "Char range LLVM IR omitted the Unicode scalar successor or USize index advancement" >&2
  exit 1
fi
char_range_stdout="$(timeout 10s "$char_range_output" | tr -d '\r')"
expected_char_range_stdout=$'1\n1\n0\n1\n0\n0\n0\n0\n1\n10\n11\n12\n13\n20\n21\n22\nscan-start\nscan-end\n30\n31\nmembership-start\nmembership-end\n1\n40\n41\n42\n43\n50\n51\n52\n1\n0'
if [[ "$char_range_stdout" != "$expected_char_range_stdout" ]]; then
  echo "Char range native output was unexpected:" >&2
  printf '%s\n' "$char_range_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_int32_range_scan.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int32_range_scan.cat" "$range_scan_output" >/dev/null
expect_no_sibling_ll "$range_scan_output"
range_scan_ll="${range_scan_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_int32_range_scan.cat" > "$range_scan_ll"
if ! grep -q 'icmp sle i32' "$range_scan_ll" || ! grep -q 'add i64' "$range_scan_ll"; then
  echo "Range scan LLVM IR omitted inclusive signed bounds or USize index advancement" >&2
  exit 1
fi
range_scan_stdout="$(timeout 10s "$range_scan_output" | tr -d '\r')"
expected_range_scan_stdout=$'1\n2\n3\n6\n7\nscan-start\nscan-end\n2\n3\n3\n100\n4\n101\n5\n102\n10\n100\n12\n102\n13\n199\nempty\nexclusive-max\n2147483646\n100\ninclusive-max\n2147483647\n100'
if [[ "$range_scan_stdout" != "$expected_range_scan_stdout" ]]; then
  echo "Range scan native output was unexpected:" >&2
  printf '%s\n' "$range_scan_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_int32_range_scan_shadowing.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int32_range_scan_shadowing.cat" "$range_scan_shadow_output" >/dev/null
expect_no_sibling_ll "$range_scan_shadow_output"
range_scan_shadow_stdout="$(timeout 10s "$range_scan_shadow_output" | tr -d '\r')"
expected_range_scan_shadow_stdout=$'shadow\n20\n0\n7\n1\n0\n7\n2\n1\n20\n0\n21\n1\n7\n1\n0\n7\n2\n1\n21\n1'
if [[ "$range_scan_shadow_stdout" != "$expected_range_scan_shadow_stdout" ]]; then
  echo "Nested Range scan shadowing output was unexpected:" >&2
  printf '%s\n' "$range_scan_shadow_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_local_shadowing_binding_identity.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_local_shadowing_binding_identity.cat" "$local_shadowing_output" >/dev/null
expect_no_sibling_ll "$local_shadowing_output"
local_shadowing_stdout="$(timeout 10s "$local_shadowing_output" | tr -d '\r')"
expected_local_shadowing_stdout=$'8\n3\n8\n99\n70\n110\n7\n5\n99\n1\n2\n88\n99'
if [[ "$local_shadowing_stdout" != "$expected_local_shadowing_stdout" ]]; then
  echo "Ordinary local/scan shadowing native output was unexpected:" >&2
  printf '%s\n' "$local_shadowing_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_builtin_member_receiver_shadowing.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_builtin_member_receiver_shadowing.cat" "$builtin_receiver_shadowing_output" >/dev/null
expect_no_sibling_ll "$builtin_receiver_shadowing_output"
builtin_receiver_shadowing_stdout="$(timeout 10s "$builtin_receiver_shadowing_output" | tr -d '\r')"
expected_builtin_receiver_shadowing_stdout=$'20\n99'
if [[ "$builtin_receiver_shadowing_stdout" != "$expected_builtin_receiver_shadowing_stdout" ]]; then
  echo "Builtin member receiver shadowing native output was unexpected: $builtin_receiver_shadowing_stdout" >&2
  exit 1
fi
echo "[build/pass] test_native/revise_str_bounds_shadowing.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_str_bounds_shadowing.cat" "$str_bounds_shadowing_output" >/dev/null
expect_no_sibling_ll "$str_bounds_shadowing_output"
str_bounds_shadowing_stdout="$(timeout 10s "$str_bounds_shadowing_output" | tr -d '\r')"
expected_str_bounds_shadowing_stdout=$'89\n89\n89\nY'
if [[ "$str_bounds_shadowing_stdout" != "$expected_str_bounds_shadowing_stdout" ]]; then
  echo "Shadowed Str bounds-check native output was unexpected: $str_bounds_shadowing_stdout" >&2
  exit 1
fi
echo "[build/pass] test_native/revise_try_result_shadowing.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_try_result_shadowing.cat" "$try_result_shadowing_output" >/dev/null
expect_no_sibling_ll "$try_result_shadowing_output"
try_result_shadowing_stdout="$(timeout 10s "$try_result_shadowing_output" | tr -d '\r')"
expected_try_result_shadowing_stdout=$'7\n99\ninner\n0'
if [[ "$try_result_shadowing_stdout" != "$expected_try_result_shadowing_stdout" ]]; then
  echo "Try-result shadowing native output was unexpected: $try_result_shadowing_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_pick_payload_shadowing.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_pick_payload_shadowing.cat" "$pick_payload_shadowing_output" >/dev/null
expect_no_sibling_ll "$pick_payload_shadowing_output"
pick_payload_shadowing_stdout="$(timeout 10s "$pick_payload_shadowing_output" | tr -d '\r')"
expected_pick_payload_shadowing_stdout=$'7\n99\n8\n99\n12\n99\n14\n99'
if [[ "$pick_payload_shadowing_stdout" != "$expected_pick_payload_shadowing_stdout" ]]; then
  echo "Pick-payload shadowing native output was unexpected: $pick_payload_shadowing_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_pick_anchor_payload_shadowing.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_pick_anchor_payload_shadowing.cat" "$pick_anchor_payload_shadowing_output" >/dev/null
expect_no_sibling_ll "$pick_anchor_payload_shadowing_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_pick_anchor_payload_shadowing.cat" > "${pick_anchor_payload_shadowing_output%.exe}.ll"
pick_anchor_payload_shadowing_stdout="$(timeout 10s "$pick_anchor_payload_shadowing_output" | tr -d '\r')"
expected_pick_anchor_payload_shadowing_stdout=$'inner\nouter\ninner\nouter'
if [[ "$pick_anchor_payload_shadowing_stdout" != "$expected_pick_anchor_payload_shadowing_stdout" ]]; then
  echo "Owned Anchor pick-payload shadowing native output was unexpected: $pick_anchor_payload_shadowing_stdout" >&2
  exit 1
fi

echo "[build/fail] mixed Char and Int32 range bounds are rejected before producing a native binary"
rm -f "$range_reject_output" "${range_reject_output%.exe}.ll"
if range_reject_diagnostic="$("$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_bad_range_mixed_bounds.cat" "$range_reject_output" 2>&1)"; then
  echo "mixed Char and Int32 range unexpectedly built a native executable" >&2
  exit 1
fi
if [[ "$range_reject_diagnostic" != *"Range bounds currently support only Int8, Int16, Int32, Int64, Int128, UInt8, UInt16, UInt32, UInt64, UInt128, USize, or Char with matching types"* ]]; then
  echo "mixed range native build failed without the expected sema diagnostic" >&2
  echo "$range_reject_diagnostic" >&2
  exit 1
fi
if [[ -e "$range_reject_output" ]]; then
  echo "unsupported Char range left a native binary behind" >&2
  exit 1
fi

echo "[build/fail] indexed scan over Str is rejected before producing a native binary"
rm -f "$indexed_scan_reject_output" "${indexed_scan_reject_output%.exe}.ll"
if indexed_scan_reject_diagnostic="$("$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_bad_indexed_scan_str.cat" "$indexed_scan_reject_output" 2>&1)"; then
  echo "indexed scan over Str unexpectedly built a native executable" >&2
  exit 1
fi
if [[ "$indexed_scan_reject_diagnostic" != *"An indexed scan is supported only over supported Range values or a fixed Array[T, N]."* ]]; then
  echo "unsupported indexed scan build failed without the expected sema diagnostic" >&2
  echo "$indexed_scan_reject_diagnostic" >&2
  exit 1
fi
if [[ -e "$indexed_scan_reject_output" ]]; then
  echo "unsupported indexed scan left a native binary behind" >&2
  exit 1
fi

echo "[build/fail] fixed-array byte-size overflow is rejected before native or LLVM output"
fixed_array_overflow_output="$CWD_TEST_DIR/revise_bad_fixed_array_size_overflow.exe"
if fixed_array_overflow_diagnostic="$("$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_bad_fixed_array_size_overflow.cat" \
  "$fixed_array_overflow_output" 2>&1)"; then
  echo "overflowing fixed array unexpectedly built a native executable" >&2
  exit 1
fi
if [[ "$fixed_array_overflow_diagnostic" != *'Fixed Array byte size overflows the target size limit'* ]]; then
  echo "overflowing fixed-array build failed without the expected size diagnostic:" >&2
  printf '%s\n' "$fixed_array_overflow_diagnostic" >&2
  exit 1
fi
if [[ -e "$fixed_array_overflow_output" || -e "${fixed_array_overflow_output%.exe}.ll" ]]; then
  echo "overflowing fixed-array rejection left native or LLVM output behind" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_numeric_literals.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_numeric_literals.cat" "$numeric_literals_output" >/dev/null
expect_no_sibling_ll "$numeric_literals_output"
numeric_literals_stdout="$(normalize_stdout "$numeric_literals_output")"
if [[ "$numeric_literals_stdout" != "127" ]]; then
  echo "numeric-literal native build produced unexpected output: $numeric_literals_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_integer_radix_literals.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_integer_radix_literals.cat" "$radix_literals_output" >/dev/null
expect_no_sibling_ll "$radix_literals_output"
radix_literals_ll="${radix_literals_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_integer_radix_literals.cat" > "$radix_literals_ll"
# `claw llvm` IR is LLVM-printer spelling: unsigned maxima print as the
# signed value with identical bits (i8 -1 == 255, i128 -1 == UInt128 max).
if ! grep -Fq 'store i32 43981,' "$radix_literals_ll" ||
   ! grep -Fq 'store i8 -1,' "$radix_literals_ll" ||
   ! grep -Fq 'store i16 170,' "$radix_literals_ll" ||
   ! grep -Fq 'store i16 493,' "$radix_literals_ll" ||
   ! grep -Fq 'store i128 -1,' "$radix_literals_ll" ||
   ! grep -Fq 'store i128 -170141183460469231731687303715884105728,' "$radix_literals_ll"; then
  echo "radix integer LLVM constants were not normalized to their expected decimal values" >&2
  exit 1
fi
radix_literals_stdout="$(normalize_stdout "$radix_literals_output")"
expected_radix_literals_stdout=$'grouped-ok\nhex-separator-ok\nhex-suffix-ok\nbinary-ok\noctal-ok\nint-suffix-ok\nhex-float-suffix-ok\nfloat-separator-ok\nint128-min-ok\nuint128-max-ok'
if [[ "$radix_literals_stdout" != "$expected_radix_literals_stdout" ]]; then
  echo "radix integer native output did not match normalized values/types:" >&2
  echo "$radix_literals_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_builtin_type_case.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_builtin_type_case.cat" "$builtin_type_case_output" >/dev/null
expect_no_sibling_ll "$builtin_type_case_output"
builtin_type_case_stdout="$(normalize_stdout "$builtin_type_case_output")"
expected_builtin_type_case_stdout=$'hex-f-separator-ok\nhex-alpha-separator-ok\nint-lower-suffix-ok\nint-mixed-suffix-ok\nint-upper-suffix-ok\nint-alias-ok\nuint-alias-ok\nfloat-lower-suffix-ok\nfloat-mixed-suffix-ok\nfloat-upper-suffix-ok\nfloat-alias-ok\nhex-float-suffix-ok\narray-context-ok'
if [[ "$builtin_type_case_stdout" != "$expected_builtin_type_case_stdout" ]]; then
  echo "builtin type case-insensitivity native output was unexpected:" >&2
  printf '%s\n' "$builtin_type_case_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_builtin_case_native.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_builtin_case_native.cat" "$builtin_case_native_output" >/dev/null
expect_no_sibling_ll "$builtin_case_native_output"
builtin_case_native_stdout="$(normalize_stdout "$builtin_case_native_output")"
if [[ "$builtin_case_native_stdout" != $'42\ncat\nshadow\n63\n300' ]]; then
  echo "builtin case native output was unexpected: $builtin_case_native_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_choice_resolution.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_choice_resolution.cat" "$choice_resolution_output" >/dev/null
expect_no_sibling_ll "$choice_resolution_output"
choice_resolution_stdout="$(normalize_stdout "$choice_resolution_output")"
if [[ "$choice_resolution_stdout" != $'42\n42' ]]; then
  echo "Choice-resolution native build produced unexpected output: $choice_resolution_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_workspace"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_workspace" "$workspace_output" >/dev/null
expect_no_sibling_ll "$workspace_output"
workspace_stdout="$(normalize_stdout "$workspace_output")"
if [[ "$workspace_stdout" != "36" ]]; then
  echo "revised workspace native build produced unexpected output: $workspace_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_same_name_cross_module"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_same_name_cross_module" "$same_name_cross_module_output" >/dev/null
expect_no_sibling_ll "$same_name_cross_module_output"
same_name_cross_module_stdout="$(normalize_stdout "$same_name_cross_module_output")"
if [[ "$same_name_cross_module_stdout" != $'1\n22\n5\n5\n4\n7\n10\n30\n1\n102\n111\n222' ]]; then
  echo "same-name cross-module native build produced unexpected output: $same_name_cross_module_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_cross_module_methods"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_cross_module_methods" "$cross_module_methods_output" >/dev/null
expect_no_sibling_ll "$cross_module_methods_output"
cross_module_methods_stdout="$(normalize_stdout "$cross_module_methods_output")"
if [[ "$cross_module_methods_stdout" != $'7\n14\n11' ]]; then
  echo "cross-module methods native build produced unexpected output: $cross_module_methods_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_cross_module_borrow_precision"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_cross_module_borrow_precision" "$cross_module_borrow_precision_output" >/dev/null
expect_no_sibling_ll "$cross_module_borrow_precision_output"
cross_module_borrow_precision_stdout="$(normalize_stdout "$cross_module_borrow_precision_output")"
if [[ "$cross_module_borrow_precision_stdout" != $'7\nstatic label\n3\n7' ]]; then
  echo "cross-module borrow precision native build produced unexpected output: $cross_module_borrow_precision_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_returns.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_returns.cat" "$borrow_carrier_returns_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_returns_output"
borrow_carrier_returns_stdout="$(normalize_stdout "$borrow_carrier_returns_output")"
if [[ "$borrow_carrier_returns_stdout" != $'4\ncat\n42\n9\n2\n3\n42\n9\n4' ]]; then
  echo "borrow carrier returns native build produced unexpected output: $borrow_carrier_returns_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_merge_none.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_merge_none.cat" "$borrow_carrier_merge_none_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_merge_none_output"
borrow_carrier_merge_none_stdout="$(normalize_stdout "$borrow_carrier_merge_none_output")"
if [[ "$borrow_carrier_merge_none_stdout" != $'4\n9\n8\n4\n3\n4\n6\ncat\nstatic\ncat\n42\n0\n4\n9' ]]; then
  echo "borrow carrier merge none native build produced unexpected output: $borrow_carrier_merge_none_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_merge_call_candidate.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_merge_call_candidate.cat" "$borrow_carrier_merge_call_candidate_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_merge_call_candidate_output"
borrow_carrier_merge_call_candidate_stdout="$(normalize_stdout "$borrow_carrier_merge_call_candidate_output")"
if [[ "$borrow_carrier_merge_call_candidate_stdout" != $'4\n9\n2\n3\ncat\n42\n16\n4\n18\n9\n43\ncat\nstatic\n10\n17\n5\n8\n14' ]]; then
  echo "borrow carrier merge call candidate native build produced unexpected output: $borrow_carrier_merge_call_candidate_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_merge_mayset.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_merge_mayset.cat" "$borrow_carrier_merge_mayset_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_merge_mayset_output"
borrow_carrier_merge_mayset_stdout="$(normalize_stdout "$borrow_carrier_merge_mayset_output")"
if [[ "$borrow_carrier_merge_mayset_stdout" != $'6\n14\n7\n4\n3\n3\n8\n41\n2\n1\n5\n1\n1\n1\n8\n13\n1\n1\n1\n1\n12\n101\n21' ]]; then
  echo "borrow carrier merge mayset native build produced unexpected output: $borrow_carrier_merge_mayset_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_return_merge_mayset.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_return_merge_mayset.cat" "$borrow_return_merge_mayset_output" >/dev/null
expect_no_sibling_ll "$borrow_return_merge_mayset_output"
borrow_return_merge_mayset_stdout="$(normalize_stdout "$borrow_return_merge_mayset_output")"
if [[ "$borrow_return_merge_mayset_stdout" != $'32\n30\n33\n1\n34\n7\n3\n8\n86\n86\n42\n3\n35\n10\n35\n24\n23\n37\n38\n1\n13\n43\n42\n42\n2\n35' ]]; then
  echo "borrow return merge mayset native build produced unexpected output: $borrow_return_merge_mayset_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_return_merge_workspace"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_return_merge_workspace" "$borrow_return_merge_workspace_output" >/dev/null
expect_no_sibling_ll "$borrow_return_merge_workspace_output"
borrow_return_merge_workspace_stdout="$(normalize_stdout "$borrow_return_merge_workspace_output")"
if [[ "$borrow_return_merge_workspace_stdout" != $'32\n33\n33\n35\n40' ]]; then
  echo "borrow return merge workspace native build produced unexpected output: $borrow_return_merge_workspace_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_return_contract_subset.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_return_contract_subset.cat" "$borrow_return_contract_subset_output" >/dev/null
expect_no_sibling_ll "$borrow_return_contract_subset_output"
borrow_return_contract_subset_stdout="$(normalize_stdout "$borrow_return_contract_subset_output")"
if [[ "$borrow_return_contract_subset_stdout" != $'30\n23\n42\n32\n28\n43\n34\n35\n71\n10\n11\n36\n60\n37\n30\n20\n30\n38\n39\n20\n55\n40\n41\n42\n53' ]]; then
  echo "borrow return contract subset native build produced unexpected output: $borrow_return_contract_subset_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_return_contract_subset_workspace"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_return_contract_subset_workspace" "$borrow_return_contract_subset_workspace_output" >/dev/null
expect_no_sibling_ll "$borrow_return_contract_subset_workspace_output"
borrow_return_contract_subset_workspace_stdout="$(normalize_stdout "$borrow_return_contract_subset_workspace_output")"
if [[ "$borrow_return_contract_subset_workspace_stdout" != $'30\n23\n31\n32\n33' ]]; then
  echo "borrow return contract subset workspace native build produced unexpected output: $borrow_return_contract_subset_workspace_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_merge_audit_legal.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_merge_audit_legal.cat" "$borrow_carrier_merge_audit_legal_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_merge_audit_legal_output"
borrow_carrier_merge_audit_legal_stdout="$(normalize_stdout "$borrow_carrier_merge_audit_legal_output")"
if [[ "$borrow_carrier_merge_audit_legal_stdout" != $'1\n11\n28\n9\n9\n1\n10\n20\n39\n7' ]]; then
  echo "borrow carrier merge audit legal native build produced unexpected output: $borrow_carrier_merge_audit_legal_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_rebind_payloadless.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_rebind_payloadless.cat" "$borrow_carrier_rebind_payloadless_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_rebind_payloadless_output"
borrow_carrier_rebind_payloadless_stdout="$(normalize_stdout "$borrow_carrier_rebind_payloadless_output")"
if [[ "$borrow_carrier_rebind_payloadless_stdout" != $'4\n5\n6\n6\n7\n9\n11\n30\n40\n50\n7\n8\n9\ndog\n16\n8\n62\n63\n64\n4\n2\n9' ]]; then
  echo "borrow carrier rebind payloadless native build produced unexpected output: $borrow_carrier_rebind_payloadless_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_rebind_call_candidates.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_rebind_call_candidates.cat" "$borrow_carrier_rebind_call_candidates_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_rebind_call_candidates_output"
borrow_carrier_rebind_call_candidates_stdout="$(normalize_stdout "$borrow_carrier_rebind_call_candidates_output")"
if [[ "$borrow_carrier_rebind_call_candidates_stdout" != $'11\n15\n47\n24\n4\n34\n54\n65' ]]; then
  echo "borrow carrier rebind call candidates native build produced unexpected output: $borrow_carrier_rebind_call_candidates_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_rebind_default_stamp.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_rebind_default_stamp.cat" "$borrow_carrier_rebind_default_stamp_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_rebind_default_stamp_output"
borrow_carrier_rebind_default_stamp_stdout="$(normalize_stdout "$borrow_carrier_rebind_default_stamp_output")"
if [[ "$borrow_carrier_rebind_default_stamp_stdout" != $'4\ndog\n7\n30\nfish\n8\n33\n16\ndog' ]]; then
  echo "borrow carrier rebind default stamp native build produced unexpected output: $borrow_carrier_rebind_default_stamp_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_borrow_carrier_stamp_provenance.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_borrow_carrier_stamp_provenance.cat" "$borrow_carrier_stamp_provenance_output" >/dev/null
expect_no_sibling_ll "$borrow_carrier_stamp_provenance_output"
borrow_carrier_stamp_provenance_stdout="$(normalize_stdout "$borrow_carrier_stamp_provenance_output")"
if [[ "$borrow_carrier_stamp_provenance_stdout" != $'3\n3\n12\n7\n7\n102\n6\n14\n4\n5\n6\n6\n11\n4\n2' ]]; then
  echo "borrow carrier stamp provenance native build produced unexpected output: $borrow_carrier_stamp_provenance_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_cross_module_contracts"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_cross_module_contracts" "$cross_module_contracts_output" >/dev/null
expect_no_sibling_ll "$cross_module_contracts_output"
cross_module_contracts_stdout="$(normalize_stdout "$cross_module_contracts_output")"
if [[ "$cross_module_contracts_stdout" != $'42\n2' ]]; then
  echo "cross-module contracts native build produced unexpected output: $cross_module_contracts_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_cross_module_fields"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_cross_module_fields" "$cross_module_fields_output" >/dev/null
expect_no_sibling_ll "$cross_module_fields_output"
cross_module_fields_stdout="$(normalize_stdout "$cross_module_fields_output")"
if [[ "$cross_module_fields_stdout" != $'1\n2\n42\n7' ]]; then
  echo "cross-module fields native build produced unexpected output: $cross_module_fields_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_maybe.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_maybe.cat" "$maybe_output" >/dev/null
expect_no_sibling_ll "$maybe_output"
maybe_stdout="$(normalize_stdout "$maybe_output")"
expected_maybe_stdout=$'42\n0\nC@\nworld'
if [[ "$maybe_stdout" != "$expected_maybe_stdout" ]]; then
  echo "revised Maybe native build produced unexpected output:" >&2
  printf '%s\n' "$maybe_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_scope_refs.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_scope_refs.cat" "$scope_output" >/dev/null
expect_no_sibling_ll "$scope_output"
scope_stdout="$(normalize_stdout "$scope_output")"
if [[ "$scope_stdout" != "scope" ]]; then
  echo "revised scope-ref native build produced unexpected output: $scope_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_anchor.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_anchor.cat" "$anchor_output" >/dev/null
expect_no_sibling_ll "$anchor_output"
anchor_stdout="$(normalize_stdout "$anchor_output")"
if [[ "$anchor_stdout" != "anchor" ]]; then
  echo "revised anchor native build produced unexpected output: $anchor_stdout" >&2
  exit 1
fi

echo "[build/fail] nested Anchor payload is rejected before native output"
nested_anchor_payload_output="$CWD_TEST_DIR/revise_bad_anchor_nested_payload.exe"
if nested_anchor_payload_diagnostic="$("$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_bad_anchor_nested_payload.cat" "$nested_anchor_payload_output" 2>&1)"; then
  echo "nested Anchor payload unexpectedly built successfully" >&2
  exit 1
fi
if [[ -e "$nested_anchor_payload_output" ]]; then
  echo "nested Anchor payload rejection left a native binary behind: $nested_anchor_payload_output" >&2
  exit 1
fi
if [[ "$nested_anchor_payload_diagnostic" != *'Anchor.new(...) cannot store payload type `Anchor[Int32]` because it contains a nested Anchor'* ]]; then
  echo "nested Anchor payload build did not report the expected sema diagnostic:" >&2
  printf '%s\n' "$nested_anchor_payload_diagnostic" >&2
  exit 1
fi

echo "[build/fail] generic Shape specialization rejects nested Anchor without native output"
nested_anchor_shape_output="$CWD_TEST_DIR/revise_bad_anchor_nested_shape_specialization.exe"
if nested_anchor_shape_diagnostic="$("$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_bad_anchor_nested_shape_specialization.cat" "$nested_anchor_shape_output" 2>&1)"; then
  echo "nested AnchorBox specialization unexpectedly built successfully" >&2
  exit 1
fi
if [[ -e "$nested_anchor_shape_output" ]]; then
  echo "nested AnchorBox specialization rejection left a native binary behind: $nested_anchor_shape_output" >&2
  exit 1
fi
if [[ "$nested_anchor_shape_diagnostic" != *'AnchorBox[Anchor[Int32]]` is unsupported because an Anchor payload cannot contain another Anchor'* ]]; then
  echo "nested AnchorBox specialization build did not report the expected sema diagnostic:" >&2
  printf '%s\n' "$nested_anchor_shape_diagnostic" >&2
  exit 1
fi

echo "[build/fail] Anchor.new rejects nested Anchor inside inferred Shape payload"
nested_anchor_shape_payload_output="$CWD_TEST_DIR/revise_bad_anchor_nested_shape_payload.exe"
if nested_anchor_shape_payload_diagnostic="$("$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_bad_anchor_nested_shape_payload.cat" "$nested_anchor_shape_payload_output" 2>&1)"; then
  echo "Anchor.new with nested Anchor inside a Shape payload unexpectedly built successfully" >&2
  exit 1
fi
if [[ -e "$nested_anchor_shape_payload_output" ]]; then
  echo "nested Anchor Shape payload rejection left a native binary behind: $nested_anchor_shape_payload_output" >&2
  exit 1
fi
if [[ "$nested_anchor_shape_payload_diagnostic" != *'is unsupported because an Anchor payload cannot contain another Anchor'* ]]; then
  echo "nested Anchor Shape payload build did not report the expected sema diagnostic:" >&2
  printf '%s\n' "$nested_anchor_shape_payload_diagnostic" >&2
  exit 1
fi

echo "[build/pass] valid AnchorBox[Str] and Anchor[Int32] specialization"
anchor_box_output="$CWD_TEST_DIR/revise_anchor_box_specialization.exe"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_anchor_box_specialization.cat" "$anchor_box_output" >/dev/null
"$anchor_box_output"

echo "[build/pass] test_native/revise_anchor_choice.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_anchor_choice.cat" "$anchor_choice_output" >/dev/null
expect_no_sibling_ll "$anchor_choice_output"
anchor_choice_stdout="$(normalize_stdout "$anchor_choice_output")"
expected_anchor_choice_stdout=$'choice\nnone'
if [[ "$anchor_choice_stdout" != "$expected_anchor_choice_stdout" ]]; then
  echo "revised anchor-choice native build produced unexpected output:" >&2
  printf '%s\n' "$anchor_choice_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_view_shape_scope.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_view_shape_scope.cat" "$view_shape_output" >/dev/null
expect_no_sibling_ll "$view_shape_output"
view_shape_stdout="$(normalize_stdout "$view_shape_output")"
if [[ "$view_shape_stdout" != "hello" ]]; then
  echo "revised view-shape native build produced unexpected output: $view_shape_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_scoped_type_propagation.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_scoped_type_propagation.cat" "$scoped_type_output" >/dev/null
expect_no_sibling_ll "$scoped_type_output"
scoped_type_stdout="$(normalize_stdout "$scoped_type_output")"
if [[ "$scoped_type_stdout" != "alpha" ]]; then
  echo "scoped-type native build produced unexpected output: $scoped_type_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_scoped_workspace"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_scoped_workspace" "$scoped_workspace_output" >/dev/null
expect_no_sibling_ll "$scoped_workspace_output"
scoped_workspace_stdout="$(normalize_stdout "$scoped_workspace_output")"
if [[ "$scoped_workspace_stdout" != "workspace" ]]; then
  echo "scoped workspace native build produced unexpected output: $scoped_workspace_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_nested_scoped_generic.cat"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_nested_scoped_generic.cat" "$nested_scoped_output" >/dev/null
expect_no_sibling_ll "$nested_scoped_output"
nested_scoped_stdout="$(normalize_stdout "$nested_scoped_output")"
if [[ "$nested_scoped_stdout" != "alpha" ]]; then
  echo "nested scoped generic native build produced unexpected output: $nested_scoped_stdout" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_nested_scoped_workspace"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_nested_scoped_workspace" "$nested_scoped_workspace_output" >/dev/null
expect_no_sibling_ll "$nested_scoped_workspace_output"
nested_scoped_workspace_stdout="$(normalize_stdout "$nested_scoped_workspace_output")"
if [[ "$nested_scoped_workspace_stdout" != "workspace" ]]; then
  echo "nested scoped generic workspace native build produced unexpected output: $nested_scoped_workspace_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_builtin_methods.cat"
builtin_methods_output="$ARTIFACT_DIR/revise_builtin_methods.exe"
rm -f "$builtin_methods_output"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_builtin_methods.cat" "$builtin_methods_output" >/dev/null
expect_no_sibling_ll "$builtin_methods_output"
"$builtin_methods_output" >/dev/null 2>&1 || exit_code="$?"
exit_code="${exit_code:-0}"
if [[ "$exit_code" != "0" ]]; then
  echo "revised builtin-methods native build produced unexpected exit code: $exit_code" >&2
  exit 1
fi

echo "[build/pass] test_frontend/revise_str_search_methods.cat"
str_search_output="$ARTIFACT_DIR/revise_str_search_methods.exe"
rm -f "$str_search_output" "${str_search_output%.exe}.ll"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_str_search_methods.cat" "$str_search_output" >/dev/null
expect_no_sibling_ll "$str_search_output"
str_search_stdout="$(normalize_stdout "$str_search_output")"
if [[ "$str_search_stdout" != "str-search-ok" ]]; then
  echo "Str search native output was unexpected: $str_search_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_implements.cat"
implements_output="$ARTIFACT_DIR/revise_implements.exe"
rm -f "$implements_output" "${implements_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_implements.cat" "$implements_output" >/dev/null
expect_no_sibling_ll "$implements_output"
implements_stdout="$(normalize_stdout "$implements_output")"
if [[ "$implements_stdout" != "localhost" ]]; then
  echo "revised implements native output was unexpected: $implements_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_implements_advanced.cat"
implements_adv_output="$ARTIFACT_DIR/revise_implements_advanced.exe"
rm -f "$implements_adv_output" "${implements_adv_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_implements_advanced.cat" "$implements_adv_output" >/dev/null
expect_no_sibling_ll "$implements_adv_output"
implements_adv_stdout="$(normalize_stdout "$implements_adv_output")"
if [[ "$implements_adv_stdout" != "24" ]]; then
  echo "revised implements advanced native output was unexpected: $implements_adv_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_typepath_associated.cat"
typepath_assoc_output="$ARTIFACT_DIR/revise_typepath_associated.exe"
rm -f "$typepath_assoc_output" "${typepath_assoc_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_typepath_associated.cat" "$typepath_assoc_output" >/dev/null
expect_no_sibling_ll "$typepath_assoc_output"
typepath_assoc_stdout="$(normalize_stdout "$typepath_assoc_output")"
if [[ "$typepath_assoc_stdout" != "7" ]]; then
  echo "revised typepath associated native output was unexpected: $typepath_assoc_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_bare_name_guards.cat"
bare_name_guards_output="$ARTIFACT_DIR/revise_bare_name_guards.exe"
rm -f "$bare_name_guards_output" "${bare_name_guards_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_bare_name_guards.cat" "$bare_name_guards_output" >/dev/null
expect_no_sibling_ll "$bare_name_guards_output"
bare_name_guards_stdout="$(normalize_stdout "$bare_name_guards_output")"
if [[ "$bare_name_guards_stdout" != $'1\n7\n7\n5\n42' ]]; then
  echo "revised bare-name guards native output was unexpected: $bare_name_guards_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_static.cat"
static_output="$ARTIFACT_DIR/revise_static.exe"
rm -f "$static_output" "${static_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_static.cat" "$static_output" >/dev/null
expect_no_sibling_ll "$static_output"
static_stdout="$(normalize_stdout "$static_output")"
if [[ "$static_stdout" != $'1.0.0\n1.0.0\nstable\ntrue' ]]; then
  echo "revised static native output was unexpected: $static_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_contract.cat"
contract_output="$ARTIFACT_DIR/revise_contract.exe"
rm -f "$contract_output" "${contract_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_contract.cat" "$contract_output" >/dev/null
expect_no_sibling_ll "$contract_output"
contract_stdout="$(normalize_stdout "$contract_output")"
if [[ "$contract_stdout" != $'30\n40' ]]; then
  echo "revised contract native output was unexpected: $contract_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_arena.cat"
arena_output="$ARTIFACT_DIR/revise_arena.exe"
rm -f "$arena_output" "${arena_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_arena.cat" "$arena_output" >/dev/null
expect_no_sibling_ll "$arena_output"
arena_stdout="$(normalize_stdout "$arena_output")"
if [[ "$arena_stdout" != $'100\n200\n300' ]]; then
  echo "revised arena native output was unexpected: $arena_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_arena_heap.cat"
arena_heap_output="$ARTIFACT_DIR/revise_arena_heap.exe"
rm -f "$arena_heap_output" "${arena_heap_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_arena_heap.cat" "$arena_heap_output" >/dev/null
expect_no_sibling_ll "$arena_heap_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_arena_heap.cat" > "${arena_heap_output%.exe}.ll"
arena_heap_stdout="$(normalize_stdout "$arena_heap_output")"
if [[ "$arena_heap_stdout" != $'100\n101\n111\nreset-done\n333\n444\n555\n666\n777\n7\n42\n7\n10\n20\n30\n123\ntrue\n65\n3.5\n1\n170141183460469231731687303715884105727\n1000\n199990000\narena-heap-ok' ]]; then
  echo "revised arena heap native output was unexpected: $arena_heap_stdout" >&2
  exit 1
fi
# Leak proof: every Arena (including the shape-field one) is freed.
arena_heap_sanitized="$CWD_TEST_DIR/revise_arena_heap_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/arena_heap_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] arena heap ownership cleanup"
  sanitizer_relink "${arena_heap_output%.exe}.ll" "$arena_heap_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$arena_heap_sanitized" > "$CWD_TEST_DIR/revise_arena_heap_sanitized.out"
  arena_heap_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_arena_heap_sanitized.out")"
  if [[ "$arena_heap_sanitized_stdout" != "$arena_heap_stdout" ]]; then
    echo "sanitized arena heap output was unexpected:" >&2
    printf '%s\n' "$arena_heap_sanitized_stdout" >&2
    exit 1
  fi
elif [[ "${OS:-}" == "Windows_NT" || "${OSTYPE:-}" == msys* || "${OSTYPE:-}" == cygwin* ]]; then
  echo "[asan/ubsan/lsan/skip] sanitizer runtimes are unavailable on Windows"
else
  echo "sanitizer runtimes are required for arena heap on this platform" >&2
  exit 1
fi

# Arena final: ArenaError pick cases, recursive Arena[Node]/Anchor
# drop, Id[T] in Array/Vec/Span. The sanitizer relink is the
# exactly-once proof for the recursive drop and Vec[Id[T]] buffer.
arena_final_dir="$CLAW_DIR/compiler/claw_tests/semantic/fixtures/arena_final"
for arena_case in error_cases recursive_drop id_collections; do
  echo "[build/pass] arena_final/revise_arena_final_${arena_case}.cat"
  arena_case_output="$ARTIFACT_DIR/revise_arena_final_${arena_case}.exe"
  rm -f "$arena_case_output" "${arena_case_output%.exe}.ll"
  "$CLAW_EXE" build \
    "$arena_final_dir/revise_arena_final_${arena_case}.cat" \
    "$arena_case_output" >/dev/null
  expect_no_sibling_ll "$arena_case_output"
  # IR for the relink/grep below is on demand via claw llvm.
  "$CLAW_EXE" llvm "$arena_final_dir/revise_arena_final_${arena_case}.cat" > "${arena_case_output%.exe}.ll"
  arena_case_stdout="$(normalize_stdout "$arena_case_output")"
  case "$arena_case" in
    error_cases)
      arena_case_expected=$'10\n2\nforeign-mut\nstale\n1\n30' ;;
    recursive_drop)
      arena_case_expected=$'grandchild\nfirst\nsecond\nparent\nsibling\n2\n0\nfresh' ;;
    id_collections)
      arena_case_expected=$'10\n30\nsame\n0\n10\n1\n30\n40\n30\n3\n30\n30\n30\n20\n30\n3\n20\n30\n20\n30\n0\ntrue\n2\n30\n30\n10' ;;
  esac
  if [[ "$arena_case_stdout" != "$arena_case_expected" ]]; then
    echo "arena_final ${arena_case} native output was unexpected: $arena_case_stdout" >&2
    exit 1
  fi
  arena_case_sanitized="$CWD_TEST_DIR/revise_arena_final_${arena_case}_sanitized"
  if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/arena_final_sanitizer_probe" >/dev/null 2>&1; then
    echo "[asan/ubsan/lsan/pass] arena_final ${arena_case} ownership cleanup"
    sanitizer_relink "${arena_case_output%.exe}.ll" "$arena_case_sanitized" -fsanitize=address,undefined,leak
    ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
    UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
    LSAN_OPTIONS=exitcode=23 \
      "$arena_case_sanitized" > "$CWD_TEST_DIR/revise_arena_final_${arena_case}_sanitized.out"
    arena_case_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_arena_final_${arena_case}_sanitized.out")"
    if [[ "$arena_case_sanitized_stdout" != "$arena_case_expected" ]]; then
      echo "sanitized arena_final ${arena_case} output was unexpected:" >&2
      printf '%s\n' "$arena_case_sanitized_stdout" >&2
      exit 1
    fi
  elif [[ "${OS:-}" == "Windows_NT" || "${OSTYPE:-}" == msys* || "${OSTYPE:-}" == cygwin* ]]; then
    echo "[asan/ubsan/lsan/skip] sanitizer runtimes are unavailable on Windows"
  else
    echo "sanitizer runtimes are required for arena_final ${arena_case} on this platform" >&2
    exit 1
  fi
done

echo "[build/pass] test_native/revise_operator_overload.cat"
op_output="$ARTIFACT_DIR/revise_operator_overload.exe"
rm -f "$op_output" "${op_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_operator_overload.cat" "$op_output" >/dev/null
expect_no_sibling_ll "$op_output"
op_stdout="$(normalize_stdout "$op_output")"
if [[ "$op_stdout" != $'15\n35\nfalse\ntrue\n17\n38' ]]; then
  echo "revised operator overload native output was unexpected: $op_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_operator_groups_ab.cat"
operator_groups_output="$ARTIFACT_DIR/revise_operator_groups_ab.exe"
rm -f "$operator_groups_output" "${operator_groups_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_operator_groups_ab.cat" "$operator_groups_output" >/dev/null
expect_no_sibling_ll "$operator_groups_output"
operator_groups_stdout="$(normalize_stdout "$operator_groups_output")"
if [[ "$operator_groups_stdout" != $'-2\n-2\n5\n4\n14\ntrue\n5\ntrue\n99\n99\ntrue\nfalse\ntrue\nfalse\ntrue' ]]; then
  echo "operator A-B native output was unexpected: $operator_groups_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_operator_short_circuit_ownership.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_operator_short_circuit_ownership.cat" "$short_circuit_ownership_output" >/dev/null
expect_no_sibling_ll "$short_circuit_ownership_output"
short_circuit_ownership_stdout="$(normalize_stdout "$short_circuit_ownership_output")"
if [[ "$short_circuit_ownership_stdout" != "held" ]]; then
  echo "short-circuit ownership native output was unexpected: $short_circuit_ownership_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_float64_unary_negation.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_float64_unary_negation.cat" "$float_unary_output" >/dev/null
expect_no_sibling_ll "$float_unary_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_float64_unary_negation.cat" > "${float_unary_output%.exe}.ll"
if ! grep -q 'fneg double' "${float_unary_output%.exe}.ll" || ! grep -q 'fneg float' "${float_unary_output%.exe}.ll"; then
  echo "Float32/Float64 unary-minus LLVM IR did not contain fneg for both types" >&2
  exit 1
fi
float_unary_stdout="$(normalize_stdout "$float_unary_output")"
if [[ "$float_unary_stdout" != $'1\n-0\n0\n-0\n0' ]]; then
  echo "Float32/Float64 unary-negation or signed-zero native output was unexpected: $float_unary_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_float_nan_cast_char_from.cat"
nan_cast_output="$ARTIFACT_DIR/revise_float_nan_cast_char_from.exe"
rm -f "$nan_cast_output" "${nan_cast_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_float_nan_cast_char_from.cat" "$nan_cast_output" >/dev/null
expect_no_sibling_ll "$nan_cast_output"
nan_cast_stdout="$(normalize_stdout "$nan_cast_output")"
if [[ "$nan_cast_stdout" != $'false\ntrue\nfalse\ntrue\n255\n127\n0\n-128\n0\n9223372036854775807\n0\n4294967295\n1000000000000000019884624838656\n1000000000000000019884624838656\n65535\n97\nnone\nnone\n1114111\nnone\n98' ]]; then
  echo "NaN/cast/Char.from native output was unexpected: $nan_cast_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_method_field_same_name.cat"
method_field_output="$ARTIFACT_DIR/revise_method_field_same_name.exe"
rm -f "$method_field_output" "${method_field_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_method_field_same_name.cat" "$method_field_output" >/dev/null
expect_no_sibling_ll "$method_field_output"
method_field_stdout="$(normalize_stdout "$method_field_output")"
if [[ "$method_field_stdout" != $'1\n99' ]]; then
  echo "field/method same-name native output was unexpected: $method_field_stdout" >&2
  exit 1
fi

# Vec.span fixture lives with the semantic fixtures (no constructible
# Vec value in it); the constructible slice is revise_vec_literal.cat.
echo "[build/pass] test_frontend/revise_vec_span_legacy.cat"
vec_span_output="$ARTIFACT_DIR/revise_vec_span_legacy.exe"
rm -f "$vec_span_output" "${vec_span_output%.exe}.ll"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_vec_span_legacy.cat" "$vec_span_output" >/dev/null
expect_no_sibling_ll "$vec_span_output"
vec_span_stdout="$(normalize_stdout "$vec_span_output")"
if [[ "$vec_span_stdout" != "1" ]]; then
  echo "Vec.span legacy native output was unexpected: $vec_span_stdout" >&2
  exit 1
fi

# Span range views (PRD section 22 point 4) on the default backend:
# span(a, b)/try_span(a, b) exact stdout, writable span reaches owner.
echo "[build/pass] span range views on the default backend"
span_range_output="$ARTIFACT_DIR/revise_span_range.exe"
rm -f "$span_range_output" "${span_range_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_span_range.cat" "$span_range_output" >/dev/null
expect_no_sibling_ll "$span_range_output"
span_range_stdout="$(normalize_stdout "$span_range_output")"
if [[ "$span_range_stdout" != $'3\n20\n40\n90\n0\ntrue\n50\n7\n5\n-2\n-3\n0' ]]; then
  echo "span range native output was unexpected: $span_range_stdout" >&2
  exit 1
fi
span_range_mutable_output="$ARTIFACT_DIR/revise_span_range_mutable.exe"
rm -f "$span_range_mutable_output" "${span_range_mutable_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_span_range_mutable.cat" "$span_range_mutable_output" >/dev/null
expect_no_sibling_ll "$span_range_mutable_output"
span_range_mutable_stdout="$(normalize_stdout "$span_range_mutable_output")"
if [[ "$span_range_mutable_stdout" != $'20\n13\n6' ]]; then
  echo "span range mutable native output was unexpected: $span_range_mutable_stdout" >&2
  exit 1
fi

echo "[build/pass] vec literal plain Int32/UInt8 slice on the default backend"
vec_literal_output="$ARTIFACT_DIR/revise_vec_literal.exe"
vec_literal_ll="${vec_literal_output%.exe}.ll"
rm -f "$vec_literal_output" "$vec_literal_ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_vec_literal.cat" "$vec_literal_output" >/dev/null
expect_no_sibling_ll "$vec_literal_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_vec_literal.cat" > "$vec_literal_ll"
vec_literal_stdout="$(normalize_stdout "$vec_literal_output")"
expected_vec_literal_stdout=$'1\n2\n3\n3\n3\nfalse\n10\n30\n60\n3\n20\n60\n0\n0\ntrue\n0\n0\n3\n7\n9\n4\n5\n42\n0\n18\n2\n12\n3\n2\n41\n2\n1\n2\n3\n3'
if [[ "$vec_literal_stdout" != "$expected_vec_literal_stdout" ]]; then
  echo "vec literal native output was unexpected:" >&2
  printf '%s\n' "$vec_literal_stdout" >&2
  exit 1
fi

vec_literal_oob_output="$ARTIFACT_DIR/revise_vec_literal_oob.exe"
rm -f "$vec_literal_oob_output" "${vec_literal_oob_output%.exe}.ll"
echo "[defect/pass] vec indexing traps when index equals length"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_vec_literal_oob.cat" "$vec_literal_oob_output" >/dev/null
expect_no_sibling_ll "$vec_literal_oob_output"
if "$vec_literal_oob_output" >/dev/null 2>&1; then
  echo "expected vec index==len defect, but execution succeeded" >&2
  exit 1
fi

if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/vec_literal_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] vec literal allocation, move and drop behavior"
  vec_literal_sanitized="$CWD_TEST_DIR/revise_vec_literal_sanitized"
  sanitizer_relink "$vec_literal_ll" "$vec_literal_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$vec_literal_sanitized" > "$CWD_TEST_DIR/revise_vec_literal_sanitized.out"
  vec_literal_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_vec_literal_sanitized.out")"
  if [[ "$vec_literal_sanitized_stdout" != "$expected_vec_literal_stdout" ]]; then
    echo "sanitized vec literal output was unexpected" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for vec literal"
fi

echo "[build/pass] vec plain scalar elements on the default backend"
vec_scalars_output="$ARTIFACT_DIR/revise_vec_plain_scalars.exe"
rm -f "$vec_scalars_output" "${vec_scalars_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_vec_plain_scalars.cat" "$vec_scalars_output" >/dev/null
expect_no_sibling_ll "$vec_scalars_output"
vec_scalars_stdout="$(normalize_stdout "$vec_scalars_output")"
expected_vec_scalars_stdout=$'3\n3\n10000000000\n10000000014\n7\n10000000014\n4\n3\n0.25\n4\n4\ntrue\nfalse\n2\ntrue\n97\n122\n97\n98\n122\n1\n18446744073709551615\n1\n170141183460469231731687303715884105727\n-1\n4\n42\n19\n4'
if [[ "$vec_scalars_stdout" != "$expected_vec_scalars_stdout" ]]; then
  echo "vec plain scalars native output was unexpected:" >&2
  printf '%s\n' "$vec_scalars_stdout" >&2
  exit 1
fi

echo "[build/pass] span float64 index and vec len parameter forms on the default backend"
span_vec_param_output="$ARTIFACT_DIR/revise_span_float64_vec_len_param.exe"
rm -f "$span_vec_param_output" "${span_vec_param_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_span_float64_vec_len_param.cat" "$span_vec_param_output" >/dev/null
expect_no_sibling_ll "$span_vec_param_output"
span_vec_param_stdout="$(normalize_stdout "$span_vec_param_output")"
if [[ "$span_vec_param_stdout" != $'3.75\n0.25\n1.5\n3\n2.25\n0.25\n6\n3\n2\n4\n0\n3\n2.5\n2.5\n2.5' ]]; then
  echo "span float64/vec len parameter native output was unexpected: $span_vec_param_stdout" >&2
  exit 1
fi

echo "[build/pass] borrowed nested field reads on the default backend"
borrowed_nested_output="$ARTIFACT_DIR/revise_borrowed_nested_field.exe"
rm -f "$borrowed_nested_output" "${borrowed_nested_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_borrowed_nested_field.cat" "$borrowed_nested_output" >/dev/null
expect_no_sibling_ll "$borrowed_nested_output"
borrowed_nested_stdout="$(normalize_stdout "$borrowed_nested_output")"
if [[ "$borrowed_nested_stdout" != $'7\n8\n42\nleft\nleft\n5\n20\n2\n15\n3\n30\n7\nright\n9' ]]; then
  echo "borrowed nested field native output was unexpected: $borrowed_nested_stdout" >&2
  exit 1
fi

echo "[build/pass] auto-deref plain scalar through ref and ref mut on the default backend"
auto_deref_output="$ARTIFACT_DIR/revise_auto_deref_native.exe"
rm -f "$auto_deref_output" "${auto_deref_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_auto_deref_native.cat" "$auto_deref_output" >/dev/null
expect_no_sibling_ll "$auto_deref_output"
auto_deref_stdout="$(normalize_stdout "$auto_deref_output")"
if [[ "$auto_deref_stdout" != $'52\n11\n10\n1' ]]; then
  echo "auto-deref native output was unexpected: $auto_deref_stdout" >&2
  exit 1
fi

echo "[build/pass] definite assignment of uninitialized vars on the default backend"
uninit_output="$ARTIFACT_DIR/revise_uninit_native.exe"
rm -f "$uninit_output" "${uninit_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_uninit_native.cat" "$uninit_output" >/dev/null
expect_no_sibling_ll "$uninit_output"
uninit_stdout="$(normalize_stdout "$uninit_output")"
if [[ "$uninit_stdout" != $'42\n3\n3\n10\n5\n1\n1\n6\n2\n6\n2\n4\n4\n4\n3\n3\n5\n4\n5\n5' ]]; then
  echo "uninitialized definite-assignment native output was unexpected: $uninit_stdout" >&2
  exit 1
fi

echo "[build/pass] definite assignment around short-circuit operators on the default backend"
uninit_short_circuit_output="$ARTIFACT_DIR/revise_uninit_short_circuit_native.exe"
rm -f "$uninit_short_circuit_output" "${uninit_short_circuit_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_uninit_short_circuit_native.cat" "$uninit_short_circuit_output" >/dev/null
expect_no_sibling_ll "$uninit_short_circuit_output"
uninit_short_circuit_stdout="$(normalize_stdout "$uninit_short_circuit_output")"
if [[ "$uninit_short_circuit_stdout" != $'true\n1\nfalse\n2\ntrue\n3\nfalse\n4\ntrue\n5\ntrue\n6\ntrue\n9\ntrue\n10\ntrue\nfalse\ntrue\nfalse\ntrue\nfinal\nfalse\nfinal\ntrue\n15\nfalse\n15' ]]; then
  echo "short-circuit definite-assignment native output was unexpected: $uninit_short_circuit_stdout" >&2
  exit 1
fi

echo "[build/pass] owned aggregate reassigned from an if/pick expression on the default backend"
assign_if_expr_output="$ARTIFACT_DIR/revise_assign_if_expr_owned_native.exe"
rm -f "$assign_if_expr_output" "${assign_if_expr_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_assign_if_expr_owned_native.cat" "$assign_if_expr_output" >/dev/null
expect_no_sibling_ll "$assign_if_expr_output"
assign_if_expr_stdout="$(normalize_stdout "$assign_if_expr_output")"
if [[ "$assign_if_expr_stdout" != $'5\n0\n5\n6\nhello\n1\nx\n2\n8\n0' ]]; then
  echo "assign if-expr owned native output was unexpected: $assign_if_expr_stdout" >&2
  exit 1
fi

echo "[build/pass] span returned from a ref Vec parameter on the default backend"
vec_span_return_output="$ARTIFACT_DIR/revise_vec_span_return.exe"
rm -f "$vec_span_return_output" "${vec_span_return_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_vec_span_return.cat" "$vec_span_return_output" >/dev/null
expect_no_sibling_ll "$vec_span_return_output"
vec_span_return_stdout="$(normalize_stdout "$vec_span_return_output")"
if [[ "$vec_span_return_stdout" != $'1\n3\n3\n6' ]]; then
  echo "vec span return native output was unexpected: $vec_span_return_stdout" >&2
  exit 1
fi

echo "[build/pass] vec push/pop/try_push growth on the default backend"
vec_push_pop_output="$ARTIFACT_DIR/revise_vec_push_pop.exe"
vec_push_pop_ll="${vec_push_pop_output%.exe}.ll"
rm -f "$vec_push_pop_output" "$vec_push_pop_ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_vec_push_pop.cat" "$vec_push_pop_output" >/dev/null
expect_no_sibling_ll "$vec_push_pop_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_vec_push_pop.cat" > "$vec_push_pop_ll"
vec_push_pop_stdout="$(normalize_stdout "$vec_push_pop_output")"
expected_vec_push_pop_stdout=$'0\ntrue\n10\ntrue\n1\n10\n55\n10\n9\n8\n99\nstored\n10\n100\n7\nempty\n0\n8\n2\n250\n4\n4\n10000000005\n5\n3.75\n2.25\n3\n1000\n2\n2\n2\n3\n6\n3\n2\n2\n20\n20\n1\n10'
if [[ "$vec_push_pop_stdout" != "$expected_vec_push_pop_stdout" ]]; then
  echo "vec push/pop native output was unexpected:" >&2
  printf '%s\n' "$vec_push_pop_stdout" >&2
  exit 1
fi

if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/vec_push_pop_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] vec growth reallocation, pop and drop behavior"
  vec_push_pop_sanitized="$CWD_TEST_DIR/revise_vec_push_pop_sanitized"
  sanitizer_relink "$vec_push_pop_ll" "$vec_push_pop_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$vec_push_pop_sanitized" > "$CWD_TEST_DIR/revise_vec_push_pop_sanitized.out"
  vec_push_pop_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_vec_push_pop_sanitized.out")"
  if [[ "$vec_push_pop_sanitized_stdout" != "$expected_vec_push_pop_stdout" ]]; then
    echo "sanitized vec push/pop output was unexpected" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for vec push/pop"
fi

echo "[build/pass] bitwise/is/annotation native fixture on the default backend"
bitwise_is_output="$ARTIFACT_DIR/revise_bitwise_is_annotation.exe"
bitwise_is_ll="${bitwise_is_output%.exe}.ll"
rm -f "$bitwise_is_output" "$bitwise_is_ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_bitwise_is_annotation.cat" "$bitwise_is_output" >/dev/null
expect_no_sibling_ll "$bitwise_is_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_bitwise_is_annotation.cat" > "$bitwise_is_ll"
bitwise_is_stdout="$(normalize_stdout "$bitwise_is_output")"
expected_bitwise_is_stdout=$'8\n14\n6\n-13\n48\n3\n-4\n134217728\n1\n16\ntrue\nfalse\nfalse\n6'
if [[ "$bitwise_is_stdout" != "$expected_bitwise_is_stdout" ]]; then
  echo "bitwise/is/annotation native output was unexpected:" >&2
  printf '%s\n' "$bitwise_is_stdout" >&2
  exit 1
fi

if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/bitwise_is_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] bitwise/is/annotation native fixture"
  bitwise_is_sanitized="$CWD_TEST_DIR/revise_bitwise_is_annotation_sanitized"
  sanitizer_relink "$bitwise_is_ll" "$bitwise_is_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$bitwise_is_sanitized" > "$CWD_TEST_DIR/revise_bitwise_is_annotation_sanitized.out"
  bitwise_is_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_bitwise_is_annotation_sanitized.out")"
  if [[ "$bitwise_is_sanitized_stdout" != "$expected_bitwise_is_stdout" ]]; then
    echo "sanitized bitwise/is/annotation output was unexpected" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for bitwise/is/annotation"
fi

echo "[build/pass] test_native/revise_int32_min_literal.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_int32_min_literal.cat" "$int32_min_output" >/dev/null
expect_no_sibling_ll "$int32_min_output"
int32_min_stdout="$(normalize_stdout "$int32_min_output")"
if [[ "$int32_min_stdout" != "-2147483648" ]]; then
  echo "Int32 minimum native output was unexpected: $int32_min_stdout" >&2
  exit 1
fi

echo "[build/pass] compiler locates bundled runtime outside repository working directory"
(
  cd -- "$CWD_TEST_DIR"
  # Keep the working directory outside the repo; keep output paths on the stable artifact tree.
  cwd_independent_output="$ARTIFACT_DIR/revise_cwd_independent.exe"
  "$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_single_file.cat" "$cwd_independent_output" >/dev/null
  expect_no_sibling_ll "$cwd_independent_output"
  cwd_independent_stdout="$(normalize_stdout "$cwd_independent_output")"
  if [[ "$cwd_independent_stdout" != "3" ]]; then
    echo "native build from an unrelated working directory produced unexpected output: $cwd_independent_stdout" >&2
    exit 1
  fi
)

echo "[build/pass] test_native/revise_exit_code.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_exit_code.cat" "$exit_code_output" >/dev/null
expect_no_sibling_ll "$exit_code_output"
"$exit_code_output" >/dev/null 2>&1 || exit_code="$?"
exit_code="${exit_code:-0}"
if [[ "$exit_code" != "7" ]]; then
  echo "revised exit-code native build produced unexpected process exit code: $exit_code" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_operator_index_compound.cat"
index_compound_output="$ARTIFACT_DIR/revise_operator_index_compound.exe"
index_compound_ll="${index_compound_output%.exe}.ll"
index_compound_failure_log="$CWD_TEST_DIR/revise_operator_index_compound-oob.log"
rm -f "$index_compound_output" "$index_compound_ll"
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_operator_index_compound.cat" >"$index_compound_ll"
if ! grep -q 'index.bounds_fail' "$index_compound_ll"; then
  echo "index LLVM IR did not contain the bounds-failure path" >&2
  exit 1
fi
index_call_count="$(grep -c 'call i64 @"revise_operator_index_compound::next_index"()' "$index_compound_ll" || true)"
if [[ "$index_call_count" != "1" ]]; then
  echo "compound index expression should call next_index exactly once; found $index_call_count calls" >&2
  exit 1
fi
if grep -Fq 'target triple = "x86_64-w64-windows-gnu"' "$index_compound_ll"; then
  if ! grep -Fq 'define i32 @"revise_operator_index_compound::update"(ptr %arg.values.addr)' "$index_compound_ll" ||
     ! grep -Fq 'define i32 @"revise_operator_index_compound::forward_update"(ptr %arg.values.addr)' "$index_compound_ll" ||
     ! grep -Fq 'call i32 @"revise_operator_index_compound::update"(ptr %arg.values.addr)' "$index_compound_ll" ||
     ! grep -Fq 'define i64 @"revise_operator_index_compound::text_length"(ptr %arg.text.addr)' "$index_compound_ll" ||
     ! grep -Fq 'define i64 @"revise_operator_index_compound::forward_text_length"(ptr %arg.text.addr)' "$index_compound_ll" ||
     ! grep -Fq 'call i64 @"revise_operator_index_compound::text_length"(ptr %arg.text.addr)' "$index_compound_ll"; then
    echo "Win64 borrowed Str/Span ABI must use pointer parameters for both callee definitions and direct calls" >&2
    exit 1
  fi
elif grep -Fq 'target triple = "x86_64-unknown-linux-gnu"' "$index_compound_ll"; then
  if ! grep -Fq 'define i32 @"revise_operator_index_compound::update"(%claw.slice %arg.values)' "$index_compound_ll" ||
     ! grep -Fq 'call i32 @"revise_operator_index_compound::update"(%claw.slice %arg.values)' "$index_compound_ll" ||
     ! grep -Fq 'define i64 @"revise_operator_index_compound::text_length"(%claw.slice %arg.text)' "$index_compound_ll" ||
     ! grep -Fq 'define i64 @"revise_operator_index_compound::forward_text_length"(%claw.slice %arg.text)' "$index_compound_ll" ||
     ! grep -Fq 'call i64 @"revise_operator_index_compound::text_length"(%claw.slice %arg.text)' "$index_compound_ll"; then
    echo "SysV x64 borrowed Str/Span ABI must retain direct aggregate parameters and calls" >&2
    exit 1
  fi
else
  target_triple="$(sed -n 's/^target triple = \"\(.*\)\"$/\1/p' "$index_compound_ll")"
  printf '[abi/skip] no explicit borrowed Str/Span signature assertion for target %s\n' "${target_triple:-unknown}"
fi
"$RELINK_CLANG" -Wno-override-module \
  "$index_compound_ll" \
  "$RUNTIME_IR" \
  "$NATIVE_FIXTURE_DIR/revise_operator_index_compound_harness.c" \
  -o "$index_compound_output"
index_compound_stdout="$(normalize_stdout "$index_compound_output")"
if [[ "$index_compound_stdout" != $'9\n42\n42\n3' ]]; then
  echo "index-compound native output was unexpected: $index_compound_stdout" >&2
  exit 1
fi
ulimit -c 0
if "$index_compound_output" out-of-bounds >"$index_compound_failure_log" 2>&1; then
  echo "native index access beyond Span length unexpectedly succeeded" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_operator_str_index_read.cat"
str_index_output="$ARTIFACT_DIR/revise_operator_str_index_read.exe"
rm -f "$str_index_output" "${str_index_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_operator_str_index_read.cat" "$str_index_output" >/dev/null
expect_no_sibling_ll "$str_index_output"
str_index_ll="${str_index_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_operator_str_index_read.cat" > "$str_index_ll"
# Byte-position methods are not part of Cat (2026-12-20); the
# fixture walks bytes with scan, which loads each UInt8.
if ! grep -q 'load i8' "$str_index_ll"; then
  echo "Str scan LLVM IR did not contain a byte load" >&2
  exit 1
fi
str_index_stdout="$(normalize_stdout "$str_index_output")"
if [[ "$str_index_stdout" != "66" ]]; then
  echo "Str scan native output was unexpected: $str_index_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_if_pick_values.cat"
if_pick_values_output="$ARTIFACT_DIR/revise_if_pick_values.exe"
rm -f "$if_pick_values_output" "${if_pick_values_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_if_pick_values.cat" "$if_pick_values_output" >/dev/null
expect_no_sibling_ll "$if_pick_values_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_if_pick_values.cat" > "${if_pick_values_output%.exe}.ll"
if_pick_values_stdout="$(normalize_stdout "$if_pick_values_output")"
expected_if_pick_values_stdout=$'11\n22\n33\n44\n55\n77\n101\n202\n303\n404\n505\n606\n0\n-1\ninner\nouter'
if [[ "$if_pick_values_stdout" != "$expected_if_pick_values_stdout" ]]; then
  echo "if/pick value native output was unexpected: $if_pick_values_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_inline_value_composition.cat"
inline_value_composition_output="$ARTIFACT_DIR/revise_inline_value_composition.exe"
rm -f "$inline_value_composition_output" "${inline_value_composition_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_inline_value_composition.cat" "$inline_value_composition_output" >/dev/null
expect_no_sibling_ll "$inline_value_composition_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_inline_value_composition.cat" > "${inline_value_composition_output%.exe}.ll"
if grep -Eq 'println\.void|void \(void\)' "${inline_value_composition_output%.exe}.ll"; then
  echo "inline value composition emitted a malformed void println declaration or call" >&2
  exit 1
fi
inline_value_composition_stdout="$(normalize_stdout "$inline_value_composition_output")"
expected_inline_value_composition_stdout=$'1\n3\n5\n40\n7\n8\n9\n109\n10\n110\n11\n13\n120\nmark\n21\nif-owned-left\n1\npick-owned-left\n1\npick-owned-right\n1\nborrowed-left\nborrowed-right\nowned-right'
expected_inline_value_composition_stdout+=$'\n2\n3\n14\nmark\n2\n33\n7\n15\nmark\n4\ndirect-borrow-left\ndirect-consume-left\n1\ndirect-if-left\n1\ndirect-borrow-right\ndirect-consume-right\n1\ndirect-if-right\n1\n31\n5\nprint-if-pick'
expected_inline_value_composition_stdout+=$'\n5\n17\n9\n17'
expected_inline_value_composition_stdout+=$'\n42\n1.5\n3.5\n23\n23'
expected_inline_value_composition_stdout+=$'\n24\n1.5\n4.5'
expected_inline_value_composition_stdout+=$'\n7.5'
if [[ "$inline_value_composition_stdout" != "$expected_inline_value_composition_stdout" ]]; then
  echo "inline value composition native output was unexpected:" >&2
  printf '%s\n' "$inline_value_composition_stdout" >&2
  exit 1
fi
inline_value_composition_sanitized="$CWD_TEST_DIR/revise_inline_value_composition_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/inline_value_composition_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] inline value composition native output and ownership cleanup"
  sanitizer_relink "${inline_value_composition_output%.exe}.ll" "$inline_value_composition_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$inline_value_composition_sanitized" > "$CWD_TEST_DIR/revise_inline_value_composition_sanitized.out"
  inline_value_composition_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_inline_value_composition_sanitized.out")"
  if [[ "$inline_value_composition_sanitized_stdout" != "$expected_inline_value_composition_stdout" ]]; then
    echo "sanitized inline value composition output was unexpected:" >&2
    printf '%s\n' "$inline_value_composition_sanitized_stdout" >&2
    exit 1
  fi
elif [[ "${OS:-}" == "Windows_NT" || "${OSTYPE:-}" == msys* || "${OSTYPE:-}" == cygwin* ]]; then
  echo "[asan/ubsan/lsan/skip] sanitizer runtimes are unavailable on Windows"
else
  echo "sanitizer runtimes are required for inline value composition on this platform" >&2
  exit 1
fi

if_pick_values_asan="$CWD_TEST_DIR/revise_if_pick_values_asan"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address -x c - -o "$CWD_TEST_DIR/asan_probe" >/dev/null 2>&1; then
  echo "[asan/pass] if/pick branch ownership cleanup"
  sanitizer_relink "${if_pick_values_output%.exe}.ll" "$if_pick_values_asan" -fsanitize=address
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 "$if_pick_values_asan" >/dev/null
else
  echo "[asan/skip] clang AddressSanitizer is unavailable"
fi

echo "[build/pass] test_native/revise_string_temporary_cleanup.cat"
string_temporary_output="$ARTIFACT_DIR/revise_string_temporary_cleanup.exe"
rm -f "$string_temporary_output" "${string_temporary_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_string_temporary_cleanup.cat" "$string_temporary_output" >/dev/null
expect_no_sibling_ll "$string_temporary_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_string_temporary_cleanup.cat" > "${string_temporary_output%.exe}.ll"
string_temporary_stdout="$(normalize_stdout "$string_temporary_output")"
expected_string_temporary_stdout=$'3\n5\ntemporary\nborrowed\n8\n97\nretained\nretained'
if [[ "$string_temporary_stdout" != "$expected_string_temporary_stdout" ]]; then
  echo "String temporary cleanup native output was unexpected: $string_temporary_stdout" >&2
  exit 1
fi

string_temporary_asan="$CWD_TEST_DIR/revise_string_temporary_cleanup_asan"
if [[ -x "$CWD_TEST_DIR/asan_probe" ]]; then
  echo "[asan/pass] temporary String receiver/argument cleanup and named-owner borrowing"
  sanitizer_relink "${string_temporary_output%.exe}.ll" "$string_temporary_asan" -fsanitize=address,undefined
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "$string_temporary_asan" > "$CWD_TEST_DIR/revise_string_temporary_cleanup_asan.out"
  string_temporary_asan_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_string_temporary_cleanup_asan.out")"
  if [[ "$string_temporary_asan_stdout" != "$expected_string_temporary_stdout" ]]; then
    echo "String temporary cleanup ASan output was unexpected: $string_temporary_asan_stdout" >&2
    exit 1
  fi
else
  echo "[asan/skip] clang AddressSanitizer is unavailable for temporary String cleanup test"
fi

discarded_anchor_asan="$CWD_TEST_DIR/revise_discarded_anchor_temporary_asan"
if [[ -x "$CWD_TEST_DIR/asan_probe" ]]; then
  echo "[asan/pass] discarded Anchor temporary is freed and side effects execute once"
  sanitizer_relink "${discarded_anchor_output%.exe}.ll" "$discarded_anchor_asan" -fsanitize=address
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 "$discarded_anchor_asan" > "$CWD_TEST_DIR/revise_discarded_anchor_temporary_asan.out"
  discarded_anchor_asan_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_discarded_anchor_temporary_asan.out")"
  if [[ "$discarded_anchor_asan_stdout" != "$expected_discarded_anchor_stdout" ]]; then
    echo "discarded Anchor temporary ASan output was unexpected: $discarded_anchor_asan_stdout" >&2
    exit 1
  fi
else
  echo "[asan/skip] clang AddressSanitizer is unavailable for discarded Anchor temporary test"
fi

discarded_binary_anchor_asan="$CWD_TEST_DIR/revise_discarded_binary_anchor_temporary_asan"
if [[ -x "$CWD_TEST_DIR/asan_probe" ]]; then
  echo "[asan/pass] overloaded Add Anchor result and If/Pick call results are freed once"
  sanitizer_relink "${discarded_binary_anchor_output%.exe}.ll" "$discarded_binary_anchor_asan" -fsanitize=address
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 "$discarded_binary_anchor_asan" > "$CWD_TEST_DIR/revise_discarded_binary_anchor_temporary_asan.out"
  discarded_binary_anchor_asan_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_discarded_binary_anchor_temporary_asan.out")"
  if [[ "$discarded_binary_anchor_asan_stdout" != "$expected_discarded_binary_anchor_stdout" ]]; then
    echo "discarded BinaryExpr Anchor ASan output was unexpected: $discarded_binary_anchor_asan_stdout" >&2
    exit 1
  fi
else
  echo "[asan/skip] clang AddressSanitizer is unavailable for discarded BinaryExpr Anchor test"
fi

tuple_owned_asan="$CWD_TEST_DIR/revise_tuple_owned_destructuring_asan"
if [[ -x "$CWD_TEST_DIR/asan_probe" ]]; then
  echo "[asan/pass] owned tuple wildcard drops, field transfer, nested cleanup, and scope cleanup"
  sanitizer_relink "${tuple_owned_output%.exe}.ll" "$tuple_owned_asan" -fsanitize=address
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 "$tuple_owned_asan" > "$CWD_TEST_DIR/revise_tuple_owned_destructuring_asan.out"
  tuple_owned_asan_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_tuple_owned_destructuring_asan.out")"
  if [[ "$tuple_owned_asan_stdout" != "$expected_tuple_owned_stdout" ]]; then
    echo "owned tuple destructuring ASan output was unexpected: $tuple_owned_asan_stdout" >&2
    exit 1
  fi
else
  echo "[asan/skip] clang AddressSanitizer is unavailable for owned tuple destructuring test"
fi

tuple_nested_destructuring_asan="$CWD_TEST_DIR/revise_tuple_nested_destructuring_asan"
if [[ -x "$CWD_TEST_DIR/asan_probe" ]]; then
  echo "[sanitizer/pass] nested plain tuple pattern projections under ASan and UBSan"
  sanitizer_relink "${tuple_nested_destructuring_output%.exe}.ll" "$tuple_nested_destructuring_asan" -fsanitize=address,undefined
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "$tuple_nested_destructuring_asan" > "$CWD_TEST_DIR/revise_tuple_nested_destructuring_sanitizer.out"
  tuple_nested_destructuring_sanitizer_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_tuple_nested_destructuring_sanitizer.out")"
  if [[ "$tuple_nested_destructuring_sanitizer_stdout" != "$expected_tuple_nested_destructuring_stdout" ]]; then
    echo "nested tuple destructuring sanitizer output was unexpected: $tuple_nested_destructuring_sanitizer_stdout" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang AddressSanitizer is unavailable for nested tuple destructuring test"
fi

echo "[build/pass] test_native/revise_try_contract.cat"
try_contract_output="$ARTIFACT_DIR/revise_try_contract.exe"
rm -f "$try_contract_output" "${try_contract_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_try_contract.cat" "$try_contract_output" >/dev/null
expect_no_sibling_ll "$try_contract_output"
try_contract_stdout="$(normalize_stdout "$try_contract_output")"
expected_try_contract_stdout=$'37\nstep-failed\n-1\n37\nstep-failed\n41'
if [[ "$try_contract_stdout" != "$expected_try_contract_stdout" ]]; then
  echo "try contract native output was unexpected: $try_contract_stdout" >&2
  exit 1
fi

echo "[build/pass] test_native/revise_try_owned_result.cat"
try_owned_result_output="$ARTIFACT_DIR/revise_try_owned_result.exe"
rm -f "$try_owned_result_output" "${try_owned_result_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_try_owned_result.cat" "$try_owned_result_output" >/dev/null
expect_no_sibling_ll "$try_owned_result_output"
# IR for the relink/grep below is on demand via claw llvm.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_try_owned_result.cat" > "${try_owned_result_output%.exe}.ll"
try_owned_result_stdout="$(normalize_stdout "$try_owned_result_output")"
expected_try_owned_result_stdout=$'temporary-ok\nno-anchor\nowned\nno-anchor\nowned\nouter\nno-anchor'
if [[ "$try_owned_result_stdout" != "$expected_try_owned_result_stdout" ]]; then
  echo "owned Result try native output was unexpected: $try_owned_result_stdout" >&2
  exit 1
fi

try_owned_result_asan="$CWD_TEST_DIR/revise_try_owned_result_asan"
if [[ -x "$CWD_TEST_DIR/asan_probe" ]]; then
  echo "[asan/pass] owned Result try success/failure ownership and leak checks"
  sanitizer_relink "${try_owned_result_output%.exe}.ll" "$try_owned_result_asan" -fsanitize=address
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 "$try_owned_result_asan" > "$CWD_TEST_DIR/revise_try_owned_result_asan.out"
  try_owned_result_asan_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_try_owned_result_asan.out")"
  if [[ "$try_owned_result_asan_stdout" != "$expected_try_owned_result_stdout" ]]; then
    echo "owned Result try ASan output was unexpected: $try_owned_result_asan_stdout" >&2
    exit 1
  fi
else
  echo "[asan/skip] clang AddressSanitizer is unavailable"
fi

pick_anchor_payload_sanitized="$CWD_TEST_DIR/revise_pick_anchor_payload_shadowing_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/asan_ubsan_lsan_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] shadowed Anchor pick payload is read and freed exactly once"
  sanitizer_relink "${pick_anchor_payload_shadowing_output%.exe}.ll" "$pick_anchor_payload_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$pick_anchor_payload_sanitized" > "$CWD_TEST_DIR/revise_pick_anchor_payload_shadowing_sanitized.out"
  pick_anchor_payload_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_pick_anchor_payload_shadowing_sanitized.out")"
  if [[ "$pick_anchor_payload_sanitized_stdout" != "$expected_pick_anchor_payload_shadowing_stdout" ]]; then
    echo "Anchor pick-payload sanitizer output was unexpected: $pick_anchor_payload_sanitized_stdout" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for Anchor pick-payload cleanup test"
fi

wide_range_sanitized="$CWD_TEST_DIR/revise_wide_integer_ranges_sanitized"
if [[ -x "$CWD_TEST_DIR/asan_ubsan_lsan_probe" ]]; then
  echo "[asan/ubsan/lsan/pass] stored wide integer Range layouts, membership, and scans"
  sanitizer_relink "$wide_range_ll" "$wide_range_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$wide_range_sanitized" > "$CWD_TEST_DIR/revise_wide_integer_ranges_sanitized.out"
  wide_range_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_wide_integer_ranges_sanitized.out")"
  if [[ "$wide_range_sanitized_stdout" != "$expected_wide_range_stdout" ]]; then
    echo "wide integer Range sanitizer output differed from the native regression" >&2
    printf '%s\n' "$wide_range_sanitized_stdout" >&2
    exit 1
  fi
  int128_range_sanitized="$CWD_TEST_DIR/revise_int128_uint128_ranges_sanitized"
  echo "[asan/ubsan/lsan/pass] Int128/UInt128 Range boundary membership, inclusive termination, and scans"
  sanitizer_relink "$int128_range_ll" "$int128_range_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$int128_range_sanitized" > "$CWD_TEST_DIR/revise_int128_uint128_ranges_sanitized.out"
  int128_range_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_int128_uint128_ranges_sanitized.out")"
  if [[ "$int128_range_sanitized_stdout" != "$expected_int128_range_stdout" ]]; then
    echo "Int128/UInt128 Range sanitizer output differed from the native regression" >&2
    printf '%s\n' "$int128_range_sanitized_stdout" >&2
    exit 1
  fi
  nested_range_tuple_sanitized="$CWD_TEST_DIR/revise_wide_range_tuple_layout_sanitized"
  echo "[asan/ubsan/lsan/pass] nested Range tuple layout, padding, and field access"
  sanitizer_relink "$wide_range_tuple_ll" "$nested_range_tuple_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$nested_range_tuple_sanitized" | tr -d '\r' > "$CWD_TEST_DIR/revise_wide_range_tuple_layout_sanitized.out"
  if ! cmp -s "$wide_range_tuple_expected" "$CWD_TEST_DIR/revise_wide_range_tuple_layout_sanitized.out"; then
    echo "nested Range tuple sanitizer output differed from the native regression" >&2
    od -An -tx1c "$CWD_TEST_DIR/revise_wide_range_tuple_layout_sanitized.out" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for wide integer Range test"
fi

char_output="$ARTIFACT_DIR/revise_char_literals.exe"
char_ll="${char_output%.exe}.ll"
rm -f "$char_output" "$char_ll"
echo "[build/pass] test_native/revise_char_literals.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_char_literals.cat" "$char_output" >/dev/null
expect_no_sibling_ll "$char_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_char_literals.cat" > "$char_ll"
for codepoint in 233 128512 55295 57344 1114111; do
  if ! grep -Eq "i32[[:space:]]+$codepoint([^0-9]|$)" "$char_ll"; then
    echo "Char LLVM IR did not contain 32-bit Unicode scalar U+$codepoint" >&2
    exit 1
  fi
done
if "$char_output"; then
  :
else
  char_status="$?"
  echo "Char native executable failed with exit status $char_status" >&2
  exit 1
fi

char_sanitized="$CWD_TEST_DIR/revise_char_literals_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/char_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] native Unicode Char scalar comparisons and static global"
  sanitizer_relink "$char_ll" "$char_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$char_sanitized"
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for Unicode Char tests"
fi
string_escape_output="$ARTIFACT_DIR/revise_string_escapes.exe"
string_escape_ll="${string_escape_output%.exe}.ll"
rm -f "$string_escape_output" "$string_escape_ll"
echo "[build/pass] test_native/revise_string_escapes.cat"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_string_escapes.cat" "$string_escape_output" >/dev/null
expect_no_sibling_ll "$string_escape_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_string_escapes.cat" > "$string_escape_ll"
"$string_escape_output" > "$CWD_TEST_DIR/revise_string_escapes.out"
python3 - "$CWD_TEST_DIR/revise_string_escapes.out" "$string_escape_ll" <<'PY'
from pathlib import Path
import sys

actual = Path(sys.argv[1]).read_bytes()
expected = bytes([65, 34, 39, 92, 10, 9, 13, 0]) + "😀😀!\n".encode("utf-8")
llvm = Path(sys.argv[2]).read_text(encoding="utf-8")
# UCRT stdout is text-mode: each LF is transported as CRLF. Do not normalize
# actual bytes: a literal CR, embedded NUL, and every UTF-8 byte must survive.
if 'target triple = "x86_64-w64-windows-gnu"' in llvm:
    expected = expected.replace(b"\n", b"\r\n")
# Independently verify decoding before any platform stdout translation.
# `claw llvm` IR is LLVM-printer spelling: backslash prints as \\, not \5C.
if r'''c"\22'\\\0A\09\0D\00\00"''' not in llvm:
    print("ordinary string control escapes differed in LLVM IR", file=sys.stderr)
    raise SystemExit(1)
if actual != expected:
    print(f"ordinary string escape output differed: {actual!r}", file=sys.stderr)
    raise SystemExit(1)
PY
if ! grep -Fq 'c"\F0\9F\98\80\F0\9F\98\80\00"' "$string_escape_ll"; then
  echo "string escape LLVM IR did not preserve UTF-8 emoji bytes and terminator" >&2
  exit 1
fi
echo "[build/pass] Str range-view indexing and safe get"
str_range_views_output="$ARTIFACT_DIR/revise_str_range_views.exe"
rm -f "$str_range_views_output" "${str_range_views_output%.exe}.ll"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_str_range_views.cat" "$str_range_views_output" >/dev/null
expect_no_sibling_ll "$str_range_views_output"
str_range_views_stdout="$(normalize_stdout "$str_range_views_output")"
expected_str_range_views_stdout=$'A\nA\né\né\né\né\n\n\nAéB\nA\néB\n\nnone\nnone\nnone\nnone\nnone\nnone\nA'
if [[ "$str_range_views_stdout" != "$expected_str_range_views_stdout" ]]; then
  echo "Str range-view native output was unexpected:" >&2
  printf '%s\n' "$str_range_views_stdout" >&2
  exit 1
fi
str_range_views_ll="${str_range_views_output%.exe}.ll"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_str_range_views.cat" > "$str_range_views_ll"
range_guard_line="$(grep -m1 -n 'br i1 %str.range.valid' "$str_range_views_ll" | cut -d: -f1 || true)"
range_gep_line="$(grep -m1 -n 'getelementptr inbounds i8, ptr %str.ptr' "$str_range_views_ll" | cut -d: -f1 || true)"
if [[ -z "$range_guard_line" || -z "$range_gep_line" || "$range_guard_line" -ge "$range_gep_line" ]]; then
  echo "Str range LLVM did not branch on validated bounds before its first source-byte GEP" >&2
  exit 1
fi
if ! grep -Eq 'sext i32 %str\.range\.end\.[^ ]+ to i64' "$str_range_views_ll" ||
   ! grep -Eq 'add i64 %str\.range\.end\.i64\.[0-9]+, 1' "$str_range_views_ll"; then
  echo "Str range LLVM did not widen the inclusive endpoint before incrementing it" >&2
  exit 1
fi

run_expect_str_range_defect() {
  local fixture="$1"
  local stem="${fixture%.cat}"
  local output="$ARTIFACT_DIR/${stem}.exe"
  rm -f "$output" "${output%.exe}.ll"
  "$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/$fixture" "$output" >/dev/null
  expect_no_sibling_ll "$output"
  if "$output" >/dev/null 2>&1; then
    echo "expected direct Str range defect for $fixture, but execution succeeded" >&2
    exit 1
  fi
  echo "[defect/pass] direct Str range rejects $fixture"
}

ulimit -c 0
run_expect_str_range_defect "revise_str_range_negative_defect.cat"
run_expect_str_range_defect "revise_str_range_reversed_defect.cat"
run_expect_str_range_defect "revise_str_range_oob_defect.cat"
run_expect_str_range_defect "revise_str_range_utf8_defect.cat"
run_expect_str_range_defect "revise_str_range_inclusive_overflow_defect.cat"

if [[ -x "$CWD_TEST_DIR/asan_probe" ]]; then
  str_range_views_sanitized="$CWD_TEST_DIR/revise_str_range_views_sanitized"
  echo "[sanitizer/pass] Str range-view valid/invalid-safe cases under ASan and UBSan"
  sanitizer_relink "$str_range_views_ll" "$str_range_views_sanitized" -fsanitize=address,undefined
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
    "$str_range_views_sanitized" > "$CWD_TEST_DIR/revise_str_range_views_sanitized.out"
  sanitized_str_range_views_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_str_range_views_sanitized.out")"
  if [[ "$sanitized_str_range_views_stdout" != "$expected_str_range_views_stdout" ]]; then
    echo "sanitized Str range-view output was unexpected" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan runtimes are unavailable for Str range-view test"
fi

fixed_array_output="$ARTIFACT_DIR/revise_fixed_array.exe"
fixed_array_ll="${fixed_array_output%.exe}.ll"
rm -f "$fixed_array_output" "$fixed_array_ll"
echo "[build/pass] fixed Array[Int32,N] inference, annotation, indexing, and scans"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_fixed_array.cat" "$fixed_array_output" >/dev/null
expect_no_sibling_ll "$fixed_array_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_fixed_array.cat" > "$fixed_array_ll"
fixed_array_stdout="$(normalize_stdout "$fixed_array_output")"
expected_fixed_array_stdout=$'1\n2\n3\n10\n20\n30\n10\narray-once\nindex-once\n8\n10\n20\n30\n0\n10\n1\n20\n2\n30\narray-once\n7\n8\n9'
if [[ "$fixed_array_stdout" != "$expected_fixed_array_stdout" ]]; then
  echo "fixed-array native output was unexpected:" >&2
  printf '%s\n' "$fixed_array_stdout" >&2
  exit 1
fi

fixed_array_oob_output="$ARTIFACT_DIR/revise_fixed_array_oob.exe"
rm -f "$fixed_array_oob_output" "${fixed_array_oob_output%.exe}.ll"
echo "[defect/pass] fixed Array indexing traps when index equals length"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_fixed_array_oob.cat" "$fixed_array_oob_output" >/dev/null
expect_no_sibling_ll "$fixed_array_oob_output"
if "$fixed_array_oob_output" >/dev/null 2>&1; then
  echo "expected fixed-array index==len defect, but execution succeeded" >&2
  exit 1
fi

fixed_array_sanitized="$CWD_TEST_DIR/revise_fixed_array_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/fixed_array_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] fixed-array literal, indexing, and scan native behavior"
  sanitizer_relink "$fixed_array_ll" "$fixed_array_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$fixed_array_sanitized" > "$CWD_TEST_DIR/revise_fixed_array_sanitized.out"
  fixed_array_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_fixed_array_sanitized.out")"
  if [[ "$fixed_array_sanitized_stdout" != "$expected_fixed_array_stdout" ]]; then
    echo "sanitized fixed-array output was unexpected" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for fixed arrays"
fi

fixed_array_large_output="$ARTIFACT_DIR/revise_fixed_array_large.exe"
rm -f "$fixed_array_large_output" "${fixed_array_large_output%.exe}.ll"
echo "[build/pass] fixed Array[Int32,5] indirect return and parameter ABI"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_fixed_array_large.cat" "$fixed_array_large_output" >/dev/null
expect_no_sibling_ll "$fixed_array_large_output"
fixed_array_large_stdout="$(normalize_stdout "$fixed_array_large_output")"
if [[ "$fixed_array_large_stdout" != "15" ]]; then
  echo "large fixed-array native output was unexpected: $fixed_array_large_stdout" >&2
  exit 1
fi

uint8_fixed_array_output="$ARTIFACT_DIR/revise_fixed_array_uint8.exe"
uint8_fixed_array_ll="${uint8_fixed_array_output%.exe}.ll"
rm -f "$uint8_fixed_array_output" "$uint8_fixed_array_ll"
echo "[build/pass] fixed Array[UInt8,N] literals, indexing, parameters, returns, and scans"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_fixed_array_uint8.cat" "$uint8_fixed_array_output" >/dev/null
expect_no_sibling_ll "$uint8_fixed_array_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_fixed_array_uint8.cat" > "$uint8_fixed_array_ll"
uint8_fixed_array_stdout="$(normalize_stdout "$uint8_fixed_array_output")"
expected_uint8_fixed_array_stdout=$'0\n128\n255\n255\narray-once\nindex-once\n255\n0\n128\n255\n0\n0\n1\n128\n2\n255\narray-once\n0\n7\n1\n128\n2\n255\n255'
if [[ "$uint8_fixed_array_stdout" != "$expected_uint8_fixed_array_stdout" ]]; then
  echo "UInt8 fixed-array native output was unexpected:" >&2
  printf '%s\n' "$uint8_fixed_array_stdout" >&2
  exit 1
fi

uint8_fixed_array_oob_output="$ARTIFACT_DIR/revise_fixed_array_uint8_oob.exe"
rm -f "$uint8_fixed_array_oob_output" "${uint8_fixed_array_oob_output%.exe}.ll"
echo "[defect/pass] UInt8 fixed Array indexing traps when index equals length"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_fixed_array_uint8_oob.cat" "$uint8_fixed_array_oob_output" >/dev/null
expect_no_sibling_ll "$uint8_fixed_array_oob_output"
if "$uint8_fixed_array_oob_output" >/dev/null 2>&1; then
  echo "expected UInt8 fixed-array index==len defect, but execution succeeded" >&2
  exit 1
fi

uint8_fixed_array_sanitized="$CWD_TEST_DIR/revise_fixed_array_uint8_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/uint8_fixed_array_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] UInt8 fixed-array literal, indexing, ABI, and scan native behavior"
  sanitizer_relink "$uint8_fixed_array_ll" "$uint8_fixed_array_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$uint8_fixed_array_sanitized" > "$CWD_TEST_DIR/revise_fixed_array_uint8_sanitized.out"
  uint8_fixed_array_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_fixed_array_uint8_sanitized.out")"
  if [[ "$uint8_fixed_array_sanitized_stdout" != "$expected_uint8_fixed_array_stdout" ]]; then
    echo "sanitized UInt8 fixed-array output was unexpected" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for UInt8 fixed arrays"
fi


string_owner_output="$ARTIFACT_DIR/revise_string_owner.exe"
string_owner_ll="${string_owner_output%.exe}.ll"
rm -f "$string_owner_output" "$string_owner_ll"
echo "[build/pass] Str/String aliases, owned moves/returns/parameters, clone, UTF-8 view"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_string_owner.cat" "$string_owner_output" >/dev/null
expect_no_sibling_ll "$string_owner_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_string_owner.cat" > "$string_owner_ll"
string_owner_stdout="$(normalize_stdout "$string_owner_output")"
expected_string_owner_stdout=$'static literal\nstatic literal\nstatic literal\nstatic literal\nstatic literal\nowned return\nowned return\nowned return\né'
if [[ "$string_owner_stdout" != "$expected_string_owner_stdout" ]]; then
  echo "String ownership native output was unexpected:" >&2
  printf '%s\n' "$string_owner_stdout" >&2
  exit 1
fi
if ! grep -q '%claw.buffer = type { ptr, i64, i64 }' "$string_owner_ll" ||
   ! grep -q '%claw.slice = type { ptr, i64 }' "$string_owner_ll"; then
  echo "Str/String LLVM ABI did not expose {ptr,len} view and {ptr,len,cap} owner layouts" >&2
  exit 1
fi
string_owner_mir="$("$CLAW_EXE" mir "$NATIVE_FIXTURE_DIR/revise_string_owner.cat")"
if ! grep -Fq 'mir.fn identity_view(text: ref Str [direct]) -> ref Str [direct]' <<<"$string_owner_mir" ||
   ! grep -Fq 'mir.fn relay_owned(value: String [indirect]) -> String [indirect]' <<<"$string_owner_mir"; then
  echo "Str/String MIR parameter and return ABI classifications were unexpected" >&2
  exit 1
fi
string_alloc_calls="$(grep -c 'call ptr @claw.runtime.string.alloc' "$string_owner_ll" || true)"
string_free_calls="$(grep -c 'call void @claw.runtime.string.free' "$string_owner_ll" || true)"
if [[ "$string_alloc_calls" != "4" || "$string_free_calls" != "5" ]]; then
  echo "String allocation/free lowering was unexpected: alloc=$string_alloc_calls free=$string_free_calls" >&2
  exit 1
fi

string_owner_sanitized="$CWD_TEST_DIR/revise_string_owner_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/string_owner_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] String clone, move, parameter, explicit/implicit return, and drop"
  sanitizer_relink "$string_owner_ll" "$string_owner_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$string_owner_sanitized" > "$CWD_TEST_DIR/revise_string_owner_sanitized.out"
  string_owner_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_string_owner_sanitized.out")"
  if [[ "$string_owner_sanitized_stdout" != "$expected_string_owner_stdout" ]]; then
    echo "sanitized String ownership output was unexpected" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for String ownership"
fi
branch_escape_bad_output="$CWD_TEST_DIR/revise_bad_str_branch_local_escape.exe"
rm -f "$branch_escape_bad_output" "${branch_escape_bad_output%.exe}.ll"
echo "[build/fail] branch-local Str view escape must not emit native artifacts"
if "$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_bad_str_branch_local_escape.cat" "$branch_escape_bad_output" >"$CWD_TEST_DIR/revise_bad_str_branch_local_escape.build.log" 2>&1; then
  echo "branch-local Str escape unexpectedly built" >&2
  exit 1
fi
if [[ -e "$branch_escape_bad_output" || -e "${branch_escape_bad_output%.exe}.ll" ]]; then
  echo "rejected branch-local Str escape emitted .exe or .ll artifacts" >&2
  find "$CWD_TEST_DIR" -maxdepth 1 -type f -name 'revise_bad_str_branch_local_escape*' -print >&2
  exit 1
fi
branch_escape_output="$ARTIFACT_DIR/revise_str_branch_escape_safe.exe"
branch_escape_ll="${branch_escape_output%.exe}.ll"
rm -f "$branch_escape_output" "$branch_escape_ll"
echo "[build/pass] safe Str branches, ref parameters, nested literals, and owned String results"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_str_branch_escape_safe.cat" "$branch_escape_output" >/dev/null
expect_no_sibling_ll "$branch_escape_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_str_branch_escape_safe.cat" > "$branch_escape_ll"
expected_branch_escape_stdout=$'outer owner\nouter owner\nstatic second\nouter owner\nnested true\nliteral safe\nowned true\nowned false\nouter owner'
branch_escape_stdout="$(normalize_stdout "$branch_escape_output")"
if [[ "$branch_escape_stdout" != "$expected_branch_escape_stdout" ]]; then
  echo "safe Str branch native output was unexpected:" >&2
  printf '%s\n' "$branch_escape_stdout" >&2
  exit 1
fi
branch_escape_sanitized="$CWD_TEST_DIR/revise_str_branch_escape_safe_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/branch_escape_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] safe Str branch ownership regression"
  sanitizer_relink "$branch_escape_ll" "$branch_escape_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$branch_escape_sanitized" > "$CWD_TEST_DIR/revise_str_branch_escape_safe_sanitized.out"
  branch_escape_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_str_branch_escape_safe_sanitized.out")"
  if [[ "$branch_escape_sanitized_stdout" != "$expected_branch_escape_stdout" ]]; then
    echo "sanitized safe Str branch output was unexpected" >&2
    printf '%s\n' "$branch_escape_sanitized_stdout" >&2
    exit 1
  fi
elif [[ "$(uname -s)" == Linux* ]]; then
  echo "Linux clang ASan/UBSan/LSan runtimes are required for Str branch coverage" >&2
  exit 1
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for Str branch coverage"
fi
static_str_return_output="$ARTIFACT_DIR/revise_static_str_return.exe"
static_str_return_ll="${static_str_return_output%.exe}.ll"
"$CLAW_EXE" build "$FRONTEND_FIXTURE_DIR/revise_static_str_return.cat" "$static_str_return_output" >/dev/null
expect_no_sibling_ll "$static_str_return_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$FRONTEND_FIXTURE_DIR/revise_static_str_return.cat" > "$static_str_return_ll"
if [[ "$(normalize_stdout "$static_str_return_output")" != "static-view" ]] ||
   grep -q 'call ptr @claw.runtime.string.alloc' "$static_str_return_ll"; then
  echo "static Str return output or allocation-free lowering was unexpected" >&2
  exit 1
fi

string_shadowed_owner_output="$ARTIFACT_DIR/revise_string_shadowed_owner.exe"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_string_shadowed_owner.cat" "$string_shadowed_owner_output" >/dev/null
expect_no_sibling_ll "$string_shadowed_owner_output"
if [[ "$(normalize_stdout "$string_shadowed_owner_output")" != $'inner\nouter' ]]; then
  echo "same-name nested String owner/view scopes produced unexpected output" >&2
  exit 1
fi


string_utf8_oob_output="$ARTIFACT_DIR/revise_string_view_utf8_defect.exe"
rm -f "$string_utf8_oob_output" "${string_utf8_oob_output%.exe}.ll"
echo "[defect/pass] String.as_str() keeps UTF-8 boundary checks"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_string_view_utf8_defect.cat" "$string_utf8_oob_output" >/dev/null
expect_no_sibling_ll "$string_utf8_oob_output"
if "$string_utf8_oob_output" >/dev/null 2>&1; then
  echo "expected String-derived Str range ending inside a UTF-8 code point to trap" >&2
  exit 1
fi


string_shape_drop_output="$ARTIFACT_DIR/revise_string_shape_drop.exe"
string_shape_drop_ll="${string_shape_drop_output%.exe}.ll"
rm -f "$string_shape_drop_output" "$string_shape_drop_ll"
echo "[build/pass] recursive drop and overwrite for String inside nested shapes"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_string_shape_drop.cat" "$string_shape_drop_output" >/dev/null
expect_no_sibling_ll "$string_shape_drop_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_string_shape_drop.cat" > "$string_shape_drop_ll"
string_shape_drop_stdout="$(normalize_stdout "$string_shape_drop_output")"
if [[ "$string_shape_drop_stdout" != "after" ]]; then
  echo "nested String field replacement output was unexpected: $string_shape_drop_stdout" >&2
  exit 1
fi

string_choice_drop_output="$ARTIFACT_DIR/revise_string_choice_drop.exe"
string_choice_drop_ll="${string_choice_drop_output%.exe}.ll"
rm -f "$string_choice_drop_output" "$string_choice_drop_ll"
echo "[build/pass] recursive drop for String payload in generic choices"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_string_choice_drop.cat" "$string_choice_drop_output" >/dev/null
expect_no_sibling_ll "$string_choice_drop_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_string_choice_drop.cat" > "$string_choice_drop_ll"
string_choice_drop_stdout="$(normalize_stdout "$string_choice_drop_output")"
if [[ "$string_choice_drop_stdout" != "drop-ok" ]]; then
  echo "choice-owned String output was unexpected: $string_choice_drop_stdout" >&2
  exit 1
fi

if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/string_drop_sanitizer_probe" >/dev/null 2>&1; then
  for string_drop_case in revise_string_shape_drop revise_string_choice_drop revise_string_overwrite revise_static revise_try_contract revise_try_owned_result revise_string_shadowed_owner revise_static_str_return; do
    case "$string_drop_case" in
      revise_string_shape_drop) expected_drop_stdout="after" ;;
      revise_string_choice_drop) expected_drop_stdout="drop-ok" ;;
      revise_string_overwrite) expected_drop_stdout="new" ;;
      revise_static) expected_drop_stdout=$'1.0.0\n1.0.0\nstable\ntrue' ;;
      revise_try_contract) expected_drop_stdout=$'37\nstep-failed\n-1\n37\nstep-failed\n41' ;;
      revise_try_owned_result) expected_drop_stdout=$'temporary-ok\nno-anchor\nowned\nno-anchor\nowned\nouter\nno-anchor' ;;
      revise_string_shadowed_owner) expected_drop_stdout=$'inner\nouter' ;;
      revise_static_str_return) expected_drop_stdout="static-view" ;;
    esac
    drop_output="$ARTIFACT_DIR/${string_drop_case}_sanitized.exe"
    drop_ll="${drop_output%.exe}.ll"
    if [[ "$string_drop_case" == "revise_static_str_return" ]]; then
      drop_fixture="$FRONTEND_FIXTURE_DIR/${string_drop_case}.cat"
    else
      drop_fixture="$NATIVE_FIXTURE_DIR/${string_drop_case}.cat"
    fi
    "$CLAW_EXE" build "$drop_fixture" "$drop_output" >/dev/null
    expect_no_sibling_ll "$drop_output"
    # IR is on demand now: builds write no sibling .ll.
    "$CLAW_EXE" llvm "$drop_fixture" > "$drop_ll"
    if [[ "$string_drop_case" == "revise_static" ]]; then
      static_alloc_calls="$(grep -c 'call ptr @claw.runtime.string.alloc' "$drop_ll" || true)"
      static_free_calls="$(grep -c 'call void @claw.runtime.string.free' "$drop_ll" || true)"
      if [[ "$static_alloc_calls" != "1" || "$static_free_calls" != "1" ]]; then
        echo "static Str globals caused unexpected ownership calls: alloc=$static_alloc_calls free=$static_free_calls" >&2
        exit 1
      fi
    fi
    if [[ "$string_drop_case" == "revise_string_overwrite" ]]; then
      overwrite_alloc_calls="$(grep -c 'call ptr @claw.runtime.string.alloc' "$drop_ll" || true)"
      overwrite_free_calls="$(grep -c 'call void @claw.runtime.string.free' "$drop_ll" || true)"
      if [[ "$overwrite_alloc_calls" != "2" || "$overwrite_free_calls" != "2" ]]; then
        echo "String overwrite did not allocate/free exactly twice: alloc=$overwrite_alloc_calls free=$overwrite_free_calls" >&2
        exit 1
      fi
    fi
    sanitizer_relink "$drop_ll" "$drop_output.san" -fsanitize=address,undefined,leak
    ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
    UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
    LSAN_OPTIONS=exitcode=23 "$drop_output.san" > "$drop_output.san.out"
    sanitized_drop_stdout="$(tr -d '\r' < "$drop_output.san.out")"
    if [[ "$sanitized_drop_stdout" != "$expected_drop_stdout" ]]; then
      echo "sanitized recursive String drop output was unexpected for $string_drop_case" >&2
      exit 1
    fi
  done
  echo "[asan/ubsan/lsan/pass] String owner/overwrite, recursive drops, Result/Anchor transfers, static return, and shadowed owners"
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for recursive String drop"
fi

fixed_array_assignment_output="$ARTIFACT_DIR/revise_fixed_array_index_assignment.exe"
fixed_array_assignment_ll="${fixed_array_assignment_output%.exe}.ll"
rm -f "$fixed_array_assignment_output" "$fixed_array_assignment_ll"
echo "[build/pass] fixed Array indexed assignment, readback, and index-before-RHS order"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_fixed_array_index_assignment.cat" "$fixed_array_assignment_output" >/dev/null
expect_no_sibling_ll "$fixed_array_assignment_output"
# IR is on demand now: builds write no sibling .ll.
"$CLAW_EXE" llvm "$NATIVE_FIXTURE_DIR/revise_fixed_array_index_assignment.cat" > "$fixed_array_assignment_ll"
fixed_array_assignment_stdout="$(normalize_stdout "$fixed_array_assignment_output")"
expected_fixed_array_assignment_stdout=$'index-int\nrhs-int\n41\nindex-u8\nrhs-u8\n254'
if [[ "$fixed_array_assignment_stdout" != "$expected_fixed_array_assignment_stdout" ]]; then
  echo "fixed-array indexed-assignment output/order was unexpected:" >&2
  printf '%s\n' "$fixed_array_assignment_stdout" >&2
  exit 1
fi

fixed_array_assignment_oob_output="$ARTIFACT_DIR/revise_fixed_array_index_assignment_oob.exe"
rm -f "$fixed_array_assignment_oob_output" "${fixed_array_assignment_oob_output%.exe}.ll"
echo "[defect/pass] dynamic fixed Array indexed store traps before GEP/store when index equals length"
"$CLAW_EXE" build "$NATIVE_FIXTURE_DIR/revise_fixed_array_index_assignment_oob.cat" "$fixed_array_assignment_oob_output" >/dev/null
expect_no_sibling_ll "$fixed_array_assignment_oob_output"
if "$fixed_array_assignment_oob_output" >/dev/null 2>&1; then
  echo "expected dynamic fixed-array store index==len defect, but execution succeeded" >&2
  exit 1
fi

fixed_array_assignment_sanitized="$CWD_TEST_DIR/revise_fixed_array_index_assignment_sanitized"
if printf 'int main(void) { return 0; }\n' | "$SANITIZER_CLANG" -fsanitize=address,undefined,leak -x c - -o "$CWD_TEST_DIR/fixed_array_index_assignment_sanitizer_probe" >/dev/null 2>&1; then
  echo "[asan/ubsan/lsan/pass] fixed Array Int32/UInt8 mutation, readback, and evaluation order"
  sanitizer_relink "$fixed_array_assignment_ll" "$fixed_array_assignment_sanitized" -fsanitize=address,undefined,leak
  ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  LSAN_OPTIONS=exitcode=23 \
    "$fixed_array_assignment_sanitized" > "$CWD_TEST_DIR/revise_fixed_array_index_assignment_sanitized.out"
  fixed_array_assignment_sanitized_stdout="$(tr -d '\r' < "$CWD_TEST_DIR/revise_fixed_array_index_assignment_sanitized.out")"
  if [[ "$fixed_array_assignment_sanitized_stdout" != "$expected_fixed_array_assignment_stdout" ]]; then
    echo "sanitized fixed-array indexed-assignment output was unexpected" >&2
    exit 1
  fi
else
  echo "[sanitizer/skip] clang ASan/UBSan/LSan runtimes are unavailable for fixed-array indexed assignment"
fi

python3 "$SCRIPT_DIR/run_division_by_zero_tests.py"
python3 "$SCRIPT_DIR/run_shift_defect_tests.py"
python3 "$SCRIPT_DIR/run_overflow_tests.py"

owned_shape_missing_compiler="$CWD_TEST_DIR/missing compiler.exe"
owned_shape_handoff_log="$CWD_TEST_DIR/owned_shape_handoff.log"
if CLAW_EXE="$CLAW_EXE" "$BASH" "$SCRIPT_DIR/run_owned_shape_safety_tests.sh" "$owned_shape_missing_compiler" >"$owned_shape_handoff_log" 2>&1; then
  echo "owned-shape runner ignored an invalid explicit compiler argument" >&2
  exit 1
fi
grep -Fq "missing compiler executable: $owned_shape_missing_compiler" "$owned_shape_handoff_log" || {
  echo "owned-shape runner did not preserve the explicit compiler path" >&2
  cat "$owned_shape_handoff_log" >&2
  exit 1
}
echo "[runner/pass] owned-shape explicit compiler path overrides environment fallback"
"$BASH" "$SCRIPT_DIR/run_owned_shape_safety_tests.sh" "$CLAW_EXE"
