#!/usr/bin/env python3
"""Malformed-input robustness regressions for `claw check`.

The compiler must never crash, hang, or flood output on damaged or
adversarial source: every case below must finish quickly with a
coded CAT diagnostic (or pass, for the legal recursive-generic
cases) and bounded output. Cases are generated in a temp directory
because several are thousands of tokens long.
"""
import os
import subprocess
import sys
import tempfile

CLAW = os.environ.get("CLAW_EXE")
if not CLAW or not os.access(CLAW, os.X_OK):
    print(f"missing compiler executable: {CLAW}", file=sys.stderr)
    sys.exit(1)

TIMEOUT = 10
CASES = 0


def check(label, source, expect_rc, expect_text=None, max_output=200_000):
    global CASES
    CASES += 1
    with tempfile.TemporaryDirectory() as td:
        path = os.path.join(td, "case.cat")
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(source)
        try:
            result = subprocess.run(
                [CLAW, "check", path], capture_output=True,
                timeout=TIMEOUT, cwd=td)
        except subprocess.TimeoutExpired:
            print(f"[robust/fail] {label}: timed out after {TIMEOUT}s",
                  file=sys.stderr)
            sys.exit(1)
    output = (result.stdout + result.stderr).decode("utf-8", "replace")
    if result.returncode != expect_rc:
        print(f"[robust/fail] {label}: rc={result.returncode}, "
              f"expected {expect_rc}\n{output[:2000]}", file=sys.stderr)
        sys.exit(1)
    if expect_text and expect_text not in output:
        print(f"[robust/fail] {label}: missing {expect_text!r}\n"
              f"{output[:2000]}", file=sys.stderr)
        sys.exit(1)
    if len(output) > max_output:
        print(f"[robust/fail] {label}: output {len(output)} bytes "
              f"exceeds {max_output}", file=sys.stderr)
        sys.exit(1)
    # The cap applies per diagnostic list (dead-code warnings,
    # semantic warnings, errors are printed as separate lists), so
    # the printed total stays within a few hundred, never thousands.
    diagnostics = output.count("error[") + output.count("warning[")
    if diagnostics > 303:
        print(f"[robust/fail] {label}: {diagnostics} diagnostics "
              f"printed, cap is 100 per list plus suppression notes",
              file=sys.stderr)
        sys.exit(1)
    print(f"[robust/pass] {label}")


MAIN = "fn main() -> Int32 {{ {} }}"

# An else-if chain recursed past the parser depth guard and
# segfaulted around 2000 branches.
check("deep else-if chain is rejected, not a crash",
      MAIN.format("if true { return 1 } else " * 2000 + "{ return 0 }"),
      1, "Source nesting is too deep")

# A call chain over a non-callable value re-analyzed the callee at
# every level: exponential time and duplicated diagnostics.
check("non-callable call chain terminates",
      MAIN.format("val a = 1 return a" + "()" * 60),
      1, "is not callable")
check("non-callable member call chain terminates",
      MAIN.format("val a = 1 return a" + ".b()" * 60),
      1)

# Growing generic recursion through an indirection is legal, but
# type-expansion validators unfolded it forever.
check("growing generic shape through Vec checks",
      "shape S[T] { x: Vec[S[Vec[T]]] }\n"
      + MAIN.format("val s: S[Int32] return 0"),
      0)
check("growing generic choice through Vec checks",
      "choice C[T] { node(Vec[C[Vec[T]]]), leaf }\n"
      + MAIN.format("val c: C[Int32] = leaf return 0"),
      0)
check("growing generic arena payload checks",
      "shape S[T] { x: Vec[S[Vec[T]]] }\n"
      + MAIN.format("val a: Arena[S[Int32]] return 0"),
      0)
check("growing generic Send bound checks",
      "shape S[T] { x: Vec[S[Vec[T]]] }\n"
      "fn f[T](v: T) -> Int32 with T: Send { return 0 }\n"
      "fn g(s: S[Int32]) -> Int32 { return f(s) }\n"
      + MAIN.format("return 0"),
      0)
check("growing generic anchor payload checks",
      "shape S[T] { x: Vec[S[Vec[T]]] }\n"
      + MAIN.format("val a: Anchor[S[Int32]] return 0"),
      0)
check("growing generic pool payload checks",
      "shape S[T] { x: Vec[S[Vec[T]]] }\n"
      + MAIN.format("val a: Pool[S[Int32], 4] return 0"),
      0)
# Pick over a growing generic choice: the owned-payload scan in
# ownership and MIR unfolded the instantiation forever.
check("pick over growing generic choice checks",
      "choice C[T] { node(Vec[C[Vec[T]]]), leaf(String) }\n"
      + MAIN.format(
          'val c: C[Int32] = leaf("x".to_string()) '
          "return pick c { node(v) { 1 } leaf(s) { 2 } }"),
      0)
