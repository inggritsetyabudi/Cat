#!/usr/bin/env python3
"""Mechanical text-vs-direct divergence probe (legacy retirement Fase 0).

Enumerates every form the text path accepts but the product default
(``llvm-direct-lld``, no flag) rejects, over two corpora:

- every ``*.cat`` fixture under ``tests/`` and ``examples/`` (workspace
  module files are skipped except the ``main.cat`` entry;
  fixtures without ``fn main`` and fixtures ``claw check`` rejects cannot build
  on any backend, because all backends share the frontend, so they are
  counted and skipped), and
- generated boundary forms (``boundary_cases`` below): container
  element types x receiver positions, Array widths, Range widths,
  statics, payloads, generics. This includes the two forms the
  2026-12-15 maturity pass named as known divergences,
  ``Span[Float64]`` indexing (``boundary:span-param-index-Float64``)
  and ``Vec.len`` on a parameter (``boundary:vec-*-param-len-*``).

Verdicts per case:

- MATCH       default and llvm-object (text) build and run identically
- DIVERGENCE  default rejects, llvm-object and/or legacy clang builds
              and runs -- the exact list Fase 1 must close or decide
- ALL-FAIL    check passes but every backend rejects (staged boundary)
- REVERSE / RUN-MISMATCH  default builds but text disagrees -- a bug,
              never allowed

The divergence list is pinned in ``EXPECTED_DIVERGENCES`` with its
Fase 1 classification (close-in-direct / reject-in-sema /
escalate-Setya; the same table lives in docs/compiler/STATUS.md).
The probe fails when a divergence appears that is not pinned, when a
pinned divergence closes (update the pin and STATUS together), or on
any REVERSE/RUN-MISMATCH. When the default builds, only llvm-object
is compared: a legacy-clang-only disagreement with an agreeing
default+text pair is a legacy bug, not a retirement blocker. When
the default rejects, both text paths (llvm-object and clang) are
tried, because Fase 3 removes the clang path and Fase 4 would remove
the text emitter; either one accepting is a divergence.

Frontend-first seed (Setya, 2026-12-19): the probe also guards the
syntax-form inventory (docs/compiler/syntax-form-inventory.md).
Every AST node kind and every keyword token in the parser's own
vocabulary must be mentioned there with a per-form status
(accepted+validated / honestly rejected / not yet tracked), so a
new syntax form cannot land untracked. Divergence resolution is
framed in sema/HIR/MIR/LIR terms: a form those layers accept but
the direct backend cannot lower yet is a lowering gap to close in
direct, never a reason to reject the form in sema.
"""
from __future__ import annotations

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import re
import resource
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]

# Pinned divergences: case name -> Fase 1 classification.
# Regenerate by running this probe; it prints the exact list.
# Fase 1 (2026-12-19) closed all eight Fase 0 divergences (nested field
# reads through a borrowed aggregate) in direct admission/builder; the
# pinned list is now empty and any new divergence fails this probe.
EXPECTED_DIVERGENCES: dict[str, str] = {}

PLAIN_SCALARS = [
    ("Bool", "true", "false"), ("Char", "'a'", "'b'"),
    ("Int8", "1", "2"), ("Int16", "1", "2"), ("Int32", "1", "2"),
    ("Int64", "1", "2"), ("Int128", "1", "2"),
    ("UInt8", "1", "2"), ("UInt16", "1", "2"), ("UInt32", "1", "2"),
    ("UInt64", "1", "2"), ("UInt128", "1", "2"),
    ("USize", "1", "2"), ("Float32", "1.5", "2.5"),
    ("Float64", "1.5", "2.5"),
]


