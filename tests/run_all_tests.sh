#!/usr/bin/env bash
set -Eeuo pipefail
trap 'echo "::error::run_all failed at line $LINENO: $BASH_COMMAND"' ERR

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

# Variant contract: product claw defaults to llvm-direct-lld; the no-LLVM
# legacy-only variant rejects that default honestly. Suites that assert the
# product default must only do so for the product variant; every other
# native build in this suite pins --native-backend=clang explicitly.
CLAW_VARIANT="product"
if [[ -n "${CLAW_EXE:-}" ]] && "$CLAW_EXE" --version 2>/dev/null | grep -q "no-LLVM legacy-only"; then
    CLAW_VARIANT="no-llvm"
fi
export CLAW_VARIANT
echo "=== C@ test suite variant: $CLAW_VARIANT (CLAW_EXE=${CLAW_EXE:-unset}) ==="

echo "=== Running C@ PRD Doc-Test Suite (tagged slice) ==="
bash "$SCRIPT_DIR/docs/run_doc_tests.sh"

echo ""
echo "=== Running C@ Documentation Command CLI Test Suite ==="
python3 "$SCRIPT_DIR/docs/run_doc_command_tests.py"

echo ""
echo "=== Running C@ Native Path Regression Suite ==="
python3 "$SCRIPT_DIR/codegen/native/run_native_path_tests.py"

echo ""
echo "=== Running C@ Windows CRT Argument Regression Suite ==="
python3 "$SCRIPT_DIR/codegen/native/run_windows_argv_tests.py"

echo ""
echo "=== Running C@ Frontend Test Suite ==="
bash "$SCRIPT_DIR/semantic/run_frontend_tests.sh"

echo ""
echo "=== Running C@ Terminal Transport Contract Suite ==="
python3 "$SCRIPT_DIR/cli/run_terminal_contract_tests.py"

echo ""
echo "=== Running C@ Lexer Comment Regression Suite ==="
bash "$SCRIPT_DIR/semantic/run_lexer_comment_tests.sh"

echo ""
echo "=== Running C@ MIR Formatter Golden Test Suite ==="
bash "$SCRIPT_DIR/ir/run_mir_tests.sh"
echo ""
echo "=== Running C@ MIR Check (CFG + drop/move/borrow dataflow) Test Suite ==="
bash "$SCRIPT_DIR/ir/run_mir_check_tests.sh"

echo ""
echo "=== Running C@ Backend LLVM Test Suite ==="
bash "$SCRIPT_DIR/codegen/backend/run_backend_tests.sh"

echo ""
echo "=== Running C@ Native Executable Test Suite ==="
bash "$SCRIPT_DIR/codegen/native/run_native_tests.sh"
echo ""
echo "=== Running C@ Allocation Fault-Injection Suite ==="
python3 "$SCRIPT_DIR/codegen/native/run_alloc_fault_tests.py"
echo ""
echo "=== Running C@ Fixed Alloca Native Regression Suite ==="
python3 "$SCRIPT_DIR/codegen/native/run_fixed_alloca_regression.py"
echo ""
echo "=== Running C@ PR25 Composition Integration Suite ==="
python3 "$SCRIPT_DIR/integration/run_composition_tests.py"
echo ""
echo "=== Running C@ Target-Directed Float Literal Regression Suite ==="
python3 "$SCRIPT_DIR/codegen/native/run_float_target_direct_tests.py"

echo ""
echo "=== Running C@ CLI Build Status Test Suite ==="
bash "$SCRIPT_DIR/cli/run_cli_status_tests.sh"

echo ""
echo "=== Running C@ CLI Diagnostic Format Suite ==="
bash "$SCRIPT_DIR/cli/run_diagnostic_format_tests.sh"

echo ""
echo "=== Running C@ CLI Build UX Contract Suite ==="
python3 "$SCRIPT_DIR/cli/run_build_ux_tests.py"

echo ""
echo "=== All C@ test suites passed successfully! ==="