# The direct (no-indirection) cycle stays a named layout error.
check("direct generic layout cycle is named",
      "shape S[T] { x: S[Vec[T]] }\n"
      + MAIN.format("val s: S[Int32] return 0"),
      1, "Owned type layout cycle")
# The mutual expanding form is named the same way, and a
# finite nested instantiation field is not a cycle at all:
# Wrap[Wrap[T]] expands to a Wrap[T] field and terminates.
check("mutual expanding generic layout cycle is named",
      "shape A[T] { b: B[Vec[T]] }\n"
      "shape B[T] { a: A[T] }\n"
      + MAIN.format("val v: Vec[A[Int32]] = vec[] return v.len() as Int32"),
      1, "A[T] -> B[Vec[T]] -> A[Vec[T]]")
check("finite nested generic field checks",
      "shape Wrap[T] { value: T }\n"
      "shape Holder { w: Wrap[Wrap[Wrap[Int32]]] }\n"
      + MAIN.format(
          "val h = Holder { w: Wrap { value: Wrap { value: Wrap { value: 5 } } } } "
          "return h.w.value.value.value"),
      0)

# Diagnostic floods: thousands of errors/warnings on one long line
# produced tens of megabytes (every diagnostic echoed the line).
check("error flood is capped with a suppression note",
      MAIN.format(" ".join(["x"] * 5000) + " return 0"),
      1, "further diagnostics suppressed")
check("warning flood is capped",
      "fn f(" + ",".join(f"a{i}: Int32" for i in range(2000))
      + ") -> Int32 { return 0 }\n" + MAIN.format("return 0"),
      0, "further diagnostics suppressed")
check("move chain diagnostics are bounded",
      MAIN.format("return " + "move " * 512 + "x"),
      1)

# Giant literals: arbitrary-precision conversion was quadratic and
# the diagnostic echoed the whole literal.
check("giant decimal literal is rejected quickly",
      MAIN.format("return " + "9" * 100_000),
      1, "does not fit", max_output=10_000)
check("giant hex literal is rejected quickly",
      MAIN.format("return 0x" + "f" * 100_000),
      1, "does not fit", max_output=10_000)
check("giant separated literal is rejected quickly",
      MAIN.format("return " + "1" + "_1" * 50_000),
      1, "does not fit", max_output=10_000)
check("giant negated literal is rejected quickly",
      MAIN.format("return -" + "9" * 50_000),
      1, "does not fit", max_output=10_000)
# Leading zeros are not significant: a long zero run still fits.
check("giant leading-zero literal still fits",
      MAIN.format("return " + "0" * 100_000 + "1"),
      0)

# Deeply nested finite generic instantiations are legal and
# must check in polynomial time: MIR place classification
# evaluated its recursive call three times per type
# parameter (3^depth), and the fn-containment / plain-copy /
# drop / contract walks re-walked the same subterm through
# both the type argument and the substituted field (2^depth),
# so depth 16 took tens of seconds and depth 17+ hung.
def _nest(depth, name, inner="Int32"):
    result = inner
    for _ in range(depth):
        result = f"{name}[{result}]"
    return result


def _wrap_literal(depth):
    result = "1"
    for _ in range(depth):
        result = f"Wrap{{value: {result}}}"
    return result


check("deep nested Wrap annotation and literal check",
      "shape Wrap[T] { value: T }\n"
      + MAIN.format(
          f"val w: {_nest(32, 'Wrap')} = {_wrap_literal(32)} "
          f"return w{'.value' * 32}"),
      0)
check("deep nested Pair copy Show Send check",
      "@derive(Show)\nshape Pair[T] { a: T\n b: T }\n"
      "fn send_it[T](v: T) -> Int32 with T: Send { return 1 }\n"
      f"fn take(w: {_nest(32, 'Pair')}) -> Int32 "
      "{ println(w.show()) val x = w return send_it(x) }\n"
      + MAIN.format("return 0"),
      0)
# The implicit-claim resolution behind a derived Show
# synthesizes one dispatch term per field; identical
# field terms must deduplicate or a branching shape
# expands 2^depth (3^depth for Triple) terms and the
# Pair case above times out (integrasi44 CI, both
# builds). The f-string, generic-bound, and derived
# Hash routes reach the same resolution.
check("deep nested Triple Show checks",
      "@derive(Show)\nshape Triple[T] { a: T\n b: T\n c: T }\n"
      f"fn take(w: {_nest(24, 'Triple')}) -> Int32 "
      "{ println(w.show()) return 1 }\n"
      + MAIN.format("return 0"),
      0)
check("deep nested Pair f-string Show checks",
      "@derive(Show)\nshape Pair[T] { a: T\n b: T }\n"
      f"fn take(w: {_nest(32, 'Pair')}) -> Int32 "
      '{ println(f"{w}") return 1 }\n'
      + MAIN.format("return 0"),
      0)