def boundary_cases():
    c: dict[str, str] = {}
    for t, a, b in PLAIN_SCALARS:
        c[f"span-param-index-{t}"] = f"""
fn probe(view: Span[{t}]) -> {t} {{ return view[1] }}
fn main() -> Int32 {{
    val values: Vec[{t}] = vec[{a}, {b}]
    println(probe(values.span()))
    return 0
}}"""
        c[f"span-param-len-{t}"] = f"""
fn probe(view: Span[{t}]) -> USize {{ return view.len() }}
fn main() -> Int32 {{
    val values: Vec[{t}] = vec[{a}, {b}]
    println(probe(values.span()))
    return 0
}}"""
        c[f"vec-ref-param-len-{t}"] = f"""
fn probe(values: ref Vec[{t}]) -> USize {{ return values.len() }}
fn main() -> Int32 {{
    val values: Vec[{t}] = vec[{a}, {b}]
    println(probe(ref values))
    return 0
}}"""
        c[f"vec-owned-param-len-{t}"] = f"""
fn probe(values: Vec[{t}]) -> USize {{ return values.len() }}
fn main() -> Int32 {{
    println(probe(vec[{a}, {b}]))
    return 0
}}"""
        c[f"vec-ref-param-index-{t}"] = f"""
fn probe(values: ref Vec[{t}]) -> {t} {{ return values[1] }}
fn main() -> Int32 {{
    val values: Vec[{t}] = vec[{a}, {b}]
    println(probe(ref values))
    return 0
}}"""
        c[f"array-local-{t}"] = f"""
fn main() -> Int32 {{
    var values: Array[{t}, 2] = [{a}, {b}]
    println(values[1])
    return 0
}}"""
        c[f"array-param-{t}"] = f"""
fn probe(values: Array[{t}, 2]) -> {t} {{ return values[1] }}
fn main() -> Int32 {{
    val values: Array[{t}, 2] = [{a}, {b}]
    println(probe(values))
    return 0
}}"""
        c[f"array-span-{t}"] = f"""
fn main() -> Int32 {{
    var values: Array[{t}, 2] = [{a}, {b}]
    val borrowed: ref Array[{t}, 2] = ref values
    println(borrowed.span()[1])
    return 0
}}"""
        c[f"static-{t}"] = f"""
static value: {t} = {a}
fn main() -> Int32 {{ println(value)
    return 0 }}"""
    # receiver positions for Vec[Int32] / Span / Str / String
    c["vec-len-temporary"] = """
fn make() -> Vec[Int32] { return vec[1, 2, 3] }
fn main() -> Int32 { println(make().len())
    return 0 }"""
    c["vec-index-temporary"] = """
fn make() -> Vec[Int32] { return vec[1, 2, 3] }
fn main() -> Int32 { println(make()[1])
    return 0 }"""
    c["vec-capacity-ref-param"] = """
fn probe(values: ref Vec[Int32]) -> USize { return values.capacity() }
fn main() -> Int32 { val v = vec[1, 2]
    println(probe(ref v))
    return 0 }"""
    c["vec-is-empty-ref-mut-param"] = """
fn probe(values: ref mut Vec[Int32]) -> Bool { return values.is_empty() }
fn main() -> Int32 { var v = vec[1]
    println(probe(ref mut v))
    return 0 }"""
    c["vec-push-field"] = """
shape Bag { items: Vec[Int32] }
fn main() -> Int32 {
    var bag = Bag { items: vec[1] }
    bag.items.push(2)
    println(bag.items.len())
    println(bag.items[1])
    return 0
}"""
    c["vec-pop-ref-mut-param"] = """
fn probe(values: ref mut Vec[Int32]) -> Int32 {
    val last = values.pop()
    pick last { Some(v) { return v } None { return -1 } }
}
fn main() -> Int32 { var v = vec[1, 2]
    println(probe(ref mut v))
    println(v.len())
    return 0 }"""
    c["span-store-ref-mut-param"] = """
fn probe(view: ref mut Span[Int32]) { view[0] = 9 }
fn main() -> Int32 {
    var values = vec[1, 2]
    var view: Span[Int32] = values.span()
    probe(ref mut view)
    println(values[0])
    return 0
}"""
    c["span-scan-param"] = """
fn probe(view: Span[Int32]) -> Int32 {
    var total: Int32 = 0
    scan item over view { total += item }
    return total
}
fn main() -> Int32 { val v = vec[1, 2, 3]
    println(probe(v.span()))
    return 0 }"""
    c["str-methods-param"] = """
fn probe(text: ref Str) -> Bool { return text.starts_with("he") }
fn main() -> Int32 { val s: Str = "hello"
    println(probe(ref s))
    return 0 }"""
    c["str-len-temporary"] = """
fn make() -> Str { return "hello" }
fn main() -> Int32 { println(make().len())
    return 0 }"""
    c["string-len-param"] = """
fn probe(text: ref String) -> USize { return text.len() }
fn main() -> Int32 { val s = String.from("hello")
    println(probe(ref s))
    return 0 }"""
    c["string-capacity-local"] = """
fn main() -> Int32 { val s = String.from("hello")
    println(s.capacity())
    return 0 }"""
    c["string-field-len"] = """
shape Holder { text: String }
fn main() -> Int32 { val h = Holder { text: String.from("hello") }
    println(h.text.len())
    return 0 }"""
    for t in ["Int8","Int16","Int32","Int64","Int128","UInt8","UInt16","UInt32","UInt64","UInt128","USize","Char"]:
        lo,hi=("'a'","'c'") if t=="Char" else ("1","3")
        c[f"range-scan-{t}"] = f"""
fn main() -> Int32 {{
    var total: Int32 = 0
    scan item over {lo}..{hi} {{ total += 1 }}
    println(total)
    return 0
}}"""
        c[f"range-contains-{t}"] = f"""
fn main() -> Int32 {{
    val r: Range[{t}] = {lo}..{hi}
    println({lo} in r)
    return 0
}}"""
    # payloads / aggregates
    c["tuple-vec"] = """
fn main() -> Int32 { val pair = (vec[1, 2], 3)
    println(pair.0.len())
    println(pair.1)
    return 0 }"""
    c["shape-span-field"] = """
shape Holder { view: Span[Int32] }
fn main() -> Int32 { val v = vec[1, 2]
    val h = Holder { view: v.span() }
    println(h.view[1])
    return 0 }"""
    c["choice-vec-payload"] = """
choice Wrap {
    items(Vec[Int32])
    empty
}
fn main() -> Int32 {
    val w: Wrap = items(vec[1, 2])
    pick w { items(items) { println(items.len()) } empty { println(0) } }
    return 0
}"""
    c["maybe-span"] = """
fn main() -> Int32 {
    val v = vec[1, 2]
    val m: Maybe[Span[Int32]] = Some(v.span())
    pick m { Some(view) { println(view[1]) } None { println(0) } }
    return 0
}"""
    c["result-vec"] = """
fn make(flag: Bool) -> Result[Vec[Int32], String] {
    if flag { return Ok(vec[1, 2]) }
    return Fail(String.from("no"))
}
fn main() -> Int32 {
    val r = make(true)
    pick r { Ok(items) { println(items.len()) } Fail(e) { println(e.as_str()) } }
    return 0
}"""
    c["anchor-vec-len"] = """
fn main() -> Int32 { val a = Anchor.new(vec[1, 2])
    println(a.get().len())
    return 0 }"""
    c["anchor-shape-field"] = """
shape Point { x: Int32 }
fn main() -> Int32 { val a = Anchor.new(Point { x: 7 })
    println(a.get().x)
    return 0 }"""
    c["generic-shape-vec"] = """
shape Box[T] { value: T }
fn main() -> Int32 { val b: Box[Vec[Int32]] = Box { value: vec[1, 2] }
    println(b.value.len())
    return 0 }"""
    c["generic-shape-string"] = """
shape Box[T] { value: T }
fn main() -> Int32 { val b: Box[String] = Box { value: String.from("hi") }
    println(b.value.len())
    return 0 }"""
    c["generic-fn"] = """
fn identity[T](value: T) -> T { return value }
fn main() -> Int32 { println(identity(42))
    return 0 }"""
    c["arena-vec-payload"] = """
fn main() -> Int32 {
    var arena: Arena[Vec[Int32]] = Arena[Vec[Int32]].new()
    val id = arena.alloc(vec[1, 2])
    println(arena.get(id).len())
    return 0
}"""
    c["arena-string-payload"] = """
fn main() -> Int32 {
    var arena: Arena[String] = Arena[String].new()
    val id = arena.alloc(String.from("hi"))
    println(arena.get(id).len())
    return 0
}"""
    c["float32-ops"] = """
fn main() -> Int32 { val a: Float32 = 1.5
    val b: Float32 = 2.5
    println(a * b)
    println(a < b)
    return 0 }"""
    c["int128-divmod"] = """
fn main() -> Int32 { val a: Int128 = 100
    println(a / 3)
    println(a % 3)
    return 0 }"""
    c["cast-float-int"] = """
fn main() -> Int32 { val a: Float64 = 3.7
    println(a as Int32)
    val b: Int32 = 3
    println(b as Float64)
    return 0 }"""
    c["ref-return-shape-field"] = """
shape Point { x: Int32 }
fn get_x(p: ref Point) -> ref Int32 { return ref p.x }
fn main() -> Int32 { val p = Point { x: 7 }
    println(get_x(ref p))
    return 0 }"""
    # Borrowed-aggregate projections: the one corpus divergence found
    # by this probe lives here, so probe the neighbourhood, not only
    # the fixture that exposed it.
    c["ref-nested-string-clone"] = """
shape Pair { left: String, right: String }
shape Outer { inner: Pair, tail: String }
fn extract(value: ref Outer) -> String {
    return value.inner.left.clone()
}
fn main() -> Int32 {
    val source = Outer { inner: Pair { left: String.from("left"), right: String.from("right") }, tail: String.from("tail") }
    val taken = extract(ref source)
    println(taken.as_str())
    return 0
}"""
    c["ref-shape-string-clone"] = """
shape Holder { text: String }
fn extract(value: ref Holder) -> String { return value.text.clone() }
fn main() -> Int32 {
    val holder = Holder { text: String.from("hi") }
    val taken = extract(ref holder)
    println(taken.as_str())
    return 0
}"""
    c["ref-nested-scalar-read"] = """
shape Pair { left: Int32, right: Int32 }
shape Outer { inner: Pair, tail: Int32 }
fn extract(value: ref Outer) -> Int32 { return value.inner.left }
fn main() -> Int32 {
    val source = Outer { inner: Pair { left: 7, right: 8 }, tail: 9 }
    println(extract(ref source))
    return 0
}"""
    c["ref-nested-string-as-str"] = """
shape Pair { left: String, right: String }
shape Outer { inner: Pair, tail: String }
fn show(value: ref Outer) { println(value.inner.left.as_str()) }
fn main() -> Int32 {
    val source = Outer { inner: Pair { left: String.from("left"), right: String.from("right") }, tail: String.from("tail") }
    show(ref source)
    return 0
}"""
    c["ref-shape-vec-len"] = """
shape Bag { items: Vec[Int32] }
fn count(value: ref Bag) -> USize { return value.items.len() }
fn main() -> Int32 {
    val bag = Bag { items: vec[1, 2, 3] }
    println(count(ref bag))
    return 0
}"""
    c["ref-nested-vec-index"] = """
shape Bag { items: Vec[Int32] }
shape Outer { bag: Bag, tail: Int32 }
fn second(value: ref Outer) -> Int32 { return value.bag.items[1] }
fn main() -> Int32 {
    val source = Outer { bag: Bag { items: vec[10, 20] }, tail: 9 }
    println(second(ref source))
    return 0
}"""
    c["ref-mut-nested-write"] = """
shape Pair { left: Int32, right: Int32 }
shape Outer { inner: Pair, tail: Int32 }
fn bump(value: ref mut Outer) { value.inner.left += 1 }
fn main() -> Int32 {
    var source = Outer { inner: Pair { left: 7, right: 8 }, tail: 9 }
    bump(ref mut source)
    println(source.inner.left)
    return 0
}"""
    c["local-nested-string-clone"] = """
shape Pair { left: String, right: String }
shape Outer { inner: Pair, tail: String }
fn main() -> Int32 {
    val source = Outer { inner: Pair { left: String.from("left"), right: String.from("right") }, tail: String.from("tail") }
    val taken = source.inner.left.clone()
    println(taken.as_str())
    return 0
}"""
    c["anchor-nested-string-clone"] = """
shape Pair { left: String, right: String }
fn main() -> Int32 {
    val anchor = Anchor.new(Pair { left: String.from("left"), right: String.from("right") })
    val taken = anchor.get().left.clone()
    println(taken.as_str())
    return 0
}"""
    c["arena-shape-field"] = """
shape Point { x: Int32 }
fn main() -> Int32 {
    var arena: Arena[Point] = Arena[Point].new()
    val id = arena.alloc(Point { x: 7 })
    println(arena.get(id).x)
    return 0
}"""
    c["scan-field-vec"] = """
shape Bag { items: Vec[Int32] }
fn main() -> Int32 {
    val bag = Bag { items: vec[1, 2, 3] }
    var total: Int32 = 0
    scan item over bag.items { total += item }
    println(total)
    return 0
}"""
    c["scan-temporary-vec"] = """
fn make() -> Vec[Int32] { return vec[1, 2, 3] }
fn main() -> Int32 {
    var total: Int32 = 0
    scan item over make() { total += item }
    println(total)
    return 0
}"""
    c["ref-nested3-scalar-read"] = """
shape Inner { value: Int32 }
shape Middle { inner: Inner }
shape Outer { middle: Middle }
fn extract(value: ref Outer) -> Int32 { return value.middle.inner.value }
fn main() -> Int32 {
    val source = Outer { middle: Middle { inner: Inner { value: 7 } } }
    println(extract(ref source))
    return 0
}"""
    c["ref-mut-nested-scalar-read"] = """
shape Pair { left: Int32, right: Int32 }
shape Outer { inner: Pair, tail: Int32 }
fn extract(value: ref mut Outer) -> Int32 { return value.inner.left }
fn main() -> Int32 {
    var source = Outer { inner: Pair { left: 7, right: 8 }, tail: 9 }
    println(extract(ref mut source))
    return 0
}"""
    c["owned-param-nested-scalar-read"] = """
shape Pair { left: Int32, right: Int32 }
shape Outer { inner: Pair, tail: Int32 }
fn extract(value: Outer) -> Int32 { return value.inner.left }
fn main() -> Int32 {
    val source = Outer { inner: Pair { left: 7, right: 8 }, tail: 9 }
    println(extract(source))
    return 0
}"""
    c["local-ref-nested-scalar-read"] = """
shape Pair { left: Int32, right: Int32 }
shape Outer { inner: Pair, tail: Int32 }
fn main() -> Int32 {
    val source = Outer { inner: Pair { left: 7, right: 8 }, tail: 9 }
    val borrowed: ref Outer = ref source
    println(borrowed.inner.left)
    return 0
}"""
    c["ref-nested-method-call"] = """
shape Pair { left: Int32, right: Int32 }
shape Outer { inner: Pair, tail: Int32 }
implements Pair {
    fn total(self: ref) -> Int32 { return self.left + self.right }
}
fn extract(value: ref Outer) -> Int32 { return value.inner.total() }
fn main() -> Int32 {
    val source = Outer { inner: Pair { left: 7, right: 8 }, tail: 9 }
    println(extract(ref source))
    return 0
}"""
    c["tuple-one-element"] = """
fn main() -> Int32 {
    val pair = (7,)
    println(pair.0)
    return 0
}"""
    return c


