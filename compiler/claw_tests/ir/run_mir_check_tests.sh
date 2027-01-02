#!/usr/bin/env bash
# MIR check mode + pipeline gate over real programs: structural
# validation and drop/move/borrow dataflow must report no definite
# findings, and lowering through the MIR -> LIR gate must succeed.
# Definite-finding paths that valid source cannot produce are
# covered by compiler/claw_tests/ir/mir_analysis_tests.cpp (ctest mir-analysis).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
CLAW_DIR="$(cd -- "$SCRIPT_DIR/../../.." && pwd)"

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

check_ok "error-handling" "$CLAW_DIR/compiler/claw_tests/semantic/fixtures/revise_error_handling.cat"
check_ok "string-owner" "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_string_owner.cat"
check_ok "string-overwrite" "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_string_overwrite.cat"
check_ok "string-choice-drop" "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_string_choice_drop.cat"
check_ok "fixed-array-scan" "$SCRIPT_DIR/fixtures/fixed-array.cat"
check_ok "scan-reentry" "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_scan_reentry.cat"
check_ok "if-pick-values" "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_if_pick_values.cat"
check_ok "scope-refs" "$CLAW_DIR/compiler/claw_tests/semantic/fixtures/revise_scope_refs.cat"
check_ok "ref-mut-local" "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_maturity_ref_mut_local.cat"
check_ok "array-span" "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_maturity_array_span.cat"
check_ok "ref-mut-write-through" "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_ref_mut_scalar_write_through.cat"
check_ok "vec-push-pop" "$SCRIPT_DIR/fixtures/vec-push-pop.cat"
# Legacy-retirement Fase 1: Span[Float64] indexing and Vec.len on a
# parameter must be represented in HIR/MIR/LIR (not only run), pass
# mir-check with no definite findings, and lower through the gate.
span_vec_fixture="$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_span_float64_vec_len_param.cat"
check_ok "span-float64-vec-len-param" "$span_vec_fixture"
hir_output="$("$CLAW_EXE" hir "$span_vec_fixture")"
for expect in \
  "hir.fn span_first_two(values: Span[Float64]) -> Float64" \
  "values[0 : USize]" \
  "hir.fn vec_len_ref(values: ref Vec[Int32]) -> USize"; do
  if [[ "$hir_output" != *"$expect"* ]]; then
    echo "HIR missing expected form: $expect" >&2
    exit 1
  fi
done
mir_output="$("$CLAW_EXE" mir "$span_vec_fixture")"
for expect in \
  "index values[0] : Float64" \
  "index values[index] : Float64"; do
  if [[ "$mir_output" != *"$expect"* ]]; then
    echo "MIR missing expected form: $expect" >&2
    exit 1
  fi
done
lir_output="$("$CLAW_EXE" lir "$span_vec_fixture")"
for expect in \
  "index values[0] : Float64" \
  "hook builtin.Vec.len" \
  "hook builtin.Vec.span"; do
  if [[ "$lir_output" != *"$expect"* ]]; then
    echo "LIR missing expected form: $expect" >&2
    exit 1
  fi
done

# The move/borrow analyses must actually see work on a borrow-heavy
# program, not silently track nothing.
report="$("$CLAW_EXE" mir-check "$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_ref_mut_scalar_write_through.cat" 2>&1)"
if [[ "$report" != *"tracked-borrows="* || "$report" == *"tracked-borrows=0 "* ]]; then
  echo "mir-check tracked no borrows on ref-mut fixture" >&2
  echo "$report" >&2
  exit 1
fi

# Legacy-retirement Fase 1 (Fase 0 probe): nested field reads through
# a borrowed aggregate (value.inner.left) are represented in
# HIR/MIR/LIR as ref-typed projections and pass mir-check.
nested_fixture="$CLAW_DIR/compiler/claw_tests/codegen/native/fixtures/revise_borrowed_nested_field.cat"
check_ok "borrowed-nested-field" "$nested_fixture"
hir_output="$("$CLAW_EXE" hir "$nested_fixture")"
for expect in \
  "hir.fn nested_scalar(value: ref Outer) -> Int32" \
  "return value.inner.left : Int32" \
  "pair_total(ref value.inner : ref Pair)"; do
  if [[ "$hir_output" != *"$expect"* ]]; then
    echo "HIR missing expected nested form: $expect" >&2
    exit 1
  fi
