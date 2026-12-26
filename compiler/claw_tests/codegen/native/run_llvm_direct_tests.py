#!/usr/bin/env python3
"""Integration checks for the only native backend (llvm-direct-lld).

Candidate builds are plain `claw build` (no backend flag exists), so
they exercise the only backend exactly as users get it. Admitted fixtures must execute
identically to the pinned expected stdout in debug and
release. A rejected fixture must fail with an admission diagnostic,
leave prior artifacts byte-identical, and never fall back.
"""
from __future__ import annotations

import argparse
import json
import os
import re
from pathlib import Path
import subprocess
import sys
from typing import Any

HERE = Path(__file__).resolve().parent
FIXTURES = HERE / "fixtures"
INTEGRATION = HERE.parent.parent / "integration" / "fixtures"
FRONTEND = HERE.parent.parent / "semantic" / "fixtures"

ADMITTED = {
    "single-file": (FIXTURES / "revise_single_file.cat", "3\n"),
    # Safe integer conversion x.to[T]() -> Maybe[T] (PRD section
    # 22 point 13), exact in debug and release.
    "to-conversion": (
        FIXTURES / "revise_to_conversion.cat",
        "100\nnone\n-5\n127\nnone\nnone\n100\nnone\n100\n100\n"
        "none\n100\n-2147483648\nnone\n9223372036854775807\nnone\n"
        "170141183460469231731687303715884105727\nnone\n100\nnone\n42\n"),
    # Unit collection elements + stored Unit (points 5 and 12).
    "unit-collections": (
        FIXTURES / "revise_unit_collections.cat",
        "3\n4\n2\n2\n0\n2\n0\n72\n"),
    "pool-unit-payload": (
        FIXTURES / "revise_pool_unit_payload.cat", "1\n"),
    # Zero-size stored types (ratified design decision, 2026-12-25): Empty and
    # shapes of only zero-size fields in Vec/Array/Span/Set/
    # Map/Queue/Arena/Pool, generic fn/method/shape at
    # zero-size, derive Hash/Equal constant/true (Set at most
    # one, Map one key), scan/get/pop/replace/remove order,
    # holder fields, nested containers. Internal one-byte
    # dummy slot; exact debug and release.
    "zero-size-containers": (
        FIXTURES / "revise_zero_size_containers.cat",
        "true\ntrue\ntrue\ntrue\nEmpty { }\nOnlyUnit { u: () }\nNested { e: Empty { }, o: OnlyUnit { u: () } }\ntrue\n"
        "Wrap { v: Empty { } }\ntrue\ntrue\n1\n4\ntrue\ntrue\n4\n"
        "2\n5\n4\n3\n1\n200\n200\n0\n"
        "7\n3\ntrue\ntrue\n3\n2\n3\n2\n"
        "true\n2\ntrue\ntrue\ntrue\ntrue\n3\ntrue\n"
        "false\n1\n2\ntrue\ntrue\n1\n1\nfalse\n"
        "true\n1\ntrue\n0\ntrue\n1\n1\n1\n"
        "2\n2\n1\n3\n3\n0\n4\n2\n"
        "1\n2\ntrue\ntrue\n1\n2\n1\nfirst\n"
        "second\n1\n3\n3\ntrue\n2\n1\n1\n"
        "0\ntrue\n2\ntrue\ntrue\ntrue\ntrue\n3\n"
        "0\n3\n2\ntrue\ntrue\n4\ntrue\n0\n"
        "6\ntrue\n1\n7\ntrue\n9\n2\n3\n"
        "1\ntrue\ntrue\n"),
    # Control runs only; the OOM paths execute in
    # run_alloc_fault_tests.py (native-alloc-fault).
    "zero-size-vec-try-push-oom": (
        FIXTURES / "revise_zero_size_vec_try_push_oom.cat",
        "stored\n5\nstored\n6\n6\n"),
    "zero-size-queue-try-push-oom": (
        FIXTURES / "revise_zero_size_queue_try_push_oom.cat",
        "stored\n5\nstored\n6\n5\n1\n"),
    "zero-size-vec-push-oom-abort": (
        FIXTURES / "revise_zero_size_vec_push_oom_abort.cat",
        "unreachable\n"),
    "zero-size-queue-push-oom-abort": (
        FIXTURES / "revise_zero_size_queue_push_oom_abort.cat",
        "unreachable\n"),
    "zero-size-set-insert-oom-abort": (
        FIXTURES / "revise_zero_size_set_insert_oom_abort.cat",
        "true\n1\n"),
    "zero-size-map-insert-oom-abort": (
        FIXTURES / "revise_zero_size_map_insert_oom_abort.cat",
        "stored\n1\n"),
    "unit-value": (
        FRONTEND / "scalar_final" / "revise_unit_value.cat", "1\n10\n"),
    "implicit-return": (FIXTURES / "revise_implicit_return.cat", "42\n"),
    # Ownership slice: aggregate (shape/tuple) + choice + try + owned drop
    # as one admission unit. Expected stdout is pinned;
    # the default run must match it exactly.
    "tuples": (FIXTURES / "revise_tuples.cat",
               "42\n42\n42\n42\n42\n42\n42\nfloat-ok\n"),
    "tuple-destructuring": (FIXTURES / "revise_tuple_destructuring.cat",
                            "1\n2\n3\n5\n6\n6\n7\n7\n"),
    "tuple-nested-destructuring": (
        FIXTURES / "revise_tuple_nested_destructuring.cat",
        "nested-factory\n1\n2\n3\n6\n5\n6\n7\n6\n8\n9\n8\n2\n3\n4\n2\n1\n"),
    "tuple-pick": (FIXTURES / "revise_tuple_pick.cat",
                   "selector-once\n18\nselector-once\n19\n0\n7\n"),
    "pick-nested-patterns": (
        FIXTURES / "revise_pick_nested_patterns.cat",
        "1\n100\n3\n4\n7\n7\n30\n6\n33\n44\n0\n42\n1\n2\n"
        "owned\nnone\nfailed\n1\n3\n8\n5\nscrutinee-once\n41\n66\n77\n55\n"),
    # Pick over a borrowed choice binds an owned-containing
    # payload as a read-only `ref payload` view of the owner's
    # slot (25 Des 2026): hand-written Hash/Equal for a
    # String-payload choice key with Set/Map/scan, copy+wildcard
    # blocker shape, nested and pick-expression bindings,
    # projection and returned-`ref` scrutinees, generic `ref T`,
    # shape/Vec/Array/Fn/Pool/Anchor/zero-size payloads, deferred
    # outer `ref String`, closure capturing the owner. Exact
    # debug and release.
    "pick-ref-owned-payload-native": (
        FIXTURES / "revise_pick_ref_owned_payload_native.cat",
        "true\nfalse\ntrue\ntrue\ntrue\n4\ntrue\n0\n"
        "1\n2\n-1\n1\nalpha\nbeta\n7\nempty\n"
        "alpha\n2\nalpha\nalpha\nalpha\n5\nnamed-wild\nalpha\n"
        "alpha\nnum\n3\npayload\n9\ng\ndeep\ndeep\n"
        "expr\nheld\n5\nreturned\nreturned\ntrue\n41\n3\n"
        "pt\n2\nbb\nyy\nx\nyy\nnothing\n42\n"
        "pooled\n1\nanchored\n7\nnothing\ndeferred\nafter\n7\n"),
    "tuple-owned-destructuring": (
        FIXTURES / "revise_tuple_owned_destructuring.cat",
        "factory\n11\n22\nafter-multi-wildcard\nfactory\n11\n22\n11\n22\n"
        "factory\n11\n22\n22\n22\nfactory\n11\n22\n11\n0\n31\n32\n32\n"
        "41\n42\n43\nfactory\n11\n22\n22\n"),
    "anchor": (FIXTURES / "revise_anchor.cat", "anchor\n"),
    "anchor-choice": (FIXTURES / "revise_anchor_choice.cat", "choice\nnone\n"),
    "string-shape-drop": (FIXTURES / "revise_string_shape_drop.cat", "after\n"),
    "string-choice-drop": (FIXTURES / "revise_string_choice_drop.cat", "drop-ok\n"),
    # Payload-less user choice variants (integration batch 22): all-less
    # and mixed choices, bare-case construction at every
    # expected-type position including a comparison operand,
    # pick/is/derive Show, owned-to-payload-less rebind drop.
    # Exact debug and release.
    "choice-payloadless-native": (
        FIXTURES / "revise_choice_payloadless_native.cat",
        "green\ntrue\nfalse\ntrue\ntrue\ntrue\ngreen\nblue\nred\n"
        "blue\n4\n1\n2\n3\n3\ntrue\nred\ngreen\ntrue\non\noff\n"
        "true\nSome(blue)\nNone\nOk(red)\n0\n41\n9\ntrue\n7\ntrue\n"),
    # Bare-case sibling/generic inference (integration batch 23): branch
    # tails and generic arguments take the expected type the
    # sibling branch or generic binding determines, either
    # order, nested tails, payload case with branch local,
    # ambiguous name picked by the sibling, generic choice,
    # collection tail, shadow variable wins. Exact debug and
    # release.
    "bare-case-sibling-generic-native": (
        FIXTURES / "revise_bare_case_sibling_generic_native.cat",
        "green\ngreen\nred\ngreen\nred\nnone\ntrue\ngreen\ngreen\n"
        "42\n7\noff\ngreen\ngreen\nred\ngreen\ngreen\ngreen\n"
        "none\ngreen\ngreen\noff\ngreen\nred\nred\n"),
    # Bare-case collection sibling inference: vec/array/set
    # elements and map keys/values (separate pools) take the
    # expected type sibling elements determine, either order;
    # nested literal, payload case, ambiguous name picked by
    # the sibling, shadow variable wins. Exact debug/release.
    "bare-case-collection-native": (
        FIXTURES / "revise_bare_case_collection_native.cat",
        "red\ngreen\nblue\ngreen\nred\ngreen\nblue\n2\ntrue\n"
        "2\n2\ngreen\n2\n20\ngreen\n42\nnone\nblue\n"),
    # Bare-case pick scrutinee inference: the branch patterns
    # determine the scrutinee choice (ambiguous name picked by
    # the other patterns, nested pick/if/generic-call
    # scrutinees, generic choice bound by payload and nested
    # patterns, try operands bound by declared/propagated
    # types, shadow variable wins, shared choices across
    # modules). Exact debug and release.
    "bare-case-scrutinee-workspace": (
        FIXTURES / "revise_bare_case_scrutinee_workspace" / "main.cat",
        "1\n30\n3\n1\n1\n2\n1\n1\n1\n7\n0\n2\n1\n1\n5\n3\n7\n1\n9\n"),
    # Bare-case receiver/closure/is inference: method arity/
    # argument/payload, `is` tag, generic/sibling/return
    # closure binders, comparison/operator operands, Show
    # positions, generic choice bound by payload/method
    # argument, shadow variable wins, shared choice across
    # modules under an import alias. Exact debug and release.
    "bare-case-receiver-closure-is-workspace": (
        FIXTURES / "revise_bare_case_receiver_closure_is_workspace" / "main.cat",
        "green\n2\n10\n5\nsignal\nnone\nsignal\non(7)\nSome(green)\n"
        "blue\nfalse\nfalse\nfalse\nfalse\nfalse\ntrue\n2\n3\n"
        "2\n2\nfalse\nfalse\nblue\ngreen\nblue\non(green)\n"
        "green\ncrimson\nazure\nfalse\nfalse\ntrue\n3\ntrue\n"),
    "string-owner": (
        FIXTURES / "revise_string_owner.cat",
        "static literal\nstatic literal\nstatic literal\nstatic literal\n"
        "static literal\nowned return\nowned return\nowned return\n\u00e9\n"),
    # Str/String conversion pair (ratified design decision, 2026-12-23): Str.as_str
    # is the identity borrow (no allocation, bound to the same
    # source), Str.to_string alloc+copies into an owned String
    # free of its source; literal/variable/ref/ref-mut/field/
    # view-shape/generic/temporary receivers, exact debug and
    # release. String.from is staged for a non-Str source.
    "str-string-conversion": (
        FIXTURES / "revise_str_string_conversion.cat",
        "0\ntrue\n0\nh\u00e9llo\nvariable\nvariable\nvariable\n"
        "source\nreplaced\nscoped\nfield\nvariable\nvariable\n"
        "variable\nvariable\nvariable\ntemporary\n"
        "118\n97\n114\n105\n97\n98\n108\n101\n"),
    "str-string-workspace": (
        FIXTURES / "revise_str_string_workspace" / "main.cat",
        "cross-module\nreplaced\nliteral\n0\n"),
    "try-contract": (FIXTURES / "revise_try_contract.cat",
                     "37\nstep-failed\n-1\n37\nstep-failed\n41\n"),
    "try-owned-result": (
        FIXTURES / "revise_try_owned_result.cat",
        "temporary-ok\nno-anchor\nowned\nno-anchor\nowned\nouter\nno-anchor\n"),
    "try-result-shadowing": (FIXTURES / "revise_try_result_shadowing.cat",
                             "7\n99\ninner\n0\n"),
    "if-pick-values": (
        FIXTURES / "revise_if_pick_values.cat",
        "11\n22\n33\n44\n55\n77\n101\n202\n303\n404\n505\n606\n0\n-1\n"
        "inner\nouter\n"),
    "pick-payload-shadowing": (
        FIXTURES / "revise_pick_payload_shadowing.cat",
        "7\n99\n8\n99\n12\n99\n14\n99\n"),
    # Iteration/index slice: Range/Array/Str/Span scan, index/store,
    # bounds checks and safe Str views as one admission unit. Expected
    # stdout is pinned from the native runner values.
    "int32-range": (FIXTURES / "revise_int32_range.cat",
                    "10\n1\n1\n1\n1\nstart\nend\n0\n1\n1\n0\n1\n1\n0\n0\n0\n0\n1\n1\n1\n0\n1\n"),
    "int32-range-scan": (FIXTURES / "revise_int32_range_scan.cat",
                         "1\n2\n3\n6\n7\nscan-start\nscan-end\n2\n3\n3\n100\n4\n101\n5\n102\n"
                         "10\n100\n12\n102\n13\n199\nempty\nexclusive-max\n2147483646\n100\n"
                         "inclusive-max\n2147483647\n100\n"),
    "range-scan-shadowing": (FIXTURES / "revise_int32_range_scan_shadowing.cat",
                             "shadow\n20\n0\n7\n1\n0\n7\n2\n1\n20\n0\n21\n1\n7\n1\n0\n7\n2\n1\n21\n1\n"),
    "char-range": (FIXTURES / "revise_char_range.cat",
                   "1\n1\n0\n1\n0\n0\n0\n0\n1\n10\n11\n12\n13\n20\n21\n22\nscan-start\n"
                   "scan-end\n30\n31\nmembership-start\nmembership-end\n1\n40\n41\n42\n43\n"
                   "50\n51\n52\n1\n0\n"),
    "uint8-range": (FIXTURES / "revise_uint8_range.cat",
                    "1\n1\n0\n0\n1\n0\n1\n0\n0\nmembership-start\nmembership-end\n1\n1\n2\n3\n"
                    "254\n254\n0\n255\n1\n7\nscan-start\nscan-end\n254\n255\n255\n0\n255\n256\n"),
    "int8-range": (FIXTURES / "revise_int8_range.cat",
                   "1\n0\n1\n1\n1\n1\n0\n-2\nordinary-negative\n-1\n0\nordinary-zero\n1\n"
                   "ordinary-positive\n4\n-1\n0\nindex-zero-value\n0\n1\nindex-one-value\n1\n2\n"
                   "index-two-value\nempty-exclusive\nempty-reversed\nequal-inclusive\nequal-item\n"
                   "start-once\nend-once\n1\n-128\nminimum-edge\n127\nmaximum-edge\n256\n"),
    "int16-range": (FIXTURES / "revise_int16_range.cat",
                    "1\n1\n1\n0\n0\n-2\n-1\n0\n1\n2\n5\n-1\n0\n0\n1\n1\n2\nempty-exclusive\n"
                    "empty-reversed\nequal-inclusive\nequal-item\nstart-once\nend-once\n1\n-32768\n"
                    "32767\n65536\n-32768\n0\n0\n32768\n32767\n65535\n65536\n"),
    "wide-ranges": (FIXTURES / "revise_wide_integer_ranges.cat",
                    "1\n1\n0\n1\n0\n1\n0\n1\n0\n1\n0\n1\n2\n1\n1\n2\n1\n1\n2\n1\n1\n2\n1\n1\n2\n1\n"),
    "int128-ranges": (FIXTURES / "revise_int128_uint128_ranges.cat",
                      "1\n1\n0\n0\n1\n1\n1\n0\n1\n0\n1\n1\n0\n0\n1\n1\n1\n0\n1\n0\n1\n1\n0\n1\n"
                      "41\n1\n42\n2\n1\n2\n1\n2\n1\n2\n1\n2\n"),
    "fixed-array": (FIXTURES / "revise_fixed_array.cat",
                    "1\n2\n3\n10\n20\n30\n10\narray-once\nindex-once\n8\n10\n20\n30\n0\n10\n1\n"
                    "20\n2\n30\narray-once\n7\n8\n9\n"),
    "fixed-array-uint8": (FIXTURES / "revise_fixed_array_uint8.cat",
                          "0\n128\n255\n255\narray-once\nindex-once\n255\n0\n128\n255\n0\n0\n1\n"
                          "128\n2\n255\narray-once\n0\n7\n1\n128\n2\n255\n255\n"),
    "fixed-array-large": (FIXTURES / "revise_fixed_array_large.cat", "15\n"),
    "vec-span-param": (FRONTEND / "revise_vec_span_legacy.cat", "1\n"),
    "cast-literal": (FIXTURES / "revise_cast_literal.cat",
                     "2\n200\n1\n4000000000\n44\n4294967295\n5000000000\n2\n2\n2\n"),
    "vec-literal": (FIXTURES / "revise_vec_literal.cat",
                    "1\n2\n3\n3\n3\nfalse\n10\n30\n60\n3\n20\n60\n0\n0\ntrue\n0\n0\n3\n7\n9\n4\n5\n42\n0\n18\n2\n12\n3\n2\n41\n2\n1\n2\n3\n3\n"),
    "vec-plain-scalars": (FIXTURES / "revise_vec_plain_scalars.cat",
                    "3\n3\n10000000000\n10000000014\n7\n10000000014\n4\n3\n0.25\n4\n4\n"
                    "true\nfalse\n2\ntrue\n97\n122\n97\n98\n122\n1\n"
                    "18446744073709551615\n1\n"
                    "170141183460469231731687303715884105727\n-1\n4\n42\n19\n4\n"),
    "span-float64-vec-len-param": (
        FIXTURES / "revise_span_float64_vec_len_param.cat",
        "3.75\n0.25\n1.5\n3\n2.25\n0.25\n6\n3\n2\n4\n0\n3\n2.5\n2.5\n2.5\n"),
    "owned-shape-ref-view-nested": (
        FIXTURES.parent / "owned_shape" / "ref_view_nested.cat", "left\n"),
    "borrowed-nested-field": (
        FIXTURES / "revise_borrowed_nested_field.cat",
        "7\n8\n42\nleft\nleft\n5\n20\n2\n15\n3\n30\n7\nright\n9\n"),
    "vec-span-return": (FIXTURES / "revise_vec_span_return.cat",
                        "1\n3\n3\n6\n"),
    # Span[fn] and sibling fn-payload carriers (try_span,
    # merge, helper return, field, alias, Arena.get, ref fn,
    # ref Vec[fn], Map.get): read the view, mutate the owner
    # only after its last use, exact debug and release.
    "span-fn-borrow": (
        FRONTEND / "revise_span_fn_borrow.cat",
        "42\n2\n42\n11\n2\n2\n2\n2\n6\n7\n4\n5\n8\n2\n10\n0\n"
        "41\n101\n42\n2\n42\n2\n42\n2\n42\n2\n"),
    "vec-push-pop": (FIXTURES / "revise_vec_push_pop.cat",
                     "0\ntrue\n10\ntrue\n1\n10\n55\n10\n9\n8\n99\nstored\n10\n100\n"
                     "7\nempty\n0\n8\n2\n250\n4\n4\n10000000005\n5\n3.75\n2.25\n"
                     "3\n1000\n2\n2\n2\n3\n6\n3\n2\n2\n20\n20\n1\n10\n"),
    # Carrier rebind kills the previous borrow (dataflow
    # last-use): push between a Span's last read and its
    # rebind, and the scalar `ref` analogue, exact in debug
    # and release.
    "borrow-reassign-kill": (
        FRONTEND / "revise_borrow_reassign_kill.cat",
        "1\n4\n8\n4\n1\n2\n5\n1\n1\n1\n1\n11\n"),
    # Rebind on every structured path (both `if` branches,
    # every `pick` branch, one branch while the other
    # returns or is dead, swapped branches) and through
    # loop/scan flow, exact in debug and release.
    "borrow-rebind-flow": (
        FRONTEND / "revise_borrow_rebind_flow.cat",
        "1\n4\n1\n2\n5\n1\n4\n4\n1\n7\n1\n4\n1\n6\n2\n7\n10\n8\n9\n4\n"
        "true\n10\n1\n9\n4\n"),
    "borrow-rebind-loop-flow": (
        FRONTEND / "revise_borrow_rebind_loop_flow.cat",
        "1\n4\n4\n4\n5\n6\n6\n1\n5\n6\n7\n8\n4\n1\n10\n20\n4\n"
        "1\n10\n1\n10\n1\n10\n1\n0\n"),
    # Carrier rebind nested inside a must-enter Array scan body
    # (branches/pick/inner loop/inner scan/stop/skip/return):
    # the MIR borrow gate follows the first-iteration edge, so
    # no false definite blocks the build. Exact debug+release.
    "borrow-scan-rebind-nested": (
        FRONTEND / "revise_borrow_scan_rebind_nested.cat",
        "1\n10\n20\n4\n1\n10\n20\n4\n1\n1\n2\n10\n1\n2\n20\n4\n"
        "1\n10\n20\n10\n1\n10\n20\n4\n1\n4\n1\n20\n4\n1\n10\n20\n4\n"),
    # `ref mut` -> `ref` downgrade temporary nested in another
    # call (direct, chained, shared second argument, scalar,
    # Span carrier, method receiver), exact debug+release.
    "downgrade-temporary-nested": (
        FRONTEND / "revise_downgrade_temporary_nested.cat",
        "60\n60\n20\n198\n42\n30\n15\n"),
    "fixed-array-index-assignment": (
        FIXTURES / "revise_fixed_array_index_assignment.cat",
        "index-int\nrhs-int\n41\nindex-u8\nrhs-u8\n254\n"),
    "str-index-read": (FIXTURES / "revise_operator_str_index_read.cat", "66\n"),
    "scan-temporary-owner": (FIXTURES / "revise_scan_temporary_owner.cat",
                             "97\n98\n99\n10\n20\n7\n"),
    "str-bounds-shadowing": (FIXTURES / "revise_str_bounds_shadowing.cat", "89\n89\n89\nY\n"),
    "str-range-views": (FIXTURES / "revise_str_range_views.cat",
                        "A\nA\n\u00e9\n\u00e9\n\u00e9\n\u00e9\n\n\nA\u00e9B\nA\n\u00e9B\n\nnone\nnone\nnone\nnone\nnone\nnone\nA\n"),
    "scan-reentry": (FIXTURES / "revise_scan_reentry.cat",
                     "97\n98\n10\n20\n30\n0\n7\n1\n8\n97\n98\n10\n20\n30\n0\n7\n1\n8\n"
                     "15\n16\n120\n121\n25\n26\n120\n121\n"),
    # Span functions admitted and code-generated; Span execution
    # through main is proven separately by maturity-array-span.
    "span-update": (FIXTURES / "revise_span_update.cat", "42\n"),
    "composition-core": (INTEGRATION / "composition_core.cat",
                         "9\n11\n15\n12\n15\n8\nA\n2\n"),
    "composition-ownership-ranges": (
        INTEGRATION / "composition_ownership_ranges.cat",
        "left\n10\nright\n20\nmissing\n\u00e9\nboundary\nA\u00e9B\n0\n1\n1\n2\n254\n0\n255\n1\n1\n3\n"),
    "composition-owned-result-loops": (
        INTEGRATION / "composition_owned_result_loops.cat",
        "scan-success\nnext\nscan-guard\nbypass\nnext\nscan-guard\nhalt\nscan-after\n2\n"
        "report-after\nscan-failure\nnext\nscan-guard\nbypass\nfailure\nreport-after\n"
        "loop-success\nnext\nloop-guard\nbypass\nnext\nloop-guard\nhalt\n4\nreport-after\n"
        "loop-failure\nnext\nloop-guard\nbypass\nloop-error\nfailure\nreport-after\nall-after\n"),
    "try-cleanup-paths": (
        INTEGRATION / "try_cleanup_paths.cat",
        "param-success\nowned-local\n10\nparam-failure\nowned-failure-local\nowned-param-failure\n"
        "anchor-success\nanchor-failure\nanchor-success\nbundle-label\nanchor-failure\nchoice-text\n99\n"
        "prior-owner\nanchor-success\n21\nanchor-failure\nchanged-success\nnumber-failure\n"
        "anchor-success\nouter-owner\nbranch-owner\n32\nanchor-failure\nanchor-failure\n"
        "7\nnumber-failure\nborrowed-view\n41\nnumber-failure\n"
        "loop-guard\n0\nloop-guard\n1\n2\nloop-guard\nnumber-failure\nnumber-failure\n"),
    "lexer-nested-valid": (FRONTEND / "lexer_nested_valid.cat",
                           "4\n7\n2\n/* not a comment */\n"),
    # Builtin slice: only families proven native on the text path.
    "builtin-methods": (FIXTURES / "revise_builtin_methods.cat", ""),
    "str-search-methods": (FRONTEND / "revise_str_search_methods.cat",
                           "str-search-ok\n"),
    # Replacement surface for byte-position questions on text
    # (ratified design decision, 2026-12-23): first/last via starts_with/ends_with,
    # scan and range views; find/count/contains via scan and
    # contains. Exact stdout pinned debug+release.
    "str-text-walk": (FIXTURES / "revise_str_text_walk.cat",
                      "true\ntrue\nh\no\n104\n111\n2\n2\ntrue\n"),
    # User methods named slice/span/replace are ordinary direct
    # calls, not builtin bounds checks (2026-12-24 legacy audit).
    "user-method-names": (
        FIXTURES / "revise_user_method_names_native.cat", "13\n6\n13\n"),
    "string-escapes": (FIXTURES / "revise_string_escapes.cat",
                       "A\"'\\\n\t\n\x00\U0001f600\U0001f600!\n"),  # \r normalized by text capture
    "string-temporary-cleanup": (
        FIXTURES / "revise_string_temporary_cleanup.cat",
        "3\n5\ntemporary\nborrowed\n8\n97\nretained\nretained\n"),
    "builtin-string-span": (
        FIXTURES / "revise_builtin_string_span.cat",
        "5\nfalse\n5\n0\ntrue\n1\n17\ntrue\ntrue\ntrue\ntrue\nfalse\n"),
    "print-wide-integers": (
        FIXTURES / "revise_print_wide_integers.cat",
        "-12345678901234567890|170141183460469231731687303715884105727\n"
        "0|340282366920938463463374607431768211455\n-1\n"
        "170141183460469231731687303715884105728\n"),
    # Foreign slice: the PRD `foreign c` scalar boundary,
    # signatures in code only, called only inside `raw { }`
    # behind safe wrappers; claw.toml holds configuration only.
    "foreign-c-wrappers": (
        FIXTURES / "revise_foreign_c_wrappers" / "main.cat",
        "42\n123456789\ntrue\nfalse\n65\n7\n"),
    "foreign-c-abs": (
        FIXTURES / "revise_foreign_c_abs" / "main.cat", "42\n"),
    "foreign-c-scalar": (
        FIXTURES / "revise_foreign_c_scalar.cat",
        "42\n123456789\ntrue\nfalse\n65\n16777216\ntrue\n71876166\n1\n3\n4\n"),
    # as_c_str (ratified design decision, 2026-12-26): borrowed raw CStr into libc
    # strlen/puts exact in both modes; interior NUL and
    # unterminated sub-views are named Result failures
    # (InteriorNul / NotTerminated), never truncation or a copy.
    "foreign-c-cstr-native": (
        FIXTURES / "revise_foreign_c_cstr_native.cat",
        "5\nwhole=5\ntail=3\nmiddle=NotTerminated\nempty=0\n"
        "interior=InteriorNul\nstring=6\n"
        "string-middle=NotTerminated\nclone=6\nfstring=4\n"
        "default=0\nabcdef\n7\n"),
    # [link] libraries = ["m", "m"]: libm fabs/fabsf exact in
    # both modes, duplicate entry removed deterministically.
    "foreign-c-link-m": (
        FIXTURES / "revise_foreign_c_link_m" / "main.cat",
        "2.5\n3.25\n1.5\n0.5\n4\nlibm\n5\n"),
    # F-string native lowering (PRD section 22 point 11): builtin
    # Show interpolation (every integer width incl. MIN/MAX, Bool,
    # Char UTF-8, Float32 %.9g / Float64 %.17g as print renders,
    # Str/String borrowed, owned temporaries dropped once, nested
    # f-string, literal braces) expands to an owned String.
    "fstring-native": (
        FIXTURES / "revise_fstring_native.cat",
        "-128 255 -32768 65535\n"
        "-2147483648 4294967295\n"
        "-9223372036854775808 18446744073709551615 18446744073709551615\n"
        "-170141183460469231731687303715884105728\n"
        "340282366920938463463374607431768211455\n"
        "true false zé😀\n"
        "0.100000001 0.10000000000000001 2 1.5\n"
        "name=cat owned=owned x=7 temp=tmp nested=in 7 show=(7, pt)\n"
        "owned\npt\nn=7 s=owned\nmut=5\nstatic 5\nchar=é\n"
        "braces={{}} empty=[] lit=42 ch=q b=false str=hi\n"
        "0\nplain\ncatcatowned\n1144\ndone 7\n"),
    # Builtin Show/Default native lowering (PRD section 22 point
    # 3): scalar/text Show renders as f-string interpolation into
    # an owned String; Default is the zero initial value for every
    # integer width, USize, floats, Bool, Char, Str/String, Unit.
    "builtin-show-default": (
        FIXTURES / "revise_builtin_show_default.cat",
        "0\n" * 13 + "false\ntrue\ntrue\n0\ntrue\n0\n0\n0\n"
        "-42\n-42\n-9223372036854775808\n"
        "340282366920938463463374607431768211455\n"
        "0.100000001\n0.10000000000000001\ntrue\n\u00e9\ncat\nowned\nowned\n"
        "interp=-42 show=-42\n190\n"),
    # `@derive(Default)` shape/container Default native lowering
    # (PRD section 22 point 3): field-by-field zero values, generic
    # shapes at concrete arguments, empty Vec that still pushes,
    # elementwise Array, None Maybe, owned fields dropped once.
    "derive-default-native": (
        FIXTURES / "revise_derive_default_native.cat",
        "0\nfalse\n0\n0\n0\n0\n0\n0\ntrue\n0\ntrue\ntrue\n"
        "1\n7\n0\ncat\nfalse\nfalse\nabsent\n0\n0\n0\n1\n0\ntrue\ntrue\ntrue\n"),
    # Hand-written `Default` dispatch native lowering (PRD
    # section 22 point 3): `implements ... with Default`
    # dispatch from derived fields, Array elements, a generic
    # impl at concrete arguments, and `T: Default` bound
    # instantiations, exactly once per constructed value;
    # Vec/Maybe of a hand-written element dispatch nothing.
    # The repeated dispatch lines pin the count (four Secret
    # dispatches per Holder, three more Holders in the loop).
    "default-dispatch-native": (
        FIXTURES / "revise_default_dispatch_native.cat",
        "secret-default\ntoken-default\n"
        "secret-default\nsecret-default\nsecret-default\n"
        "empty-default\n"
        "Holder { s: secret(42), t: ok(3), "
        "pair: [secret(42), secret(42)], items: [], "
        "maybe: None, w: some(secret(42)), w2: some(0), "
        "e: Empty { }, n: 0 }\n"
        "cat\n0\n0\n"
        "secret-default\nsecret-default\n42\ncat\n"
        "0\nsecret-default\n1\n42\n"
        "None\n"
        "secret-default\n42\n"
        "secret-default\nsome(secret(42))\n"
        "secret-default\nsecret-default\n42\n"
        "token-default\nok(3)\n"
        "none\nempty\n"
        + ("secret-default\ntoken-default\n"
           "secret-default\nsecret-default\nsecret-default\n"
           "empty-default\n") * 3
        + "255\n"),
    # Cross-module hand-written `Default` dispatch: a shared
    # derived shape over a hand-written-Default field, a local
    # derived shape over the imported type, and a bound
    # instantiation all dispatch across the boundary.
    "default-dispatch-workspace": (
        FIXTURES / "revise_default_dispatch_workspace" / "main.cat",
        "secret-default\nsecret-default\nsecret-default\n"
        "Holder { s: secret(42), pair: [secret(42), secret(42)] }\n"
        "secret-default\n"
        "Local { s: secret(42) }\n"
        "secret-default\n"
        "secret(42)\n"),
    # `@derive(Show)` native lowering (PRD section 22 point 3,
    # format decided 2026-12-23): construction form exactly --
    # shape `Point { x: 1, y: 2 }`, choice `ok(1)` / `none`,
    # String/Char fields unquoted, nested/generic/recursive
    # derived types, tuple and Maybe/Result recursion, `.show()`
    # and f-string rendering the same owned String.
    "derive-show-native": (
        FIXTURES / "revise_derive_show_native.cat",
        "Point { x: 1, y: 2 }\n"
        "pt=Point { x: 1, y: 2 }\n"
        "Point { x: 1, y: 2 }\n"
        "Point { x: -3, y: 4 }\n"
        "Label { text: cat dog, letter: \u00e9, visible: true, ratio: 1.5 }\n"
        "cat dog\n"
        "Label { text: temp, letter: z, visible: false, ratio: 0.5 }\n"
        "temp=Label { text: temp, letter: z, visible: false, ratio: 0.5 }\n"
        "Empty { }\n"
        "WithUnit { u: (), wide: -170141183460469231731687303715884105728 }\n"
        "()\n"
        "Box { value: 7 }\n"
        "boxed=Box { value: in }\n"
        "Box { value: Point { x: 5, y: 6 } }\n"
        "ok(1)\nword(hi there)\npair(2, true)\nnone=none\n"
        "some(Point { x: 8, y: 9 })\nnone\n"
        "Outer { point: Point { x: 1, y: 2 }, token: ok(3), "
        "boxed: Box { value: cat }, maybe: Some(Point { x: 4, y: 5 }), "
        "result: Fail(none), coords: (7, true) }\n"
        "outer=Outer { point: Point { x: 1, y: 2 }, token: ok(3), "
        "boxed: Box { value: cat }, maybe: Some(Point { x: 4, y: 5 }), "
        "result: Fail(none), coords: (7, true) }\n"
        "None\nSome(11)\nFail(bad)\n"
        "Some(Some(Point { x: 3, y: 3 }))\n"
        "Point { x: 1, y: 2 }\nok(1)\nBox { value: 7 }\n7600\n"),
    # Cross-module `@derive(Show)`: a shared derived shape/choice
    # renders in the importing module in construction form.
    # Cross-module container/hand-written Show: a shared derived
    # shape over a Vec of a hand-written Show type renders in
    # the importing module, dispatching across the boundary.
    "derive-show-workspace": (
        FIXTURES / "revise_derive_show_workspace" / "main.cat",
        "Point { x: 1, label: cat }\n"
        "pt=Point { x: 1, label: cat }\n"
        "ok(Point { x: 2, label: dog })\nnone\n"
        "Bag { items: [secret(1), secret(2)] }\n"
        "bag=Bag { items: [secret(1), secret(2)] }\n"
        "secret(3)\nsecret=secret(3)\n[secret(3)]\n"),
    # Container, hand-written, and ArenaError `Show` native
    # lowering (PRD section 22 point 3, construction form):
    # Vec/Array/Span as `[element, ...]`, Range as `1..3` /
    # `1..=3`, hand-written Show dispatch from derived
    # fields/payloads, container elements, f-strings, and
    # `T: Show` bounds (generic impls at concrete arguments),
    # ArenaError variant names, recursive and nested forms,
    # `.show()` and f-string rendering the same owned String.
    # The repeated `secret-show 8` lines pin exactly one
    # dispatch per rendering (50 in the drop loop).
    "container-show-native": (
        FIXTURES / "revise_container_show_native.cat",
        "[1, 2, 3]\n"
        "numbers=[1, 2, 3]\n"
        "[1, 2, 3]\n"
        "[1, 2, 3]\n"
        "interp=[1, 2, 3]\n"
        "[]\n"
        "empty=[]\n"
        "[4, 5]\n"
        "[cat dog, bird]\n"
        "[true, false]\n"
        "[a, é]\n"
        "[1.5, 0.25]\n"
        "[(), ()]\n"
        "[[1, 2], [], [3]]\n"
        "Some([7, 8])\n"
        "[10, 20, 30]\n"
        "grid=[10, 20, 30]\n"
        "[10, 20, 30]\n"
        "[[1], [2, 3]]\n"
        "[[1, 2], [3, 4]]\n"
        "[1, 2, 3]\n"
        "span=[1, 2, 3]\n"
        "[2, 3]\n"
        "[cat dog, bird]\n"
        "1..3\n"
        "range=1..=3\n"
        "a..=c\n"
        "secret-show 7\n"
        "secret(7)\n"
        "secret-show 7\n"
        "secret=secret(7)\n"
        "secret-show 7\n"
        "secret(7)\n"
        "secret-show 1\n"
        "secret-show 2\n"
        "[secret(1), secret(2)]\n"
        "token!\n"
        "token=token!\n"
        "wrap(3)\n"
        "wrapped=wrap(3)\n"
        "wrap(3)\n"
        "secret-show 4\n"
        "wrap(secret(4))\n"
        "secret-show 8\n"
        "Bag { items: [Point { x: 1, y: 2 }, Point { x: 3, y: 4 }], labels: [cat, dog], secret: secret(8), token: token!, wrapped: wrap([5, 6]) }\n"
        "secret-show 8\n"
        "bag=Bag { items: [Point { x: 1, y: 2 }, Point { x: 3, y: 4 }], labels: [cat, dog], secret: secret(8), token: token!, wrapped: wrap([5, 6]) }\n"
        "secret-show 8\n"
        "Bag { items: [Point { x: 1, y: 2 }, Point { x: 3, y: 4 }], labels: [cat, dog], secret: secret(8), token: token!, wrapped: wrap([5, 6]) }\n"
        "Node { value: 1, kids: [Node { value: 2, kids: [] }, Node { value: 3, kids: [Node { value: 4, kids: [] }] }] }\n"
        "secret-show 6\n"
        "batch([secret(6)])\n"
        "event=idle\n"
        "branch([leaf(1), branch([leaf(2)])])\n"
        "nested=wrap(wrap(13))\n"
        "secret-show 14\n"
        "secret-show 15\n"
        "[secret(14), secret(15)]\n"
        "secret-show 11\n"
        "Box { value: [secret(11)] }\n"
        "boxed=Box { value: wrap(12) }\n"
        "Fail(StaleId)\n"
        "Ok(42)\n"
        "StaleId\n"
        "error=StaleId\n"
        "StaleId\n"
        "ForeignId\n"
        "390\n"
        "395\n" +
        "secret-show 8\n" * 50 +
        "6800\n"),
    # Anchor `Show` native lowering (PRD section 22 point 3,
    # construction form): `Anchor.new(payload)` with the payload
    # recursing through its own Show; derived fields, container
    # elements, Maybe payloads, hand-written and generic
    # hand-written payloads, and a `T: Show` bound render
    # the same owned String from
    # `.show()` and f-string interpolation.
    "anchor-show-native": (
        FIXTURES / "revise_anchor_show_native.cat",
        "Anchor.new(42)\n"
        "number=Anchor.new(42)\n"
        "Anchor.new(42)\n"
        "Anchor.new(42)\n"
        "Anchor.new(cat dog)\n"
        "Anchor.new([1, 2, 3])\n"
        "Anchor.new(Point { x: 1, y: 2 })\n"
        "secret-show 7\n"
        "Anchor.new(secret(7))\n"
        "Anchor.new(wrap([5, 6]))\n"
        "wrapped=Anchor.new(wrap([5, 6]))\n"
        "Holder { cell: Anchor.new(Point { x: 3, y: 4 }), cells: [Anchor.new(10), Anchor.new(20)] }\n"
        "holder=Holder { cell: Anchor.new(Point { x: 3, y: 4 }), cells: [Anchor.new(10), Anchor.new(20)] }\n"
        "Holder { cell: Anchor.new(Point { x: 3, y: 4 }), cells: [Anchor.new(10), Anchor.new(20)] }\n"
        "Some(Anchor.new(9))\n"
        "None\n"
        "4500\n"),

    # Monomorphization slice 1 (PRD section 22 point 1): generic
    # free functions at concrete scalar type arguments (several
    # instantiations, deduplicated repeats, explicit type
    # arguments, two parameters, nested calls, plain recursion,
    # Show/Default bounds, ref mut parameter) execute exact;
    # an unused generic function and generic-impl method do not
    # poison the build.
    "monomorph-scalar": (
        FIXTURES / "revise_monomorph_scalar.cat",
        "7\n41\n41\ntrue\n40\n1.5\n41\n41\ntrue\nz\n0\nfalse\n0\n"
        "true\n41\n41\ntrue\n41\ntrue\n41\n41\n"),
    # Monomorphization slice 2 (PRD section 22 points 1-2):
    # generic methods on a concrete receiver (inherent and
    # contract impls, fixed impl argument, method calling
    # method, plain method recursion, ref/ref mut/owned self)
    # and owned/aggregate/text type arguments with nested
    # generic signature types and user contract bounds execute
    # exact; closures mentioning a type parameter execute in
    # slice 3 below, including the carrier/owned-signature
    # forms admitted natively since integration batch 29.
    "monomorph-method-owned": (
        FIXTURES / "revise_monomorph_method_owned.cat",
        "7\n7\ntrue\ncat\n7\n7\n!\n7\n7\n3\n7\n7\ntrue\n7\n"
        "true\ncat\ncat\n7\ndog\n\n1\n3\n41\ncat\nmochi\n9\n"
        "42\n9\nbird\n"),
    "monomorph-generic-method": (
        FRONTEND / "generic_contracts" / "admission_generic_method.cat",
        "7\n"),
    "monomorph-generic-implements": (
        FRONTEND / "generic_contracts" / "generic_implements.cat",
        "7\n7\n7\n"),
    "monomorph-workspace": (
        FIXTURES / "revise_monomorph_workspace" / "main.cat",
        "41\ntrue\n7\ncat\ndog\n2\n3\n3\n3\n"),
    # Monomorphization slice 3 (PRD section 22 points 1-2, 10):
    # a closure inside a generic function or generic-impl
    # method mentioning a type parameter in its captures, its
    # signature, or only its body instantiates per concrete
    # type argument (borrow/move captures, returned/stored/
    # mutated move environments, nested closures, bound
    # Show/Default/user-contract calls, generic calls and
    # f-strings inside the closure) and executes exact; a
    # `ref T` carrier capture and an owned signature at an
    # owned type argument stay rejected below.
    "monomorph-closure": (
        FIXTURES / "revise_monomorph_closure.cat",
        "2\n2\n3\n4\n2\n2\n3\n3\n41\ntrue\nz\n1\n5\n0\n"
        "2\n3\n2\n3\n5\n5\n2\n1\n1\n0\n2\n3\n6\n4\n5\n1\n"
        "4\n5\n2\n3\n42\n3\n10\n2\n3\n42\n3\n3\n3\n3\n"
        "42\n43\n"),
    # Generic shape literal in a generic context (PRD section
    # 22 points 1-3): the expected type names the type
    # arguments (`Box[T]` return, nested field, assignment
    # target, explicit generic call argument),
    # so the manual generic Default/Show shape impls, the
    # generic constructor, nested literals, collection fields
    # of `T`, and an owned `T` field execute exact per concrete
    # instantiation; the derived holder dispatches into the
    # literal-built manual Default impls.
    "generic-shape-literal-native": (
        FIXTURES / "revise_generic_shape_literal_native.cat",
        "box(7)\nbox(cat)\nbox(0)\n0\nfalse\n0\n0\n"
        "pair(0, )\npair(false, 0)\n"
        "41\ndog\n41\n1\n0\ntrue\ncat\ndog\n0\n"
        "pair(cat, 7)\npair(true, dog)\n"
        "1\n1\n2\n0\ncat\ndog\n0\n"
        "41\n0\n42\ndog\n2\n3\n"
        "Holder { boxed: box(0), pair: pair(0, false), n: 0 }\n"
        "0\n150\n"),
    # Cross-module: the literal is built in the defining
    # module inside a `share` generic function and the manual
    # generic Default impls, instantiated from the importer.
    "generic-shape-literal-workspace": (
        FIXTURES / "revise_generic_shape_literal_workspace" / "main.cat",
        "box(41)\nbox(cat)\nbox(0)\nbox()\n"
        "pair(0, )\npair(false, 0)\n"),
    # Cheap-REJECTED slice: same-name bindings in disjoint branches,
    # zero/exponent float literals, and borrowed scalar objects. These
    # were the last sweep rejections outside Arena/view/ref[s].
    "fixed-alloca-condition": (
        FIXTURES / "revise_fixed_alloca_condition.cat", "200000\n200006\n"),
    "str-branch-escape-safe": (
        FIXTURES / "revise_str_branch_escape_safe.cat",
        "outer owner\nouter owner\nstatic second\nouter owner\nnested true\n"
        "literal safe\nowned true\nowned false\nouter owner\n"),
    "duplicate-binding-branches": (
        FIXTURES / "revise_duplicate_binding_branches.cat",
        "even\nodd\neven\n20\n10\nyes\n1\nno\n2\n"),
    "float-target-direct": (
        FIXTURES / "revise_float_target_direct.cat", "float-target-direct-ok\n"),
    "float-zero-exponent": (
        FIXTURES / "revise_float_zero_exponent.cat",
        "float-zero-exponent-ok\n100\n2.5\n"),
    "fixed-alloca-stress": (
        FIXTURES / "revise_fixed_alloca_stress.cat", "625023\n"),
    "inline-value-composition": (
        FIXTURES / "revise_inline_value_composition.cat",
        "1\n3\n5\n40\n7\n8\n9\n109\n10\n110\n11\n13\n120\nmark\n21\n"
        "if-owned-left\n1\npick-owned-left\n1\npick-owned-right\n1\n"
        "borrowed-left\nborrowed-right\nowned-right\n2\n3\n14\nmark\n2\n"
        "33\n7\n15\nmark\n4\ndirect-borrow-left\ndirect-consume-left\n1\n"
        "direct-if-left\n1\ndirect-borrow-right\ndirect-consume-right\n1\n"
        "direct-if-right\n1\n31\n5\nprint-if-pick\n5\n17\n9\n17\n42\n"
        "1.5\n3.5\n23\n23\n24\n1.5\n4.5\n7.5\n"),
    "ref-scalar-borrow": (
        FIXTURES / "revise_ref_scalar_borrow.cat",
        "41\n41\n41\n41\n123456789\n3.5\ntrue\n65\n41\n"),
    # Irrefutable single-branch pick over a non-choice value lowers to
    # a plain block (owned String moves into the binding exactly once).
    "pick-irrefutable-binding": (
        FIXTURES / "revise_pick_irrefutable_binding.cat",
        "5\n5\n6\n9\nhi\n7\n7\n"),
    # ref mut scalar write-through: parameter, local alias, plain
    # assignment, forwarding, field/index place borrows.
    "ref-mut-scalar-write-through": (
        FIXTURES / "revise_ref_mut_scalar_write_through.cat",
        "2\n3\n5\n5\n16\n42\ntrue\n11\n12\n11\n11\n2\n"),
    # Bound Arena/Pool scalar carrier write-through (get_mut and
    # try_get_mut Ok carrier, plain + compound): the legal form
    # the direct `get_mut(...) = value` diagnostic tutors.
    "arena-pool-scalar-carrier": (
        FIXTURES / "revise_arena_pool_scalar_carrier.cat",
        "7\n7\n21\n21\n101\n101\n1021\n1021\n"),
    # Carrier payloads (integration batch 30): Pool/Arena payloads that
    # are Maybe[String], an owned-payload choice, or a Map
    # alloc in place, replace whole through a bound get_mut
    # carrier, mutate a Map through insert, and pick
    # try_get/try_get_mut directly (Ok payload is a borrow
    # carrier); full/stale/foreign discriminated exactly.
    "pool-carrier-payload": (
        FIXTURES / "revise_pool_carrier_payload_native.cat",
        "2\naa\nnone\nnone\nfull\n0\nstale\nforeign\n"
        "9\nbb\n0\n1\n1\nnone\n2\n2\n1\n0\n"
        "bb\nempty\n1\n1\npool-carrier-payload-ok\n"),
    # View + ref[s] slice: scoped borrows and view shapes as one unit.
    # Expected stdout is pinned exactly.
    "view-shape": (FIXTURES / "revise_view_shape_scope.cat", "hello\n"),
    "scope-refs": (FIXTURES / "revise_scope_refs.cat", "scope\n"),
    "scoped-type-propagation": (
        FRONTEND / "revise_scoped_type_propagation.cat", "alpha\n"),
    "nested-scoped-generic": (
        FRONTEND / "revise_nested_scoped_generic.cat", "alpha\n"),
    "view-refs-edge": (
        FIXTURES / "revise_view_refs_edge.cat",
        "alpha\n5\nfalse\ntrue\n41\n7\n8\n10\nalpha\n41\nalpha\n"
        "beta\nalpha\nalpha\nafter\n"),
    # Review fixes: spill cache must not leak across sibling branches,
    # and static Str escapes decode exactly like string literals.
    "spill-branch-payload": (
        FIXTURES / "revise_spill_branch_payload.cat",
        "payload-ok\n42\npayload-ok\n42\n"),
    "static-string-escapes": (
        FIXTURES / "revise_static_string_escapes.cat",
        "\"abc\"\nabc\na\tb\n"),
    # Arena heap slice (experimental): plain payloads only, alloc ->
    # read-only ref T, lexical reset, grow past one block, drop frees.
    "arena": (FIXTURES / "revise_arena.cat", "100\n200\n300\n"),
    # Maturity (15 Des 2026): local ref mut mutation reaches the
    # owner, static integer widths materialize exactly, and
    # Array.span constructs a Span executed through main.
    "maturity-ref-mut-local": (
        FIXTURES / "revise_maturity_ref_mut_local.cat", "9\n10\n10\n7\n"),
    "maturity-static-widths": (
        FIXTURES / "revise_maturity_static_widths.cat",
        "42\n-7\n200\n18446744073709551615\n43981\n"
        "-170141183460469231731687303715884105728\n"),
    "maturity-array-span": (
        FIXTURES / "revise_maturity_array_span.cat", "10\n3\n60\n30\n66\n"),
    # Span reborrow (18 Des 2026): span() from ref mut is the unique
    # mutable view; index compound evaluates idx() exactly once (99
    # printed once), ref mut Span mutation reaches the owner.
    "span-index-compound-eval-once": (
        FIXTURES / "revise_span_index_compound_eval_once.cat",
        "99\n25\n37\n25\n37\n"),
    # Span range views (PRD section 22 point 4): half-open
    # span(a, b)/try_span(a, b) over Array and Vec, empty range,
    # reversed/out-of-range try_span is None, writable span from
    # an exclusive borrow reaches the owner.
    "span-range": (
        FIXTURES / "revise_span_range.cat",
        "3\n20\n40\n90\n0\ntrue\n50\n7\n5\n-2\n-3\n0\n"),
    "span-range-mutable": (
        FIXTURES / "revise_span_range_mutable.cat", "20\n13\n6\n"),
    # Arena final observability/recursion/collections (19 Des 2026):
    # ArenaError pick cases, recursive Arena[Node]/Anchor drop,
    # Id[T] stored in Array/Vec/Span.
    "arena-error-cases": (
        FRONTEND / "arena_final" / "revise_arena_final_error_cases.cat",
        "10\n2\nforeign-mut\nstale\n1\n30\n"),
    "arena-recursive-drop": (
        FRONTEND / "arena_final" / "revise_arena_final_recursive_drop.cat",
        "grandchild\nfirst\nsecond\nparent\nsibling\n2\n0\n"
        "fresh\n"),
    "arena-id-collections": (
        FRONTEND / "arena_final" / "revise_arena_final_id_collections.cat",
        "10\n30\nsame\n0\n10\n1\n30\n40\n30\n3\n30\n30\n30\n20\n30\n"
        "3\n20\n30\n20\n30\n0\ntrue\n2\n30\n30\n10\n"),
    "arena-heap": (
        FIXTURES / "revise_arena_heap.cat",
        "100\n101\n111\nreset-done\n333\n444\n555\n666\n777\n7\n42\n7\n"
        "10\n20\n30\n123\ntrue\n65\n3.5\n1\n"
        "170141183460469231731687303715884105727\n"
        "1000\n199990000\narena-heap-ok\n"),
    # Pool[T, N] native lowering (Arena revision): inline storage,
    # identical API, pool-full as OOM, stale/foreign ArenaError
    # discrimination, owned payload drop on reset/scope exit,
    # shape field, ref/ref mut params, move return, Pool nested in
    # Vec/Array/Maybe/Arena/Pool. The frontend fixtures now execute
    # on the default too.
    "pool-native": (
        FIXTURES / "revise_pool_native.cat",
        "0\n2\n101\n200\n300\n3\nfull\nforeign\nforeign-mut\n7\n0\n"
        "stale\nstale-mut\n111\n112\nkid\nparent\nsibling\n"
        "full-owned\n0\nfresh\n777\n7\n1\n2\n1\n0\n0\n0\n0\n0\n"
        "170141183460469231731687303715884105727\ntrue\n2\n3\n"
        "pool-native-ok\n"),
    "pool-basic": (
        FRONTEND / "arena_final" / "revise_pool_basic.cat",
        "2\n101\n200\n300\n200\n201\n0\nstale\n"),
    "pool-field-param": (
        FRONTEND / "arena_final" / "revise_pool_field_param.cat", "7\n0\n"),
    # Pool projection places (field/nested field/Array element/
    # Span element) mutate the owner's inline storage, and
    # Queue.try_push through a field stores into the owner.
    "pool-projection-native": (
        FIXTURES / "revise_pool_projection_native.cat",
        "field\n1\n0\nagain\nqueued\n1\n7\n42\n0\n"
        "array\nsecond\n0\n1\nspan\nspan2\n0\n1\n"
        "42\n41\n43\n43\n0\ndeep\n1\n0\nspan\n1\n"),
    # Borrowing method on a projection out of borrowed storage
    # (arena/pool/anchor payload, temporary span) borrows from
    # the named owner, not a temporary.
    "chained-borrow-projection-native": (
        FIXTURES / "revise_chained_borrow_projection_native.cat",
        "2\n7\n8\n0\n3\n3\n4\n5\n2\n2\n"),
    # Nested generic shape literals inherit the expected type
    # from set/insert/map/vec/push/queue/alloc/return contexts.
    "nested-generic-literal-native": (
        FIXTURES / "revise_nested_generic_literal_native.cat",
        "false\ntrue\n2\n1\n2\nseven\ninserted\n2\n"
        "1\n2\n3\n4\n5\n9\n"),
    # Finite nested generic field layout (Wrap[Wrap[T]]
    # expands to a Wrap[T] field and terminates): depth
    # 3-4 fields, Vec/Arena/Pool payloads, choice payload,
    # derived Show/Default/Hash/Equal, owned nested String
    # drop, and a static Pool of the plain nested type,
    # exact in debug and release.
    "nested-generic-field-layout": (
        FIXTURES / "revise_nested_generic_field_layout.cat",
        "7\n8\n"
        "Holder { w: Wrap { value: Wrap { value: 7 } }, "
        "deep: Wrap { value: Wrap { value: Wrap { value: 8 } } } }\n"
        "0\n0\n9\nfalse\ntrue\n2\n7\n11\n12\n13\n14\n"
        "wrap(Wrap { value: Wrap { value: 7 } })\n7\n11\n"
        "after-drop\n15\n1\n"),
    # Static Pool + take (ratified design decision, 2026-12-21): fixed
    # address inline storage, one atomic exclusive claim, then
    # ordinary pool use; second static independent.
    # Generic identity over borrowed carriers (`Str` binds
    # `T = Str` exactly; Span/Maybe[Str]/ref keep theirs),
    # exact in debug and release.
    "generic-str-identity-native": (
        FIXTURES / "revise_generic_str_identity_native.cat",
        "inferred\nexplicit\nannotated\nsecond\nfirst\nhe\n20\n7\n"),
    "pool-static-take": (
        FIXTURES / "revise_pool_static_take.cat",
        "0\n2\n101\n200\nforeign\n0\nstale\n111\n42\nfull\n"
        "static-take-ok\n"),
    "vec-pool-element": (
        FIXTURES / "revise_vec_pool_element.cat", "2\n0\n2\n"),
    # Orphaned e2e contract fixtures, registered in place under
    # e2e/ (outside the direct sweep's fixtures/*.cat glob, so the
    # sweep needs no entry for them): concrete contract method
    # call, Self return, and one shape with two contracts.
    "e2e-contract-bounds": (
        HERE / "e2e" / "e2e_contract_bounds.cat", "Valid\n"),
    "e2e-contract-self": (
        HERE / "e2e" / "e2e_contract_self.cat", "42\n"),
    "e2e-shape-multiple-contracts": (
        HERE / "e2e" / "e2e_shape_multiple_contracts.cat", "50\n200\n"),
    # Collections slice: plain-element replace (Array var, Vec,
    # Array[Float64], Array[Id[T]]) returns the old element and
    # stores the new one. Array plain scalars index/store/scan
    # at Float64/Int64/Bool/Char widths. Owned Array/Vec/Span
    # elements (drop glue, store/replace/scan, nested, shape
    # field, recursive Vec[Node]) and Array.len/is_empty lower
    # natively, Vec[Pool[T, N]] included (pool-native above).
    "replace-native": (
        FIXTURES / "revise_replace_native.cat",
        "20\n99\n7\n70\n2.5\n4.25\n20\n30\n"),
    "array-plain-scalar": (
        FIXTURES / "revise_array_plain_scalar.cat",
        "3.75\n1.5\n2.25\n4.5\n10000000027\n10000000000\n27\n"
        "true\ntrue\n3\n97\n121\n97\n121\n122\n"),
    "array-drop-element": (
        FIXTURES / "revise_array_drop_element.cat", "1\n1\nfalse\n"),
    "replace-owned": (
        FIXTURES / "revise_replace_owned.cat", "1\n1\n2\n"),
    "array-len-is-empty": (
        FIXTURES / "revise_array_len_is_empty.cat",
        "3\nfalse\n2\nfalse\n2\nfalse\n2\n3\nfalse\n2\n4\n1\n"
        "2\nfalse\n2\nfalse\n1\n"),
    "array-owned-elements": (
        FIXTURES / "revise_array_owned_elements.cat",
        "1\n2\n0\n1\n1\n2\n3\n1\n1\n3\n2\n1\n2\n3\n4\n2\n10\n"
        "3\n20\n2\n6\n1\n3\n2\n1\n1\n2\n2\n2\n1\n0\n2\n3\n2\n"
        "3\n5\n2\n1\n1\n2\n2\n3\n"),
    "vec-owned-elements": (
        FIXTURES / "revise_vec_owned_elements.cat",
        "2\nfalse\n1\n2\n3\n2\n4\n2\n2\nstored\n4\n5\n4\n4\n4\n3\n"
        "true\nempty\n4\n10\ntrue\n60\n3\n1\n2\n4\n1\n3\n1\n2\n3\n"
        "4\n2\n1\n3\n5\n3\n2\n1\n1\n2\n1\n1\n2\n1\n0\n1\n2\n2\n"
        "3\n5\n1\n4\n2\n2\n3\n4\n2\n3\n"),
    # Set/Map/Queue buffer containers: insertion order, hash
    # filter with equality deciding (constant hand-written
    # Hash), literal duplicates keeping the first occurrence,
    # Map replace-in-place returning the old value, removal
    # shifting down, Queue FIFO, empty Default, derived and
    # hand-written Hash/Equal, owned String keys/values.
    "set-map-queue-native": (
        FIXTURES / "revise_set_map_queue_native.cat",
        "3\ntrue\nfalse\ntrue\n4\ntrue\nfalse\n3\nfalse\n"
        "2\ntrue\nfalse\ntrue\n1\ntrue\n2\n2\ntrue\n"
        "false\n3\n7\ntrue\ntrue\ntrue\nfalse\n2\n1\n2\n"
        "false\ntrue\ntrue\n"
        "1\n2\n99\nfalse\n0\ntrue\nnone\n1\n1\n"
        "5\n5\n0\ntrue\nnone\n1\n2\n2\ntrue\n"
        "3\n1\n2\n3\n4\n0\ntrue\n50\ntrue\n"
        "false\n50\nfalse\ntrue\n3\n5\n11\n2\ntrue\n"
        "false\ntrue\ntrue\ntrue\nstored\n5\n"),
    # Adversarial audit regressions: duplicate Map literal
    # replaces the value in place, Map.get over a nested
    # container/Pool value picks through Maybe[ref V], and
    # Hash/Equal spell lowercase like Show/Default.
    "smq-audit-native": (
        FIXTURES / "revise_smq_audit_native.cat",
        "2\n1\n99\n2\n20\n2\na\nnew\nb\nbee\n"
        "none\n2\na\nbb\n1\nnone\ndeep\n1\n1\n"
        "none\nin-pool\n1\ntrue\nfalse\n1\n1\n2\n1\n2\n"),
    # Map.get_mut (ratified design decision, 2026-12-26): Maybe[ref mut V] on a
    # ref mut receiver, key read-only, absent None, order and
    # stored keys untouched, owned/carrier/choice/Pool values
    # replaced in place, constant manual Hash with Equal
    # deciding, generic bound key, shape method, returned
    # borrow, closure capture. Exact debug+release.
    "map-get-mut-native": (
        FIXTURES / "revise_map_get_mut_native.cat",
        "none\n3\nana\n15\nbudi\n20\ncitra\n30\nnew\n42\n30\n3\n"
        "new\nkeep\na\n100\nb\nnew\n2\na\nbb\n"
        "1\nnone\n2\nsecond\n42\nnew\n1\nin-map\n"
        "1\n10\n2\n99\n3\n30\ntrue\nfalse\n42\ntrue\nfalse\n7\n"
        "1\n5\n2\n60\n105\n6\nbeta-longer\n"),
    "map-get-mut-workspace": (
        FIXTURES / "revise_map_get_mut_workspace" / "main.cat",
        "true\nfalse\nana\n13\nbudi\n4\n1\n5\n2\n66\n"),
    # Stored-hash slots: the key hash is computed once at
    # insertion and kept beside the element/pair, so the Noisy
    # hand-written Hash prints exactly once per operation (the
    # probe/incoming key), never per stored candidate; constant
    # collisions, shift-remove, duplicate-first, Map replace,
    # reinsert-at-end, derived/String/Int128/small keys, nested
    # owned drop, and growth keep insertion order. Exact
    # debug+release.
    "smq-hash-slot-native": (
        FIXTURES / "revise_smq_hash_slot_native.cat",
        "h10\ntrue\nh20\ntrue\nh30\ntrue\nh30\ntrue\nh99\nfalse\n"
        "h10\ntrue\nh20\ntrue\nh20\nfalse\n20\n30\n"
        "true\ntrue\ntrue\ntrue\ntrue\ntrue\nfalse\n"
        "1\n1\n3\n3\n2\n2\n"
        "3\ntrue\ntrue\ntrue\n1\n3\n2\n"
        "none\nnone\nnone\n2\n22\n1\n3\nnone\n"
        "b\n22\nc\n3\na\n11\n"
        "true\ntrue\nfalse\ntrue\ntrue\n1\n3\n"
        "true\ntrue\ntrue\ntrue\ntrue\n"
        "170141183460469231731687303715884105727\n12345678901234567890\n"
        "2\ntrue\ntrue\n2\ntrue\ntrue\n"
        "2\n1\n3\n3\n2\n"
        "200\n100\n10000\ntrue\nfalse\n"),
    # Unit in Set/Map/Queue non-key positions: Queue[Unit]
    # and Map[K, Unit] run natively (dummy slot), a shape key
    # may carry a Unit field via hand-written Hash/Equal
    # (derive on it is legal too since the 2026-12-24 Unit
    # Hash+Equal decision; see smq-unit-hash-equal), nested
    # Queue/Map[Queue[Unit]] drop cleanly.
    "smq-unit-elements": (
        FIXTURES / "revise_smq_unit_elements.cat",
        "true\n0\n3\n3\nnone\n4\n4\nnone\n3\n203\n203\n"
        "2\ntrue\nfalse\nsome\nnone\n3\n306\ntrue\n2\n"
        "true\nnone\n1\n2\ntrue\n1\n1\n1\n2\nnone\n1\n"),
    # Unit Hash+Equal builtin (ratified design decision, 2026-12-24): constant
    # hash, equality always true. Set[Unit] holds at most one
    # element, Map[Unit, V] one key (insert replaces, old value
    # returned), derive shape with a Unit field, direct
    # hash()/equal(), generic Hash/Equal bounds at Unit,
    # Holder/nested Map[Unit, Set[Unit]], churn loops.
    "smq-unit-hash-equal": (
        FIXTURES / "revise_smq_unit_hash_equal.cat",
        "true\ntrue\ntrue\ntrue\n1\nfalse\ntrue\nfalse\n"
        "1\n1\ntrue\n0\nfalse\nfalse\ntrue\n1\n"
        "true\ntrue\nfalse\ntrue\nfalse\n1\n1\n2\n"
        "true\n2\n1\n3\n3\n0\nfalse\n0\n"
        "0\n1\nnone\nfirst\nsecond\nsecond\ntrue\n2\n"
        "true\ntrue\nfalse\ntrue\ntrue\nfalse\na\nb\n"
        "true\n1\ntrue\nb\na\ntrue\ntrue\ntrue\n"
        "1\nfalse\n7\nnone\n1\n1\n0\n400\n"
        "true\n5851\n1\n"),
    # Hand-written Hash/Equal travel with their shared shape
    # across a module boundary (constant hash, Equal by id).
    "smq-cross-module-manual-key": (
        FRONTEND / "revise_smq_cross_module_manual_key" / "main.cat",
        "0\ntrue\ntrue\nfalse\ntrue\n2\n1\na\n2\nb\n"
        "none\none\n1\nfirst\nuno\n"),
    "span-owned-elements": (
        FIXTURES / "revise_span_owned_elements.cat",
        "4\n2\n4\n9\n5\n3\nfalse\n3\n5\n-1\n1\n3\n3\n4\n1\n-2\n"),
    # ref/ref mut Array[T, N] parameters carry the owner's address
    # (inline storage): index/len/is_empty/scan/span/store/replace
    # over plain, Id[T] and owned elements, Array field through a
    # ref mut shape parameter and a local owner, nested Array
    # element store, and an Arena get_mut Array payload passed on.
    "ref-array-param": (
        FIXTURES / "revise_ref_array_param.cat",
        "3\nfalse\n1\n0\n1\n2\n3\n3\n5\n3\n6\n3\n3\nfalse\n109\n0\n1\n2\n"
        "3\n7\n12\n114\n121\n109\n5\n7\n7\n3\n40\n7\n40\n7\n60\n140\n7\n"
        "60\n3\nfalse\n140\n0\n1\n2\n3\n60\n67\n147\n207\n20\n3\n2\n"
        "false\n1\n2\n3\n2\n2\nfalse\n4\n3\n7\n4\n3\n20\n20\n30\n9\n2\n"),
    # Returning ref Array[T, N] carries the owner's address back
    # (pointer return ABI, like the parameter): identity/chained/
    # implicit-tail/downgrade/generic/method-field/nested-row
    # returns over plain and owned elements, index/len/is_empty/
    # scan/span/Show through the returned view, owner mutation
    # after the view's last use.
    "ref-array-return": (
        FIXTURES / "revise_ref_array_return.cat",
        "3\nfalse\n4\n6\n5\n3\n2\n1\n[1, 2, 3]\n99\n20\n60\n"
        "10\n99\n100\n15\n3\n6\n15\n2\n2\n3\n1\n"),
    # Control run only; the OOM paths execute in
    # run_alloc_fault_tests.py (native-alloc-fault).
    "vec-owned-try-push-oom": (
        FIXTURES / "revise_vec_owned_try_push_oom.cat",
        "stored\n5\n10\nstored\n6\n5\n"),
    "vec-owned-push-oom-abort": (
        FIXTURES / "revise_vec_owned_push_oom_abort.cat", "5\n5\n"),
    # Closure scalar slice (PRD section 22 point 10): non-capturing
    # and scalar borrow/move captures, direct/binding/parameter
    # calls, mutated move capture, nested closure, Str/Bool/Char/
    # Float64/Unit signatures, loop creation, if-chosen closure.
    "closure-basic": (
        FRONTEND / "closure_fstring" / "revise_closure_basic.cat",
        "12\n12\n10\n101\n5\n"),
    "closure-native": (
        FIXTURES / "revise_closure_native.cat",
        "12\n15\n21\n6\n12\n10\n101\n102\n12\n5\n12\n15\n2\n42\n42\n63\n"
        "16\ncat\nfalse\n97\n2.5\n9\n10000000005\n42\n"),
    # Closure field slice: a closure stored in a shape/tuple field
    # calls through binding, temporary, nested, ref/ref mut,
    # array/vec/anchor element, Maybe, generic, and if-chosen
    # receivers; mutated capture persists in the field, field
    # replacement and owner drops free each environment once.
    "closure-field-native": (
        FIXTURES / "revise_closure_field_native.cat",
        "5\n12\n3\n4\n22\n42\n42\n44\n42\n42\n300\n11\n12\n13\n"
        "15\n17\n18\n19\n20\n16\ncat\n9\n33\n"),
    # Field setter through a borrowed owner plus plain
    # copy-out: owned String/Vec/fn fields assigned through
    # a ref mut parameter and a ref mut self method (old
    # value dropped once, right-hand side moved in, generic
    # Box[String] field, loop replacement, whole-value
    # write-through a ref mut binding), swap of scalars
    # and plain shapes through two ref mut parameters, and
    # scalar/shape/Array copies read after the owner mutates.
    # Exact debug and release.
    "fieldcopy-native": (
        FIXTURES / "revise_fieldcopy_native.cat",
        "new\n3\n42\n7\n7\n4\n4\nrenamed\n5\n3\nloop\n4\nmoved\n"
        "boxed\n2\n1\n7\n3\n5\n99\n3\n7\n3\n30\n1\n1\n99\n"
        "ident\n5\n2\n5\n4\n2\n11\nlocal-new\n7\n"
        "arena\n2\npool\n101\n"),
    # Closure owned/aggregate captures: `move` captures of
    # String/shape/Array/Vec/Anchor/Arena/closure values, field
    # storage and return of a move literal, mutated captures
    # persisting through the environment slot (assignment,
    # `ref mut self` builtin and user methods, field assignment,
    # `ref mut` lend), plain-aggregate borrow captures, loop
    # creation and replacement dropping each environment once.
    "closure-owned-native": (
        FIXTURES / "revise_closure_owned_native.cat",
        "3\n3\n3\nhi\nhi!\n2\nhi\nhi!\n2\n8\n8\n7\n7\n5\n5\n"
        "3\n3\n3\n3\n4\n4\n2\n3\n2\n3\n11\n12\n3\n4\n42\n41\n"
        "42\n30\n5\n5\n6\n6\n5\n4\n4\n11\n6\n15\n"),
    # Closure borrow captures of owned values: String/shape/
    # Array/Vec/Anchor/Arena/Pool owners read through a stack
    # environment that owns nothing, owner still usable, local
    # and non-escaping-parameter calls, nested borrow of an
    # owned outer capture, branch and loop creation. Admission
    # proves non-escape; escaping forms reject below.
    "closure-borrow-owned-native": (
        FIXTURES / "revise_closure_borrow_owned_native.cat",
        "3\n3\n3\n3\n3\n4\nhi\nhi!\n2\nhi\n8\nowned\n3\n3\nbb\n"
        "3\n2\n6\n6\n5\n5\n4\n4\n11\n5\n6\n6\n10\n5\n5\n6\n6\n27\n"),
    # If-merge closure transfer: borrow branches, a merge of
    # existing closure bindings (else path), assignment into
    # an existing slot, and move-environment branches, each
    # transferred and used before both owners change. Exact
    # debug and release; the Span carrier-capture form is
    # check-only (staged native capture) in the frontend
    # suite.
    "closure-if-merge-transfer-native": (
        FIXTURES / "revise_closure_if_merge_transfer_native.cat",
        "4\n15\n2\n4\n3\n3\nleft\ndone\n"),
    # Move-capture carrier closure (`Str`/`ref` view bits in
    # the environment, guard on the owner): if-merge into a
    # Vec, a call-only argument, loop-store last-use for
    # `Str` and `Span[fn]`, owners mutated after the last
    # call. Exact debug and release; frame escapes reject in
    # the frontend suite.
    "closure-carrier-move-native": (
        FIXTURES / "revise_closure_carrier_move_native.cat",
        "4\n4\n4\n6\n15\n42\n100\n42\n42\n2\n"),
    # Nested mutated capture: an inner move closure created
    # inside an outer move closure copies the outer slot at
    # creation; its mutations persist across inner calls,
    # the outer slot keeps its own value for the next outer
    # call. Exact debug and release.
    "closure-nested-mutated-native": (
        FIXTURES / "revise_closure_nested_mutated_native.cat",
        "11\n12\n2\n3\n1\n3\n4\n2\n"),
    # Move capture of a ref carrier with an owned pointee:
    # the environment slot is a pointee snapshot that never
    # drops the pointee (local/Map.get/Pool/Maybe/parameter/
    # scan/generic families, stored Vec/Maybe/field/Queue
    # forms guarding the owner until the container drops).
    # Exact debug and release; pick-store owner mutation
    # rejects in the frontend suite.
    "closure-ref-owned-pointee-native": (
        FIXTURES / "revise_closure_ref_owned_pointee_native.cat",
        "5\n5\n5\n5\n5\n5\n5\n1\n5\n5\n0\n9\n2\n5\n5\n5\n5\n11\n"),
    # Owned closure as a tuple field: environment drops
    # exactly once with the tuple, mutated capture persists,
    # return and destructure forms exact debug and release.
    "closure-tuple-field-native": (
        FIXTURES / "revise_closure_tuple_field_native.cat",
        "1\n2\n7\n5\n41\n3\n7\n"),
    # Generic return-carrier provenance: first/wrap/forward
    # prove source {0} exactly, so the non-source owner may
    # change while the carrier lives. Exact debug/release.
    "borrow-generic-return-exact-native": (
        FIXTURES / "revise_borrow_generic_return_exact_native.cat",
        "5\n8\n5\n14\n5\n5\n7\n"),
    # Field-disjoint borrow provenance: a carrier proven to
    # borrow `self.values` (direct, forwarded, either-branch,
    # bound-contract dispatch) leaves `name`/`other` and the
    # non-source argument mutable while it lives. Exact
    # debug and release; aliasing the borrowed field rejects
    # in the frontend suite.
    "borrow-field-disjoint-native": (
        FIXTURES / "revise_borrow_field_disjoint_native.cat",
        "2\n14\n2\n2\n2\n17\n2\n13\n2\n"),
    # Pick reinitialization: the consuming `Some` case
    # extracts and writes the holder back, the payload-less
    # `None` case never moved it, so the holder reads again
    # after the pick (statement, expression, WrapWrap, and
    # the wildcard form left with only payload-less
    # variants). Exact debug and release.
    "pick-reinit-native": (
        FIXTURES / "revise_pick_reinit_native.cat",
        "41\n1\n42\n42\n1\n2\n2\n3\n3\n3\n3\n"),
    # Closure collection/payload storage: an owned (non-capturing
    # or `move`) closure as a Vec/Array element, Span read,
    # Arena/Pool/Anchor/Maybe/Result/choice payload, nested and
    # generic storage, growth/replace/pop/reset dropping each
    # environment once, mutated captures persisting through the
    # element, and a closure binding/parameter returned or stored
    # through a parameter. Borrow storage rejects below.
    # Bound-contract dispatch, instantiation-sensitive closure
    # escape summary: borrow closures instantiated only at the
    # call-only implementation (direct, nested generic,
    # created in the template, second of two bounds) execute
    # with the storing implementation present in the program;
    # a `move` closure through the bound stores and calls back.
    "closure-bound-native": (
        FIXTURES / "revise_closure_bound_native.cat",
        "16\n16\n16\n16\n0\n11\n1\n"),
    # The same bound dispatch through contract import aliases in
    # both directions (template bounds on the defining spelling,
    # implementations under the alias, and vice versa): contract
    # identity is the defining module, so the call-only borrow
    # instantiations and the storing `move` instantiations
    # resolve and execute exact, debug and release.
    "closure-bound-alias-native": (
        FIXTURES / "revise_closure_bound_alias_workspace" / "main.cat",
        "16\n0\n11\n18\n0\n12\n1\n"),
    # Same contract, same-tailed `Stash` shapes in two modules:
    # borrow into the call-only left implementation and `move`
    # into the storing right one execute exact, debug and
    # release; the both-storing variant rejects below.
    "closure-bound-same-tail-native": (
        FIXTURES / "revise_closure_bound_same_tail_workspace"
        / "main.cat",
        "16\n0\n12\n1\n"),
    # Abstract bound dispatch legal pairs: a dead `share`
    # template creating a borrow closure for the bound (never
    # instantiated, storing implementation present), call-only
    # instantiations direct, through a nested generic, and
    # through a forwarding generic impl, plus a `move` into
    # the storing implementation. Exact debug and release.
    "closure-bound-abstract-native": (
        FIXTURES / "revise_closure_bound_abstract_workspace"
        / "main.cat",
        "16\n16\n16\n0\n11\n1\n"),
    # Per-literal precision: one slot rebound borrow -> `move`
    # -> borrow -> `move` (called, stored through a parameter,
    # called, pushed), both branches rebinding to `move`
    # before a store, a loop recreating the slot each
    # iteration, and borrow/`move` pairs through a
    # two-parameter callee and bound dispatch. No literal is
    # judged by another literal's fate; exact debug and
    # release. The rebound-to-borrow mirror rejects below.
    "closure-literal-precision-native": (
        FIXTURES / "revise_closure_literal_precision_native.cat",
        "11\n12\n13\n14\n11\n15\n11\n11\n13\n12\n28\n11\n0\n18\n"),
    "closure-collection-native": (
        FIXTURES / "revise_closure_collection_native.cat",
        "3\n42\n5\n12\n4\n20\n33\n4\n36\n2\n101\n51\n0\n4\n4\n4\n"
        "3\n10\n5\n11\n81\n51\n3\n41\n5\n2\n21\n41\n21\n6\n8\n6\n"
        "7\n51\n51\n8\n9\n10\n51\n51\n0\n51\n51\n0\n51\n11\n1\n5\n"
        "11\n18\n0\n12\n51\n13\n0\n0\n51\n15\n14\n14\n51\n17\n2\n"
        "16\n1\n"),
    # Compound indexed assignment on plain Array/Vec elements:
    # every compound operator, UInt8/Float64 elements, ref mut
    # Array/Vec parameters, Array/Vec fields (local owner and
    # ref mut shape parameter), nested Array element, ref mut
    # view binding, index evaluated once, Vec grown by the
    # right-hand side. Exact stdout, debug and --release.
    "array-vec-compound-assign": (
        FIXTURES / "revise_array_vec_compound_assign.cat",
        "index\n22\n12\n1\n150\n12\n3.25\n0.5\n11\n40\n122\n24\n33\n"
        "11\n25\n12\n60\n42\n12\n1\n4\n42\n15\n3\n99\n100\n"),
    # False-reject audit fixes (23 Des 2026), exact debug and
    # release: vec literal with builtin-named elements, scan
    # over a non-empty range literal definite-assigning and
    # killing a carrier rebind, closure capture borrow ending
    # at the closure's last use, and field access through a
    # `ref T` call result.
    "vec-literal-builtin-named-element": (
        FRONTEND / "revise_vec_literal_builtin_named_element.cat",
        "[3, 1]\n1\n[41, 1]\n[42]\n[7, 1]\n7\n0\n2\nfalse\n"),
    "scan-range-must-enter": (
        FRONTEND / "revise_scan_range_must_enter.cat",
        "step2\n2\n63\n99\n20\n"),
    "closure-capture-last-use": (
        FRONTEND / "revise_closure_capture_last_use.cat",
        "42\n30\n4\n42\n100\n2\n42\n41\n42\n"),
    "ref-aggregate-field-temp": (
        FRONTEND / "revise_ref_aggregate_field_temp.cat",
        "7\n8\n8\n"),
    # Residual borrow false-rejects (24 Des 2026), exact debug
    # and release: two-phase `ref mut` receiver borrow, a
    # borrow-carrier temporary forwarded through a by-value
    # carrier parameter, a carrier recreated inside a loop
    # releasing through the flow proof, a scan over a
    # non-empty vec/string literal must-entering, and a
    # downgrade temporary indexed in a larger expression.
    "borrow-two-phase-receiver": (
        FRONTEND / "revise_borrow_two_phase_receiver.cat",
        "3\na\n30\n5\nstored\n3\nx\n4\na\na\n102\na\na\n"),
    "borrow-carrier-temporary-arg": (
        FRONTEND / "revise_borrow_carrier_temporary_arg.cat",
        "42\n4\n43\n42\n4\n"),
    "borrow-loop-recreate-closure": (
        FRONTEND / "revise_borrow_loop_recreate_closure.cat",
        "3\n5\n5\ndoggy\n1\n10\n1\n11\n5\n"),
    "borrow-scan-literal-must-enter": (
        FRONTEND / "revise_borrow_scan_literal_must_enter.cat",
        "1\n10\n20\n4\n97\n98\nseen\n7\n"),
    "downgrade-temporary-index": (
        FRONTEND / "revise_downgrade_temporary_index.cat",
        "30\n60\n149\n99\n"),
    # Payload-less carrier rebind (24 Des 2026): provenance is
    # flow-sensitive per program point, so mutating the old
    # owner after a `None`/`Fail` rebind on every reaching
    # path is exact in both modes.
    "borrow-carrier-rebind-payloadless": (
        FRONTEND / "revise_borrow_carrier_rebind_payloadless.cat",
        "4\n5\n6\n6\n7\n9\n11\n30\n40\n50\n7\n8\n9\ndog\n"
        "16\n8\n62\n63\n64\n4\n2\n9\n"),
    # Carrier rebind from an unproven call (24 Des 2026): the
    # candidate may-set stamp releases owners outside the
    # call's borrow-typed inputs, exact in both modes.
    "borrow-carrier-rebind-call-candidates": (
        FRONTEND / "revise_borrow_carrier_rebind_call_candidates.cat",
        "11\n15\n47\n24\n4\n34\n54\n65\n"),
    # Carrier rebind from the builtin Default / a
    # zero-candidate call (25 Des 2026): the result borrows
    # no owner, so the previous owner is released, exact in
    # both modes.
    "borrow-carrier-rebind-default-stamp": (
        FRONTEND / "revise_borrow_carrier_rebind_default_stamp.cat",
        "4\ndog\n7\n30\nfish\n8\n33\n16\ndog\n"),
    # Carrier merge of an unproven call with a payload-less
    # branch (25 Des 2026): one distinct candidate owner
    # binds the merged carrier, exact in both modes.
    "borrow-carrier-merge-call-candidate": (
        FRONTEND / "revise_borrow_carrier_merge_call_candidate.cat",
        "4\n9\n2\n3\ncat\n42\n16\n4\n18\n9\n43\ncat\n"
        "static\n10\n17\n5\n8\n14\n"),
    # Carrier merge with a proven multi-owner may-set
    # (25 Des 2026): if/pick/Span/Str/Result merges, copy,
    # by-value temporary, scrutinee, and contract candidates
    # bind every owner, exact in both modes.
    "borrow-carrier-merge-mayset": (
        FRONTEND / "revise_borrow_carrier_merge_mayset.cat",
        "6\n14\n7\n4\n3\n3\n8\n41\n2\n1\n5\n1\n1\n1\n"
        "8\n13\n1\n1\n1\n1\n12\n101\n21\n"),
    # Return merge may-set (25 Des 2026): fn/method/generic/
    # contract/recursive/forward returns naming several
    # sources bind exactly those owners, exact both modes.
    "borrow-return-merge-mayset": (
        FRONTEND / "revise_borrow_return_merge_mayset.cat",
        "32\n30\n33\n1\n34\n7\n3\n8\n86\n86\n42\n3\n35\n"
        "10\n35\n24\n23\n37\n38\n1\n13\n43\n42\n42\n2\n35\n"),
    "borrow-return-merge-workspace": (
        FRONTEND / "revise_borrow_return_merge_workspace" / "main.cat",
        "32\n33\n33\n35\n40\n"),
    # Contract-bound subset per instantiation (25 Des
    # 2026): Holder/Selfish/Staticish/Box/nested/recursive/
    # operator/Str/temporary/by-value/scrutinee/merge/alias
    # non-source mutation exact in both modes.
    "borrow-return-contract-subset": (
        FRONTEND / "revise_borrow_return_contract_subset.cat",
        "30\n23\n42\n32\n28\n43\n34\n35\n71\n10\n11\n36\n"
        "60\n37\n30\n20\n30\n38\n39\n20\n55\n40\n41\n42\n53\n"),
    "borrow-return-contract-subset-workspace": (
        FRONTEND / "revise_borrow_return_contract_subset_workspace"
        / "main.cat",
        "30\n23\n31\n32\n33\n"),
    # Check/build parity residuals (25 Des 2026): one
    # forwarded/imported static Pool claim, a temporary
    # carrier by-value argument, and local closure assign /
    # if-merge pairs, exact in both modes. The dead-branch
    # param store is frontend-only: its unreachable-branch
    # warning promotes to a release error by design.
    "static-claim-legal": (
        FRONTEND / "revise_static_claim_legal.cat",
        "41\n1\n"),
    # Integration batch 32 slice P1: one claim through a nested
    # maker and the value-branch legal pairs, exact in
    # both modes.
    "static-claim-nested-legal": (
        FRONTEND / "revise_static_claim_nested_legal.cat",
        "41\n1\n"),
    "borrow-rhs-legal": (
        FRONTEND / "revise_borrow_rhs_legal.cat",
        "1\n0\n2\nempty\n0\n0\n3\n2\n3\nnone\n"),
    "static-claim-imported": (
        FRONTEND / "revise_static_claim_imported" / "main.cat",
        "0\n"),
    # Integration batch 32 slice claim-import: one claim through
    # an imported maker, exact in both modes.
    "static-claim-imported-maker": (
        FRONTEND / "revise_static_claim_imported_maker_legal"
        / "main.cat",
        "41\n1\n"),
    "borrow-carrier-temporary-argument": (
        FRONTEND / "revise_borrow_carrier_temporary_argument.cat",
        "5\nbeta\n41\n5\n41\n3\n4\n41\n41\n1\n41\n2\n42\n4\n4\n"
        "beta-longer\n"),
    "closure-local-assign-merge-pairs": (
        FRONTEND / "revise_closure_local_assign_merge_pairs.cat",
        "5\n5\nalpha\n"),
    # Stamped provenance sources (25 Des 2026): operator
    # Str/Maybe[Span]/static/scan results, a merged operator
    # carrier, a by-value operator temporary, scoped field
    # rebind, view-aggregate choose rebind, exact in both modes.
    "borrow-carrier-stamp-provenance": (
        FRONTEND / "revise_borrow_carrier_stamp_provenance.cat",
        "3\n3\n12\n7\n7\n102\n6\n14\n4\n5\n6\n6\n11\n4\n2\n"),
    # adversarial audit (integration batch 26) legal pairs (25 Des 2026):
    # independent merges, copy/loop/scan rebind release, and
    # a generic carrier argument beside a shared alias,
    # exact in both modes.
    "borrow-carrier-merge-audit-legal": (
        FRONTEND / "revise_borrow_carrier_merge_audit_legal.cat",
        "1\n11\n28\n9\n9\n1\n10\n20\n39\n7\n"),
    # Closure-environment provenance (25 Des 2026): move-env
    # result before rebind, static result across slot
    # rebind, holder field disjoint mutation, immediate
    # transient, merge/identity closure, pop-then-push, and a
    # foreign scalar under a live borrow, exact in both modes.
    "borrow-closure-env-provenance": (
        FRONTEND / "revise_borrow_closure_env_provenance.cat",
        "owned-env\nstatic\nstatic-text\n"
        "held-env\nm\nimmediate\nleft\ndone\nidentity\ndone\n"
        "42\n7\nlive\n"),
    # Check/build parity (integration batch 29): the closure signature
    # matrix (owned/aggregate/borrowed/nested-fn/Unit/Span/
    # Str/ref-Array parameters and returns, generic owned
    # instantiations, borrowed-storage and zero-size
    # captures, mutated Tuple/Id captures, a recursive
    # call-only helper, and a static Pool claim through a
    # closure capture), text joining by f-string vs
    # one-source Str views, and the formerly check-only
    # carrier-capture/static-copy/generic-literal fixtures,
    # exact in both modes. The recursive storing helper,
    # text `+`, and temporary pick forms reject at check in
    # the frontend suite.
    "closure-signature-native": (
        FIXTURES / "revise_closure_signature_native.cat",
        "5\nhello\n3\n6\n4\n0\nxy\n5\n2\n5\ncde\nabc\n5\n"
        "6\nlonger\n6\n4\n4\n4\n3\n4\nunit\n8\nhello\n"
        "hello\n8\nhello\ngreen\nhello\n2\n20\n30\n4\n"
        "abcd\n47\n8\n11\n21\n2\n2\n7\nhello\n42\n"),
    "text-join-native": (
        FIXTURES / "revise_text_join_native.cat",
        "ab\nx\nabcd\nowned\n"),
    "borrow-closure-env-static-copy": (
        FRONTEND / "revise_borrow_closure_env_static_copy.cat",
        "static-text\nstatic-text\n"),
    "borrow-closure-env-carrier-capture-release": (
        FRONTEND
        / "revise_borrow_closure_env_carrier_capture_release.cat",
        "1\n4\n7\n5\n0\n6\n0\n7\n"),
    "borrow-closure-env-if-merge-carrier-transfer": (
        FRONTEND
        / "revise_borrow_closure_env_if_merge_carrier_transfer.cat",
        "1\n44\n1\n44\n1\n44\n1\n44\n1\n44\n1\n44\n"),
    "borrow-carrier-stamp-closure-move": (
        FRONTEND / "revise_borrow_carrier_stamp_closure_move.cat",
        "1\n3\n"),
    "borrow-closure-env-borrow-rebind": (
        FRONTEND / "revise_borrow_closure_env_borrow_rebind.cat",
        "borrowed\nchanged\n"),
    "generic-literal-closure": (
        FRONTEND / "revise_generic_literal_closure.cat",
        "0\n0\n"),
    "monomorph-ref-carrier-native": (
        FIXTURES / "revise_monomorph_ref_carrier_native.cat",
        "2\n"),
    # Integration batch 29 closure/carrier/borrow: a borrow-capture
    # closure over a Span/Str/ref/Maybe[Span] carrier that
    # does not escape ends its guard at the call/last use
    # (immediate, argument, named, method-argument, mixed
    # borrow, branch call, shadowed parameter, carrier
    # result), exact in both modes. The container forms
    # (shape field / Vec[fn] / Maybe[fn] move capture) are
    # check-exact frontend fixtures; move capture of
    # borrowed storage and borrowed/nested fn signatures
    # execute natively in the entries below.
    "borrow-closure-carrier-transient": (
        FRONTEND / "revise_borrow_closure_carrier_transient.cat",
        "1\n3\n20\n3\n5\n11\n42\n10\n3\n3\n12\n2\n14\n42\n2\n"
        "11\n2\n42\n3\nalpha\n11\n"),
    # Owned closure signatures and borrowed-bits captures
    # (integration batch 29): fn(String)->String and Vec/shape/
    # Maybe[String] signatures, generic maker[String], a
    # field signature, borrow captures of Str/ref/ref mut
    # (read-only)/Maybe[Span], exact in both modes.
    "closure-owned-signature-native": (
        FIXTURES / "revise_closure_owned_signature_native.cat",
        "cat\ndog\n5\ncaptured\ncaptured\n3\n41\ntwo\n42\nb\ncat\n"
        "abc\n5\n11\n42\n10\n42\n10\n41\n3\n100\n"),
    "closure-owned-signature-binding-native": (
        FIXTURES / "revise_closure_owned_signature_binding_native.cat",
        "cat\n"),
    "closure-field-owned-signature-native": (
        FIXTURES / "revise_closure_field_owned_signature_native.cat",
        "abc\n"),
    "monomorph-ref-capture-native": (
        FIXTURES / "revise_monomorph_ref_capture_native.cat",
        "2\n"),
    "monomorph-closure-owned-signature-native": (
        FIXTURES / "revise_monomorph_closure_owned_signature_native.cat",
        "cat\n"),
    # Implicit fn provenance (ratified design decision, 2026-12-26): return,
    # store through a parameter, multi-source union, holder
    # field, and read-only `ref mut` capture (P2-1) exact in
    # both modes; sources change after the last use. The
    # `share` workspace pair derives the same provenance
    # deterministically from the parameters across modules.
    "closure-provenance-native": (
        FIXTURES / "revise_closure_provenance_native.cat",
        "4\n2\n2\n4\n4\n2\n"),
    "closure-provenance-workspace-native": (
        FIXTURES / "revise_closure_provenance_workspace"
        / "main.cat",
        "4\n4\n2\n"),
    # Integrasi33 residual: closures stored into an existing
    # container (push/field/index/nested/method-self/Arena/
    # helper store-effect, stash twice, extract, branch and
    # loop last call) release their source at the
    # container's last use, exact in both modes; mutate
    # then call again stays CAT0202 in the frontend suite.
    "closure-container-last-use-native": (
        FIXTURES / "revise_closure_container_last_use_native.cat",
        "1\n4\n2\n5\n3\n6\n4\n7\n5\n8\n6\n9\n8\n4\n1\n"
        "10\n3\n50\n50\n60\n"),
    # Audit integrasi33 P3: Vec[fn() -> ref Pool] is a
    # legal declaration and a fn() -> ref mut Pool grabber
    # pushes/binds through the shared signature, exact in
    # both modes; Vec[ref Pool] stays CAT0114 and the
    # reverse upgrade stays CAT0101 in the frontend suite.
    "fn-return-downgrade-native": (
        FIXTURES / "revise_fn_return_downgrade_native.cat",
        "0\n0\n0\n"),
    # Audit P2-1: writable Span[fn] from a ref mut Vec[fn]
    # (copy and ref mut Span[fn] parameter included),
    # element replacement exact in both modes.
    "span-fn-writable-native": (
        FIXTURES / "revise_span_fn_writable_native.cat",
        "101\n1\n101\n201\n101\n100\n100\n"),
    # Audit P2-2: field assignment through an index writes
    # the element storage (Vec and writable Span), RHS may
    # read the old field, compound place recomputed after a
    # growing RHS, exact in both modes.
    "index-field-assignment-native": (
        FIXTURES / "revise_index_field_assignment_native.cat",
        "old\n42\nsecond\nsecond\n42\n6\nloop\n"),
    # Audit P2-3: a static is not captured by a closure; the
    # outlined body names it directly, so pool.take() claims
    # it once and a shadowing local is captured normally.
    "static-closure-take-native": (
        FIXTURES / "revise_static_closure_take_native.cat",
        "12\n12\n5\n"),
    # Static claim through a stored closure: Vec[fn() ->
    # ref mut Pool] inferred/annotated, direct binding,
    # if-merge, and Maybe payload claim once and mutate the
    # static storage, exact in both modes.
    "static-vec-fn-ref-pool-native": (
        FIXTURES / "revise_static_vec_fn_ref_pool_native.cat",
        "41\n1\n42\n0\n0\n"),
    # Formerly staged in the closure slice, native through
    # the parity admission/ABI (integration batch 29 union): a move
    # capture of a Span whose owner outlives the closure's
    # last call, a borrowed Span signature, and a nested fn
    # signature, exact in both modes.
    "closure-move-span-capture-native": (
        FIXTURES / "revise_closure_move_span_capture_native.cat",
        "1\n2\n"),
    "closure-span-signature-native": (
        FIXTURES / "revise_closure_span_signature_native.cat",
        "41\n"),
    "closure-nested-fn-signature-native": (
        FIXTURES / "revise_closure_nested_fn_signature_native.cat",
        "41\n"),
}
# Bounds defects are named traps in every mode, like integer
# overflow: the runtime defect function prints the exact fatal
# message (index/range and length) to stderr and aborts
# (SIGABRT), with empty stdout. Debug and release must match
# byte for byte.
def _index_oob(index, length):
    return (
        f"fatal: index out of bounds: index {index} is not within "
        f"length {length}; the index must be smaller than the length.\n"
    )


