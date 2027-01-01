#!/usr/bin/env python3
"""Diagnostic quality: span points at the offending token and a
`= help:` tutor line names the legal fix, for the common semantic
error classes. Exact line/column/caret assertions (not substrings
alone) so a span regression to the keyword or receiver fails here.
Accept/reject behaviour is unchanged: every case below was already
rejected (or warned) before, with the same CAT code.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

# name, source, expect_failure, header substring, (line, column, caret) or None,
# help substring or None, forbidden substring or None
CASES = [
    ("bind_mismatch",
     'fn main() {\n    val x: Int32 = "hello"\n    println(x)\n}\n', True,
     "error[CAT0101]: Initializer type mismatch for 'x': expected Int32, got Str.",
     (2, 20, 7), "make this value `Int32`, or change the declared type of 'x'", None),
    ("return_mismatch",
     'fn f() -> Int32 {\n    return "hello"\n}\nfn main() { println(f()) }\n', True,
     "Return type mismatch in function 'f': expected Int32, got Str.",
     (2, 12, 7), "change the return type of 'f'", None),
    ("assign_mismatch",
     'fn main() {\n    var x: Int32 = 1\n    x = "hello"\n    println(x)\n}\n', True,
     "Assigned value type mismatch for 'x': expected Int32, got Str.",
     (3, 9, 7), "make this value `Int32`", None),
    ("unknown_field",
     "shape Point { x: Int32, y: Int32 }\nfn main() {\n"
     "    val p = Point { x: 1, y: 2 }\n    println(p.z)\n}\n", True,
     "error[CAT0103]: Unknown field 'z' on type Point",
     (4, 15, 1), "'Point' has fields 'x' and 'y'", None),
    ("unknown_method",
     'fn main() {\n    val s: String = "hi".to_string()\n    println(s.frobnicate())\n}\n', True,
     "error[CAT0103]: Type 'String' does not provide method 'frobnicate'.",
     (3, 15, 10), "walk the bytes explicitly with `scan byte over text", None),
    ("undef_typo",
     "fn main() {\n    val count: Int32 = 3\n    println(cont)\n}\n", True,
     "Undefined variable: cont.",
     (3, 13, 4), "did you mean 'count'?", None),
    ("undef_fn",
     "fn main() {\n    println(nosuchfn(1))\n}\n", True,
     "Undefined variable: nosuchfn.",
     (2, 13, 8), "a variable must be declared with `val` or `var`", None),
    ("arg_count",
     "fn add(a: Int32, b: Int32) -> Int32 { return a + b }\n"
     "fn main() {\n    println(add(1))\n}\n", True,
     "Call to 'add' expects 2 arguments, got 1.",
     (3, 13, 3), "'add' takes (Int32, Int32); pass exactly 2 arguments", None),
    ("arg_type",
     'fn add(a: Int32, b: Int32) -> Int32 { return a + b }\n'
     'fn main() {\n    println(add(1, "x"))\n}\n', True,
     "Call argument type mismatch: expected Int32, got Str.",
     (3, 20, 3), "make this value `Int32`, or change the parameter type", None),
    ("duplicate_fn",
     "fn f() -> Int32 { return 1 }\nfn f() -> Int32 { return 2 }\n"
     "fn main() { println(f()) }\n", True,
     "Duplicate declaration: f.",
     (2, 4, 1), "already declared in this module", None),
    ("shape_lowercase",
     "shape point { x: Int32 }\nfn main() { println(1) }\n", True,
     "Type name 'point' must start with an uppercase letter.",
     (1, 7, 5), "rename it to 'Point'", None),
    ("fn_uppercase",
     "fn Helper() -> Int32 { return 1 }\nfn main() { println(Helper()) }\n", True,
     "Function name 'Helper' must start with a lowercase letter.",
     (1, 4, 6), "rename it to 'helper'", None),
    ("unknown_annotation",
     "@frobnicate\nfn main() { println(1) }\n", True,
     "Unknown annotation '@frobnicate'.",
     (1, 1, 11), "check the spelling, or remove the annotation", None),
    ("dead_fn",
     "fn helper() -> Int32 { return 1 }\nfn main() { println(1) }\n", False,
     "warning[CAT0301]: unused private function 'helper'",
     (1, 4, 6), "remove it, call it from reachable code", None),
    ("unused_val",
     "fn main() {\n    val unused_thing: Int32 = 1\n    println(2)\n}\n", False,
     "warning[CAT0301]: unused variable 'unused_thing'",
     (2, 9, 12), "rename it to exactly '_'", None),
    ("unused_shape",
     "shape Unused { x: Int32 }\nfn main() { println(1) }\n", False,
     "warning[CAT0301]: unused private shape 'Unused'",
     (1, 7, 6), "remove it, use it from reachable code", None),
    ("must_use",
     "fn maybe_val() -> Maybe[Int32] { return Some(1) }\n"
     "fn main() {\n    maybe_val()\n    println(1)\n}\n", True,
     "Unused Maybe[Int32] value.",
     (3, 5, 9), "handle it with `try` or `pick`", None),
    ("borrow_conflict",
     "fn main() {\n    var x: Int32 = 1\n    val a = ref x\n"
     "    val b = ref mut x\n    println(a)\n    println(b)\n}\n", True,
     "is still borrowed.",
     None, "take the views one at a time", None),
    ("literal_overflow",
     "fn main() {\n    val x: Int32 = 99999999999999999999\n    println(x)\n}\n", True,
     "Integer literal '99999999999999999999' does not fit target type Int32.",
     (2, 20, 20), "`Int32` holds -2147483648 to 2147483647", None),
    ("negative_uint",
     "fn main() {\n    val x: UInt32 = -1\n    println(x)\n}\n", True,
     "Integer literal '-1' does not fit target type UInt32.",
     (2, 21, 2), "`UInt32` holds 0 to 4294967295", None),
    ("shape_unknown_field",
     "shape Point { x: Int32, y: Int32 }\nfn main() {\n"
     "    val p = Point { x: 1, y: 2, z: 3 }\n    println(p.x)\n}\n", True,
     "Unknown field 'z' in shape literal 'Point'.",
     None, "'Point' has fields 'x' and 'y'", None),
    ("shape_missing_field",
     "shape Point { x: Int32, y: Int32 }\nfn main() {\n"
     "    val p = Point { x: 1 }\n    println(p.x)\n}\n", True,
     "Missing field 'y' in shape literal 'Point'.",
     None, "add 'y: Int32' to the literal", None),
    ("condition_type",
     "fn main() {\n    if 1 { println(1) }\n}\n", True,
     "'if' condition must be Bool, got integer literal.",
     (2, 8, 1), "write a comparison such as `x > 0`", None),
    ("binary_mismatch",
     'fn main() {\n    val x = 1 + "a"\n    println(x)\n}\n', True,
     "Incompatible arithmetic operands: integer literal and Str",
     (2, 17, 3), "both operands of '+' must have the same type", None),
    ("unknown_variant",
     "choice Color { red green }\nfn main() {\n"
     "    val c: Color = blue\n    println(1)\n}\n", True,
     "Unknown choice variant 'blue' for type 'Color'.",
     None, "'Color' has variants 'red' and 'green'", None),
    ("branch_mismatch",
     'fn main() {\n    val selected = if true {\n        1\n'
     '    } else {\n        "text"\n    }\n    println(selected)\n}\n', True,
     "Incompatible branch types in if expression: Int32 and Str.",
     (5, 9, 6), "every branch of a value if expression must produce the same type", None),
    # No removed spelling is special-cased (ratified design decision, 2026-12-23):
    # a word outside the keyword vocabulary is an ordinary
    # identifier, so an undefined one gets the generic tutor, and
    # an unknown method on text/Vec gets the generic receiver
    # tutor without naming any removed method as a feature.
    ("undefined_ordinary_name_generic_tutor",
     "fn main() {\n    hold x = 1\n    println(x)\n}\n", True,
     "Undefined variable: hold",
     None, "a variable must be declared with `val` or `var`", None),
    ("unknown_text_method_generic_tutor",
     'fn main() {\n    val s: String = "hi".to_string()\n    println(s.byte_at(0))\n}\n', True,
     "error[CAT0103]: Type 'String' does not provide method 'byte_at'",
     (3, 15, 7), "walk the bytes explicitly with `scan byte over text",
     "methods come from the receiver type"),
    ("unknown_vec_method_generic_tutor",
     "fn main() {\n    var values = vec[1, 2, 3]\n"
     "    println(values.slice(0, 2))\n}\n", True,
     "error[CAT0103]: Type 'Vec' does not provide method 'slice'.",
     (3, 20, 5), "values.try_span(start, end)", "Cat has no"),
    ("unknown_vec_method_same_tutor",
     "fn main() {\n    var values = vec[1, 2, 3]\n"
     "    println(values.frobnicate())\n}\n", True,
     "error[CAT0103]: Type 'Vec' does not provide method 'frobnicate'.",
     (3, 20, 10), "values.try_span(start, end)", "Cat has no"),
    # A bare case name with no expected type is a declared
    # case, not an undefined variable (integration batch 22): name the
    # choice, tutor annotating the binding, and never cascade
    # into "Undefined variable" -- including when the expected
    # choice type itself was already rejected as a borrowed
    # carrier.
    ("bare_variant_no_expected",
     "choice Color { red, green, blue }\n"
     "fn main() {\n    val color = green\n    println(1)\n}\n", True,
     "error[CAT0116]: `green` is a case of choice `Color`, not a variable",
     (3, 17, 5), "annotate the binding, for example `val value: Color = green`",
     "Undefined variable"),
    ("bare_variant_ambiguous",
     "choice A { none, some(Int32) }\nchoice B { none, other }\n"
     "fn main() {\n    val value = none\n    println(1)\n}\n", True,
     "`none` is a case of choices `A` and `B`, not a variable",
     (4, 17, 4), "annotate the binding with the choice you mean",
     "Undefined variable"),
    ("bare_variant_case_miss",
     "fn main() {\n    val value = none\n    println(1)\n}\n", True,
     "did you mean `None`, a case of choice `Maybe`",
     (2, 17, 4), "Cases are case-sensitive",
     "Undefined variable"),
    ("choice_carrier_generic_span_no_cascade",
     "choice W[T] { none, some(T) }\n"
     "fn main() -> Int32 {\n"
     "    var values: Vec[Int32] = vec[1, 2]\n"
     "    var held: W[Span[Int32]] = some(values.span())\n"
     "    held = none\n"
     "    values.push(3)\n"
     "    return values.len()\n}\n", True,
     "error[CAT0114]: Type `W[Span[Int32]]` cannot store a borrowed view",
     None, "use `String` for owned text",
     "Undefined variable"),
    # Bare-case sibling/generic inference (integration batch 23): a
    # sibling-determined mismatch names both sides (CAT0101),
    # and a generic argument with no binder keeps the single
    # CAT0116 root error without a cannot-infer cascade.
    ("bare_case_sibling_mismatch",
     "choice Color { red, green, blue }\n"
     "choice Shape { none, other }\n"
     "fn make_shape() -> Shape { return other }\n"
     "fn main() {\n    val flag = true\n"
     "    val value = if flag { make_shape() } else { green }\n"
     "    println(1)\n}\n", True,
     "error[CAT0101]: `green` is a case of choice `Color`, but the "
     "other branches produce `Shape`",
     None, "make this branch produce `Shape` (its cases are `none`, `other`)",
     "Undefined variable"),
    ("bare_case_generic_no_binder",
     "choice Color { red, green, blue }\n"
     "fn identity[T](value: T) -> T { return value }\n"
     "fn main() {\n    val color = identity(green)\n"
     "    println(1)\n}\n", True,
     "error[CAT0116]: `identity(...)` is constructed where the "
     "expected type is known",
     None, "annotate the binding, for example "
     "`val value: Color = identity(...)`",
     "CAT0117"),
    # Integration batch 28 diagnostic slice: typo tutors, println help,
    # syntax tutors, precise spans, one-root-one-error, dead
    # code cascade suppression, and variant-use dead code.
    ("lenght_typo_str",
     'fn main() {\n    val text: Str = "hello"\n'
     '    println(text.lenght())\n}\n', True,
     "error[CAT0103]: Type 'Str' does not provide method 'lenght'.",
     (3, 18, 6), "did you mean `len()`?", "byte-position"),
    ("lenght_typo_string",
     'fn main() {\n    val s: String = "hi".to_string()\n'
     '    println(s.lenght())\n}\n', True,
     "error[CAT0103]: Type 'String' does not provide method 'lenght'.",
     (3, 15, 6), "did you mean `len()`?", "byte-position"),
    ("println_derive_show",
     "@derive(Show)\nshape Point { x: Int32, y: Int32 }\n"
     "fn main() {\n    val p = Point { x: 1, y: 2 }\n"
     "    println(p)\n}\n", True,
     "error[CAT0101]: Builtin 'println' cannot print value of type Point.",
     (5, 13, 1), "print its text with `println(value.show())`", None),
    ("println_maybe",
     "fn main() {\n    val m: Maybe[Int32] = Some(3)\n"
     "    println(m)\n}\n", True,
     "cannot print value of type Maybe[Int32].",
     (3, 13, 1), "handle the `Maybe` first", None),
    ("println_vec",
     "fn main() {\n    var values = vec[1, 2, 3]\n"
     "    println(values)\n}\n", True,
     "cannot print value of type Vec[Int32].",
     (3, 13, 6), "scan item over values", None),
    ("semicolon_tutor",
     "fn main() {\n    val x = 1;\n    println(x)\n}\n", True,
     "error[CAT0002]: Unexpected token in source.",
     (2, 14, 1), "Cat has no semicolons", None),
    ("missing_brace_tutor",
     "fn main() {\n    println(1)\n", True,
     "error[CAT0002]: Expected '}' to end block.",
     (2, 14, 1), "never closed; add the missing `}`", None),
    ("rust_pick_arrow",
     "choice Signal { ready, done(Int32) }\nfn main() {\n"
     "    val s: Signal = done(42)\n"
     "    pick s { ready => println(0), done(v) => println(v) }\n}\n",
     True,
     "error[CAT0002]: Expected '{' to start pick branch block.",
     (4, 20, 2), "a `pick` branch is a pattern followed directly",
     "Unexpected token at top level"),
    ("duplicate_var_span",
     "fn main() {\n    val answer = 1\n    val answer = 2\n"
     "    println(answer)\n}\n", True,
     "error[CAT0105]: Duplicate variable declaration: answer.",
     (3, 9, 6), "rename one of them", "CAT0301"),
    ("main_signature_span",
     "fn main(count: Int32) -> Bool {\n    return true\n}\n", True,
     "`main` must take no parameters and return Unit or Int32.",
     (1, 4, 4), "move inputs into a helper function", "CAT0301"),
    ("map_str_one_error",
     "fn main() {\n    var counts: Map[Str, Int32] = map{}\n"
     "    println(counts.len())\n}\n", True,
     "error[CAT0114]: Type `Map[Str, Int32]` cannot store a borrowed view",
     (2, 17, 3), "use `String` for owned text",
     "stores a borrowed view inside another"),
    ("map_str_default_one_error",
     "fn main() {\n"
     "    var counts: Map[Str, Int32] = Map[Str, Int32].default()\n"
     "    println(counts.len())\n}\n", True,
     "error[CAT0114]: Type `Map[Str, Int32]` cannot store a borrowed view",
     (2, 17, 3), "use `String` for owned text",
     "stores a borrowed view inside another"),
    ("cascade_dead_code_suppressed",
     "shape Point { x: Int32, y: Int32 }\nfn main() {\n"
     "    val answer = 1\n    val p = Point { x: 1, y: 2 }\n"
     "    println(answr + p.z)\n}\n", True,
     "error[CAT0102]: Undefined variable: answr.",
     (5, 13, 5), "did you mean 'answer'?", "CAT0301"),
    ("dead_pick_variant_is_used",
     "choice Signal { ready, done(Int32) }\n"
     "fn main() -> Int32 {\n    val s: Signal = done(42)\n"
     "    pick s { ready { println(0) } done(v) { println(v) } }\n"
     "    return 0\n}\n", False,
     "Check passed", None, None, "CAT0301"),
    ("dead_is_variant_is_used",
     "choice Signal { ready, done(Int32) }\n"
     "fn main() -> Int32 {\n    val s: Signal = done(42)\n"
     "    if s is ready { println(0) } else { println(1) }\n"
     "    return 0\n}\n", False,
     "Check passed", None, None, "CAT0301"),
    ("dead_unmentioned_variant",
     "choice Signal { ready, done(Int32), extra }\n"
     "fn main() -> Int32 {\n    val s: Signal = done(42)\n"
     "    pick s { ready { println(0) } done(v) { println(v) } "
     "_ { println(9) } }\n    return 0\n}\n", False,
     "warning[CAT0301]: variant 'extra' of choice 'Signal' is never used",
     (1, 37, 5), "remove the variant", "variant 'ready'"),
    # external review round 2: an unused parameter IS dead code (CAT0301
    # warning in every profile); CLI.md once claimed otherwise. The only
    # discard spelling is exactly `_`.
    ("unused_parameter_reported",
     "fn helper(other: Int32, pid: Int32) -> Int32 {\n"
     "    return other\n}\nfn main() {\n"
     "    println(helper(1, 2))\n}\n", False,
     "warning[CAT0301]: unused parameter 'pid': its value is never read.",
     (1, 25, 3), "rename it to exactly '_' if it is intentionally unused",
     "_pid"),
    ("underscore_parameter_tutor",
     "fn helper(_other: Int32) -> Int32 {\n    return 1\n}\n"
     "fn main() {\n    println(helper(1))\n}\n", True,
     "error[CAT0111]: Parameter name '_other' must start with a "
     "lowercase letter.",
     (1, 11, 6),
     "rename it to 'other' if the value is used, or to exactly '_'",
     "rename it to '_other'"),
    ("dash_parameters_clean",
     "fn helper(_: Int32, _: Int32) -> Int32 {\n    return 1\n}\n"
     "fn main() {\n    println(helper(1, 2))\n}\n", False,
     "Check passed", None, None, "CAT0301"),
    # external review round 2: writing a slot through get_mut/try_get_mut is a
    # use of the carrier, even with no read back through it.
    ("getmut_write_only_used",
     "fn main() {\n    var arena = Arena[Int32].new()\n"
     "    val id = arena.alloc(1)\n"
     "    val cell = arena.get_mut(id)\n    cell = 2\n"
     "    println(arena.get(id))\n}\n", False,
     "Check passed", None, None, "CAT0301"),
    ("trygetmut_pick_write_used",
     "fn main() {\n    var arena = Arena[Int32].new()\n"
     "    val id = arena.alloc(1)\n"
     "    pick arena.try_get_mut(id) {\n"
     "        Ok(cell) { cell = 2 }\n"
     "        Fail(_) { println(0) }\n    }\n"
     "    println(arena.get(id))\n}\n", False,
     "Check passed", None, None, "CAT0301"),
    ("try_getmut_write_used",
     "fn update(arena: ref mut Arena[Int32], id: Id[Int32]) "
     "-> Result[Unit, ArenaError] {\n"
     "    val cell = try arena.try_get_mut(id)\n    cell = 2\n"
     "    return Ok(())\n}\nfn main() {\n"
     "    var arena = Arena[Int32].new()\n"
     "    val id = arena.alloc(1)\n"
     "    pick update(ref mut arena, id) {\n"
     "        Ok(_) { println(arena.get(id)) }\n"
     "        Fail(_) { println(0) }\n    }\n}\n", False,
     "Check passed", None, None, "CAT0301"),
    # A plain write-only variable is still dead code: only a
    # carrier write is a use.
    ("writeonly_plain_var_reported",
     "fn main() {\n    var x = 1\n    x = 2\n"
     "    println(0)\n}\n", False,
     "warning[CAT0301]: unused variable 'x': its value is never read.",
     (2, 9, 1), "rename it to exactly '_'", None),
    # Vec element mutation (integration batch 28): the owner is `var`,
    # so the diagnostic names the `.span()` element-borrow rule
    # and the mutable-span form, never "not `val`".
    ("vec_element_push_span_tutor",
     "fn main() {\n"
     "    var outer: Vec[Vec[Int32]] = vec[vec[1]]\n"
     "    outer[0].push(2)\n"
     "    println(outer[0].len())\n}\n", True,
     "error[CAT0112]: `push` cannot borrow a Vec element directly "
     "for mutation; Vec elements are borrowed through `.span()` first.",
     (3, 5, 5), "var elements = owner.span(0, owner.len())",
     "not `val`"),
    # Pool carrier payload (integration batch 30): a pattern binding
    # over a borrowed payload has no var/ref mut spelling, so
    # the tutor names the bound-carrier replacement instead.
    ("pool_pattern_binding_tutor",
     "fn main() -> Int32 {\n"
     "    var pool: Pool[Maybe[String], 2] = Pool[Maybe[String], 2].new()\n"
     "    val id = pool.alloc(Some(\"aa\".to_string()))\n"
     "    pick pool.get_mut(id) {\n"
     "        Some(text) { text = \"bb\".to_string() }\n"
     "        None { println(\"none\") }\n    }\n"
     "    return 0\n}\n", True,
     "error[CAT0112]: Cannot assign to immutable binding: text.",
     (5, 22, 4), "val cell = pool.get_mut(id)",
     "declare it `ref mut` at the source"),
    # Direct get_mut assignment over a Maybe payload tutors
    # the bound carrier whole-payload replacement that works,
    # never that replacing the whole payload is unsupported.
    ("pool_get_mut_maybe_assign_tutor",
     "fn main() -> Int32 {\n"
     "    var pool: Pool[Maybe[String], 2] = Pool[Maybe[String], 2].new()\n"
     "    val id = pool.alloc(Some(\"aa\".to_string()))\n"
     "    pool.get_mut(id) = Some(\"bb\".to_string())\n"
     "    return 0\n}\n", True,
     "error[CAT0112]: Cannot assign directly to the result of `get_mut(...)`.",
     (4, 5, 4), "replace the whole payload with `cell = value`",
     "not supported"),
    # Map.get_mut (ratified design decision, 2026-12-26): Set has no get_mut
    # because the element is the key; the tutor names the
    # hash reason, never a typo suggestion toward `get()`.
    ("set_get_mut_tutor",
     "fn main() {\n    var values = set(1, 2)\n"
     "    val one: Int32 = 1\n"
     "    println(values.get_mut(ref one))\n}\n", True,
     "error[CAT0103]: Type 'Set' does not provide method 'get_mut'.",
     (4, 20, 7), "the element is the key",
     "did you mean"),
    # Direct assignment through Map.get_mut stays rejected
    # (separate undecided surface) tutoring the pick form.
    ("map_get_mut_direct_assign_tutor",
     "fn main() {\n    var table = map{1: 10}\n"
     "    val key: Int32 = 1\n"
     "    table.get_mut(ref key) = 99\n}\n", True,
     "error[CAT0112]: Cannot assign directly to the result of "
     "`get_mut(...)`: it returns `Maybe[ref mut Int32]`",
     (4, 5, 5), "pick table.get_mut(ref key) { Some(cell) { cell = value }",
     "Cannot assign to a call result"),
    # A ref mut lookup key is rejected by name: only the
    # returned value borrow is mutable, the key is read-only.
    ("map_get_mut_ref_mut_key_tutor",
     "fn main() {\n    var table = map{1: 10}\n"
     "    var key: Int32 = 1\n"
     "    pick table.get_mut(ref mut key) {\n"
     "        Some(value) { value = 99 }\n"
     "        None { println(0) }\n    }\n}\n", True,
     "error[CAT0101]: `get_mut` takes the key as `ref Int32`, "
     "not `ref mut`",
     (4, 24, 3), "only the returned value borrow is `ref mut`",
     "lifetime"),
    ("valid_control",
     "fn main() {\n    val count: Int32 = 3\n    println(count)\n}\n", False,
     "Check passed",
     None, None, "error["),
]


# Workspace cases (integration batch 28): import/module-member spans and
# did-you-mean. name, files, header, (line, column, caret), help
MATH = "share fn double(value: Int32) -> Int32 {\n    return value * 2\n}\n"
MANIFEST = ('[project]\nname = "diagqual"\nversion = "0.1.0"\n'
            'edition = "0.3"\nentry = "main.cat"\n\n[dependencies]\n')
WORKSPACE_CASES = [
    ("import_module_typo",
     {"main.cat": "import src.maths\nfn main() {\n    println(1)\n}\n",
      "src/math.cat": MATH,
      "claw.toml": MANIFEST},
     "Unable to resolve imported module 'src.maths'.",
     (1, 8, 9), "did you mean `import src.math`?"),
    ("import_item_typo",
     {"main.cat": "import src.math.{ doubl }\nfn main() {\n"
                  "    println(doubl(21))\n}\n",
      "src/math.cat": MATH,
      "claw.toml": MANIFEST},
     "Module 'src.math' does not share item 'doubl'.",
     (1, 19, 5), "did you mean 'double'?"),
    ("module_member_typo",
     {"main.cat": "import src.math as math_ops\nfn main() {\n"
                  "    println(math_ops.doubl(21))\n}\n",
      "src/math.cat": MATH,
      "claw.toml": MANIFEST},
     "error[CAT0110]: Module 'math_ops' does not expose callable "
     "member 'doubl'.",
     (3, 22, 5), "did you mean `math_ops.double(...)`?"),
]


def main() -> int:
    compiler = str(Path(sys.argv[1]).resolve())
    env = dict(os.environ, NO_COLOR="1")
    failures = []
    with tempfile.TemporaryDirectory(prefix="claw-diagqual-") as temporary:
        root = Path(temporary)
        for name, source, expect_failure, header, span, help_text, forbidden in CASES:
            path = root / f"{name}.cat"
            path.write_text(source, encoding="utf-8")
            result = subprocess.run(
                [compiler, "check", str(path)], capture_output=True, text=True,
                encoding="utf-8", env=env, timeout=30, check=False)
            out = result.stdout + result.stderr
            problems = []
            if expect_failure and result.returncode == 0:
                problems.append("expected failure, check passed")
            if not expect_failure and result.returncode != 0:
                problems.append(f"expected success, rc={result.returncode}")
            if header not in out:
                problems.append(f"missing header {header!r}")
            if span is not None:
                line, column, caret = span
                if f"{name}.cat:{line}:{column}" not in out:
                    problems.append(f"missing span {line}:{column}")
                caret_lines = [m.group(1) for ln in out.splitlines()
                               for m in [re.search(r"\|\s*(\^+)\s*$", ln)] if m]
                if not any(len(ln) == caret for ln in caret_lines):
                    problems.append(
                        f"no caret of length {caret} in {caret_lines!r}")
            if help_text is not None and f"= help: " not in out:
                problems.append("no = help: line")
            if help_text is not None and help_text not in out:
                problems.append(f"missing help {help_text!r}")
            if forbidden is not None and forbidden in out:
                problems.append(f"forbidden text present {forbidden!r}")
            if name.startswith("map_str") and \
                    out.count("error[CAT0114]") != 1:
                problems.append(
                    f"expected exactly one CAT0114, got "
                    f"{out.count('error[CAT0114]')}")
            if "lifetime" in out.lower():
                problems.append("diagnostic mentions lifetime")
            if problems:
                failures.append(f"{name}: " + "; ".join(problems) + f"\n{out}")
        for name, files, header, span, help_text in WORKSPACE_CASES:
            case_root = root / name
            for relative, source in files.items():
                target = case_root / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(source, encoding="utf-8")
            result = subprocess.run(
                [compiler, "check", str(case_root / "main.cat")],
                capture_output=True, text=True, encoding="utf-8",
                env=env, timeout=30, check=False)
            out = result.stdout + result.stderr
            problems = []
            if result.returncode == 0:
                problems.append("expected failure, check passed")
            if header not in out:
                problems.append(f"missing header {header!r}")
            line, column, caret = span
            if f"main.cat:{line}:{column}" not in out:
                problems.append(f"missing span {line}:{column}")
            caret_lines = [m.group(1) for ln in out.splitlines()
                           for m in [re.search(r"\|\s*(\^+)\s*$", ln)] if m]
            if not any(len(ln) == caret for ln in caret_lines):
                problems.append(
                    f"no caret of length {caret} in {caret_lines!r}")
            if help_text not in out:
                problems.append(f"missing help {help_text!r}")
            if "lifetime" in out.lower():
                problems.append("diagnostic mentions lifetime")
            if problems:
                failures.append(f"{name}: " + "; ".join(problems) + f"\n{out}")
    if failures:
        print("\n\n".join(failures), file=sys.stderr)
        return 1
    print(f"diagnostic-quality: {len(CASES) + len(WORKSPACE_CASES)} cases passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
