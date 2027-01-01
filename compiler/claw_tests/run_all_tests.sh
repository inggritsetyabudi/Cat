#!/usr/bin/env bash
set -Eeuo pipefail
trap 'echo "::error::run_all failed at line $LINENO: $BASH_COMMAND"' ERR

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"

# Product contract: claw build uses the only backend, llvm-direct-lld (no flag,
# no external clang). The frontend-only no-LLVM build cannot run this
# suite (build/run are rejected there); its contract is the ctest
# native-no-llvm-rejection suite instead.
echo "=== C@ test suite (CLAW_EXE=${CLAW_EXE:-unset}) ==="

echo "=== Running C@ Syntax Inventory Guard Suite ==="
python3 "$SCRIPT_DIR/semantic/run_syntax_inventory_guard.py"
python3 "$SCRIPT_DIR/semantic/audit_frontend_inventory.py" --quiet
echo ""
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
echo "=== Running C@ Property/Fuzz Gate (deterministic seed) ==="
python3 "$SCRIPT_DIR/fuzz/run_property_fuzz_gate.py"
echo ""
echo "=== Running C@ Coverage-Guided Fuzz Gate (libFuzzer, fixed seed) ==="
# Needs the dedicated instrumented harness build (build-fuzz,
# -DCLAW_BUILD_FUZZ_HARNESS=ON); the product build cannot carry
# SanitizerCoverage. Skipped loudly, never silently, when the
# harness path is not provided.
if [ -n "${CLAW_FUZZ_EXE:-}" ]; then
python3 "$SCRIPT_DIR/fuzz/run_coverage_fuzz_gate.py" --harness "$CLAW_FUZZ_EXE"
else
echo "skipped: CLAW_FUZZ_EXE unset (build the harness in build-fuzz; see compiler/claw_tests/fuzz/README.md)"
fi
echo ""
echo "=== Running C@ Malformed-Input Robustness Suite ==="
python3 "$SCRIPT_DIR/semantic/run_robustness_tests.py"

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
echo "=== Running C@ EINTR Fault-Injection Suite ==="
python3 "$SCRIPT_DIR/codegen/native/run_eintr_fault_tests.py"
echo ""
echo "=== Running C@ Drop Close-on-Drop Ulimit Suite ==="
python3 "$SCRIPT_DIR/codegen/native/run_drop_ulimit_tests.py"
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
echo "=== Running C@ Compatibility Edition Suite ==="
python3 "$SCRIPT_DIR/cli/run_compat_tests.py"
echo ""
echo "=== Running C@ Fingerprint Cache Suite ==="
python3 "$SCRIPT_DIR/cli/run_fingerprint_cache_tests.py"
echo ""
echo "=== Running C@ CLI AST Dump Suite ==="
python3 "$SCRIPT_DIR/cli/run_ast_tests.py"

echo ""
echo "=== All C@ test suites passed successfully! ==="
