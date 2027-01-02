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
import shutil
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
    # Bundled stdlib std.string (integrasi65): the first
    # Cat-written standard-library module, resolved from the
    # shipped stdlib tree in single-file mode and inside a
    # project. StringBuilder chunk appends (Str/Char/owned
    # String/Show), coalescing, reserve, clear, pairwise
    # finish, and strict UTF-8 chars decoding, exact debug
    # and release.
    "std-string-builder-native": (
        FIXTURES / "revise_std_string_builder_native.cat",
        "true\n24\nfalse\nh\u00e9llo \u4e16" "42 owned(3, 4)\n24\n0\n"
        "0\ntrue\nkept!\n4000\n4000\ntrue\ntrue\ntrue\n110\n"
        "true\ntrue\n5\n[a]\n[\u00e9]\n[\u4e16]\n"
        "[\U0001f642]\n[z]\n0\n5\n5\n0\n21\ntrue\n3\nok!\n"),
    "std-string-workspace": (
        FIXTURES / "revise_std_string_workspace" / "main.cat",
        "workspace std\n13\n"),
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
    # Capacity family (D5 ratified 2027-01-01): clear/reserve/
    # try_reserve/shrink_to_fit on Vec/Set/Map/Queue plus
    # Vec/Queue truncate; drop exactly once in reverse order
    # (holes skipped), capacity kept on clear, additive
    # reserve, USize-maximum try_reserve refused cleanly,
    # reuse after clear, generic/field/ref-mut receivers,
    # nested and zero-size elements, exact debug+release.
    "collection-capacity": (
        FIXTURES / "revise_collection_capacity_native.cat",
        "drop 3\ndrop 2\ndrop 1\n0\ntrue\ntrue\n"
                     "1\n4\ndrop 4\nvec-clear-done\ndrop 13\ndrop 12\n"
                     "2\n21\n2\ndrop 11\ndrop 10\ntrue\n"
                     "14\ndrop 14\ntrue\n0\n10\n9\n"
                     "reserved\ntrue\n3\ntrue\n3\n77\n"
                     "true\n5\nhuge-refused\n1\n5\ntrue\n"
                     "1\ntrue\n9\npopped 20\ndrop 20\ndrop 23\n"
                     "2\nqueue-huge-refused\n2\ndrop 22\ndrop 21\ntrue\n"
                     "popped 24\ndrop 24\ntrue\ndrop 31\ntrue\nafter-remove\n"
                     "set-huge-refused\n2\ndrop 32\ndrop 30\ntrue\nfalse\n"
                     "true\n1\n1\ndrop 33\nset-done\n2\n"
                     "map-huge-refused\n2\ndrop 42\ndrop 43\ndrop 40\ndrop 41\n"
                     "true\ninserted\n1\n1\ndrop 44\ndrop 45\n"
                     "map-done\ntrue\ndrop 51\ndrop 50\ntrue\n52\n"
                     "drop 52\ndrop 62\ndrop 61\ndrop 60\ntrue\n63\n"
                     "drop 63\ntrue\ngamma\n1\n2\n1\n"
                     "true\n100\n100\ntrue\ntrue\ntrue\n"
                     "15\n2\n50\ntrue\ninserted\n30\n"
                     "1\ncapacity-done\ndrop 31\n"),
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
                        "A\nA\n\u00e9\n\u00e9\n\u00e9\n\u00e9\n\n\nA\u00e9B\nA\n\u00e9B\n\nA\u00e9B\nnone\nnone\nnone\nnone\nnone\nnone\nA\n"),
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
    # Text length (author correction 2027-01-01): len() is
    # the UTF-8 byte count, chars_count() the Unicode scalar
    # count (combining mark/ZWJ are their own scalars).
    "str-chars-count-native": (
        FIXTURES / "revise_str_chars_count_native.cat",
        "0\n0\n11\n5\n5\n4\n3\n2\n11\n3\n3\n3\n"
        "11\n5\n5\n5\n5\n0\n0\n"),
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
    # Windows foreign parity: the same source and claw.toml
    # (libraries = ["m"]) on GNU/Linux and Windows MSVC/UCRT;
    # "m" is -lm here and maps onto the already-linked UCRT
    # there. abs/labs/llabs/fabs/isalpha/toupper, strlen/puts
    # through as_c_str, errno() = ENOENT after a failing
    # remove. The same bytes are the Windows laptop evidence.
    "windows-foreign": (
        FIXTURES / "revise_windows_foreign" / "main.cat",
        "42\n123456789\n1234567890123\n2.5\ntrue\nfalse\n65\n"
        "13\nhello foreign\ntrue\nremove-missing=-1 errno=2\n"),
    # std.fs Windows parity residuals: rename onto an empty
    # directory, FILETIME modified_nanoseconds in range, and
    # a 387-char relative path beyond MAX_PATH, exact on
    # GNU/Linux here and on the Windows laptop.
    "std-fs-windows-parity-native": (
        FIXTURES / "revise_std_fs_windows_parity_native.cat",
        "mkdir-root=ok\nmkdir-src=ok\nmkdir-dst-empty=ok\n"
        "rename-dir-onto-empty=ok\nsrc-exists=false\n"
        "dst-is-dir=true\nmkdir-src2=ok\nmkdir-dst2=ok\n"
        "rename-dir-onto-nonempty=rename_failed(39)\n"
        "kept-exists=true\n"
        "nanos-in-range=true secs-positive=true\n"
        "mkdir-deep-all=true deep-path-len=391\n"
        "deep-write=ok\ndeep-exists=true\ndeep-meta-size=9\n"
        "deep-list-count=1\ndeep-remove-file=ok\n"
        "deep-exists-after=false\nroot-exists-after=false\n"),
    # i65 file I/O probe (2026-12-30): an Int32 fd in a move-only
    # shape with consuming close writes/reads text exact through
    # the proven scalar + borrowed raw CStr boundary, errors
    # discriminate through Result, and the probe file is removed
    # again (the run cwd is the artifacts directory). Probe
    # code, not ratified stdlib surface; the binary/errno/drop
    # blockers are recorded in the fixture header and
    # docs/changelog/2026-12-30-i65-fileio-probe.md.
    "i65-fileio-probe": (
        FIXTURES / "revise_i65_fileio_probe.cat",
        "write=10\nclose=ok\nappend=12\nclose=ok\nsize=22\n"
        "hello cat\nsecond line\nlen=22\nclose=ok\n"
        "nul=bad_text\nclose=ok\nopen_failed\nopen_failed\n"
        "remove=ok\nremove-again=remove_failed\n"),
    # i66 confined byte buffers (2026-12-30): raw Bytes /
    # raw MutBytes expand to the C pointer+length pair, so
    # binary write/read (NUL/0xFF, empty, sub-span, Array,
    # text bytes) is exact in debug and release and the
    # length cannot be lied about.
    "foreign-c-bytes-native": (
        FIXTURES / "revise_foreign_c_bytes_native.cat",
        "fd-ok=true\nwrite=512\ntail=2\nempty=0\ntext=3\n"
        "fixed=4\nclose=0\nread=521\nsum=20043382\n"
        "first=0 nul-at=254 last=7\neof=0 untouched=1\n"
        "close=0\nremove=0\n"),
    # std.fs (i66): the Cat-written File wrapper on the
    # confined byte boundary; binary exact, interior-NUL
    # text, append, chunked read, strict UTF-8 read_text,
    # named failures, self-removing probe files.
    "std-fs-fileio-native": (
        FIXTURES / "revise_std_fs_fileio_native.cat",
        "write=512\ntext=3\nempty-text=0\nclose=ok\n"
        "append=4\nclose=ok\nsize=519\n"
        "len=519 sum=19861158\nnul=0 last=108\nclose=ok\n"
        "chunk=519\nchunk-first=1 chunk-nul=0\n"
        "chunk-eof=0\nclose=ok\ninvalid_utf8\nclose=ok\n"
        "text-write=11\nclose=ok\ncaf\u00e9 \U0001f600\n"
        "text-len=11\nclose=ok\nremove-text=ok\n"
        "open_failed(2)\nopen_failed(2)\n"
        "pos-first=519\npos-size=519\n"
        "pos-second=0\nclose=ok\n"
        "devnull-size=0\nclose=ok\nremove=ok\n"
        "remove-again=remove_failed(2)\n"),
    # i67 confined errno: builtin errno() inside raw { } reads
    # the OS code immediately after the failing foreign call
    # (ENOENT=2), no pointer/USize on the surface.
    "errno-native": (
        FIXTURES / "revise_errno_native.cat",
        "missing fd=-1 code=2\ncreated=true\nclose=0\n"
        "remove=0\nremove-again=-1 code=2\n"),
    # std.fs errno (i67): IoError carries the OS code and
    # kind() discriminates not-found/permission/interrupted/
    # already-exists/invalid/other; bad_path has no code.
    "std-fs-errno-native": (
        FIXTURES / "revise_std_fs_errno_native.cat",
        "missing=open_failed(2) code=2 kind=not_found\n"
        "close=ok\n"
        "not-dir=open_failed(20) code=20 kind=other\n"
        "bad-path=bad_path code=none kind=invalid_input\n"
        "permission=open_failed(13) code=13 kind=permission_denied\n"
        "interrupted=read_failed(4) code=4 kind=interrupted\n"
        "exists=open_failed(17) code=17 kind=already_exists\n"
        "invalid=write_failed(22) code=22 kind=invalid_input\n"
        "seek=seek_failed(29) code=29 kind=other\n"
        "remove=ok\n"
        "remove-again=remove_failed(2) code=2 kind=not_found\n"
        "not_found\n"),
    # Builtin `Drop` contract (i68): user drop exactly once at
    # scope exit (reverse declaration), move, assign-over,
    # field/index store, early return, try propagation, loop
    # iteration/skip/stop, maybe-moved and deferred bindings;
    # user drop before fields in declaration order; zero-size
    # Drop. Exact debug and release.
    "drop-native": (
        FIXTURES / "revise_drop_native.cat",
        "inner 1 2\ndrop 2\ndrop 1\nafter-inner\n"
        "3\nconsume 3\ndrop 3\nafter-consume\n"
        "4\ndrop 4\nafter-return\n"
        "peek 5\nafter-peek\ndrop 5\nafter-temp\n"
        "discard-live\ndrop 6\nafter-discard\n"
        "drop 7\nassigned 8\ndrop 8\nafter-assign\n"
        "drop 9\nfield 10\ndrop 10\nafter-field\n"
        "drop 11\narray 12\ndrop 12\n"
        "drop 13\nvec 14\ndrop 14\nafter-index\n"
        "outer-live 1 21 22\nouter 1\ndrop 21\ndrop 22\nafter-outer\n"
        "holder 23\ndrop 23\n"
        "held 24\ndrop 24\nafter-pick\n"
        "maybe 25\ndrop 25\nafter-maybe-pick\n"
        "after-aggregates\n"
        "early 16\ndrop 16\nafter-early\n"
        "propagate 17\ndrop 17\nstep-failed\nafter-propagate\n"
        "peek 28\nmaybe-moved-live\ndrop 28\nafter-maybe-moved\n"
        "peek 29\ndeferred-live\ndrop 29\nafter-deferred\n"
        "loop 30\ndrop 30\nloop 31\ndrop 31\nafter-loop\n"
        "skip 33\ndrop 33\nskip 34\ndrop 34\n"
        "stop 35\ndrop 35\nafter-stop\n"
        "empty-live 1\ndrop empty\ndone\n"),
    # `Drop` through containers (i68): Vec/Array/Set/Map/
    # Queue/Arena/Pool/Anchor/nested/container assign-over/
    # zero-size elements/move-capture closure, reverse live
    # order, refused duplicate and removed/replaced values
    # exactly once. Exact debug and release.
    "drop-container-native": (
        FIXTURES / "revise_drop_container_native.cat",
        "popped 3\ndrop 3\nafter-pop\n"
        "replaced 1\nafter-replace\n"
        "vec-live\ndrop 1\ndrop 5\ndrop 2\ndrop 4\nafter-vec\n"
        "array 6 7\ndrop 7\ndrop 6\nafter-array\n"
        "drop 8\nfalse\nafter-duplicate\n"
        "drop 8\ntrue\nafter-remove\ndrop 8\ndrop 9\nafter-set\n"
        "insert-none\ninsert-none\n"
        "map-replaced 10\ndrop 10\nafter-map-replace\n"
        "map-removed 12\ndrop 12\nmap-live\ndrop 11\nafter-map\n"
        "keyed-none\nkeyed-live\ndrop 13\nafter-keyed\n"
        "queue-popped 14\ndrop 14\nqueue-live\n"
        "drop 16\ndrop 15\nafter-queue\n"
        "drop 18\ndrop 17\nafter-arena-reset\n"
        "arena-live\ndrop 19\nafter-arena\n"
        "drop 21\ndrop 20\nafter-pool-reset\n"
        "pool-live\ndrop 22\nafter-pool\n"
        "anchor-live 23\ndrop 23\nafter-anchor\n"
        "nested-live 2\ndrop 26\ndrop 25\ndrop 24\nafter-nested\n"
        "drop 27\ncontainer-assigned 1\ndrop 28\n"
        "after-container-assign\n"
        "empties 2\ndrop empty\ndrop empty\nafter-empties\n"
        "59\nclosure-live\ndrop 30\ndrop 29\ndone\n"),
    # Generic `Drop` (i68): generic shape impl at concrete
    # instantiations (nested included), generic consuming
    # function, `T: Drop` bound, recursive Node children after
    # the user drop. Exact debug and release.
    "drop-generic-native": (
        FIXTURES / "revise_drop_generic_native.cat",
        "wrapped 1\nwrap\ndrop 1\nafter-wrap-guard\n"
        "wrapped 2\nwrap\nafter-wrap-int\n"
        "nested-live 3\nwrap\nwrap\ndrop 3\nafter-nested\n"
        "generic 1\ndrop 4\nafter-generic\n"
        "generic 1\nwrap\ndrop 5\nafter-generic-wrap\n"
        "bound 1\ndrop 6\nafter-bound\n"
        "root 1 2\nnode 1\nnode 3\nnode 2\nnode 4\ndone\n"),
    # Cross-module `Drop` (i68): a share shape and a generic
    # share shape drop exactly once in the importer. Exact
    # debug and release.
    "drop-workspace": (
        FIXTURES / "revise_drop_workspace" / "main.cat",
        "1\nguard-live\ndrop 1\nafter-guard\n"
        "2\nwrap-live\nwrap\ndrop 2\nafter-wrap\n"
        "done\n"),
    # std.fs close-on-drop (i68): scope exit, explicit close
    # (no double-close), assign-over, Vec[File], Maybe[File],
    # returned File, early return. Exact debug and release.
    "std-fs-close-on-drop-native": (
        FIXTURES / "revise_std_fs_close_on_drop_native.cat",
        "write=10\nleaving-scope\nscope-drop\nclose=ok\n"
        "explicit-write=8\nexplicit-close=ok\n"
        "assign-write=11\nassign-scope-end\n"
        "files=3\nafter-vec\n"
        "returned-write=8\nmaybe-live\nafter-maybe\n"
        "early-write=5\nearly=ok\nearly\n"
        "final-close=ok\nremove=ok\n"),
    # std.fs close-on-drop loop (i68): 5000 open/drop without
    # explicit close; the dedicated ulimit runner executes
    # this under `ulimit -n 64` in debug and release.
    "std-fs-close-on-drop-ulimit-native": (
        FIXTURES / "revise_std_fs_close_on_drop_ulimit_native.cat",
        "opened=5000 failed=0\nremoved\n"),
    # The i65 probe shape now implements the builtin `Drop`
    # and its drop is called at scope exit (was: unknown
    # contract). Exact debug and release.
    "i65-fileio-drop-contract": (
        FRONTEND / "foreign_c" / "revise_i65_fileio_drop_contract.cat",
        "3\n3\n"),
    # std.process + std.io (i67): idle form here (no
    # CAT_I67_MODE, stdin untouched); controlled argv/env/
    # stdin scenarios, including invalid UTF-8 bytes and the
    # sanitizer merge, run in the dedicated section in main().
    "std-process-io-native": (
        FIXTURES / "revise_std_process_io_native.cat",
        "idle argc=1\nenv-mode=none\n"),
    # std.io buffered streams (i70): idle form here (no
    # CAT_I70_MODE, stdin untouched); controlled stdin/stdout/
    # stderr scenarios, including the sanitizer merge, run in
    # the dedicated section in main().
    "std-io-buffered-native": (
        FIXTURES / "revise_std_io_buffered_native.cat",
        "idle\n"),
    # std.path + std.fs scalar operations + std.process
    # current_dir (i72): lexical path rules exact, directory
    # create/remove, rename, exists/is_file/is_dir with named
    # OS failures, current directory copied out of the
    # runtime boundary. The exit form (CAT_I72_MODE=exit,
    # status 7) runs in the dedicated section in main().
    "std-path-fs-process-native": (
        FIXTURES / "revise_std_path_fs_process_native.cat",
        "join1=a/b\njoin2=a/b\njoin3=/b\njoin4=b\njoin5=a\n"
        "join6=/a\njoin7=a/./b/../c\n"
        "abs1=true\nabs2=false\nabs3=false\nabs4=false\n"
        "parent1=some:a\nparent2=some:\nparent3=some:/\n"
        "parent4=none\nparent5=none\nparent6=some:a\n"
        "parent7=some:a\nparent8=some:\nparent9=some:\n"
        "parent10=some:a\nparent11=some:a/.\n"
        "name1=some:b.txt\nname2=some:a\nname3=none\n"
        "name4=none\nname5=none\nname6=none\nname7=none\n"
        "name8=some:a\nname9=some:.gitignore\n"
        "name10=some:\U0001f600.txt\n"
        "ext1=some:txt\next2=some:gz\next3=none\n"
        "ext4=none\next5=some:\next6=some:b\next7=none\n"
        "ext8=some:txt\n"
        "exists-before=false\ncreate-dir=ok\nexists-dir=true\n"
        "is-dir=true\nis-file-dir=false\n"
        "create-dir-again=create_dir_failed(17) "
        "kind=already_exists\n"
        "write=2\nclose=ok\nis-file=true\nis-dir-file=false\n"
        "exists-file=true\nexists-through-file=false\n"
        "is-file-through-file=false\n"
        "remove-dir-nonempty=remove_dir_failed(39) "
        "kind=other\n"
        "rename=ok\nexists-old=false\nexists-new=true\n"
        "rename-missing=rename_failed(2) kind=not_found\n"
        "rename-bad=bad_path kind=invalid_input\n"
        "exists-bad=bad_path kind=invalid_input\n"
        "remove-file=ok\nremove-dir=ok\nexists-after=false\n"
        "remove-dir-again=remove_dir_failed(2) "
        "kind=not_found\n"
        "cwd-absolute=true\ncwd-nonempty=true\n"
        "cwd-parent-join=true\n"),
    # std.fs directory listing + metadata (i74): read_dir
    # membership/kind exact (OS order never relied on),
    # metadata size/kind/mtime, named failures, 300 entries
    # across getdents buffers. The links/nonutf8 forms
    # (runner-created symlink tree, non-UTF-8 entry name)
    # run in the dedicated section in main().
    "std-fs-readdir-metadata-native": (
        FIXTURES / "revise_std_fs_readdir_metadata_native.cat",
        "create-dir=ok\ncreate-sub=ok\n"
        "close=ok\nclose=ok\nclose=ok\nclose=ok\nclose=ok\n"
        "list-count=6\nlist-alpha=file\nlist-beta=file\n"
        "list-sub=dir\nlist-hidden=file\n"
        "list-space=file\nlist-utf8=file\n"
        "list-dot=absent\nlist-dotdot=absent\n"
        "list-missing=absent\n"
        "list-slash-count=6\nlist-slash-alpha=file\n"
        "list-slash-beta=file\nlist-slash-sub=dir\n"
        "list-slash-hidden=file\nlist-slash-space=file\n"
        "list-slash-utf8=file\nlist-slash-dot=absent\n"
        "list-slash-dotdot=absent\nlist-slash-missing=absent\n"
        "meta-file-size=5\nmeta-file-is-file=true\n"
        "meta-file-is-dir=false\n"
        "meta-file-mtime-positive=true\n"
        "meta-file-nanos-in-range=true\n"
        "meta-utf8-size=6\nmeta-dir-is-dir=true\n"
        "meta-dir-is-file=false\nmeta-dir-size-nonneg=true\n"
        "meta-missing=stat_failed(2) kind=not_found\n"
        "meta-bad=bad_path kind=invalid_input\n"
        "list-missing=read_dir_failed(2) kind=not_found\n"
        "list-file=read_dir_failed(20) kind=other\n"
        "list-bad=bad_path kind=invalid_input\n"
        "list-empty-count=0\ncreate-many=ok\n"
        "many-count=300\nmany-all-files=true\n"
        "many-first=file\nmany-last=file\n"
        "many-total-len-positive=true\n"
        "remove-many=ok\nremove-dir=ok\nexists-after=false\n"),
    # std.fs/std.io/std.process parity: one program whose
    # exact output bytes are the contract on GNU/Linux and
    # Windows alike (non-ASCII file name, binary data,
    # metadata, read_dir kinds, rename-replace, the shared
    # IoError codes, binary standard streams, UTF-8
    # args/env/cwd). Idle form here; the controlled form
    # (non-ASCII argument/environment, CRLF stdin, exit
    # status 7) runs in the dedicated section in main(),
    # and the same controlled form is the Windows laptop
    # evidence (byte-identical stdout/stderr, debug and
    # release).
    "std-parity-native": (
        FIXTURES / "revise_std_parity_native.cat",
        "argc=1\nenv=none\ncwd-nonempty=true\n"
        "stdin-line=none\nstdin-rest-len=0 sum=0\n"
        "create-dir=ok\n"
        "create-dir-again=create_dir_failed(17) "
        "kind=already_exists\n"
        "create-sub=ok\nwrite-binary=6\nsize=6\nclose=ok\n"
        "append-write=7\nappend-close=ok\n"
        "read-binary-len=13 sum=1214 first=65 nul=0 ff=255\n"
        "read-close=ok\n"
        "meta-size=13 file=true dir=false "
        "mtime-positive=true\n"
        "meta-nanos-in-range=true\n"
        "meta-dir-dir=true file=false\n"
        "exists-file=true\nis-file=true\nis-dir-file=false\n"
        "exists-through-file=false\n"
        "list-count=2\nlist-cafe=file\nlist-sub=dir\n"
        "list-dot=absent\n"
        "rename=ok\ndest-size=13\nexists-old=false\n"
        "missing=open_failed(2) kind=not_found\n"
        "meta-missing=stat_failed(2) kind=not_found\n"
        "meta-through=stat_failed(20) kind=other\n"
        "list-file=read_dir_failed(20) kind=other\n"
        "remove-dir-nonempty=remove_dir_failed(39) "
        "kind=other\n"
        "remove-file-dir=remove_failed(21) kind=other\n"
        "remove-dir-file=remove_dir_failed(20) kind=other\n"
        "rename-missing=rename_failed(2) kind=not_found\n"
        "truncate-dir=open_failed(21) kind=other\n"
        "read-dir-file=read_failed(21) kind=other\n"
        "A\x00B\nstdout-binary=4\nstderr=idle\n"
        "buffered-before-flush=9\nbuf-line\nflush=ok\n"
        "exists-after=false\n"),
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
    # Hybrid hash index (i46): dense insertion-order buffer
    # plus open-addressing index over stored hashes. Thousands
    # of permuted inserts/gets, duplicate-first position,
    # remove-half + reinsert-at-end order checksums, String
    # keys, constant-hash manual cluster, closure values,
    # Unit churn, generic bound bump. Exact debug+release.
    "smq-hybrid-native": (
        FIXTURES / "revise_smq_hybrid_native.cat",
        "5000\n37492500\nfalse\nabsent\n0\n19733946\n2500\n"
        "7819581250\n5000\n4998\n1\ntrue\n101\n3000\n3000\n"
        "2000\n3000800500\ntrue\nfalse\n1000\n499500\n500\n"
        "true\n1000\n1\n300\n89700\n300\nfalse\nstored\n999\n"
        "150\n4\n100\n5240\n4242\n4242\n99\nstored\n1\n2\n0\n"
        "stored\ntrue\nfalse\ntrue\ntrue\n1\n"),
    # Hybrid index across a module boundary: shared manual
    # Hash/Equal key, 2000-entry Map, remove-half order
    # checksum, Set contains/remove.
    "smq-hybrid-workspace": (
        FIXTURES / "revise_smq_hybrid_workspace" / "main.cat",
        "2000\n2001000\n1000\n497033500\n500\ntrue\ntrue\nfalse\n"),
    # Incremental removal (i47): backward-shift index
    # deletion, memmove dense shift, shifted-entry decrement
    # instead of a full index rebuild per removal. Last-slot,
    # front, near-end, strided-middle, constant-hash cluster,
    # owned String Set, and Queue pop patterns with order and
    # get checksums after each phase. Exact debug+release.
    "smq-remove-native": (
        FIXTURES / "revise_smq_remove_native.cat",
        "12000\n162049500\n108045000\n54040500\n0\n215982000\n"
        "0\nfalse\n18003000\n6000\n49504500\n3000\n"
        "36008999000\n1500\n9005624750\n11251500\n1600\n6198\n"
        "800\n319200\n400\n42748145\n559200\n200\n"
        "80000\n5000\n2500\n1250\ntrue\nfalse\n"
        "6250\n5000\n0\nq0\nq4999\n23883\n"),
    # Dense berlubang + proportional compaction (i48): remove
    # leaves a hole, holes > live compacts/shrinks, first_live
    # take-first, middle/even holes, constant-hash cluster,
    # owned String/Vec and closure values moved bitwise,
    # Set[String] churn after a peak, zero-size key/value/
    # element, empty churn. Exact debug+release; also in the
    # default-matrix sanitizer subset.
    "smq-dense-holes-native": (
        FIXTURES / "revise_smq_dense_holes_native.cat",
        "12000\n40504500\n3000\n49513499000\n31501500\n"
        "true\n112000\n3100\n99\n9500500\n2100\n"
        "22686899300\n3000\n18004499500\n2\n2999\n"
        "17995499500\n11998\n3\n424242\n200\n14727400\n"
        "279800\n1000\n7000\ntrue\nfalse\n500\n879750\n"
        "100\n100\n500\n11\n1\n22\n0\ntrue\n33\n10\n"
        "true\nfalse\ntrue\n0\ntrue\n1\n0\n"
        "10\n100\n955\n10\n5\n445\n7\n70\n"),
    # Dense berlubang across a module boundary: shared manual
    # Hash/Equal key, shared build/drain helpers returning and
    # mutating the hashed header, remove past the compaction
    # threshold, reinsert at end, Set order checksum.
    "smq-dense-holes-workspace": (
        FIXTURES / "revise_smq_dense_holes_workspace" / "main.cat",
        "4000\n4501500\n1000\n1834833000\n3500500\n"
        "1100\n99\n500\n229541500\n"),
    # Queue head offset + threshold compaction (i50): pop
    # advances head, compaction only when head > len on pop
    # or head >= len at a full tail on push. Large drain,
    # steady churn, small-queue growth, try_push after pops,
    # owned String/Vec elements, shape field, Array of
    # queues, returned queue, Unit/zero-size elements, scan
    # with a nonzero head. Exact debug+release; also in the
    # default-matrix sanitizer subset.
    "queue-head-native": (
        FIXTURES / "revise_queue_head_native.cat",
        "12000\n40495500\n3000\n49513499000\n12000\n179994000\n"
        "0\ntrue\n-1\n54950\n199990000\n5000\n"
        "291716665000\n36\n14384\n744\n17955\n200\n"
        "210\n7296380\n890\n50\nw250\nw251\n"
        "w252\nw253\nw254\nw255\nw256\nw257\n"
        "w258\nw259\nw260\nw261\nw262\nw263\n"
        "w264\nw265\nw266\nw267\nw268\nw269\n"
        "w270\nw271\nw272\nw273\nw274\nw275\n"
        "w276\nw277\nw278\nw279\nw280\nw281\n"
        "w282\nw283\nw284\nw285\nw286\nw287\n"
        "w288\nw289\nw290\nw291\nw292\nw293\n"
        "w294\nw295\nw296\nw297\nw298\nw299\n"
        "240\n30\nfirst\nsecond\nthird\n7\n"
        "3\n1495503\n2997\n200\n0\n200\n"
        "0\n2500\n208333000\n250\ns50\ns51\n"
        "s52\ns53\ns54\ns55\ns56\ns57\n"
        "s58\ns59\ns60\ns61\ns62\ns63\n"
        "s64\ns65\ns66\ns67\ns68\ns69\n"
        "s70\ns71\ns72\ns73\ns74\ns75\n"
        "s76\ns77\ns78\ns79\ns80\ns81\n"
        "s82\ns83\ns84\ns85\ns86\ns87\n"
        "s88\ns89\ns90\ns91\ns92\ns93\n"
        "s94\ns95\ns96\ns97\ns98\ns99\n"
        "s0\ns1\ns2\ns3\ns4\ns5\n"
        "s6\ns7\ns8\ns9\ns10\ns11\n"
        "s12\ns13\ns14\ns15\ns16\ns17\n"
        "s18\ns19\ns20\ns21\ns22\ns23\n"
        "s24\ns25\ns26\ns27\ns28\ns29\n"
        "s30\ns31\ns32\ns33\ns34\ns35\n"
        "s36\ns37\ns38\ns39\ns40\ns41\n"
        "s42\ns43\ns44\ns45\ns46\ns47\n"
        "s48\ns49\n"),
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
    # param store stays frontend-only (its unreachable-branch
    # CAT0301 warning is a warning in every profile; no native
    # case is claimed for it here).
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
    # Plain-`fn` parameter provenance (integration batch 34):
    # different source, last use, read-only, branch/field
    # disjoint, contract/generic/container/store, field and
    # method extraction, and owned-capture write-through are
    # exact in both modes; the share workspace carries the
    # same conflict-pair/store-effect summary across modules.
    "closure-provparam-native": (
        FIXTURES / "revise_closure_provparam_native.cat",
        "4\nabcd\nx\n4\nx\n4\n4\n4\nabcd\n4\nx\n4\n4\n"
        "4\n4\nx\n4\nx\n4\nx\n7\n7\n2\n"),
    "closure-provparam-workspace-native": (
        FIXTURES / "revise_closure_provparam_workspace"
        / "main.cat",
        "4\nabcd\nx\n4\nx\n4\nx\n"),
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
    # Integrasi34 residual: ref/ref mut aliases of a
    # closure container (field, alias of alias, rebind,
    # branch, helper ref argument, plain closure beside a
    # ref mut argument) release the captured source at the
    # alias's/call's last use, exact in both modes;
    # mutate-then-call stays CAT0202 in the frontend suite.
    "closure-container-alias-native": (
        FIXTURES / "revise_closure_container_alias_native.cat",
        "1\n4\n2\n5\n3\n6\n4\n7\n5\n8\n6\n9\n7\n10\n8\n11\n"
        "9\n12\n10\n13\n"),
    # Integrasi35 residual: store through a successor
    # alias (helper, receiver push, field, alias of
    # alias, reborrow, branch over two containers,
    # index/field assignment) releases the source at the
    # ultimate container's last call, exact both modes.
    "closure-successor-alias-native": (
        FIXTURES / "revise_closure_successor_alias_native.cat",
        "1\n4\n2\n5\n3\n6\n4\n7\n5\n8\n6\n9\n7\n10\n8\n11\n"),
    # Integrasi35 residual: Anchor[fn() -> ref Pool] is
    # an owned payload claimed exactly once through
    # get(); signature parameter views are call-time.
    "anchor-fn-ref-native": (
        FIXTURES / "revise_anchor_fn_ref_native.cat",
        "0\n4\n1\n7\n"),
    # Integrasi35 residual: maker+result returned/local
    # in one tuple/shape stays callable with the source
    # frozen, releases at the pair's last use, and an
    # ordinary destructured closure adopts its guard.
    "closure-maker-tuple-native": (
        FIXTURES / "revise_closure_maker_tuple_native.cat",
        "true\ntrue\nx\ntrue\ntrue\ny\ntrue\ntrue\nz\n"
        "1\n7\n4\n"),
    # Integrasi36 false-reject: successor alias from a
    # call (closure identity returning ref mut, Pool and
    # Arena get_mut, writable Span over a ref mut alias
    # and over Pool.get_mut, try-bound try_get_mut)
    # stores the closure, calls it through the ultimate
    # container, then releases the captured source,
    # exact in both modes. The closure identity form
    # also proves a ref mut return carries the owner's
    # address, so the push grows the caller's vector.
    "closure-successor-call-span-native": (
        FIXTURES / "revise_closure_successor_call_span_native.cat",
        "1\n4\n2\n5\n3\n6\n4\n7\n5\n8\n6\n9\n"),
    # Integrasi36 false-reject: a plain maker move
    # (binding, chained, assignment, parameter maker
    # returned after the result call) retargets the
    # derived guard; the result and the moved maker
    # both stay callable, exact in both modes.
    "closure-maker-move-native": (
        FIXTURES / "revise_closure_maker_move_native.cat",
        "true\ntrue\nx\ntrue\ntrue\ny\ntrue\ntrue\nz\n"),
    # Integrasi36 false-reject: destructuring two
    # proven-independent closures (literal pair through
    # a binding, direct call, forwarding call through a
    # binding and a copy, closure-literal maker, two
    # results of one external maker) adopts each guard
    # and releases the source, exact in both modes.
    "tuple-destructure-independent-native": (
        FIXTURES / "revise_tuple_destructure_independent_native.cat",
        "1\n2\n4\n1\n2\n5\n1\n2\n6\n4\n5\n7\n"
        "true\ntrue\ntrue\nx\n"),
    # Integrasi37 false-reject: destructuring an
    # unproven closure tuple (parameter pair, contract
    # maker pair, local maker/result pair, branch-mixed
    # pair) guards each sibling until the extracted
    # closure's last call; exact in both modes.
    "tuple-destructure-unproven-native": (
        FIXTURES / "revise_tuple_destructure_unproven_native.cat",
        "1\n2\n0\n4\n1\n1\n2\n0\n5\n"
        "true\ntrue\nx\nfalse\nfalse\n"),
    # Integrasi37 false-reject: a plain Span returned
    # from a call is proven writable from the callee
    # body (local, forwarding, closure, branch merge,
    # Maybe try_span forwarder, generic, method);
    # storing a closure through it releases the captured
    # source at the ultimate container's last call,
    # exact in both modes.
    "span-call-writable-native": (
        FIXTURES / "revise_span_call_writable_native.cat",
        "1\n4\n2\n5\n3\n6\n4\n7\n5\n8\n5\n6\n5\n"),
    # Integrasi37 false-reject: an imported maker pair
    # and Span forwarder carry their body proofs in the
    # exported signatures, so the importer destructures
    # and stores exact in both modes.
    "imported-pair-span-workspace": (
        FIXTURES / "revise_imported_pair_span_workspace"
        / "main.cat",
        "1\n2\n4\n1\n5\n2\n1\n6\n"),
    # Integrasi40 Span contract (ratified 2026-12-27,
    # option A): `-> ref mut Span[T]` spelled only on
    # a contract method, spelled back and proven in
    # every implementation; generic-bound, concrete,
    # generic-implementation, branch, and forwarding
    # dispatch store exact, a closure stored through
    # a dispatch Span[fn] releases its source at the
    # container's last call, both modes.
    "span-contract-writable-native": (
        FIXTURES / "revise_span_contract_writable_native.cat",
        "5\n12\n5\n12\n6\n7\n14\n7\n14\n8\n12\n1\n"
        "8\n12\n10\n0\n1\n4\n"),
    # Integrasi40 Span contract across modules: a
    # share contract + implementation, an exported
    # generic forwarder carrying the dispatch proof,
    # and a local implementation of the imported
    # contract all store exact in both modes.
    "span-contract-workspace": (
        FIXTURES / "revise_span_contract_workspace"
        / "main.cat",
        "5\n5\n6\n7\n8\n8\n"),
    # Integrasi41 audit legal pairs: both-branch
    # proven assignment and scope shadow still prove
    # the contract promise under generic dispatch, a
    # helper Span-binding store guards the captured
    # source until the container's last call, and a
    # stored claimer claims once, exact both modes.
    "span-branch-proof-legal-native": (
        FIXTURES / "revise_span_branch_proof_legal_native.cat",
        "7\n99\n7\n99\n1\n4\n0\n"),
    # Integrasi42 audit legal pairs: bound-dispatch
    # and method Span-field stores guard exactly
    # until the container's last call, a generic
    # maker container claims once, and NaN prints
    # one canonical form, exact in both modes.
    "dispatch-store-legal-native": (
        FIXTURES / "revise_dispatch_store_legal_native.cat",
        "1\n4\n0\n0\nnan\nnan\n"),
    # Integrasi38 false-reject: a destructured unproven
    # pair stores its elements into local containers
    # sequentially (two Vecs, one shared Vec with
    # growth, Arena alloc, Anchor sibling) under a
    # container-retargeted sibling guard, reassembles
    # into a returned tuple/shape, and `return None`
    # beside `Some(f)` is proven; exact in both modes.
    "pair-sequential-store-native": (
        FIXTURES / "revise_pair_sequential_store_native.cat",
        "true\ntrue\n0\ntrue\ntrue\nfalse\n0\n"
        "true\ntrue\n0\n42\n41\n0\n"
        "true\ntrue\ntrue\ntrue\ntrue\nfalse\n"),
    # Ratified 2026-12-27: a closure is never a Set/Map
    # key; identity is explicit. A wrapper shape keys on
    # its id field alone (hand-written Hash/Equal, equal
    # id keeps the first closure), Map[Int32, fn] and
    # Vec[fn] keep closures as values, exact both modes.
    # Integrasi38 audit: dispatch composition shapes
    # (dispatch+claimer helper, stored forwarder, bound
    # dispatch returning a dispatch closure) beside a
    # different Pool / with a non-claiming argument stay
    # exact in both modes.
    "static-claim-dispatch-composition-legal-native": (
        FIXTURES
        / "revise_static_claim_dispatch_composition_legal_native.cat",
        "12\n"),
    # Integrasi39 audit: branch-return maker,
    # helper-of-helper, discarded tail closures, tuple
    # simple claimers, and a 20-deep partial invocation
    # beside a live handle stay exact in both modes.
    "static-claim-branch-return-legal-native": (
        FIXTURES
        / "revise_static_claim_branch_return_legal_native.cat",
        "12\n"),
    # Integrasi40 audit: maker closure returning a
    # dispatch closure and a plain method forwarding
    # dispatch+claimer to a helper beside a different
    # Pool stay exact in both modes.
    "static-claim-maker-method-legal-native": (
        FIXTURES
        / "revise_static_claim_maker_method_legal_native.cat",
        "12\n"),
    # Integrasi39 false-reject: a 20-deep nested
    # claiming closure invoked only partially beside a
    # live handle of the same Pool does not claim yet;
    # exact depth past the old cap of 16, both modes.
    "claim-depth-partial-legal-native": (
        FIXTURES
        / "revise_claim_depth_partial_legal_native.cat",
        "1\n"),
    # Integrasi40 false-reject: guarded sibling wrap
    # into aggregate bindings, parameter/inner-scope
    # container store, bound `try_push`, view-capture
    # owner store, and tuple carrier last-use release;
    # exact in both modes.
    "pair-wrap-store-native": (
        FIXTURES / "revise_pair_wrap_store_native.cat",
        "true\ntrue\n0\ntrue\ntrue\ntrue\ntrue\n"
        "true\ntrue\n7\ntrue\ntrue\ntrue\n0\ntrue\n"
        "true\ntrue\n0\ntrue\ntrue\n0\ntrue\nabcd\n"
        "1\n3\n2\n4\ntrue\nabcd\n"),
    # Integrasi41 false-reject: a method over its own
    # closure-carrying field derives Span[fn] (inherent,
    # nested, Array, holder parameter), reads
    # len/is_empty/capacity/contains, extracts with
    # pop/remove, and hands out get/get_mut/try_get;
    # exact in both modes.
    "own-field-builtin-native": (
        FIXTURES / "revise_own_field_builtin_native.cat",
        "1\nfalse\ntrue\n1\n1\n7\n4\n6\n3\n20\n1\n30\n"
        "1\ntrue\n9\n9\n9\n0\n12\n1\n13\n"),
    # Integrasi42 false-reject: ref mut alias to an
    # fn-carrying field (Span store/push/pop/assign),
    # get_mut payload assign, sibling Map.insert and
    # replace with a bound old element; exact in both
    # modes.
    "alias-bound-store-native": (
        FIXTURES / "revise_alias_bound_store_native.cat",
        "9\n9\n2\n8\n16\n6\n9\n5\n4\n3\n"
        "true\nfalse\n0\ntrue\ntrue\n0\n"
        "true\nfalse\ntrue\n0\n"
        "true\nfalse\ntrue\n0\n"),
    # Integrasi42 audit2: self-store provenance legal
    # pairs (owned arm, self-borrow arm call-only with
    # disjoint growth, self-referential maker return,
    # external-borrow arm, generic owned dispatch),
    # exact in both modes.
    "self-store-provenance-native": (
        FIXTURES / "revise_self_store_provenance_native.cat",
        "42\n7\n11\n7\n7\n42\n"),
    # Integrasi43 audit legal pairs: owned arm
    # through a helper around bound dispatch,
    # dispatch-created claimer once, get_mut and
    # Span parameter provenance stores called
    # before the owner changes; exact both modes.
    "dispatch-store-workspace": (
        FIXTURES / "revise_dispatch_store_workspace" / "main.cat",
        "42\n"),
    "store-carrier-dispatch-legal-native": (
        FIXTURES / "revise_store_carrier_dispatch_legal_native.cat",
        "42\n0\n7\n8\n7\n9\n"),
    # Integrasi44 audit legal pairs: implicit
    # invocations claiming a static Pool exactly
    # once (Hash insert, f-string Show, + and ==
    # operators, derived Show), a Hash claiming a
    # different Pool beside a live handle, and
    # claim-free generic scalar Show / Set[Int32]
    # insert beside the handle; exact both modes.
    "implicit-dispatch-claim-legal-native": (
        FIXTURES /
        "revise_implicit_dispatch_claim_legal_native.cat",
        "true\n1\n0\n1\ntrue\n"
        "OuterE { bag: 0 }\ntrue\n42\ntrue\n0\n"),
    # Integrasi45 audit legal pairs: synthesized
    # Default claiming exactly once (derived field,
    # bound generic, Array element), a different
    # Pool beside a live handle, and claim-free
    # scalar/container/derived defaults beside the
    # handle; exact both modes.
    # Integrasi45 audit legal pairs: two-layer
    # helper and generic fn-parameter helper each
    # claim exactly once; exact both modes.
    "nested-claim-legal-native": (
        FIXTURES / "revise_nested_claim_legal_native.cat",
        "0\n0\n0\n"),
    # Integrasi51 residual legal pairs: generic
    # accessor fn/Holder, one-element scan, and
    # claim-then-stop loop each claim exactly once;
    # exact both modes.
    "accessor-claim-legal-native": (
        FIXTURES / "revise_accessor_claim_legal_native.cat",
        "0\n0\n0\n0\n"),
    # Integrasi52 residual legal pairs: Bool
    # once-guard, guard-stop, flag loop, claim-branch
    # stop, field/index/pop one-element scans, and
    # extractor harmless/once; exact both modes.
    "i52-residual-legal-native": (
        FIXTURES / "revise_i52_residual_legal_native.cat",
        "0\n0\n0\n0\n0\n0\n14\n0\n"),
    # Integrasi53 audit legal pairs: else-branch,
    # inverted-flag, conjunction, disjunction-else,
    # `!=`, flag-loop, and guard-stop once-guards
    # each claim exactly once; exact both modes.
    "i53-guard-legal-native": (
        FIXTURES / "revise_i53_guard_legal_native.cat",
        "0\n9\n9\n0\n0\n0\n9\n9\n0\n"
        "0\n9\n9\n0\n0\n0\n0\n"),
    # Integrasi53 residual legal pairs: counter
    # once-guards, spelled owned-field tuples in
    # containers/shape/choice/generic, and
    # bound-result stores kept by a push argument,
    # field assign, or aggregate binding; exact both
    # modes.
    "i53-residual-legal-native": (
        FIXTURES / "revise_i53_residual_legal_native.cat",
        "0\n0\n0\n0\n0\n0\n0\n"
        "7\n8\n8\n7\n9\n10\n11\n12\n13\n14\n"
        "15\n16\n17\n"
        "true\ntrue\nfalse\n0\n"
        "true\ntrue\nfalse\n0\n"
        "true\ntrue\nfalse\n0\n"),
    # Integrasi54 residual legal pairs: bound-result
    # stores kept by an if/pick branch tail value
    # (bind, assign, place assign, push argument,
    # pick branch, nested aggregate, try_push/insert
    # branch tail, nested branch, carrier call in
    # the other branch); exact both modes.
    "i54-branch-bound-store-native": (
        FIXTURES /
        "revise_i54_branch_bound_store_native.cat",
        "true\nfalse\n0\n" * 6
        + "true\ntrue\n0\n"
        + "true\nfalse\n0\n" * 2
        + "true\ntrue\ntrue\n0\n"),
    # Integrasi55 residual legal pairs: owner
    # reassign after an iteration-local bound-result
    # sibling store (loop replace/branch/insert/
    # assign/push-argument/aggregate, flag and
    # counter once-guards, scan body, containers
    # kept outside the loop); exact both modes.
    "i55-loop-bound-store-native": (
        FIXTURES /
        "revise_i55_loop_bound_store_native.cat",
        "true\nfalse\n" * 3 + "abcd\n0\n"
        + ("true\nfalse\n" * 3 + "0\n") * 5
        + ("true\nfalse\nabcd\n0\n") * 2
        + "true\nfalse\n" * 3 + "abcd\n0\n"
        + "true\n" * 4 + "false\n0\n"),
    # Integrasi55 audit legal pairs: a second
    # bound-result store into a frozen container
    # (another index, same index, branch tail,
    # two-store aggregate, push argument, plain
    # value, second Map insert); exact both modes.
    "i55-second-bound-store-native": (
        FIXTURES /
        "revise_i55_second_bound_store_native.cat",
        "true\ntrue\nfalse\ntrue\n0\n"
        + "true\ntrue\nfalse\ntrue\ntrue\n0\n"
        + "true\ntrue\nfalse\ntrue\n0\n" * 3
        + "true\nfalse\ntrue\n0\n"
        + "true\ntrue\ntrue\ntrue\nfalse\ntrue\n0\n"),
    # Integrasi56 residual legal pairs: a
    # bound-result store in only one branch whose
    # other branch keeps the guarded sibling in the
    # handed-back value itself (bind, assign, place
    # assign, push argument, pick branch, nested
    # aggregate, try_push/insert branch tail, nested
    # branch, both-branch store, else-branch store,
    # aggregate wrap, pure branch literal, owner
    # reassign after the branch store, loop
    # reassign), both paths; exact both modes.
    "i56-branch-literal-store-native": (
        FIXTURES /
        "revise_i56_branch_literal_store_native.cat",
        ("true\nfalse\n0\ntrue\ntrue\n0\n" * 6)
        + "true\ntrue\n0\n" * 2
        + "true\nfalse\n0\ntrue\ntrue\n0\n"
        + "true\nfalse\n0\n"
        + "true\ntrue\n0\n" * 2
        + "true\nfalse\n0\ntrue\ntrue\n0\n"
        + "true\ntrue\n0\ntrue\nfalse\n0\n"
        + "true\nfalse\n0\ntrue\ntrue\n0\n"
        + "true\ntrue\n0\n" * 2
        + "true\nfalse\nwxyz\n0\n"
        + "true\ntrue\nwxyz\n0\n"
        + "true\nfalse\ntrue\ntrue\ntrue\ntrue\n"
        + "abcd\n0\n"),
    # Integrasi56 audit legal pairs: a bound-result
    # store kept by a proven helper store argument
    # (direct/forwarding/target-first/method/Map
    # insert/aggregate/second store) and nested in
    # another keeping bound-result store (bind/push/
    # triple/helper/branch tail); exact both modes.
    "i56-helper-nested-bound-store-native": (
        FIXTURES /
        "revise_i56_helper_nested_bound_store_native.cat",
        "true\nfalse\ntrue\n0\n" * 4
        + "true\ntrue\n1\n0\n"
        + "true\nfalse\ntrue\ntrue\n0\n"
        + "true\nfalse\ntrue\n0\n"
        + "true\ntrue\ntrue\nfalse\n0\n" * 2
        + "true\nfalse\ntrue\nfalse\ntrue\n0\n"
        + "true\ntrue\ntrue\nfalse\n0\n" * 2),
    # Integrasi57 residual legal pairs: a
    # bound-result store in a return value (direct,
    # branch, pick arm, nested aggregate, Vec/Some
    # wrap, early return, second store, implicit
    # tail) and a carrier assigned in a branch whose
    # maker a keeping store in the same branch lands
    # in an outer container (push, bound store, pick
    # arm, one branch, nested branch, outer-var
    # wrap, helper stash, loop, rebind inside,
    # captured text, place assign), both paths;
    # exact both modes.
    "i57-return-carrier-assign-native": (
        FIXTURES /
        "revise_i57_return_carrier_assign_native.cat",
        "true\nfalse\n"
        + "true\nfalse\ntrue\ntrue\n" * 2
        + "true\nfalse\n" * 3
        + "false\ntrue\ntrue\n"
        + "true\nfalse\ntrue\n"
        + "true\nfalse\n"
        + "true\ntrue\n0\n" * 2
        + "true\nfalse\ntrue\n0\n"
        + "true\ntrue\nfalse\n0\n"
        + "true\ntrue\n0\n" * 2
        + "true\n0\nfalse\n0\n"
        + "true\ntrue\n0\n" * 7
        + "true\ntrue\ntrue\ntrue\n0\n"
        + "true\ntrue\ntrue\n0\nfalse\n0\n"
        + "true\nabcd\n0\n" * 2
        + "true\ntrue\n0\n" * 2),
    # Integrasi57 audit legal pairs: a bound-result
    # store nested in another keeping bound-result
    # store whose container differs from the inner
    # container (bind/push/helper/branch/triple/Map
    # insert/Array replace/Queue try_push) and a
    # proven helper that stores two arguments
    # (first/second/both bound stores, generic
    # field target with a branch argument); exact
    # both modes.
    "i57-nested-diff-helper-two-native": (
        FIXTURES /
        "revise_i57_nested_diff_helper_two_native.cat",
        "true\ntrue\ntrue\nfalse\n0\n"
        + "true\ntrue\nfalse\n0\n" * 3
        + "true\nfalse\nfalse\ntrue\n0\n"
        + "true\ntrue\ntrue\ntrue\n0\n"
        + "true\ntrue\nfalse\n0\n"
        + "true\n1\ntrue\n0\n"
        + "true\nfalse\ntrue\n0\n"
        + "true\ntrue\nfalse\n0\n"
        + "true\nfalse\ntrue\n0\n"
        + "true\nfalse\n0\n"),
    # Integrasi58 audit legal pairs: a discard
    # binding is not a keeping place; discarding
    # after the carrier's last call, the
    # first-store discard, and a second store
    # kept intact stay exact both modes.
    "i58-discard-legal-native": (
        FIXTURES /
        "revise_i58_discard_legal_native.cat",
        "true\ntrue\ntrue\n0\n"
        "true\ntrue\n0\n"
        "true\n1\n0\n"
        "true\ntrue\nfalse\n0\n"
        "true\ntrue\n2\n1\n0\n"),
    # Integrasi59 audit legal pairs: helper
    # derived views (get_mut slot, span view)
    # read/rebind/scalar-assign with the carrier
    # live and assign over the guarded element
    # after its last call; exact both modes.
    "i59-derived-view-legal-native": (
        FIXTURES /
        "revise_i59_derived_view_legal_native.cat",
        "1\n1\n1\ntrue\ntrue\ntrue\n0\n"
        "true\ntrue\ntrue\n1\n1\n0\n"
        "2\ntrue\ntrue\n0\n"),
    # Integrasi59 residual legal pairs: a Maybe
    # bound-result store in a return value (Map
    # insert, Vec/Queue try_push, extraction
    # pop/remove returns), a direct maker stored
    # after the carrier's last call, and a proven
    # helper store returning a value; exact both
    # modes, 147 stdout lines.
    "i59-maybe-return-helper-ret-native": (
        FIXTURES /
        "revise_i59_maybe_return_helper_ret_native.cat",
        "true\nfalse\n"
        + "true\n" * 4
        + "false\ntrue\ntrue\nfalse\n"
        + "true\n" * 6
        + "false\ntrue\ntrue\ntrue\n1\n"
        + "true\n" * 13
        + "false\n"
        + "true\n" * 22
        + "1\n0\ntrue\ntrue\n0\ntrue\n1\n0\ntrue\n1\n1\n0\ntrue\n1\n0\ntrue\ntrue\n"
        + "0\ntrue\ntrue\n0\ntrue\nfalse\ntrue\n0\n7\ntrue\ntrue\n0\ntrue\ntrue\n"
        + "0\n7\ntrue\ntrue\n0\n1\ntrue\ntrue\n0\n1\ntrue\ntrue\n0\nkept\n"
        + "true\ntrue\n0\ntrue\ntrue\ntrue\n0\n1\ntrue\ntrue\n0\n1\ntrue\ntrue\n"
        + "0\n2\ntrue\ntrue\ntrue\n0\n7\ntrue\ntrue\n0\n7\ntrue\ntrue\n0\n"
        + "8\ntrue\ntrue\n0\n1\ntrue\ntrue\n0\n7\ntrue\nfalse\ntrue\n0\n"
        + "true\n7\ntrue\n0\n"),
    # Integrasi60 residual legal pairs: a direct
    # maker stored by a proven helper while the
    # carrier lives, a bound extraction kept intact,
    # a helper branch/pick store beside compute,
    # f-string, and println side expressions, a
    # helper returning its own bound-result store,
    # and a consuming insert/replace; exact both
    # modes, 107 stdout lines.
    "i60-residual-native": (
        FIXTURES /
        "revise_i60_residual_native.cat",
        "true\n" * 10
        + "7\n"
        + "true\n" * 4
        + "kept 1 7\n7\n"
        + "true\n" * 13
        + "1\ntrue\n1\n"
        + "true\n" * 2
        + "1\n"
        + "true\n" * 13
        + "7\n"
        + "true\n" * 2
        + "kept 1\n"
        + "true\n" * 2
        + "0\nkept 1\n"
        + "true\n" * 2
        + "2\n"
        + "true\n" * 3
        + "1\n"
        + "true\n" * 2
        + "1\n"
        + "true\n" * 2
        + "1\n"
        + "true\n" * 2
        + "1\n"
        + "true\n" * 2
        + "1\n"
        + "true\n" * 6
        + "0\ntrue\n1\n"
        + "true\n" * 2
        + "1\n"
        + "true\n" * 2
        + "1\n1\n0\ntrue\n1\n0\n"
        + "true\n" * 3
        + "1\n"
        + "true\n" * 3
        + "0\n1\n"
        + "true\n" * 2),
    # Integrasi61 residual legal pairs: an emptied
    # container dropped or reassigned after a bound
    # extraction, an exactly-once loop/scan helper
    # store (including returning try_push), a local
    # closure-variable or user-method compute beside
    # the store, a move-capture maker literal stored
    # directly or by a proven helper, and assigning
    # over a proven-harmless bound insert/replace
    # result; exact both modes, 61 stdout lines.
    "i61-residual-native": (
        FIXTURES /
        "revise_i61_residual_native.cat",
        "true\n"
        + "1\n"
        + "true\n"
        + "1\n"
        + "true\n"
        + "0\n"
        + "1\n"
        + "true\n"
        + "1\n"
        + "true\n"
        + "1\n"
        + "true\n"
        + "1\n"
        + "true\n"
        + "1\n"
        + "true\n"
        + "1\n" * 2
        + "true\n"
        + "1\n"
        + "0\n"
        + "true\n"
        + "1\n"
        + "true\n"
        + "0\n"
        + "1\n"
        + "true\n"
        + "0\n"
        + "7\n"
        + "true\n"
        + "7\n" * 2
        + "true\n"
        + "1\n"
        + "true\n"
        + "3\n"
        + "true\n"
        + "0\n"
        + "true\n"
        + "0\n"
        + "true\n"
        + "1\n"
        + "true\n" * 2
        + "1\n"
        + "true\n" * 2
        + "false\n"
        + "1\n"
        + "true\n"
        + "false\n"
        + "1\n"
        + "true\n"
        + "1\n"
        + "0\n"
        + "true\n"
        + "1\n"
        + "0\n"
        + "true\n"
        + "1\n"
        + "0\n"),
    # Integrasi62 residual legal pairs: field
    # exact counts, loop/scan skip helper stores,
    # Array parameter and counted-place scans, a
    # closure capturing a parameter beside the
    # store, and a shadowing disjoint helper view;
    # exact both modes, 39 stdout lines.
    "i62-residual-native": (
        FIXTURES /
        "revise_i62_residual_native.cat",
        "true\n1\n" * 4
        + "true\n1\n0\n"
        + "true\n1\n" * 2
        + "2\ntrue\n1\n"
        + "8\ntrue\n1\n"
        + "7\ntrue\n1\n"
        + "1\ntrue\n1\n"
        + "0\ntrue\n1\n"
        + "3\n3\ntrue\n1\n"
        + "1\n1\n1\ntrue\n1\n"),
    # Integrasi60 audit legal pairs: wrapped or
    # computed helper views (if/pick span, bound
    # get_mut/try_get_mut wrapper, closure-returned
    # span, forwarded wrapper) read and rebind
    # with the carrier live and assign over the
    # guarded element after its last call; exact
    # both modes, 17 stdout lines.
    "i60-wrapped-view-legal-native": (
        FIXTURES /
        "revise_i60_wrapped_view_legal_native.cat",
        "1\n1\n1\n1\n1\n1\n1\n"
        "true\ntrue\ntrue\n0\n"
        "true\ntrue\ntrue\n1\n1\n0\n"),
    # Integrasi61 audit legal pairs: closure
    # block-body-returned, closure-alias, and
    # picked try_span helper views read with the
    # carrier live and assign over the guarded
    # element after its last call; exact both
    # modes, 11 stdout lines.
    "i61-block-view-legal-native": (
        FIXTURES /
        "revise_i61_block_view_legal_native.cat",
        "1\n1\n1\ntrue\ntrue\n0\n"
        "true\ntrue\n1\ntrue\n0\n"),
    # Integrasi62 audit legal pairs: a helper
    # storing another element beside the guarded
    # value keeps its handed-back old element
    # intact with the carrier live and assigns
    # over it after its last call; a local-container
    # bound store and a try_push of another element
    # hand back no guarded element; exact both
    # modes, 18 stdout lines.
    "i62-other-store-legal-native": (
        FIXTURES /
        "revise_i62_other_store_legal_native.cat",
        "true\n1\n0\n0\ntrue\n2\ntrue\n0\n0\n"
        "true\n1\n0\ntrue\n0\n0\ntrue\n0\n0\n"),
    # Integrasi63 residual legal pairs: a helper
    # store in a scan over a `ref Vec` parameter
    # place proven nonempty at the call site
    # (literal, counted push, field, forwarded,
    # branch, nested, generic, bound replace kept)
    # and a bound `try_span` wrapper from an
    # if-tail assigning through; exact both
    # modes, 33 stdout lines.
    "i63-residual-native": (
        FIXTURES /
        "revise_i63_residual_native.cat",
        "7\ntrue\n1\n" * 5
        + "8\ntrue\n1\n"
        + "7\ntrue\n1\n"
        + "8\ntrue\n1\n"
        + "7\ntrue\n1\n"
        + "7\ntrue\ntrue\nfalse\n"
        + "1\ntrue\n"),
    # Integrasi64 residual legal: side scans
    # beside an unconditional helper store, a
    # push before the scan, branch counts, a
    # `span()` scan, local parameter aliases,
    # and nested shape field assignment; exact
    # both modes, 38 stdout lines.
    "i64-residual-native": (
        FIXTURES /
        "revise_i64_residual_native.cat",
        "true\n1\n" * 2
        + "7\n8\ntrue\n1\n"
        + "true\n1\n"
        + "1\ntrue\n1\n1\n"
        + "1\ntrue\n1\n"
        + "7\ntrue\n1\n" * 5
        + "15\nz\n3\n4\n7\n1\n"),
    # Integrasi65 residual legal: side scan over
    # the target, call-result return counts,
    # forwarded/helper/closure-returned views,
    # shared-borrow side call, and nested tuple
    # projection assignment; exact both modes,
    # 48 stdout lines.
    "i65-residual-native": (
        FIXTURES /
        "revise_i65_residual_native.cat",
        "true\n1\n"
        + "1\ntrue\n1\ntrue\n1\n"
        + "7\ntrue\n1\n" * 2
        + "9\ntrue\n1\n"
        + "7\ntrue\n1\n" * 8
        + "9\n8\n13\n4\n6\n7\n8\n1\n"),
    # Integrasi69 residual legal: sentinel
    # helper/method/transitive/closure in
    # `drop`, whole field replacement through
    # a helper, whole replacement outside
    # `drop`, and emptied / finished-carrier
    # bound extraction reassign; exact both
    # modes, 40 stdout lines.
    "i69-residual-native": (
        FIXTURES /
        "revise_i69_residual_native.cat",
        "live 1\nguard 1\ninner 10\nguard-done -1\ninner 99\nafter-helper\n"
        + "live 2\nguard 2\ninner 20\nguard-done -1\ninner 99\nafter-forward\n"
        + "live 3\nguard 3\ninner 30\nguard-done -2\ninner 99\nafter-method\n"
        + "live 4\nguard 4\ninner 40\nguard-done -4\ninner 99\nafter-closure\n"
        + "guard 6\ninner 60\nguard-done 6\ninner 99\nreplaced 5\nguard 5\n"
        + "inner 50\nguard-done 5\ninner 99\nafter-replace-outside-drop\ntrue\n1\n"
        + "after-emptied\ntrue\n1\ndone\n"),
    # Integrasi70 legal: imported helpers handed the
    # whole `ref mut self` in `drop` whose proven
    # may-replace summaries do not name that parameter
    # (generic touch, per-parameter mark, import/local
    # alias, module-qualified transitive forwarding,
    # imported generic method, concrete field
    # sentinel); fields drop after `drop` returns.
    # Exact debug and release, 19 stdout lines.
    "i70-drop-imported-legal": (
        FIXTURES / "revise_i70_drop_imported_legal" /
        "main.cat",
        "1\nguard-live\nguard 1\ntouch -1\n"
        "inner -1\nmark-flag\ntrue\ntouch -1\n"
        "inner -1\ntouch -1\ninner -1\n-1\n"
        "janitor-clean\n-1\n"
        "guard-done 1 -1\ninner -1\n"
        "after-guard\ndone\n"),
    "default-dispatch-claim-legal-native": (
        FIXTURES /
        "revise_default_dispatch_claim_legal_native.cat",
        "1\n2\n3\n4\n0\n0\n7\n0\n0\n0\n"
        "0\nfalse\n0\n0\n"),
    # Integrasi43 false-reject: own-field Arena/Pool
    # reset, two-layer generic dispatch forwarding,
    # call-then-push sibling growth after arm (header
    # read after), Map-literal sibling wrap with
    # distinct keys, 70-deep partial claim; exact in
    # both modes.
    "i43-false-reject-native": (
        FIXTURES / "revise_i43_false_reject_native.cat",
        "7\n2\n7\n7\n9\n7\n1\n8\n7\n1\n7\n65\n"
        "2\ntrue\n0\n1\n"),
    # Integrasi44 false-reject: sibling assign into a
    # known-harmless element/field/Span place, proven
    # keeping helper store (plain/generic/forwarding),
    # self-store local/Span/arm/get_mut call-then-grow,
    # claimer reset beside a live handle and called
    # after its last use; exact in both modes.
    "i44-false-reject-native": (
        FIXTURES / "revise_i44_false_reject_native.cat",
        "true\ntrue\n0\n" * 7
        + "7\n65\n" * 6
        + "0\n"),
    # Integrasi45 false-reject: second guarded sibling
    # assign into a disjoint known-harmless field / Vec
    # element / writable Span element (two-element
    # literal) exact in both modes; same-place and loop
    # forms stay CAT0202 in the frontend suite.
    "i45-false-reject-native": (
        FIXTURES / "revise_i45_false_reject_native.cat",
        "true\ntrue\ntrue\ntrue\n0\n" * 3),
    # Integrasi46 audit: self-store through a generic
    # keeping helper (push and Arena alloc)
    # exact like the plain form: call the stored
    # closure, then grow the sibling; the
    # grow-before-call pairs stay CAT0202 in the
    # frontend suite.
    "i46-generic-self-store-native": (
        FIXTURES / "revise_i46_generic_self_store_native.cat",
        "7\n65\n65\n"),
    # Integrasi47 residual: forwarding keeping-helper
    # self-store (plain and generic) call-then-grow and
    # guarded sibling assign through Arena/Pool
    # try_get_mut, Map get_mut (literal and insert),
    # and push/try_push-created Vec elements exact in
    # both modes; the unknown-old, reset/pop, and
    # grow-before-call pairs stay CAT0202 in the
    # frontend suite.
    "i47-residual-native": (
        FIXTURES / "revise_i47_residual_native.cat",
        "7\n65\n9\n65\n" + "true\ntrue\n0\n" * 7),
    # Integrasi48 residual: aggregate-wrapped sibling
    # assign into a wholly known-harmless slot (Map/
    # Arena carrier and direct places), harmless push
    # onto a partly-known Vec at its known length
    # index, literal-index survival, literal replace,
    # moved container, harmless binding element, and
    # annotated Anchor tuple payload exact in both
    # modes; the unknown-old and pop/second-assign
    # pairs stay CAT0202 in the frontend suite.
    "i48-residual-native": (
        FIXTURES / "revise_i48_residual_native.cat",
        "true\ntrue\n0\n" * 10
        + "true\ntrue\ntrue\n0\n"
        + "true\ntrue\n0\n" * 7
        + "true\n7\n"),
    # Integrasi47 audit: the self-store guard transfers
    # and releases exactly -- call-then-grow at the
    # caller, whole-field replacement kill inside arm,
    # whole-root move, builder return through a method
    # arm, Map-value arm, owned parameter consumed
    # in-frame; grow-before-call twins stay CAT0202 in
    # the frontend suite.
    "i47-self-store-legal-native": (
        FIXTURES / "revise_i47_self_store_legal_native.cat",
        "7\n65\n3\n65\n7\n65\n7\n1\n7\n65\n7\n65\n"),
    # Integrasi48 audit: `try_alloc` growth after a
    # guarded sibling assign exact like `alloc` (Arena
    # reallocating, Pool, full Pool failure, field
    # receiver); reset after the growth before the
    # carrier's last call stays CAT0202 in the
    # frontend suite.
    "i48-assign-try-alloc-native": (
        FIXTURES / "revise_i48_assign_try_alloc_native.cat",
        "false\n" * 64 + "true\ntrue\n0\n"
        "false\ntrue\ntrue\n0\n"
        "1\ntrue\ntrue\n0\n"
        "false\ntrue\ntrue\n0\n"),
    # Integrasi49 residual: storing builtins with
    # fn-deep arguments through Arena/Pool slot
    # carriers (push/replace/insert, guarded sibling
    # push) exact in both modes like the Map get_mut
    # form; arena mutation, sibling-source change,
    # and carrier pop/replace of the guarded sibling
    # stay CAT0202 in the frontend suite.
    "i49-carrier-store-native": (
        FIXTURES / "revise_i49_carrier_store_native.cat",
        "true\n0\ntrue\n0\n"
        "false\ntrue\n0\ntrue\n0\n"
        "true\n0\n"
        "true\ntrue\n0\ntrue\ntrue\n0\n"),
    # Integrasi50 audit: places rooted at an
    # Arena/Pool slot carrier (field push/span/pop/
    # replace/len, bound field alias, nested/Queue/
    # Map field sibling stores) exact in both modes
    # like the Map get_mut form; field pop/assign of
    # the guarded sibling and arena reset under a
    # field Span or after a field sibling push stay
    # CAT0202 in the frontend suite.
    # Integrasi51 audit: scan of a carrier field,
    # Queue/Set field scan, Array field disjoint
    # assigns, and Maybe/Result/Anchor wrapper-field
    # sibling assigns exact in both modes; assigning
    # over the Array/wrapper sibling and mutating
    # the scan iterable stay CAT0202 in the
    # frontend suite.
    # Integrasi52 audit: a guarded sibling nested
    # in an aggregate literal argument of a keeping
    # store (alloc of a Map/Vec/field shape, push,
    # Map insert, Vec replace/try_push of a shape,
    # a proven helper/method store of the aggregate
    # or wrapping it inside) exact in both modes,
    # plus a bounded-span/replace store at the end
    # of a void helper; popping, assigning over,
    # removing, or resetting it before the carrier's
    # last call stays CAT0202 in the frontend suite.
    "i52-aggregate-store-sibling-native": (
        FIXTURES / "revise_i52_aggregate_store_sibling_native.cat",
        "true\ntrue\n0\ntrue\ntrue\n0\n"
        "true\ntrue\n0\ntrue\ntrue\n0\n"
        "true\ntrue\n0\n1\ntrue\ntrue\n0\n"
        "true\ntrue\nfalse\n0\n"
        "true\ntrue\n0\ntrue\ntrue\n0\n"
        "true\ntrue\n0\n9\n9\n7\n"),
    "i51-carrier-scan-wrapper-native": (
        FIXTURES / "revise_i51_carrier_scan_wrapper_native.cat",
        "false\nfalse\ntrue\ntrue\n0\n"
        "7\ntrue\ntrue\n0\n"
        "true\ntrue\ntrue\n0\n"
        "true\ntrue\n0\n"
        "true\ntrue\n0\n"),
    "i50-carrier-field-native": (
        FIXTURES / "revise_i50_carrier_field_native.cat",
        "true\ntrue\n0\ntrue\ntrue\n0\n"
        "2\ntrue\ntrue\ntrue\nfalse\n0\n"
        "true\ntrue\n0\ntrue\ntrue\n0\n"
        "true\nfalse\ntrue\n0\n"
        "true\n0\ntrue\n0\n"),
    "closure-identity-wrapper-native": (
        FIXTURES / "revise_closure_identity_wrapper_native.cat",
        "2\nfalse\ntrue\ntrue\n1\n10\n2\n20\n3\n30\n"
        "true\n2\n20\ntrue\n20\n1\n7\n8\n"),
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
    # Container/payload extraction of a claiming closure
    # (integration batch 34): span index, Queue pop,
    # Maybe pick, Map get, Pool payload get, and scan
    # each claim their own static Pool exactly once.
    "static-claim-extract-native": (
        FIXTURES / "revise_static_claim_extract_native.cat",
        "41\n42\n0\n0\n0\n0\n"),
    # One claim through a plain `fn` parameter beside a
    # different Pool's handle (maker and direct closure)
    # runs exact in both modes.
    "static-claim-param-native": (
        FIXTURES / "revise_static_claim_param_native.cat",
        "41\n0\n0\n41\n0\n0\n"),
    # The imported share form of the same legal call.
    "static-claim-param-share-legal-native": (
        FRONTEND
        / "revise_static_claim_param_share_legal"
        / "main.cat",
        "41\n0\n"),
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
    "str-range-reversed": (
        FIXTURES / "revise_str_range_reversed_defect.cat",
        _str_range_oob(2, 1, 4)),
    "str-range-oob": (
        FIXTURES / "revise_str_range_oob_defect.cat", _str_range_oob(0, 5, 4)),
    "str-range-utf8": (
        FIXTURES / "revise_str_range_utf8_defect.cat", _str_range_oob(0, 2, 4)),
    "str-range-inclusive-overflow": (
        FIXTURES / "revise_str_range_inclusive_overflow_defect.cat",
        _str_range_oob(0, 18446744073709551615, 4)),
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
    # Panic during `Drop` (i68): the defect inside the user
    # drop aborts by name; fields after it and not-yet-dropped
    # bindings do not drop (no unwinding), in both modes.
    "drop-panic": (
        FIXTURES / "revise_drop_panic_native.cat", False,
        "panic-live 2\npanic-drop\n",
        "fatal: integer overflow"),
    "drop-panic-release": (
        FIXTURES / "revise_drop_panic_native.cat", True,
        "panic-live 2\npanic-drop\n",
        "fatal: integer overflow"),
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
    # A second extracted claim after the first result's
    # last use panics by the take-once contract.
    "static-claim-extract-twice-panic": (
        FIXTURES / "revise_static_claim_extract_twice_panic.cat",
        False, "0\n",
        "panic: static value was already taken"),
    "static-claim-extract-twice-panic-release": (
        FIXTURES / "revise_static_claim_extract_twice_panic.cat",
        True, "0\n",
        "panic: static value was already taken"),
    # Sequential claim through a plain `fn` parameter
    # after the handle's last use compiles, then panics
    # by the take-once contract in both modes.
    "static-claim-param-sequential-panic": (
        FIXTURES
        / "revise_static_claim_param_sequential_panic.cat",
        False, "0\n",
        "panic: static value was already taken"),
    "static-claim-param-sequential-panic-release": (
        FIXTURES
        / "revise_static_claim_param_sequential_panic.cat",
        True, "0\n",
        "panic: static value was already taken"),
}
# Still rejected before any artifact: has_capacity was removed
# from the planned surface at 0.4 ratification (tutored to
# capacity()/len()) and an unknown Span method is a generic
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
        "there is no `has_capacity`"),
    "builtin-span-unknown-method": (
        FIXTURES / "revise_builtin_rejected_span_unknown_method.cat",
        "error[CAT0103]: Type 'Span' does not provide method 'frobnicate'"),
    # An untyped `sys` root call stays rejected by name even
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
                assert re.search(r"^define .*@main\(i32 ", text,
                                 re.MULTILINE), \
                    f"{mode}/{name} IR has no main wrapper"
                candidate_run = execute(runner, candidate, f"{mode}/{name} default")
                assert candidate_run == (0, expected, ""), (
                    f"{mode}/{name} default run mismatch: {candidate_run!r}")

        # std.process + std.io (i67) controlled scenarios:
        # exact argv/env/stdin/stdout/stderr bytes in debug and
        # release, strict vs lossy UTF-8, then the same invalid
        # scenario under the whole-program ASan/UBSan/LSan merge
        # (the matrix sanitizer subset only sees the idle form).
        process_io = FIXTURES / "revise_std_process_io_native.cat"
        scenarios = {
            "valid": (
                ["h\u00e9llo".encode(), b"", b"--flag=x"],
                {b"CAT_I67_MODE": b"bytes",
                 b"CAT_I67_NAME": "w\u00f6rld".encode(),
                 b"CAT_I67_EMPTY": b""},
                "l\u00edne1\nline2".encode(),
                ("arg-argc=4\narg[1]=h\u00e9llo\narg[2]=\n"
                 "arg[3]=--flag=x\n"
                 "lossy-argc=4\nlossy[1]=h\u00e9llo\nlossy[2]=\n"
                 "lossy[3]=--flag=x\n"
                 "env-name=some:w\u00f6rld\n"
                 "env-name-lossy=some:w\u00f6rld\n"
                 "env-empty=some:\nenv-missing=none\n"
                 "env-bad-eq=bad_name\nenv-bad-empty=bad_name\n"
                 "out-text\nstdout-text=9\n").encode()
                + b"A\x00B\n"
                + ("stdout-bytes=4\nstderr-text=9\nstdin-len=12\n"
                   "stdin-strict=l\u00edne1\nline2\n"
                   "stdin-lossy=l\u00edne1\nline2\n").encode(),
                b"err-line\n"),
            "text": (
                [b"only"],
                {b"CAT_I67_MODE": b"text", b"CAT_I67_NAME": b"x",
                 b"CAT_I67_EMPTY": b""},
                "h\u00e9llo\n".encode(),
                ("arg-argc=2\narg[1]=only\n"
                 "lossy-argc=2\nlossy[1]=only\n"
                 "env-name=some:x\nenv-name-lossy=some:x\n"
                 "env-empty=some:\nenv-missing=none\n"
                 "env-bad-eq=bad_name\nenv-bad-empty=bad_name\n"
                 "out-text\nstdout-text=9\n").encode()
                + b"A\x00B\n"
                + ("stdout-bytes=4\nstderr-text=9\n"
                   "stdin-text=h\u00e9llo\n\n").encode(),
                b"err-line\n"),
            "invalid": (
                [b"a\xffb", b"\xc3("],
                {b"CAT_I67_MODE": b"bytes",
                 b"CAT_I67_NAME": b"v\xfe",
                 b"CAT_I67_EMPTY": b""},
                b"s\xff\n",
                ("args=invalid_utf8\n"
                 "lossy-argc=3\nlossy[1]=a\ufffdb\n"
                 "lossy[2]=\ufffd(\n"
                 "env-name=invalid_utf8\n"
                 "env-name-lossy=some:v\ufffd\n"
                 "env-empty=some:\nenv-missing=none\n"
                 "env-bad-eq=bad_name\nenv-bad-empty=bad_name\n"
                 "out-text\nstdout-text=9\n").encode()
                + b"A\x00B\n"
                + ("stdout-bytes=4\nstderr-text=9\nstdin-len=3\n"
                   "stdin-strict=invalid\n"
                   "stdin-lossy=s\ufffd\n\n").encode(),
                b"err-line\n"),
        }
        def run_scenario(exe, name, extra_env=None):
            argv, env, stdin, want_out, want_err = scenarios[name]
            full_env = {b"PATH": os.fsencode(os.environ.get("PATH", ""))}
            full_env.update(env)
            if extra_env:
                full_env.update(extra_env)
            proc = subprocess.run(
                [os.fsencode(exe), *argv], input=stdin, env=full_env,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                cwd=str(artifacts), timeout=60)
            got = (proc.returncode, proc.stdout, proc.stderr)
            want = (0, want_out, want_err)
            assert got == want, (
                f"std-process-io/{name} {exe} mismatch: {got!r} "
                f"expected {want!r}")
        for mode in ("debug", "release"):
            exe = artifacts / f"default-{mode}-std-process-io-native.exe"
            assert exe.is_file(), f"std-process-io {mode} binary missing"
            for name in scenarios:
                run_scenario(exe, name)
        if sys.platform.startswith("linux"):
            helper = claw.parent / "claw-runtime-ir"
            assert helper.is_file(), (
                f"claw-runtime-ir helper missing beside claw: {helper}")
            # Probe clang candidates like the matrix gate: the
            # first on PATH may lack a working sanitizer runtime
            # (measured: /usr/local clang 23 without asan_static).
            candidates = []
            override = os.environ.get("CLAW_SANITIZER_CLANG")
            names = [override] if override else \
                ["clang"] + [f"clang-{n}" for n in range(23, 13, -1)]
            for name in names:
                found = shutil.which(name) if name else None
                if found and found not in candidates:
                    candidates.append(found)
            clang = None
            probe = artifacts / "std-process-io-sanitizer-probe.exe"
            for candidate in candidates:
                probe.unlink(missing_ok=True)
                proc = subprocess.run(
                    [candidate, "-fsanitize=address,undefined,leak",
                     "-x", "ir", "-", "-o", str(probe)],
                    input=("define i32 @main() {\n"
                           "  %p = alloca i32\n"
                           "  %q = getelementptr inbounds nuw i32, ptr %p, i32 0\n"
                           "  store i32 0, ptr %q\n"
                           "  ret i32 0\n}\n"),
                    text=True, capture_output=True, timeout=60)
                if proc.returncode == 0 and probe.is_file():
                    run_proc = subprocess.run(
                        [str(probe)], text=True, capture_output=True,
                        timeout=60)
                    if run_proc.returncode == 0 and not run_proc.stderr:
                        clang = candidate
                        break
            assert clang, "working ASan clang is required for the std-process-io sanitizer run"
            inspected = runner.run([claw, "llvm", process_io])
            assert inspected.returncode == 0, (
                f"std-process-io claw llvm failed: "
                f"{inspected.stdout}{inspected.stderr}")
            program_ir = artifacts / "std-process-io.ll"
            program_ir.write_text(inspected.stdout, encoding="utf-8")
            combined = artifacts / "std-process-io.san.ll"
            combined.unlink(missing_ok=True)
            proc = runner.run([helper, "--whole-program-sanitizer",
                               program_ir, combined])
            assert proc.returncode == 0 and combined.is_file(), (
                f"std-process-io sanitizer IR failed: "
                f"{proc.stdout}{proc.stderr}")
            variant = artifacts / "std-process-io.san.exe"
            variant.unlink(missing_ok=True)
            proc = runner.run(
                [clang, "-Wno-override-module", "-O0",
                 "-fsanitize=address,undefined,leak",
                 "-fno-omit-frame-pointer", "-g", combined, "-o", variant])
            assert proc.returncode == 0 and variant.is_file(), (
                f"std-process-io sanitizer relink failed: "
                f"{proc.stdout}{proc.stderr}")
            run_scenario(variant, "invalid", {
                b"ASAN_OPTIONS": b"detect_leaks=1:halt_on_error=1",
                b"UBSAN_OPTIONS": b"halt_on_error=1:print_stacktrace=1"})
            run_scenario(variant, "valid", {
                b"ASAN_OPTIONS": b"detect_leaks=1:halt_on_error=1",
                b"UBSAN_OPTIONS": b"halt_on_error=1:print_stacktrace=1"})

        # std.io buffered streams (i70) controlled scenarios:
        # exact stdin/stdout/stderr bytes in debug and release
        # for read_text_line (multi-line, empty line, CRLF, lone CR
        # content, final line without newline, immediate EOF,
        # >8192-byte line, multibyte characters split across
        # the refill boundary, invalid UTF-8 consumed and
        # recovered, truncated UTF-8 at EOF), read_bytes
        # (binary exact, zero count, short only at EOF, counts
        # above the buffer), interleaved line/bytes order, and
        # the writer (ordering against println, explicit flush,
        # interior NUL, empty write, stderr, drop flush,
        # auto-flush and bypass above 8192, exactly-full
        # accumulation vs exactly-8192 bypass, closed
        # descriptors with the shared IoError codes). Selected
        # scenarios also run exact under the whole-program
        # ASan/UBSan/LSan merge, reusing the sanitizer clang
        # probed for std.process above.
        buffered = FIXTURES / "revise_std_io_buffered_native.cat"
        pattern = bytes(i % 251 for i in range(20000))
        buffered_scenarios = {
            "lines-multi": (
                "lines", b"alpha\n\nbeta\r\ngamma",
                b"line len=5 sum=518 text=alpha\n"
                b"line len=0 sum=0 text=\n"
                b"line len=4 sum=412 text=beta\n"
                b"line len=5 sum=515 text=gamma\n"
                b"line none\nline none\n", b""),
            "lines-empty": (
                "lines", b"", b"line none\nline none\n", b""),
            "lines-crlf": (
                "lines", b"\r\n\r\n",
                b"line len=0 sum=0 text=\n"
                b"line len=0 sum=0 text=\n"
                b"line none\nline none\n", b""),
            "lines-cr-content": (
                "lines", b"a\rb\nlast\r",
                b"line len=3 sum=208 text=a\rb\n"
                b"line len=5 sum=449 text=last\r\n"
                b"line none\nline none\n", b""),
            "lines-long": (
                "lines", b"a" * 20000 + b"\nshort\n",
                b"line len=20000 sum=1940000 text=" + b"a" * 20000
                + b"\nline len=5 sum=560 text=short\n"
                b"line none\nline none\n", b""),
            "lines-utf8-split-2byte": (
                "lines", b"a" * 8191 + "é".encode() + b"b\n",
                b"line len=8194 sum=794989 text=" + b"a" * 8191
                + "é".encode() + b"b\nline none\nline none\n", b""),
            "lines-utf8-split-4byte": (
                "lines", b"a" * 8190 + "\U0001f600".encode() + b"b\n",
                b"line len=8195 sum=795207 text=" + b"a" * 8190
                + "\U0001f600".encode() + b"b\nline none\nline none\n", b""),
            "lines-invalid": (
                "lines", b"s\xff\nok\n",
                b"line fail=invalid_utf8 kind=invalid_input\n"
                b"line len=2 sum=218 text=ok\n"
                b"line none\nline none\n", b""),
            "lines-invalid-split": (
                "lines", b"a" * 8191 + b"\xc3(\n",
                b"line fail=invalid_utf8 kind=invalid_input\n"
                b"line none\nline none\n", b""),
            "lines-invalid-truncated-eof": (
                "lines", b"abc\xc3",
                b"line fail=invalid_utf8 kind=invalid_input\n"
                b"line none\nline none\n", b""),
            "mixed": (
                "mixed", b"head\nXYZtail\n",
                b"line len=4 sum=402 text=head\n"
                b"mixed-bytes len=3 sum=267 first=88 last=90\n"
                b"line len=4 sum=426 text=tail\n"
                b"line none\n", b""),
            "bytes-small": (
                "bytes", b"A\x00\xffB\nC",
                b"b3 len=3 sum=320 first=65 last=255\n"
                b"b0 len=0 sum=0 first=-1 last=-1\n"
                b"b15000a len=3 sum=143 first=66 last=67\n"
                b"b15000b len=0 sum=0 first=-1 last=-1\n", b""),
            "bytes-large": (
                "bytes", pattern,
                b"b3 len=3 sum=3 first=0 last=2\n"
                b"b0 len=0 sum=0 first=-1 last=-1\n"
                b"b15000a len=15000 sum=1869843 first=3 last=193\n"
                b"b15000b len=4997 sum=623314 first=194 last=170\n",
                b""),
            "writer": (
                "writer", b"",
                b"before\nw-text=6\nmiddle\nbuf-a\nflush=ok\n"
                b"after-flush\nw-bytes=4\nw-empty=0\nend\nB\x00C\n",
                b"err-1\nerr-2\n"),
            "writer-big": (
                "writer-big", b"",
                b"marker-1\n" + b"x" * 5000 + b"marker-2\n"
                + b"y" * 5000 + b"z" * 9000
                + b"marker-3\nend\ntail\n", b""),
            "writer-exact": (
                "writer-exact", b"",
                b"a" * 8192 + b"bypass-marker\nexact-marker\n"
                + b"c" * 8192 + b"exact-end\nb\n", b""),
            "writer-assign": (
                "writer-assign", b"",
                b"one\nassign-marker\nassign-end\ntwo\n", b""),
            "boundary": (
                "boundary", b"a" * 8192 + b"\ntail\n",
                b"b8192 len=8192 sum=794624 first=97 last=97\n"
                b"line len=0 sum=0 text=\n"
                b"line len=4 sum=426 text=tail\n"
                b"line none\n", b""),
            "closed": (
                "closed", b"",
                b"line fail=read_failed(9) kind=other\n",
                b"flush-closed=write_failed(9) kind=other\n"
                b"drop-closed=ignored\n"),
        }
        def run_buffered(exe, name, extra_env=None):
            mode_name, stdin, want_out, want_err = \
                buffered_scenarios[name]
            full_env = {b"PATH": os.fsencode(os.environ.get("PATH", "")),
                        b"CAT_I70_MODE": mode_name.encode()}
            if extra_env:
                full_env.update(extra_env)
            proc = subprocess.run(
                [os.fsencode(exe)], input=stdin, env=full_env,
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                cwd=str(artifacts), timeout=60)
            got = (proc.returncode, proc.stdout, proc.stderr)
            want = (0, want_out, want_err)
            assert got == want, (
                f"std-io-buffered/{name} {exe} mismatch: {got!r} "
                f"expected {want!r}")
        for mode in ("debug", "release"):
            exe = artifacts / f"default-{mode}-std-io-buffered-native.exe"
            assert exe.is_file(), f"std-io-buffered {mode} binary missing"
            for name in buffered_scenarios:
                run_buffered(exe, name)
        if sys.platform.startswith("linux"):
            inspected = runner.run([claw, "llvm", buffered])
            assert inspected.returncode == 0, (
                f"std-io-buffered claw llvm failed: "
                f"{inspected.stdout}{inspected.stderr}")
            program_ir = artifacts / "std-io-buffered.ll"
            program_ir.write_text(inspected.stdout, encoding="utf-8")
            combined = artifacts / "std-io-buffered.san.ll"
            combined.unlink(missing_ok=True)
            proc = runner.run([helper, "--whole-program-sanitizer",
                               program_ir, combined])
            assert proc.returncode == 0 and combined.is_file(), (
                f"std-io-buffered sanitizer IR failed: "
                f"{proc.stdout}{proc.stderr}")
            variant = artifacts / "std-io-buffered.san.exe"
            variant.unlink(missing_ok=True)
            proc = runner.run(
                [clang, "-Wno-override-module", "-O0",
                 "-fsanitize=address,undefined,leak",
                 "-fno-omit-frame-pointer", "-g", combined, "-o", variant])
            assert proc.returncode == 0 and variant.is_file(), (
                f"std-io-buffered sanitizer relink failed: "
                f"{proc.stdout}{proc.stderr}")
            for name in ("lines-invalid", "lines-utf8-split-4byte",
                         "bytes-large", "writer", "writer-big",
                         "writer-exact", "closed"):
                run_buffered(variant, name, {
                    b"ASAN_OPTIONS": b"detect_leaks=1:halt_on_error=1",
                    b"UBSAN_OPTIONS":
                        b"halt_on_error=1:print_stacktrace=1"})

        # std.process exit (i72) in revise_std_path_fs_process_native.cat:
        # CAT_I72_MODE=exit prints one
        # line and terminates with status 7 in debug and
        # release; the line after `exit` in the fixture never
        # prints, proving the call does not return.
        for mode in ("debug", "release"):
            exe = artifacts / f"default-{mode}-std-path-fs-process-native.exe"
            assert exe.is_file(), f"std-path-fs-process {mode} binary missing"
            proc = subprocess.run(
                [os.fsencode(exe)],
                env={b"PATH": os.fsencode(os.environ.get("PATH", "")),
                     b"CAT_I72_MODE": b"exit"},
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                cwd=str(artifacts), timeout=60)
            got = (proc.returncode, proc.stdout, proc.stderr)
            want = (7, b"exiting\n", b"")
            assert got == want, (
                f"std-process-exit/{mode} mismatch: {got!r} "
                f"expected {want!r}")

        # std parity controlled form: non-ASCII argument and
        # environment value, CRLF stdin through the buffered
        # reader, binary stdout/stderr exact, and the exit
        # form (status 7), in debug and release. This exact
        # scenario is the Windows laptop evidence: stdout and
        # stderr byte-identical to the Linux run.
        parity_want_out = (
            "argc=3\narg[1]=h\u00e9llo\narg[2]=\U0001f600\n"
            "env=some:w\u00f6rld\ncwd-nonempty=true\n"
            "stdin-line=some:l\u00edne\n"
            "stdin-rest-len=3 sum=267\n"
            "create-dir=ok\n"
            "create-dir-again=create_dir_failed(17) "
            "kind=already_exists\n"
            "create-sub=ok\nwrite-binary=6\nsize=6\n"
            "close=ok\nappend-write=7\nappend-close=ok\n"
            "read-binary-len=13 sum=1214 first=65 nul=0 "
            "ff=255\nread-close=ok\n"
            "meta-size=13 file=true dir=false "
            "mtime-positive=true\n"
            "meta-nanos-in-range=true\n"
            "meta-dir-dir=true file=false\n"
            "exists-file=true\nis-file=true\n"
            "is-dir-file=false\nexists-through-file=false\n"
            "list-count=2\nlist-cafe=file\nlist-sub=dir\n"
            "list-dot=absent\n"
            "rename=ok\ndest-size=13\nexists-old=false\n"
            "missing=open_failed(2) kind=not_found\n"
            "meta-missing=stat_failed(2) kind=not_found\n"
            "meta-through=stat_failed(20) kind=other\n"
            "list-file=read_dir_failed(20) kind=other\n"
            "remove-dir-nonempty=remove_dir_failed(39) "
            "kind=other\n"
            "remove-file-dir=remove_failed(21) kind=other\n"
            "remove-dir-file=remove_dir_failed(20) "
            "kind=other\n"
            "rename-missing=rename_failed(2) kind=not_found\n"
            "truncate-dir=open_failed(21) kind=other\n"
            "read-dir-file=read_failed(21) kind=other\n"
        ).encode() + b"A\x00B\n" + (
            "stdout-binary=4\nstderr=9\n"
            "buffered-before-flush=9\nbuf-line\nflush=ok\n"
            "exists-after=false\n"
        ).encode()
        for mode in ("debug", "release"):
            exe = artifacts / f"default-{mode}-std-parity-native.exe"
            assert exe.is_file(), f"std-parity {mode} binary missing"
            proc = subprocess.run(
                [os.fsencode(exe), "h\u00e9llo".encode(),
                 "\U0001f600".encode()],
                input="l\u00edne\r\nXYZ".encode(),
                env={b"PATH": os.fsencode(os.environ.get("PATH", "")),
                     b"CAT_PARITY_NAME": "w\u00f6rld".encode()},
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                cwd=str(artifacts), timeout=60)
            got = (proc.returncode, proc.stdout, proc.stderr)
            want = (0, parity_want_out, b"err-line\n")
            assert got == want, (
                f"std-parity controlled/{mode} mismatch: {got!r} "
                f"expected {want!r}")
            proc = subprocess.run(
                [os.fsencode(exe)],
                env={b"PATH": os.fsencode(os.environ.get("PATH", "")),
                     b"CAT_PARITY_MODE": b"exit"},
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                cwd=str(artifacts), timeout=60)
            got = (proc.returncode, proc.stdout, proc.stderr)
            want = (7, b"exiting\n", b"")
            assert got == want, (
                f"std-parity exit/{mode} mismatch: {got!r} "
                f"expected {want!r}")

        # std.fs read_dir/metadata (i74) controlled trees:
        # cat-i74-ext holds a file, a directory, a symlink to
        # the file, and a dangling symlink (read_dir reports
        # both links as symlink, metadata follows the live
        # one and fails stat_failed(2) on the dangling one);
        # cat-i74-nonutf8 holds one entry whose name is not
        # valid UTF-8, which must fail the listing with
        # invalid_utf8. Both forms exact in debug and release;
        # the trees are removed afterwards either way.
        ext = artifacts / "cat-i74-ext"
        nonutf8 = artifacts / "cat-i74-nonutf8"
        for tree in (ext, nonutf8):
            if tree.exists():
                shutil.rmtree(tree)
        try:
            (ext / "sub").mkdir(parents=True)
            (ext / "good.txt").write_bytes(b"xyz")
            os.symlink("good.txt", ext / "link")
            os.symlink("missing-target", ext / "dangling")
            (ext / "old.txt").write_bytes(b"o")
            os.utime(ext / "old.txt",
                     ns=(-100250000000, -100250000000))
            nonutf8.mkdir()
            (nonutf8 / "good.txt").write_bytes(b"g")
            fd = os.open(os.fsencode(nonutf8) + b"/bad-\xff",
                         os.O_CREAT | os.O_WRONLY, 0o644)
            os.close(fd)
            for mode in ("debug", "release"):
                exe = (artifacts /
                       f"default-{mode}-std-fs-readdir-metadata-native.exe")
                assert exe.is_file(), (
                    f"std-fs-readdir-metadata {mode} binary missing")
                for form, want in (
                        ("links",
                         b"links-count=5\nlinks-file=file\n"
                         b"links-dir=dir\nlinks-link=symlink\n"
                         b"links-dangling=symlink\n"
                         b"links-meta-size=3 file=true\n"
                         b"links-old-sec=-101 nsec=750000000\n"
                         b"links-dangling-meta=stat_failed(2) "
                         b"kind=not_found\n"),
                        ("nonutf8",
                         b"nonutf8=invalid_utf8 "
                         b"kind=invalid_input\n")):
                    proc = subprocess.run(
                        [os.fsencode(exe)],
                        env={b"PATH": os.fsencode(
                                 os.environ.get("PATH", "")),
                             b"CAT_I74_MODE": form.encode()},
                        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                        cwd=str(artifacts), timeout=60)
                    got = (proc.returncode, proc.stdout, proc.stderr)
                    assert got == (0, want, b""), (
                        f"std-fs-readdir-{form}/{mode} mismatch: "
                        f"{got!r} expected {(0, want, b'')!r}")
        finally:
            for tree in (ext, nonutf8):
                if tree.exists():
                    shutil.rmtree(tree)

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