def no_core() -> None:
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))


def run(argv: list[str], cwd: Path, timeout: int) -> tuple[int, str, str]:
    try:
        result = subprocess.run(
            argv, cwd=str(cwd), shell=False, timeout=timeout, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, preexec_fn=no_core)
        return result.returncode, result.stdout, result.stderr
    except subprocess.TimeoutExpired:
        return -999, "", "TIMEOUT"


def build_and_run(claw: Path, source: Path, work: Path, name: str,
                  flag: str | None) -> tuple[str, int, str, str]:
    exe = work / (name + ".exe")
    if exe.exists():
        exe.unlink()
    argv = [str(claw), "build"] + ([flag] if flag else []) + [str(source), str(exe)]
    rc, out, err = run(argv, work, 90)
    if rc != 0:
        tail = (out + err).strip().splitlines()
        detail = next(
            (line for line in reversed(tail)
             if "unsupported" in line or "admission" in line),
            tail[-1] if tail else "")
        return "FAIL", rc, "", detail
    rrc, rout, rerr = run([str(exe)], work, 10)
    return "OK", rrc, rout, rerr


def probe_one(claw: Path, artifacts: Path,
              item: tuple[str, Path]) -> tuple[str, str, str]:
    name, source = item
    work = artifacts / name.replace("/", "__").replace(":", "_")
    work.mkdir(parents=True, exist_ok=True)
    if not re.search(r"\bfn\s+main\s*\(", source.read_text(errors="replace")):
        return name, "NO-MAIN", ""
    rc, _, _ = run([str(claw), "check", str(source)], work, 30)
    if rc != 0:
        return name, "CHECK-REJECT", ""
    default = build_and_run(claw, source, work, "default", None)
    if default[0] == "OK":
        text = build_and_run(claw, source, work, "object",
                             "--native-backend=llvm-object")
        if text[0] == "OK":
            if default[1:] == text[1:]:
                return name, "MATCH", f"exit={default[1]}"
            return name, "RUN-MISMATCH", json.dumps(
                {"default": default[1:], "object": text[1:]})
        legacy = build_and_run(claw, source, work, "clang",
                               "--native-backend=clang")
        return name, "REVERSE", json.dumps(
            {"object": text[3], "clang": legacy[0]})
    text = build_and_run(claw, source, work, "object",
                         "--native-backend=llvm-object")
    legacy = build_and_run(claw, source, work, "clang",
                           "--native-backend=clang")
    if text[0] == "OK" or legacy[0] == "OK":
        return name, "DIVERGENCE", json.dumps({
            "default": default[3], "object": text[0], "clang": legacy[0]})
    return name, "ALL-FAIL", json.dumps(
        {"default": default[3], "object": text[3], "clang": legacy[3]})