done
mir_output="$("$CLAW_EXE" mir "$nested_fixture")"
for expect in \
  "field value.inner : ref revise_borrowed_nested_field::Pair" \
  "field %t0.left : Int32" \
  "field %t1.value : Int32"; do
  if [[ "$mir_output" != *"$expect"* ]]; then
    echo "MIR missing expected nested form: $expect" >&2
    exit 1
  fi
done
lir_output="$("$CLAW_EXE" lir "$nested_fixture")"
for expect in \
  "field value.inner : ref revise_borrowed_nested_field::Pair [proven-safe]" \
  "field %t0.left : Int32 [proven-safe]"; do
  if [[ "$lir_output" != *"$expect"* ]]; then
    echo "LIR missing expected nested form: $expect" >&2
    exit 1
  fi
done

# Sealed MIR fallbacks: a Unit static lowers to the "unit" value,
# never the "<unknown_init>" placeholder, and passes the gate.
check_ok "static-unit" "$SCRIPT_DIR/fixtures/static-unit.cat"
mir_output="$("$CLAW_EXE" mir "$SCRIPT_DIR/fixtures/static-unit.cat")"
if [[ "$mir_output" != *"mir.static marker: Unit = unit"* ]]; then
  echo "MIR static Unit did not lower to the unit value" >&2
  echo "$mir_output" >&2
  exit 1
fi
if [[ "$mir_output" == *"<unknown_init>"* ]]; then
  echo "MIR still carries the <unknown_init> placeholder" >&2
  exit 1
fi

# A closure-field call through a temporary receiver carries the
# declared field signature: no "<unknown>" placeholder reaches
# MIR, mir-check reports a clean program, and the temporary owner
# (not the loaded field copy) drops after the call.
closure_field_fixture="$SCRIPT_DIR/fixtures/closure-field-call.cat"
echo "[mir-check/closure-field] closure-field-call"
report="$("$CLAW_EXE" mir-check "$closure_field_fixture" 2>&1)"
if [[ "$report" == *"code=placeholder-value"* || "$report" == *"<unknown>"* ]]; then
  echo "mir-check still reports a placeholder for the closure-field call" >&2
  echo "$report" >&2
  exit 1
fi
if [[ "$report" != *"mir-check result=ok definite=0"* ]]; then
  echo "closure-field call must pass mir-check cleanly" >&2
  echo "$report" >&2
  exit 1
fi
mir_output="$("$CLAW_EXE" mir "$closure_field_fixture")"
if [[ "$mir_output" != *"[builtin=Closure.call]"* ||
      "$mir_output" != *": Int32 [builtin=Closure.call]"* ||
      "$mir_output" == *"<unknown>"* ]]; then
  echo "MIR closure-field call is not typed by the field signature" >&2
  echo "$mir_output" >&2
  exit 1
fi
if [[ "$mir_output" != *"drop %t0 : closure-field-call::Box"* ]]; then
  echo "MIR must drop the temporary owner after the closure-field call" >&2
  echo "$mir_output" >&2
  exit 1
fi
if ! "$CLAW_EXE" lir "$closure_field_fixture" >/dev/null 2>&1; then
  echo "lir lowering must succeed for the closure-field call" >&2
  exit 1
fi