check("deep nested Pair generic Show checks",
      "@derive(Show)\nshape Pair[T] { a: T\n b: T }\n"
      "fn show_it[T](v: T) -> Int32 with T: Show "
      "{ println(v.show()) return 1 }\n"
      f"fn take(w: {_nest(32, 'Pair')}) -> Int32 "
      "{ return show_it(w) }\n"
      + MAIN.format("return 0"),
      0)
check("deep nested Pair derived Hash checks",
      "@derive(Hash, Equal)\nshape Pair[T] { a: T\n b: T }\n"
      f"fn take(w: {_nest(32, 'Pair')}) -> Int32 "
      "{ println(w.hash()) return 1 }\n"
      + MAIN.format("return 0"),
      0)
check("deep nested choice pick checks",
      "choice C[T] { node(T), leaf }\n"
      f"fn take(w: {_nest(32, 'C')}) -> Int32 "
      "{ return pick w { node(x) { 1 } leaf { 2 } } }\n"
      + MAIN.format("return 0"),
      0)
check("deep nested Pair static Pool checks",
      "shape Pair[T] { a: T\n b: T }\n"
      f"static pool: Pool[{_nest(32, 'Pair')}, 2] = "
      f"Pool[{_nest(32, 'Pair')}, 2].new()\n"
      + MAIN.format("return 0"),
      0)
# Past the source nesting limit the rejection is named and
# immediate, never a hang.
check("extreme nested generic type is rejected by name",
      "shape Wrap[T] { value: T }\n"
      f"fn take(w: {_nest(1000, 'Wrap')}) -> Int32 {{ return 1 }}\n"
      + MAIN.format("return 0"),
      1, "Source nesting is too deep")

# Depth-guard consistency (integrasi33): programs inside
# the parser guards (nesting 256, binary/postfix chains
# 512) must check identically in every build mode. The
# monolithic -O0 frames of the semantic/ownership/MIR
# walkers segfaulted these at depth ~64-100 in Debug and
# no-LLVM builds while Release accepted them (property
# fuzz mutate-7/117/228: a 128-deep unary minus chain).
# Each legal case below is inside the guards and must
# pass; each over-limit case must reject by name.
check("deep unary chain inside guard checks",
      MAIN.format("return " + "-" * 200 + "1"), 0)
check("unary chain past guard is named",
      MAIN.format("return " + "-" * 300 + "1"),
      1, "Source nesting is too deep")
check("long binary chain inside guard checks",
      MAIN.format("return " + "+".join(["1"] * 401)), 0)
check("binary chain past guard is named",
      MAIN.format("return " + "+".join(["1"] * 601)),
      1, "Expression chain is too long")
check("long postfix field chain inside guard checks",
      "shape Wrap[T] { value: T }\n"
      + MAIN.format(
          f"val w: {_nest(60, 'Wrap')} = {_wrap_literal(60)} "
          f"return w{'.value' * 60}"),
      0)
check("combined unary and postfix depth checks",
      "shape Wrap[T] { value: T }\n"
      + MAIN.format(
          f"val w: {_nest(60, 'Wrap')} = {_wrap_literal(60)} "
          f"return {'-' * 100}w{'.value' * 60}"),
      0)
check("deep nested call argument checks",
      "fn f(x: Int32) -> Int32 { return x }\n"
      + MAIN.format("return " + "f(" * 100 + "1" + ")" * 100), 0)
check("deep else-if chain checks",
      MAIN.format("if false { return 1 } else " * 200
                  + "{ return 0 }"), 0)
check("deep nested if checks",
      MAIN.format("if true { " * 80 + "return 1 " + "} " * 80
                  + "return 0"), 0)
check("deep nested f-string checks",
      MAIN.format('val s = ' + 'f"{' * 100 + '"x"' + '}"' * 100
                  + " return 0"), 0)
# Nested loops/scans: the claim/provenance two-pass and
# the MIR dataflow used to multiply work per nesting
# level (loop depth 24 and scan depth 64 hung check).
check("deep nested loop checks",
      MAIN.format("loop true { " * 32 + "stop " + "} " * 32
                  + "return 0"), 0)
check("nested loop assigning outer binding checks",
      MAIN.format("var c = true " + "loop c { " * 16
                  + "c = false " + "} " * 16 + "return 0"), 0)
check("deep nested scan checks",
      MAIN.format("scan x over vec[1] { " * 32 + "println(x) "
                  + "} " * 32 + "return 0"), 0)
