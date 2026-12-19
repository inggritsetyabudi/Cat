#!/usr/bin/env bash
# MIR check mode + pipeline gate over real programs: structural
# validation and drop/move/borrow dataflow must report no definite
# findings, and lowering through the MIR -> LIR gate must succeed.
# Definite-finding paths that valid source cannot produce are
# covered by tests/ir/mir_analysis_tests.cpp (ctest mir-analysis).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CLAW_DIR="$(cd -- "$SCRIPT_DIR/../.." && pwd)"

if [[ -z "${CLAW_EXE:-}" ]]; then
  if [[ -x "$CLAW_DIR/build/claw" ]]; then
    CLAW_EXE="$CLAW_DIR/build/claw"
  else
    CLAW_EXE="$CLAW_DIR/build-ucrt64-clang/claw.exe"
  fi
fi
if [[ ! -x "$CLAW_EXE" ]]; then
  echo "missing compiler executable: $CLAW_EXE" >&2
  exit 1
fi

check_ok() {
  local label="$1"
  local fixture="$2"
  echo "[mir-check/pass] $label"
  local report
  if ! report="$("$CLAW_EXE" mir-check "$fixture" 2>&1)"; then
    echo "mir-check failed for $label" >&2
    echo "$report" >&2
    exit 1
  fi
  if [[ "$report" != *"mir-check result=ok definite=0"* ]]; then
    echo "mir-check did not report ok for $label" >&2
    echo "$report" >&2
    exit 1
  fi
  # The same program must pass the enforced gate on the way to LIR.
  if ! "$CLAW_EXE" lir "$fixture" >/dev/null 2>&1; then
    echo "lir lowering (MIR gate) failed for $label" >&2
    exit 1
  fi
}

check_ok "error-handling" "$CLAW_DIR/tests/semantic/fixtures/revise_error_handling.cat"
check_ok "string-owner" "$CLAW_DIR/tests/codegen/native/fixtures/revise_string_owner.cat"
check_ok "string-overwrite" "$CLAW_DIR/tests/codegen/native/fixtures/revise_string_overwrite.cat"
check_ok "string-choice-drop" "$CLAW_DIR/tests/codegen/native/fixtures/revise_string_choice_drop.cat"
check_ok "fixed-array-scan" "$SCRIPT_DIR/fixtures/fixed-array.cat"
check_ok "scan-reentry" "$CLAW_DIR/tests/codegen/native/fixtures/revise_scan_reentry.cat"
check_ok "if-pick-values" "$CLAW_DIR/tests/codegen/native/fixtures/revise_if_pick_values.cat"
check_ok "scope-refs" "$CLAW_DIR/tests/semantic/fixtures/revise_scope_refs.cat"
check_ok "ref-mut-local" "$CLAW_DIR/tests/codegen/native/fixtures/revise_maturity_ref_mut_local.cat"
check_ok "array-span" "$CLAW_DIR/tests/codegen/native/fixtures/revise_maturity_array_span.cat"
check_ok "ref-mut-write-through" "$CLAW_DIR/tests/codegen/native/fixtures/revise_ref_mut_scalar_write_through.cat"
check_ok "vec-push-pop" "$SCRIPT_DIR/fixtures/vec-push-pop.cat"

# The move/borrow analyses must actually see work on a borrow-heavy
# program, not silently track nothing.
report="$("$CLAW_EXE" mir-check "$CLAW_DIR/tests/codegen/native/fixtures/revise_ref_mut_scalar_write_through.cat" 2>&1)"
if [[ "$report" != *"tracked-borrows="* || "$report" == *"tracked-borrows=0 "* ]]; then
  echo "mir-check tracked no borrows on ref-mut fixture" >&2
  echo "$report" >&2
  exit 1
fi

echo "mir-check tests passed"