# Builtin/foreign/closure call arguments, consuming pick/try
# scrutinees, and scan borrows are tracked by the MIR dataflow:
# the fixture must report no untracked call args/receivers and
# nonzero moves/scrutinee-consumes/scan-borrows. Definite paths
# for these shapes are in mir_analysis_tests.cpp.
tracked_fixture="$SCRIPT_DIR/fixtures/mir-dataflow-tracked.cat"
check_ok "mir-dataflow-tracked" "$tracked_fixture"
report="$("$CLAW_EXE" mir-check "$tracked_fixture" 2>&1)"
for expect in \
  "moves=5" \
  "untracked-call-args=0" \
  "untracked-receivers=0" \
  "scrutinee-consumes=2" \
  "scan-borrows=2" \
  "untracked-borrow-bindings=0"; do
  if [[ "$report" != *"$expect"* ]]; then
    echo "mir-check tracked fixture missing $expect" >&2
    echo "$report" >&2
    exit 1
  fi
done

# Picking Maybe/Result[Id[owned]] (and Maybe[Span[owned]]) does not
# consume the scrutinee: Id stores no payload and Span is a view, so
# a second pick and the scheduled scope drop are both legal. The MIR
# lowering once stamped these consumed via the phantom Id parameter
# and the gate reported drop-after-move/use-after-move.
id_handle_fixture="$SCRIPT_DIR/fixtures/mir-pick-id-handle.cat"
check_ok "mir-pick-id-handle" "$id_handle_fixture"
report="$("$CLAW_EXE" mir-check "$id_handle_fixture" 2>&1)"
if [[ "$report" != *"scrutinee-consumes=0"* ]]; then
  echo "mir-check Id/Span handle picks must not consume the scrutinee" >&2
  echo "$report" >&2
  exit 1
fi

# Scan items and reborrows rooted at a function parameter are
# tracked: parameters carry no backend binding key, so the scan
# root is stamped "$place.<name>" and keyless parameter events
# map to the same identity in the borrow check. Before this, the
# fixture reported scan-borrows=0, tracked-borrows=0, and
# untracked-borrow-bindings=1. With borrow provenance merged,
# the Span parameter carrier is counted too (tracked-borrows=9
# since integrasi55 bound-store provenance counting).
# Definite paths (push through the parameter root during the
# scan / while a reborrow is live) are in
# mir_borrow_analysis_tests.cpp.
param_root_fixture="$SCRIPT_DIR/fixtures/mir-dataflow-param-root.cat"
check_ok "mir-dataflow-param-root" "$param_root_fixture"
report="$("$CLAW_EXE" mir-check "$param_root_fixture" 2>&1)"
for expect in \
  "scan-borrows=3" \
  "tracked-borrows=9" \
  "untracked-borrow-bindings=0"; do
  if [[ "$report" != *"$expect"* ]]; then
    echo "mir-check param-root fixture missing $expect" >&2
    echo "$report" >&2
    exit 1
  fi
done

# Borrow provenance: carrier bindings, pick/try token
# inheritance, closure captures, branch-merged views, static
# text, and parameter-derived borrows are tracked, with no
# untracked borrow bindings. Definite paths for these shapes
# are in mir_borrow_analysis_tests.cpp.
provenance_fixture="$SCRIPT_DIR/fixtures/mir-borrow-provenance.cat"
check_ok "mir-borrow-provenance" "$provenance_fixture"
report="$("$CLAW_EXE" mir-check "$provenance_fixture" 2>&1)"
for expect in \
  "tracked-borrows=12" \
  "untracked-borrow-bindings=0"; do
  if [[ "$report" != *"$expect"* ]]; then
    echo "mir-check provenance fixture missing $expect" >&2
    echo "$report" >&2
    exit 1
  fi
done

# Closure-call borrow provenance: a borrow returned from a
# closure call is tracked as the may-set of captures and
# borrow-typed arguments, and a static method return borrows
# no owner. Neither counts untracked.
closure_fixture="$SCRIPT_DIR/fixtures/mir-closure-call-borrow.cat"
check_ok "mir-closure-call-borrow" "$closure_fixture"
report="$("$CLAW_EXE" mir-check "$closure_fixture" 2>&1)"
if [[ "$report" != *"untracked-borrow-bindings=0"* ]]; then
  echo "mir-check closure-call fixture has untracked borrows" >&2
  echo "$report" >&2
  exit 1
fi