def corpus_items(artifacts: Path) -> list[tuple[str, Path]]:
    items: list[tuple[str, Path]] = []
    for base in ("tests", "examples"):
        for path in sorted((ROOT / base).rglob("*.cat")):
            if not path.is_file():
                continue
            ancestor = path.parent
            in_workspace = False
            while ancestor != ROOT and ROOT in ancestor.parents:
                if (ancestor / "claw.toml").exists():
                    in_workspace = True
                    break
                ancestor = ancestor.parent
            if in_workspace and path.name != "main.cat":
                continue
            items.append((str(path.relative_to(ROOT)), path))
    boundary_dir = artifacts / "boundary-src"
    boundary_dir.mkdir(parents=True, exist_ok=True)
    for name, source in sorted(boundary_cases().items()):
        path = boundary_dir / (name + ".cat")
        path.write_text(source.strip() + "\n")
        items.append((f"boundary:{name}", path))
    return items


def inventory_gaps() -> list[str]:
    """AST node kinds / keywords missing from the syntax inventory."""
    inventory = (ROOT / "docs/compiler/syntax-form-inventory.md").read_text()
    ast = (ROOT / "compiler/frontend/ast/ast.h").read_text()
    lexer = (ROOT / "compiler/frontend/lexer/lexer.h").read_text()
    nodes = re.findall(
        r"struct (\w+) : public (?:Expr|Stmt|Decl|AstNode)\b", ast)
    nodes += re.findall(r"enum class (\w+)", ast)
    keywords = re.findall(r"\bKw(\w+)\b", lexer)
    gaps = [name for name in nodes if name not in inventory]
    # Keyword tokens are inventoried by their source spelling.
    spellings = {
        "Fn": "fn", "Val": "val", "Var": "var", "Return": "return",
        "If": "if", "Else": "else", "Loop": "loop", "Scan": "scan",
        "Stop": "stop", "Skip": "skip", "Shape": "shape",
        "Choice": "choice", "View": "view", "Scope": "scope",
        "Import": "import", "Share": "share", "Super": "super",
        "As": "as", "Over": "over", "Fail": "fail", "Pick": "pick",
        "Raw": "raw", "And": "and", "Or": "or", "Not": "not",
        "In": "in", "Ref": "ref", "Mut": "mut", "Try": "try",
        "Foreign": "foreign", "Static": "static",
        "Contract": "contract", "Implements": "implements",
        "With": "with", "Self": "self", "True": "true",
        "False": "false", "Is": "is",
    }
    for keyword in keywords:
        spelling = spellings.get(keyword)
        if spelling is None:
            gaps.append(f"Kw{keyword} (no spelling registered in probe)")
        elif f"`{spelling}`" not in inventory:
            gaps.append(f"Kw{keyword} (`{spelling}`)")
    return gaps


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler", required=True, type=Path)
    parser.add_argument("--artifacts", required=True, type=Path)
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    claw = args.compiler.resolve()
    args.artifacts.mkdir(parents=True, exist_ok=True)
    cases = boundary_cases()
    # The two historically known divergences must stay in the probe
    # even after they close, so a regression reappears here.
    assert "span-param-index-Float64" in cases
    assert any(name.startswith("vec-") and "-param-len-" in name
               for name in cases)
    gaps = inventory_gaps()
    if gaps:
        print("syntax forms missing from "
              "docs/compiler/syntax-form-inventory.md (classify each "
              f"accepted+validated / honestly rejected / gap): {gaps}",
              file=sys.stderr)
        return 1
    print("INVENTORY syntax-form inventory covers every AST node "
          "kind and keyword")
    items = corpus_items(args.artifacts)
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        results = list(pool.map(
            lambda item: probe_one(claw, args.artifacts, item), items))
    counts = Counter(verdict for _, verdict, _ in results)
    divergences = {name: detail for name, verdict, detail in results
                   if verdict == "DIVERGENCE"}
    failures = [(name, verdict, detail) for name, verdict, detail in results
                if verdict in ("REVERSE", "RUN-MISMATCH")]
    for name, verdict, detail in results:
        if verdict not in ("MATCH", "CHECK-REJECT", "NO-MAIN"):
            print(f"{verdict:12s} {name}  {detail}")
    print("SUMMARY " + " ".join(
        f"{key}={counts.get(key, 0)}"
        for key in ("MATCH", "DIVERGENCE", "ALL-FAIL", "CHECK-REJECT",
                    "NO-MAIN", "REVERSE", "RUN-MISMATCH"))
        + f" total={len(results)}")
    unexpected = sorted(set(divergences) - set(EXPECTED_DIVERGENCES))
    closed = sorted(set(EXPECTED_DIVERGENCES) - set(divergences))
    if unexpected:
        print("unpinned divergences (classify and pin them, and update "
              f"docs/compiler/STATUS.md): {unexpected}", file=sys.stderr)
    if closed:
        print("pinned divergences no longer diverge (remove the pin and "
              f"update docs/compiler/STATUS.md): {closed}", file=sys.stderr)
    if failures:
        print(f"reverse/mismatch failures: {failures}", file=sys.stderr)
    return 1 if unexpected or closed or failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