def _span_oob(start, end, length):
    return (
        f"fatal: span range out of bounds: span({start}, {end}) is not "
        f"within length {length}; keep start <= end <= length, or use "
        "try_span(...) for a checked span.\n"
    )


def _str_range_oob(start, end, length):
    return (
        f"fatal: string range out of bounds: range {start}..{end} is "
        f"not within length {length} or not on a UTF-8 boundary; keep "
        "both ends on UTF-8 boundaries within the length, or use "
        "get(range) for a checked Maybe[Str] view.\n"
    )


DEFECTS = {
    "fixed-array-oob": (FIXTURES / "revise_fixed_array_oob.cat", _index_oob(3, 3)),
    "vec-literal-oob": (FIXTURES / "revise_vec_literal_oob.cat", _index_oob(3, 3)),
    "span-float64-param-oob": (
        FIXTURES / "revise_span_float64_param_oob.cat", _index_oob(5, 1)),
    "span-range-oob": (FIXTURES / "revise_span_range_oob.cat", _span_oob(1, 9, 3)),
    "span-range-reversed-oob": (
        FIXTURES / "revise_span_range_reversed_oob.cat", _span_oob(3, 1, 3)),
    "fixed-array-uint8-oob": (
        FIXTURES / "revise_fixed_array_uint8_oob.cat", _index_oob(3, 3)),
    "fixed-array-index-assignment-oob": (
        FIXTURES / "revise_fixed_array_index_assignment_oob.cat",
        _index_oob(2, 2)),
    "array-compound-assign-oob": (
        FIXTURES / "revise_array_compound_assign_oob.cat", _index_oob(2, 2)),
    "vec-store-oob": (FIXTURES / "revise_vec_store_oob.cat", _index_oob(2, 2)),
    "span-store-oob": (FIXTURES / "revise_span_store_oob.cat", _index_oob(2, 2)),
    # "A\u00e9B" is 4 bytes; the reported end is the exclusive end.
    "str-range-negative": (
        FIXTURES / "revise_str_range_negative_defect.cat",
        _str_range_oob(-1, 1, 4)),
    "str-range-reversed": (
        FIXTURES / "revise_str_range_reversed_defect.cat",
        _str_range_oob(2, 1, 4)),
    "str-range-oob": (
        FIXTURES / "revise_str_range_oob_defect.cat", _str_range_oob(0, 5, 4)),
    "str-range-utf8": (
        FIXTURES / "revise_str_range_utf8_defect.cat", _str_range_oob(0, 2, 4)),
    "str-range-inclusive-overflow": (
        FIXTURES / "revise_str_range_inclusive_overflow_defect.cat",
        _str_range_oob(0, 2147483648, 4)),
    "string-view-utf8": (
        FIXTURES / "revise_string_view_utf8_defect.cat",
        _str_range_oob(0, 2, 4)),
    "replace-oob": (FIXTURES / "revise_replace_oob.cat", _index_oob(3, 3)),
    "replace-owned-oob": (
        FIXTURES / "revise_replace_owned_oob.cat", _index_oob(2, 2)),
    "array-owned-store-oob": (
        FIXTURES / "revise_array_owned_store_oob.cat", _index_oob(2, 2)),
    "vec-owned-store-oob": (
        FIXTURES / "revise_vec_owned_store_oob.cat", _index_oob(2, 2)),
    "vec-owned-replace-oob": (
        FIXTURES / "revise_vec_owned_replace_oob.cat", _index_oob(1, 1)),
}
# Pool fatal paths: alloc on a full pool aborts like Arena OOM;
# debug get panics on stale/foreign ids, release get keeps only
# the bounds check. Each run must abort (SIGABRT) with the pinned
# stdout prefix and stderr diagnostic.
PANICS = {
    "pool-full-abort": (
        FIXTURES / "revise_pool_full_abort.cat", False, "1\n",
        "fatal: Pool is full"),
    # Stale and out-of-bounds share one combined message, so the
    # same stale-id program prints byte-identical stderr in debug
    # (generation check) and release (bounds check only).
    "pool-stale-get-panic": (
        FIXTURES / "revise_pool_stale_get_panic.cat", False, "1\n",
        "panic: pool id is invalid for this pool: it is stale"),
    "pool-stale-get-panic-release": (
        FIXTURES / "revise_pool_stale_get_panic.cat", True, "1\n",
        "panic: pool id is invalid for this pool: it is stale"),
    "arena-stale-get-panic": (
        FIXTURES / "revise_arena_stale_get_panic.cat", False, "1\n",
        "panic: arena id is invalid for this arena: it is stale"),
    "arena-stale-get-panic-release": (
        FIXTURES / "revise_arena_stale_get_panic.cat", True, "1\n",
        "panic: arena id is invalid for this arena: it is stale"),
    "pool-foreign-get-panic": (
        FIXTURES / "revise_pool_foreign_get_panic.cat", False, "1\n",
        "panic: pool id belongs to a different pool"),
    "pool-oob-get-panic": (
        FIXTURES / "revise_pool_oob_get_panic.cat", True, "1\n3\n",
        "panic: pool id is invalid for this pool: it is stale"),
    # Second take() on one static panics in every mode.
    "pool-static-take-twice": (
        FIXTURES / "revise_pool_static_take_twice.cat", False, "0\n",
        "panic: static value was already taken"),
    "pool-static-take-twice-release": (
        FIXTURES / "revise_pool_static_take_twice.cat", True, "0\n",
        "panic: static value was already taken"),
    # A second nested-maker claim after the first
    # result's last use panics by the take-once contract
    # in every mode, never a compile error.
    "static-claim-nested-twice-panic": (
        FIXTURES / "revise_static_claim_nested_twice_panic.cat",
        False, "0\n",
        "panic: static value was already taken"),
    "static-claim-nested-twice-panic-release": (
        FIXTURES / "revise_static_claim_nested_twice_panic.cat",
        True, "0\n",
        "panic: static value was already taken"),
    # A second imported-maker claim after the first
    # result's last use panics by the take-once contract
    # in every mode, never a compile error.
    "static-claim-imported-maker-twice-panic": (
        FRONTEND
        / "revise_static_claim_imported_maker_twice_panic"
        / "main.cat",
        False, "41\n1\n",
        "panic: static value was already taken"),
    "static-claim-imported-maker-twice-panic-release": (
        FRONTEND
        / "revise_static_claim_imported_maker_twice_panic"
        / "main.cat",
        True, "41\n1\n",
        "panic: static value was already taken"),
}
# Still rejected before any artifact: has_capacity is not part of
# the ratified surface and an unknown Span method is a generic
# unknown-method error, so sema rejects both with a tutor
# diagnostic before admission ever sees them. Each rejection pins the
# specific diagnostic: a fixture rejected for the wrong reason must fail.
REJECTED = {
    # Zero-size elements are legal in every container (ratified design decision,
    # 2026-12-25; see zero-size-containers above), but they do
    # not cross `foreign c`: the internal dummy slot is not a
    # C layout, so the signature is rejected by name at the
    # declaration like other aggregates. Mutating the owner
    # under a live scan borrow over zero-size elements stays
    # CAT0202 -- no borrow exception for zero-size.
    "foreign-zero-size": (
        FIXTURES / "revise_foreign_zero_size_rejected.cat",
        "Foreign function 'probe' parameter type 'Empty' is not "
        "a supported `foreign c` type yet"),
    "zero-size-borrow-mutate": (
        FIXTURES / "revise_zero_size_borrow_mutate_rejected.cat",
        "error[CAT0202]: Cannot create ref mut view of `values` "
        "while `values` is still borrowed."),
    "builtin-has-capacity": (
        FIXTURES / "revise_builtin_rejected_has_capacity.cat",
        "`String.has_capacity(...)` is not available in Cat yet"),
    "builtin-span-unknown-method": (
        FIXTURES / "revise_builtin_rejected_span_unknown_method.cat",
        "error[CAT0103]: Type 'Span' does not provide method 'frobnicate'"),
    # An untyped dependency call stays rejected by name even
    # inside `raw { }`: no signature exists for it anywhere, and
    # only `foreign c` scalar signatures cross the proven
    # boundary. Per-instruction admission span: the abs(...)
    # call is at 9:9.
    "foreign-opaque-dependency": (
        FIXTURES / "revise_foreign_raw_rejected" / "main.cat",
        "main:9:9: function 'main' block 'raw_0': "
        "raw-only or opaque external call 'abs' is not supported by "
        "the native backend yet"),
    # A `raw CStr` return stays rejected by name in the
    # frontend at the declaration, used or not, never silently
    # linked (the parameter direction from as_c_str() is the
    # proven one); admission keeps its own rejection as a
    # second fence.
    "foreign-c-cstr": (
        FIXTURES / "revise_foreign_c_cstr_rejected.cat",
        "Foreign function 'test_cstr_source' return type "
        "`raw CStr` is rejected by name"),
    # An aggregate `foreign c` parameter is rejected by name in
    # the frontend at the declaration; no C layout is invented.
    "foreign-aggregate": (
        FIXTURES / "revise_foreign_aggregate_rejected" / "main.cat",
        "Foreign function 'measure' parameter type 'String' is "
        "not a supported `foreign c` type yet"),
    # F-string interpolation of a Set stays rejected by name in
    # `claw check` (CAT0109, scan/len tutor; Vec/Array/Span
    # container Show and hand-written Show dispatch lower
    # natively, Set storage lowers, but Set/Map/Queue Show has
    # no decided text form); sentinels byte-identical.
    "fstring-user-show-staged": (
        FIXTURES / "revise_fstring_rejected.cat",
        "`Set[Int32]` does not implement `Show`"),
    # Derived choice Default is rejected by design in the
    # frontend (ratified design decision, 2026-12-23: no variant chosen, not even
    # the first, whether or not `default()` is called;
    # shape/container Default executes above); sentinel must
    # stay byte-identical.
    "derive-choice-default-staged": (
        FIXTURES / "revise_builtin_show_default_rejected.cat",
        "`@derive(Default)` on choice 'Token' is rejected by "
        "design: a choice chooses no variant for you, not even "
        "the first."),
    # A derived shape over a Set field: Vec/Array/Span fields
    # render in construction form, but Set/Map/Queue Show has
    # no decided text form, so the derive itself is rejected
    # in `claw check` (CAT0109 at the field, scan/len tutor)
    # before any backend stage. Sentinel identical.
    "fstring-derived-show-staged": (
        FIXTURES / "revise_fstring_derived_rejected.cat",
        "field 'items' has type 'Set[Int32]', which does not "
        "implement 'Show'"),
    # Closure escape rejections (PRD section 22 point 10): a
    # borrow-capture closure that escapes its owner rejects
    # with a coded CAT diagnostic -- CAT0202 from the frontend
    # ownership pass or the MIR param-escape summary (the
    # parameter store included, at `check` and build alike); a
    # direct store into a collection rejects at `check` (sema
    # CAT0114). Sentinels stay intact; borrow captures of
    # owned values that stay local, owned closure collection
    # storage, and owned/aggregate/borrowed signatures
    # execute above (integration batch 29).
    "closure-borrow-escape-staged": (
        FIXTURES / "revise_closure_borrow_escape_rejected.cat",
        "error[CAT0202]: This closure escapes its owner: "
        "it holds a view of a source the compiler cannot "
        "prove which parameter it borrows from"),
    # The frontend ownership check now catches the outer-assign
    # escape at `check` (audit 2026-12-23 check/build parity),
    # framed as a CAT0202 user diagnostic; the MIR borrow gate
    # still tracks closure captures behind it as a second layer.
    "closure-borrow-outer-assign-staged": (
        FIXTURES / "revise_closure_borrow_outer_assign_rejected.cat",
        "error[CAT0202]: This borrow-capture closure escapes its "
        "owner: `f` may still be called after `text` is gone."),
    "closure-borrow-collection-staged": (
        FIXTURES / "revise_closure_borrow_collection_rejected.cat",
        "error[CAT0114]: This closure captures by borrow, so it "
        "cannot be stored in a Vec with `push(...)`"),
    "closure-borrow-param-store-staged": (
        FIXTURES / "revise_closure_borrow_param_store_rejected.cat",
        "error[CAT0202]: This borrow-capture closure escapes "
        "its owner"),
    # Bound-contract dispatch instantiated at the storing
    # implementation: the instantiation-sensitive summary
    # resolves the bound and rejects at check/build (CAT0202);
    # the call-only instantiation of the same template executes
    # in ADMITTED as closure-bound-native.
    "closure-bound-escape-staged": (
        FIXTURES / "revise_closure_bound_escape_rejected.cat",
        "error[CAT0202]: This borrow-capture closure escapes "
        "its owner"),
    # Through a contract import alias (`Runner as Handler`) the
    # storing instantiation is the same CAT0202 at check and
    # build; the alias spelling no longer hides the
    # implementation from the summary or monomorphization.
    "closure-bound-alias-escape": (
        FRONTEND / "revise_bad_closure_escape_bound_alias_store"
        / "main.cat",
        "error[CAT0202]: This borrow-capture closure escapes "
        "its owner"),
    # Same-tailed `Stash` implementations in two modules, both
    # storing: the bound instantiation is the same CAT0202 at
    # check and build.
    "closure-bound-same-tail-escape": (
        FRONTEND
        / "revise_bad_closure_escape_bound_same_tail_store"
        / "main.cat",
        "error[CAT0202]: This borrow-capture closure escapes "
        "its owner"),
    # Per-literal precision mirror: a slot rebound from a
    # `move` literal to a borrow-capture literal and stored
    # through a parameter is the same CAT0202 at check and
    # build; the earlier `move` literal does not launder it.
    "closure-literal-rebind-escape": (
        FRONTEND / "revise_bad_closure_literal_rebind_store.cat",
        "error[CAT0202]: This borrow-capture closure escapes "
        "its owner"),
    # The annotated slot is rebound to a borrow literal inside
    # the branch, so the flow-current category makes the return
    # a direct CAT0114 (it was CAT0202 from the MIR summary
    # when the category was the declaration snapshot).
    "closure-borrow-return-binding-staged": (
        FIXTURES / "revise_closure_return_binding_rejected.cat",
        "error[CAT0114]: This closure captures by borrow, so it "
        "cannot be returned"),
}
REJECTED_PARSE = {
    # Nonzero float overflow is a semantic rejection (PRD: overflow and
    # nonzero-rounds-to-zero literals are rejected; zero with any
    # exponent is accepted). Same sentinel guarantee.
    "float-overflow": (FIXTURES / "revise_float_overflow_rejected.cat",
                       "Float literal '1e9999' does not fit target type Float64"),
    # PRD Bagian 9: ref mut[s] is rejected in v1 (parser), and normal
    # shapes may not store borrowed fields (sema). Same sentinel guarantee.
    "ref-mut-scope": (FIXTURES / "revise_ref_mut_scope_rejected.cat",
                      "`ref mut[s]` is not supported"),
    "normal-borrowed-field": (
        FIXTURES / "revise_normal_borrowed_field_rejected.cat",
        "shape 'Bad' cannot store borrowed field 'text'"),
    # No implicit Array -> Span coercion; construction is the explicit
    # Array.span() borrow (maturity-array-span). Pin the bound.
    "span-construction": (
        FIXTURES / "revise_span_construction_rejected.cat",
        "Call argument type mismatch: expected Span[Int32], got Array[Int32, 4]"),
    # Static Pool with a drop payload stays rejected: Pool's
    # drop need follows T and a static is never dropped (the author
    # decision, 2026-12-21); a plain payload executes above.
    "pool-static-drop": (
        FIXTURES / "revise_pool_static_rejected.cat",
        "Static 'pool' type 'Pool[String, 2]' needs drop"),
    # Arena final contract rejections (sema/ownership, before any artifact).
    "arena-reset-live": (
        FIXTURES / "arena_rejected" / "reset_live.cat",
        "Cannot create ref mut view of `arena` while `arena` is still borrowed"),
    "arena-escape": (
        FIXTURES / "arena_rejected" / "escape.cat",
        "Returned ref value must come from one of the function's ref parameters"),
    "arena-move-borrowed": (
        FIXTURES / "arena_rejected" / "move_borrowed.cat",
        "Cannot move `arena` while `arena` is still borrowed"),
    "arena-payload-str": (
        FIXTURES / "arena_rejected" / "payload_str.cat",
        "arena payloads must be owned and cannot borrow"),
    "arena-payload-ref": (
        FIXTURES / "arena_rejected" / "payload_ref.cat",
        "arena payloads must be owned and cannot borrow"),
    "arena-temporary-alloc": (
        FIXTURES / "arena_rejected" / "temporary_alloc.cat",
        "receiver must be a named Arena binding or field, "
        "not a temporary"),
    "arena-temporary-reset": (
        FIXTURES / "arena_rejected" / "temporary_reset.cat",
        "receiver must be a named Arena binding or field, "
        "not a temporary"),
    "arena-discard-new": (
        FIXTURES / "arena_rejected" / "discard_new.cat",
        "Cannot discard owned temporary of type `Arena[Node]`"),
    "arena-reset-value": (
        FIXTURES / "arena_rejected" / "reset_value.cat",
        "`arena.reset()` is a statement, not a value"),
    "arena-self-ref": (
        FIXTURES / "arena_rejected" / "self_ref.cat",
        "cannot store borrowed field 'next' of type Maybe[ref Node]"),
}


def parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser()
    p.add_argument("--compiler", required=True, type=Path)
    p.add_argument("--artifacts", required=True, type=Path)
    return p


class TestRun:
    def __init__(self, artifacts: Path) -> None:
        self.artifacts = artifacts
        self.records: list[dict[str, Any]] = []
        artifacts.mkdir(parents=True, exist_ok=True)

    def run(self, argv: list[object]) -> subprocess.CompletedProcess[str]:
        command = [str(x) for x in argv]
        result = subprocess.run(
            command,
            cwd=str(self.artifacts),
            shell=False,
            timeout=180,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        self.records.append({
            "argv": command,
            "returncode": result.returncode,
            "stdout": result.stdout,
            "stderr": result.stderr,
        })
        return result

    def save(self) -> None:
        (self.artifacts / "default-backend-test-results.json").write_text(
            json.dumps(self.records, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )


def compiler_path(path: Path) -> Path:
    path = path.resolve()
    if not path.is_file() or (os.name != "nt" and not os.access(path, os.X_OK)):
        raise AssertionError(f"compiler is not executable: {path}")
    return path


def object_path(output: Path) -> Path:
    return Path(str(output) + ".cat.o")


def remove_outputs(output: Path) -> None:
    for path in (output, output.with_suffix(".ll"), object_path(output)):
        path.unlink(missing_ok=True)


def build(runner: TestRun, claw: Path, source: Path,
          output: Path, *, release: bool = False) -> subprocess.CompletedProcess[str]:
    # There is one backend and no flag selects it.
    args: list[object] = [claw, "build"]
    if release:
        args.append("--release")
    args.extend([source, output])
    return runner.run(args)


def execute(runner: TestRun, output: Path, label: str) -> tuple[int, str, str]:
    result = runner.run([output])
    stdout = result.stdout.replace("\r\n", "\n").replace("\r", "\n")
    stderr = result.stderr.replace("\r\n", "\n").replace("\r", "\n")
    return result.returncode, stdout, stderr


def main() -> int:
    if sys.platform != "linux" or os.uname().machine not in {"x86_64", "amd64"}:
        print("SKIP: default backend tests require Linux x86_64")
        return 0
    args = parser().parse_args()
    claw = compiler_path(args.compiler)
    artifacts = args.artifacts.resolve()
    runner = TestRun(artifacts)
    try:
        for release in (False, True):
            mode = "release" if release else "debug"
            for name, (source, expected) in ADMITTED.items():
                candidate = artifacts / f"default-{mode}-{name}.exe"
                remove_outputs(candidate)
                result = build(runner, claw, source, candidate, release=release)
                assert result.returncode == 0, (
                    f"{mode}/{name} default backend failed: {result.stdout}{result.stderr}")
                assert candidate.is_file(), f"{mode}/{name} missing default executable"
                ll = candidate.with_suffix(".ll")
                obj = object_path(candidate)
                assert not ll.exists(), (
                    f"{mode}/{name} build wrote a sibling .ll artifact")
                assert obj.is_file(), f"{mode}/{name} missing default object artifact"
                data = obj.read_bytes()
                assert data[:6] == b"\x7fELF\x02\x01", f"{mode}/{name} object is not ELF64 LE"
                assert int.from_bytes(data[16:18], "little") == 1, f"{mode}/{name} object not relocatable"
                assert int.from_bytes(data[18:20], "little") == 62, f"{mode}/{name} object not x86_64"
                # IR is on demand: `claw llvm [--release]` prints
                # exactly the profile module the build lowered.
                inspected = runner.run(
                    [claw, "llvm"] + (["--release"] if release else [])
                    + [source])
                assert inspected.returncode == 0, (
                    f"{mode}/{name} claw llvm failed: "
                    f"{inspected.stdout}{inspected.stderr}")
                text = inspected.stdout
                assert "target datalayout" in text, f"{mode}/{name} IR has no DataLayout"
                assert re.search(r"^define .*@main\(\)", text,
                                 re.MULTILINE), \
                    f"{mode}/{name} IR has no main wrapper"
                candidate_run = execute(runner, candidate, f"{mode}/{name} default")
                assert candidate_run == (0, expected, ""), (
                    f"{mode}/{name} default run mismatch: {candidate_run!r}")

        # Bounds defects: named fatal message and abort (SIGABRT),
        # exact stderr and empty stdout in debug and release.
        for release in (False, True):
            mode = "release" if release else "debug"
            for name, (source, expected_stderr) in DEFECTS.items():
                candidate = artifacts / f"default-defect-{mode}-{name}.exe"
                remove_outputs(candidate)
                result = build(
                    runner, claw, source, candidate, release=release)
                assert result.returncode == 0, (
                    f"defect/{mode}/{name} default backend failed: "
                    f"{result.stdout}{result.stderr}")
                candidate_run = execute(
                    runner, candidate, f"defect/{mode}/{name} default")
                assert candidate_run == (-6, "", expected_stderr), (
                    f"defect/{mode}/{name} run mismatch: {candidate_run!r} "
                    f"expected stderr {expected_stderr!r}")

        # Pool fatal paths: default builds, run aborts with the
        # pinned diagnostic.
        for name, (source, release, stdout, needle) in PANICS.items():
            candidate = artifacts / f"default-panic-{name}.exe"
            remove_outputs(candidate)
            result = build(runner, claw, source, candidate,
                           release=release)
            assert result.returncode == 0, (
                f"panic/{name} default backend failed: {result.stdout}{result.stderr}")
            candidate_run = execute(runner, candidate, f"panic/{name} default")
            assert candidate_run[0] == -6 and candidate_run[1] == stdout \
                    and needle in candidate_run[2], (
                f"panic/{name} default run mismatch: {candidate_run!r}")

        # Admission rejection: prior artifacts stay byte-identical (sentinels),
        # which also proves no fallback rewrote object/executable and
        # no sibling .ll was written over the sentinel.
        for name, (source, needle) in REJECTED.items():
            rejected = artifacts / f"default-rejected-{name}.exe"
            remove_outputs(rejected)
            sentinels = {
                rejected: b"sentinel-executable\n",
                rejected.with_suffix(".ll"): b"sentinel-llvm-ir\n",
                object_path(rejected): b"sentinel-object\n",
            }
            for path, content in sentinels.items():
                path.write_bytes(content)
            result = build(runner, claw, source, rejected)
            diagnostics = result.stdout + result.stderr
            assert result.returncode != 0, (
                f"rejected fixture {name} unexpectedly succeeded via default backend")
            assert needle in diagnostics, (
                f"rejection diagnostic for {name} does not pin {needle!r}: "
                f"{diagnostics}")
            for path, content in sentinels.items():
                assert path.read_bytes() == content, (
                    f"rejection of {name} overwrote prior artifact: {path}")

        # Parse rejection (PRD foreign syntax, not yet implemented):
        # same sentinel guarantee, diagnostic is a parse error.
        for name, (source, needle) in REJECTED_PARSE.items():
            rejected = artifacts / f"default-rejected-{name}.exe"
            remove_outputs(rejected)
            sentinels = {
                rejected: b"sentinel-executable\n",
                rejected.with_suffix(".ll"): b"sentinel-llvm-ir\n",
                object_path(rejected): b"sentinel-object\n",
            }
            for path, content in sentinels.items():
                path.write_bytes(content)
            result = build(runner, claw, source, rejected)
            assert result.returncode != 0, (
                f"parse-rejected fixture {name} unexpectedly succeeded")
            assert needle in result.stdout + result.stderr, (
                f"parse rejection diagnostic for {name} does not pin {needle!r}: "
                f"{result.stdout}{result.stderr}")
            for path, content in sentinels.items():
                assert path.read_bytes() == content, (
                    f"parse rejection of {name} overwrote prior artifact: {path}")
    finally:
        runner.save()
    print(f"[default-backend/pass] results recorded in {artifacts / 'default-backend-test-results.json'}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.SubprocessError) as exc:
        print(f"[default-backend/fail] {exc}", file=sys.stderr)
        raise SystemExit(1)