# The conflicting form is now rejected by the frontend ownership
# checker (check/build parity) before MIR runs, framed as a
# CAT0201 user diagnostic with tutor help, never an internal
# error. The MIR gate remains as a second layer behind it.
conflict_fixture="$SCRIPT_DIR/fixtures/mir-closure-call-borrow-conflict.cat"
if report="$("$CLAW_EXE" mir-check "$conflict_fixture" 2>&1)"; then
  echo "mir-check closure-call conflict unexpectedly passed" >&2
  echo "$report" >&2
  exit 1
fi
if [[ "$report" != *"error[CAT0201]"* ||
      "$report" != *"while \`text\` is still borrowed"* ||
      "$report" == *"internal error"* ]]; then
  echo "mir-check closure-call conflict not rejected at frontend" >&2
  echo "$report" >&2
  exit 1
fi
if gate_output="$("$CLAW_EXE" lir "$conflict_fixture" 2>&1)"; then
  echo "lir gate closure-call conflict unexpectedly passed" >&2
  echo "$gate_output" >&2
  exit 1
fi
if [[ "$gate_output" != *"error[CAT0201]"* ||
      "$gate_output" == *"internal error"* ||
      "$gate_output" == *"compiler bug"* ]]; then
  echo "lir gate closure-call conflict framing is not CAT0201 user error" >&2
  echo "$gate_output" >&2
  exit 1
fi

# A borrow of an anonymous temporary stored in a named binding
# (`val part = make().view()`) escapes the temporary owner. The
# frontend now rejects this binding form at check time with a
# tutored CAT0114 user diagnostic (never an internal error), so
# it no longer reaches the MIR definite temporary-borrow-escape
# finding; that MIR layer stays as the second gate for forms
# that do reach it (unit-covered in mir_borrow_analysis_tests).
# The transient form (used only inside the creating statement,
# pick, or scan) stays legal.
check_ok "mir-temporary-borrow-transient" "$SCRIPT_DIR/fixtures/mir-temporary-borrow-transient.cat"
escape_fixture="$SCRIPT_DIR/fixtures/mir-temporary-borrow-escape.cat"
for mode in check mir-check lir; do
  if gate_output="$("$CLAW_EXE" "$mode" "$escape_fixture" 2>&1)"; then
    echo "$mode temporary-borrow escape unexpectedly passed" >&2
    echo "$gate_output" >&2
    exit 1
  fi
  if [[ "$gate_output" != *"error[CAT0114]"* ||
        "$gate_output" != *"view refers to a temporary value"* ||
        "$gate_output" == *"internal error"* ||
        "$gate_output" == *"compiler bug"* ||
        "$gate_output" == *"lifetime"* ]]; then
    echo "$mode temporary-borrow escape framing is not CAT0114 user error" >&2
    echo "$gate_output" >&2
    exit 1
  fi
done

# `claw check` runs the same MIR gate as build (MS-06): a borrow
# of an anonymous temporary stored into a Maybe carrier, or
# returned from a closure, passes the AST pass but is a definite
# temporary-borrow-escape in MIR. Check and the lir gate reject
# both with the same CAT0202 user diagnostic (never an internal
# error, never lifetime wording); mir-check reports the definite
# finding. The named-owner pair passes check and the gate.
check_ok "mir-temporary-borrow-maybe-named" "$SCRIPT_DIR/fixtures/mir-temporary-borrow-maybe-named.cat"
named_output="$("$CLAW_EXE" check "$SCRIPT_DIR/fixtures/mir-temporary-borrow-maybe-named.cat" 2>&1)"
if [[ "$named_output" != *"Check passed for module: mir-temporary-borrow-maybe-named"* ]]; then
  echo "check must pass the named-owner Maybe/closure pair" >&2
  echo "$named_output" >&2
  exit 1