# Nested scans/loops that each rebind a carrier: the
# back-edge token list grew per pass (a fresh token id for
# the same guard), so the ownership second pass re-ran
# every level -- exponential (depth 12 seconds, depth 16
# hung). The guard-set comparison removes the exponential
# re-run; deep nesting stays superlinear, not linear.
# Integrasi35 indexed the guard/token comparisons and
# memoized the flow-proof crossings, so depth 128 is
# the locked-in floor here (depth 200 measured ~0.7 s
# CPU in Release check).
check("nested scan rebinding carriers checks",
      "fn main() -> Int32 { var a = vec[1, 2] "
      + "".join(f"var s{i} = a.span() " for i in range(128))
      + "".join(f"scan x{i} over [1] {{ s{i} = a.span() "
                for i in range(128))
      + "println(s0[0]) " + "} " * 128
      + "".join(f"println(s{i}[0]) " for i in range(128))
      + "return 0 }", 0)
check("nested loop rebinding carriers checks",
      "fn main() -> Int32 { var a = vec[1, 2] var c = true "
      + "".join(f"var s{i} = a.span() " for i in range(128))
      + "".join(f"loop c {{ s{i} = a.span() c = false "
                for i in range(128))
      + "println(s0[0]) " + "} " * 128
      + "".join(f"println(s{i}[0]) " for i in range(128))
      + "return 0 }", 0)
# Deep must-enter scans: the MIR borrow gate's string-set
# liveness and per-question ancestor DFS were cubic in
# nesting depth (depth 200 seconds in check). Bitset
# liveness/ancestors, dataflow-ordered worklists, and
# shared copy-on-write provenance states keep the same
# equations far cheaper; still superlinear in depth.
check("deep must-enter scan checks",
      MAIN.format("scan x over [1] { " * 200 + "println(x) "
                  + "} " * 200 + "return 0"), 0)
check("deep must-enter scan carriers live checks",
      "fn main() -> Int32 { var a = vec[1, 2] "
      + "".join(f"val s{i} = a.span() " for i in range(128))
      + "".join(f"scan x{i} over [1] {{ " for i in range(128))
      + "println(s0[0]) " + "} " * 128
      + "".join(f"println(s{i}[0]) " for i in range(128))
      + "return 0 }", 0)
check("deep nested pick checks",
      "choice C { a(Int32), b }\n"
      + MAIN.format(
          "val c: C = a(1) return "
          + "pick c { a(x) { " * 64 + "x" + " } b { 0 } }" * 64),
      0)
# Declaration-chain expansion is bounded by name at 128.
check("shape declaration chain inside limit checks",
      "".join(f"shape S{i} {{ x: S{i + 1} }}\n" for i in range(100))
      + "shape S100 { x: String }\n"
      + MAIN.format("val s: S0 return 0"), 0)
check("shape declaration chain past limit is named",
      "".join(f"shape S{i} {{ x: S{i + 1} }}\n" for i in range(200))
      + "shape S200 { x: String }\n"
      + MAIN.format("val s: S0 return 0"),
      1, "nested too deeply")


def check_import_chain(label, depth, expect_rc, expect_text=None):
    global CASES
    CASES += 1
    with tempfile.TemporaryDirectory() as td:
        with open(os.path.join(td, "claw.toml"), "w") as fh:
            fh.write('[project]\nname = "p"\nversion = "0.1.0"\n'
                     'edition = "0.3"\nentry = "main.cat"\n\n'
                     '[dependencies]\n')
        with open(os.path.join(td, "main.cat"), "w") as fh:
            fh.write("import work.m0.{ f0 }\n"
                     "fn main() -> Int32 { return f0() }\n")
        for i in range(depth):
            with open(os.path.join(td, f"m{i}.cat"), "w") as fh:
                if i + 1 < depth:
                    fh.write(f"import work.m{i + 1}.{{ f{i + 1} }}\n"
                             f"share fn f{i}() -> Int32 "
                             f"{{ return f{i + 1}() }}\n")
                else:
                    fh.write(f"share fn f{i}() -> Int32 "
                             "{ return 1 }\n")
        try:
            result = subprocess.run(
                [CLAW, "check", td], capture_output=True,
                timeout=TIMEOUT, cwd=td)
        except subprocess.TimeoutExpired:
            print(f"[robust/fail] {label}: timed out",
                  file=sys.stderr)
            sys.exit(1)
    output = (result.stdout + result.stderr).decode(
        "utf-8", "replace")
    if result.returncode != expect_rc or (
            expect_text and expect_text not in output):
        print(f"[robust/fail] {label}: rc={result.returncode}, "
              f"expected {expect_rc}\n{output[:2000]}",
              file=sys.stderr)
        sys.exit(1)
    print(f"[robust/pass] {label}")


# Import chains load recursively; depth is bounded by
# name (512), module count is not.
check_import_chain("import chain inside limit checks", 100, 0)
check_import_chain("import chain past limit is named", 600, 1,
                   "Module import chain is too deep")

print(f"robustness: {CASES} cases passed")