fi
for escape_fixture in \
  "$SCRIPT_DIR/fixtures/mir-temporary-borrow-maybe-escape.cat" \
  "$SCRIPT_DIR/fixtures/mir-temporary-borrow-closure-escape.cat"; do
  for mode in check lir; do
    if gate_output="$("$CLAW_EXE" "$mode" "$escape_fixture" 2>&1)"; then
      echo "$mode $(basename "$escape_fixture") unexpectedly passed" >&2
      echo "$gate_output" >&2
      exit 1
    fi
    if [[ "$gate_output" != *"error[CAT0202]"* ||
          "$gate_output" != *"borrows a temporary value"* ||
          "$gate_output" == *"internal error"* ||
          "$gate_output" == *"compiler bug"* ||
          "$gate_output" == *"lifetime"* ]]; then
      echo "$mode $(basename "$escape_fixture") framing is not CAT0202 user error" >&2
      echo "$gate_output" >&2
      exit 1
    fi
  done
  if report="$("$CLAW_EXE" mir-check "$escape_fixture" 2>&1)"; then
    echo "mir-check $(basename "$escape_fixture") unexpectedly passed" >&2
    echo "$report" >&2
    exit 1
  fi
  if [[ "$report" != *"code=temporary-borrow-escape"* ||
        "$report" != *"definite=1"* ]]; then
    echo "mir-check $(basename "$escape_fixture") missing definite temporary-borrow-escape" >&2
    echo "$report" >&2
    exit 1
  fi
done

# Anonymous-temporary provenance: scan items over a temporary
# or literal iterable and a pick payload over a temporary
# scrutinee root at the temporary slot, so all five scans
# count as scan borrows and no borrow binding is untracked.
# Before, the pick payload counted untracked=1 and none of
# the five scans counted. The dangerous pair (mutating the
# scanned projection's owner mid-scan) stays CAT0202 at
# check, like the Maybe temporary escape above.
anon_fixture="$SCRIPT_DIR/fixtures/mir-anonymous-temporary-provenance.cat"
check_ok "mir-anonymous-temporary-provenance" "$anon_fixture"
report="$("$CLAW_EXE" mir-check "$anon_fixture" 2>&1)"
for expect in \
  "scan-borrows=5" \
  "untracked-borrow-bindings=0"; do
  if [[ "$report" != *"$expect"* ]]; then
    echo "mir-check anonymous-temporary fixture missing $expect" >&2
    echo "$report" >&2
    exit 1
  fi
done
# Stamped provenance sources: operator Str/Maybe[Span]/
# static/scan results, a merged operator carrier, a by-value
# operator temporary, scoped field rebind, view-aggregate
# choose rebind, and a move-capture closure all root their
# borrow bindings, so none is untracked. Before the stamps
# the operator and scoped-field bindings counted untracked
# (and mutating their source owner passed the gate).
stamp_fixture="$SCRIPT_DIR/../semantic/fixtures/revise_borrow_carrier_stamp_provenance.cat"
check_ok "borrow-carrier-stamp-provenance" "$stamp_fixture"
report="$("$CLAW_EXE" mir-check "$stamp_fixture" 2>&1)"
if [[ "$report" != *"untracked-borrow-bindings=0"* ]]; then
  echo "mir-check stamp-provenance fixture has untracked borrow bindings" >&2
  echo "$report" >&2
  exit 1
fi
# Closure-environment provenance: move-env/static/borrow/
# field/merge/identity closure results and the popped Fn all
# root their borrow bindings, so none is untracked.
env_fixture="$SCRIPT_DIR/../semantic/fixtures/revise_borrow_closure_env_provenance.cat"
check_ok "borrow-closure-env-provenance" "$env_fixture"
report="$("$CLAW_EXE" mir-check "$env_fixture" 2>&1)"
if [[ "$report" != *"untracked-borrow-bindings=0"* ]]; then
  echo "mir-check closure-env fixture has untracked borrow bindings" >&2
  echo "$report" >&2
  exit 1
fi
# Integrasi59 residual: Maybe bound-result stores in
# return values, extraction returns, direct-maker
# stores after the carrier's last call, and proven
# helper stores returning a value lower through the
# MIR gate with no definite findings.
check_ok "i59-maybe-return-helper-ret" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i59_maybe_return_helper_ret_native.cat"
# Integrasi60 residual: proven helper stores
# (direct maker, branch, bound-result, extraction)
# lower through the MIR gate with no definite
# findings; the must-store stamp, not the may-store
# summary, decides the stored-element move.
check_ok "i60-residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i60_residual_native.cat"
# Integrasi61 residual: emptied-container drops,
# exactly-once loop/scan helper stores, maker
# literal stores, and harmless bound-result
# assigns lower through the MIR gate with no
# definite findings.
check_ok "i61-residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i61_residual_native.cat"
# Integrasi62 residual: field-container exact
# counts, loop/scan skip helper stores, Array
# parameter and counted-place scans, a closure
# capturing a parameter beside the store, and a
# shadowing disjoint helper view lower through
# the MIR gate with no definite findings.
check_ok "i62-residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i62_residual_native.cat"
# Integrasi60 audit: wrapped or computed helper
# views reading/rebinding with the carrier live
# and assigning after its last call lower
# through the MIR gate with no definite findings.
check_ok "i60-wrapped-view-legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i60_wrapped_view_legal_native.cat"
# Integrasi61 audit: closure block-body-returned,
# closure-alias, and picked try_span helper views
# reading with the carrier live and assigning
# after its last call lower through the MIR gate
# with no definite findings.
check_ok "i61-block-view-legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i61_block_view_legal_native.cat"
# Integrasi62 audit: other-element stores beside
# a proven helper store keeping every handed-back
# old element intact lower through the MIR gate
# with no definite findings.
check_ok "i62-other-store-legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i62_other_store_legal_native.cat"
# Integrasi63 residual: a scan-over-parameter
# helper store proven nonempty at the call site
# and bound `try_span` if-tail/closure wrappers
# lower through the MIR gate with no definite
# findings.
check_ok "i63-residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i63_residual_native.cat"
# Integrasi64 residual: side scans, parameter
# aliases, and nested field assignment lower
# through the MIR gate with no definite
# findings.
check_ok "i64-residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i64_residual_native.cat"
# Integrasi65 residual: target side scans,
# call-result scans, returned views, and
# nested tuple assignment lower through the
# MIR gate with no definite findings.
check_ok "i65-residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i65_residual_native.cat"
# Integrasi69 residual: sentinel helpers in
# `drop` and bound-extraction reassign lower
# through the MIR gate with no definite
# findings.
check_ok "i69-residual" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i69_residual_native.cat"
# std.io buffered streams (i70): the reader/writer
# handles, refill/flush loops and flush-on-drop lower
# through the MIR gate with no definite findings.
check_ok "std-io-buffered" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_io_buffered_native.cat"
# std.path + std.fs scalar operations + std.process
# current_dir/exit (i72) lower through the MIR gate with no
# definite findings.
check_ok "std-path-fs-process" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_path_fs_process_native.cat"
# std parity fixture (fs/io/process) lowers through the
# MIR gate with no definite findings.
check_ok "std-parity" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_parity_native.cat"
check_ok "windows-foreign" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_windows_foreign/main.cat"
check_ok "std-fs-windows-parity" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_std_fs_windows_parity_native.cat"
# Integrasi70: imported field-only helpers handed
# the whole `ref mut self` in `drop` lower through
# the MIR gate with no definite findings.
check_ok "i70-drop-imported-legal" \
  "$SCRIPT_DIR/../codegen/native/fixtures/revise_i70_drop_imported_legal"
mutate_fixture="$SCRIPT_DIR/fixtures/mir-scan-projection-mutate.cat"
if gate_output="$("$CLAW_EXE" check "$mutate_fixture" 2>&1)"; then
  echo "check scan-projection mutate unexpectedly passed" >&2
  echo "$gate_output" >&2
  exit 1
fi
if [[ "$gate_output" != *"error[CAT0202]"* ||
      "$gate_output" == *"internal error"* ||
      "$gate_output" == *"lifetime"* ]]; then
  echo "check scan-projection mutate framing is not CAT0202 user error" >&2
  echo "$gate_output" >&2
  exit 1
fi

# The escape in an imported module is caught too, and every
# command that runs the MIR gate points the diagnostic at the
# defining file (src/lib.cat:17:5, with its source snippet),
# never at the entry file: the span's line/column belong to
# src/lib.cat, and main.cat has no line 17 to show. The source
# path travels with the unit into MIR, so check and the
# MIR -> LIR boundary (lir/llvm/build) agree exactly on code,
# path, span, and tutor help. Build/llvm run only on the
# product binary; the frontend-only variant rejects them by
# name before the gate, and lir pins the same boundary there.
imported_fixture="$SCRIPT_DIR/fixtures/mir-check-imported-escape/main.cat"
imported_modes=(check lir)
version_output="$("$CLAW_EXE" --version 2>&1 || true)"
if [[ "$version_output" != *"no-LLVM frontend-only variant"* ]]; then
  imported_modes+=(llvm build)
fi
imported_tmp="$(mktemp -d)"
trap 'rm -rf "$imported_tmp"' EXIT
for mode in "${imported_modes[@]}"; do
  if [[ "$mode" == "build" ]]; then
    if gate_output="$("$CLAW_EXE" build "$imported_fixture" "$imported_tmp/out" 2>&1)"; then
      echo "build imported-module escape unexpectedly passed" >&2
      echo "$gate_output" >&2
      exit 1
    fi
    if [[ -e "$imported_tmp/out" ]]; then
      echo "build imported-module escape produced an executable" >&2
      exit 1
    fi
  elif gate_output="$("$CLAW_EXE" "$mode" "$imported_fixture" 2>&1)"; then
    echo "$mode imported-module escape unexpectedly passed" >&2
    echo "$gate_output" >&2
    exit 1
  fi
  if [[ "$gate_output" != *"error[CAT0202]"* ||
        "$gate_output" != *"src/lib.cat:17:5"* ||
        "$gate_output" != *"part = Some(make().view())"* ||
        "$gate_output" != *"Keep the owner in its own variable first"* ||
        "$gate_output" == *"mir-check-imported-escape/main.cat"* ||
        "$gate_output" == *"internal error"* ||
        "$gate_output" == *"compiler bug"* ||
        "$gate_output" == *"lifetime"* ]]; then
    echo "$mode imported-module escape diagnostic does not point at src/lib.cat:17:5" >&2
    echo "$gate_output" >&2
    exit 1
  fi
done

# The mir-check report itself names the defining file per finding
# (at=<path>:<line>:<col>, the check/build diagnostic shape), for
# an imported module and for the entry file alike; a bare
# line=/col= without a path is not enough to locate a finding.
echo "[mir-check/path] imported-escape report path"
if report="$("$CLAW_EXE" mir-check "$imported_fixture" 2>&1)"; then
  echo "mir-check imported-escape unexpectedly passed" >&2
  echo "$report" >&2
  exit 1
fi
if [[ "$report" != *"code=temporary-borrow-escape"* ||
      "$report" != *"at="*"src/lib.cat:17:5"* ||
      "$report" == *"mir-check-imported-escape/main.cat"* ||
      "$report" == *" line="* ]]; then
  echo "mir-check imported-escape finding does not point at src/lib.cat:17:5" >&2
  echo "$report" >&2
  exit 1
fi
echo "[mir-check/path] entry-escape report path"
entry_escape_fixture="$SCRIPT_DIR/fixtures/mir-temporary-borrow-maybe-escape.cat"
if report="$("$CLAW_EXE" mir-check "$entry_escape_fixture" 2>&1)"; then
  echo "mir-check entry-escape unexpectedly passed" >&2
  echo "$report" >&2
  exit 1
fi
if [[ "$report" != *"code=temporary-borrow-escape"* ||
      "$report" != *"at="*"fixtures/mir-temporary-borrow-maybe-escape.cat:25:5"* ||
      "$report" == *" line="* ]]; then
  echo "mir-check entry-escape finding does not point at its file:25:5" >&2
  echo "$report" >&2
  exit 1
fi

echo "mir-check tests passed"
