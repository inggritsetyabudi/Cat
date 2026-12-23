#!/usr/bin/env python3
"""Deterministic property/fuzz gate for the Cat compiler.

This is the gate form of evidence class 6 in
docs/design/memory-safety-invariants.md. It is *not* a
coverage-guided fuzzing campaign: every case is generated from a
fixed seed (default 20261223) so a failure reproduces byte-for-byte
with the same command, and the case count is sized to finish inside
a CI job. Families:

- valid    structured programs (ownership/move/drop, borrow/span,
           definite assignment, choice payloads, boundary
           arithmetic/indexing) with an exact expected stdout.
           Property: an accepted program runs to completion with
           exactly that output and no stderr.
- reject   structured dangerous programs (use after move, double
           move, live borrow across mutation, use before definite
           assignment, move out of a container, non-exhaustive
           pick, ...). Property: `claw check` rejects each with a
           coded CAT diagnostic, never a crash or hang.
- trap     programs whose defect is a runtime trap by design
           (integer overflow, out-of-bounds index, division by
           zero). Property: build succeeds, the run stops at the
           defect, stderr carries the named `fatal:` trap, and the
           marker after the defect never prints. A silent signal
           (crash without the named trap) is a failure.
- mutate   seeded mutations of valid sources (truncation, byte
           flips/insertions/deletions, token duplication, nesting,
           giant literals, invalid UTF-8). Property: `claw check`
           terminates quickly with rc 0 or 1, bounded output, and
           a bounded diagnostic count. Mutations that check accepts
           are additionally compiled (build only, never executed:
           a mutated loop bound may legitimately run long) to catch
           codegen crashes on accepted input.
- garbage  random bytes and token soup under the same check
           property as mutate.
- corpus   fixed regression fixtures in corpus/ (seeds that once
           failed: parser-recovery hang seed 20261217, deep nesting
           segfault, ...). Each entry in corpus.json pins its
           expectation. Add a minimized fixture here whenever this
           gate or an audit finds a failing input; never delete one
           to make the gate green.

Malformed-input *robustness* extremes (multi-thousand else-if
chains, 100k-digit literals, diagnostic floods on megabyte lines)
are the sibling lane's run_robustness_tests.py cases; this gate
keeps mutation sizes moderate so it stays fast and does not
duplicate that suite.

Usage:
  python3 run_property_fuzz_gate.py [--compiler PATH] [--seed N]
      [--scale N] [--check-only] [--jobs N] [--artifacts DIR]
      [--time-budget SECONDS]

--check-only skips build/run families (valid/trap become check
acceptance only) for the no-LLVM frontend-only build.
Exit code 0 iff every case satisfies its property within budget.
Failing sources are written to the artifacts directory with the
seed and case id needed to reproduce.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import pathlib
import random
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
CORPUS_DIR = HERE / "corpus"

CHECK_TIMEOUT = 5
BUILD_TIMEOUT = 30
RUN_TIMEOUT = 5
MAX_OUTPUT = 256 * 1024
MAX_DIAGNOSTICS = 500
# Cap on accepted mutations that also get compiled, so a seed where
# many mutations stay valid cannot blow the time budget.
MAX_MUTANT_BUILDS = 48


class Case:
    def __init__(self, case_id, kind, source, stdout=None):
        self.id = case_id
        self.kind = kind  # valid|reject|trap|mutate|garbage|corpus-*
        self.source = source if isinstance(source, bytes) \
            else source.encode("utf-8")
        self.stdout = stdout
        self.build_mutant = False


# ------------------------------------------------------------------
# Structured generators. Each takes the family RNG and an index and
# returns a Case. Expected stdout is computed in Python, never
# copied from compiler output.
# ------------------------------------------------------------------

def gen_valid(rng, i):
    family = i % 8
    if family == 0:  # bounded arithmetic chain
        a, b, c = (rng.randint(2, 90) for _ in range(3))
        value = a * b + c - a
        src = f"""fn main() -> Int32 {{
    var x: Int32 = {a}
    var y: Int32 = {b}
    var z: Int32 = {c}
    println(x * y + z - x)
    println(x + y + z)
    return 0
}}
"""
        return Case(f"valid-arith-{i}", "valid", src,
                    f"{value}\n{a + b + c}\n")
    if family == 1:  # Vec push / scan sum / pop
        xs = [rng.randint(1, 50) for _ in range(rng.randint(3, 8))]
        pushes = "\n".join(f"    values.push({x})" for x in xs)
        src = f"""fn main() -> Int32 {{
    var values: Vec[Int32] = vec[]
{pushes}
    var sum: Int32 = 0
    scan item over values {{
        sum += item
    }}
    println(sum)
    println(values.len())
    pick values.pop() {{
        Some(item) {{ println(item) }}
        None {{ println(-1) }}
    }}
    println(values.len())
    return 0
}}
"""
        return Case(f"valid-vec-{i}", "valid", src,
                    f"{sum(xs)}\n{len(xs)}\n{xs[-1]}\n{len(xs) - 1}\n")
    if family == 2:  # definite assignment on every path
        a, b = rng.randint(1, 500), rng.randint(1, 500)
        picked = a if a > b else b
        src = f"""fn main() -> Int32 {{
    var x: Int32 = {a}
    var y: Int32 = {b}
    val chosen: Int32
    if x > y {{
        chosen = {a}
    }} else {{
        chosen = {b}
    }}
    val owned: String
    val maybe: Maybe[Int32] = Some({a})
    pick maybe {{
        Some(v) {{ owned = "cat".to_string() }}
        None {{ owned = "dog".to_string() }}
    }}
    println(chosen)
    println(owned.len())
    return 0
}}
"""
        return Case(f"valid-definite-{i}", "valid", src,
                    f"{picked}\n3\n")
    if family == 3:  # move chain through shape field replacement (drop)
        word1 = rng.choice(["alpha", "beta", "gamma", "delta"])
        word2 = rng.choice(["one", "two", "three", "four"])
        src = f"""shape Inner {{
    text: String
}}
shape Outer {{
    inner: Inner
}}
fn main() -> Int32 {{
    val first = Inner {{ text: "{word1}".to_string() }}
    var outer = Outer {{ inner: first }}
    val replacement = Inner {{ text: "{word2}".to_string() }}
    outer.inner = replacement
    println(outer.inner.text.as_str())
    println(outer.inner.text.len())
    return 0
}}
"""
        return Case(f"valid-move-drop-{i}", "valid", src,
                    f"{word2}\n{len(word2)}\n")
    if family == 4:  # span borrow read, then mutate after last use
        xs = [rng.randint(1, 30) for _ in range(4)]
        extra = rng.randint(1, 30)
        src = f"""fn main() -> Int32 {{
    var data = vec[{", ".join(map(str, xs))}]
    val view: Span[Int32] = data.span()
    println(view[0] + view[3])
    println(view.len())
    data.push({extra})
    println(data.len())
    println(data[4])
    return 0
}}
"""
        return Case(f"valid-borrow-{i}", "valid", src,
                    f"{xs[0] + xs[3]}\n4\n5\n{extra}\n")
    if family == 5:  # choice with owned payload, moved into pick
        word = rng.choice(["red", "green", "blue", "violet"])
        src = f"""choice Wrapped {{
    some(String)
    none
}}
fn main() -> Int32 {{
    val wrapped: Wrapped = some("{word}".to_string())
    pick wrapped {{
        some(text) {{ println(text.as_str()) }}
        none {{ println("none") }}
    }}
    val empty: Wrapped = none
    pick empty {{
        some(text) {{ println(text.as_str()) }}
        none {{ println("none") }}
    }}
    return 0
}}
"""
        return Case(f"valid-choice-{i}", "valid", src,
                    f"{word}\nnone\n")
    if family == 6:  # boundary arithmetic / indexing that must pass
        k = rng.randint(1, 1000)
        xs = [rng.randint(1, 9) for _ in range(5)]
        src = f"""fn main() -> Int32 {{
    var hi: Int32 = 2147483647 - {k}
    hi += {k}
    println(hi)
    var lo: Int32 = -2147483647
    lo -= 1
    println(lo)
    val values = [{", ".join(map(str, xs))}]
    println(values[4])
    println(values[0])
    return 0
}}
"""
        return Case(f"valid-boundary-{i}", "valid", src,
                    f"2147483647\n-2147483648\n{xs[4]}\n{xs[0]}\n")
    # loop accumulation with owned elements dropped at scope end
    n = rng.randint(3, 12)
    src = f"""fn main() -> Int32 {{
    var words: Vec[String] = vec[]
    var i: Int32 = 0
    loop i < {n} {{
        words.push("w".to_string())
        i += 1
    }}
    var total: USize = 0
    scan word over words {{
        total += word.len()
    }}
    println(total)
    println(words.len())
    return 0
}}
"""
    return Case(f"valid-loop-owned-{i}", "valid", src, f"{n}\n{n}\n")


def gen_reject(rng, i):
    word = rng.choice(["alpha", "beta", "gamma"])
    family = i % 10
    bodies = [
        # use after move
        f"""    val s = "{word}".to_string()
    val t = s
    println(s.as_str())
    println(t.as_str())""",
        # double move into a container
        f"""    var bag: Vec[String] = vec[]
    val s = "{word}".to_string()
    bag.push(s)
    bag.push(s)
    println(bag.len())""",
        # live span borrow across owner mutation
        """    var data = vec[1, 2, 3]
    val view: Span[Int32] = data.span()
    data.push(4)
    println(view[0])""",
        # use before definite assignment (one branch only; the
        # condition comes from a parameter so constant folding
        # cannot prove the assignment)
        """    println(uninit_probe(true))""",
        # move of outer owned value inside a loop
        f"""    val s = "{word}".to_string()
    var n: Int32 = 0
    loop n < 2 {{
        n += 1
        val t = s
        println(t.as_str())
    }}""",
        # deferred val assigned twice on one path
        """    val chosen: Int32
    chosen = 1
    chosen = 2
    println(chosen)""",
        # move out of a container index
        f"""    var bag: Vec[String] = vec[]
    bag.push("{word}".to_string())
    val taken = bag[0]
    println(taken.as_str())""",
        # non-exhaustive pick
        """    val maybe: Maybe[Int32] = Some(1)
    pick maybe {
        Some(v) { println(v) }
    }""",
        # reassign an immutable val
        """    val x: Int32 = 1
    x = 2
    println(x)""",
        # use after move through a function call argument
        f"""    val s = "{word}".to_string()
    println(consume(s))
    println(s.as_str())""",
    ]
    helper = ""
    if family == 9:
        helper = """fn consume(text: String) -> Int32 {
    println(text.as_str())
    return 1
}
"""
    elif family == 3:
        helper = """fn uninit_probe(flag: Bool) -> Int32 {
    val chosen: Int32
    if flag {
        chosen = 1
    }
    return chosen
}
"""
    src = helper + "fn main() -> Int32 {\n" + bodies[family] + \
        "\n    return 0\n}\n"
    return Case(f"reject-{family}-{i}", "reject", src)


def gen_trap(rng, i):
    family = i % 8
    k = rng.randint(1, 100)
    if family == 0:
        defect = f"    var x: Int32 = 2147483647 - {k}\n    x += {k + 1}\n    println(x)"
    elif family == 1:
        defect = f"    var x: Int32 = {rng.randint(100000, 200000)}\n    println(x * x)"
    elif family == 2:
        defect = "    var x: Int32 = -2147483647\n    x -= 1\n    println(-x)"
    elif family == 3:
        xs = ", ".join(str(rng.randint(1, 9)) for _ in range(3))
        defect = f"    val values = [{xs}]\n    var idx: USize = 2 + {rng.randint(1, 5)}\n    println(values[idx])"
    elif family == 4:
        defect = f"    var data = vec[1, 2, 3]\n    val view: Span[Int32] = data.span()\n    var idx: USize = 2 + {rng.randint(1, 5)}\n    println(view[idx])"
    elif family == 5:
        defect = f"    var x: Int32 = {rng.randint(1, 1000)}\n    var y: Int32 = {k} - {k}\n    println(x / y)"
    elif family == 6:
        defect = f"    var x: Int32 = {rng.randint(1, 1000)}\n    var y: Int32 = {k} - {k}\n    println(x % y)"
    else:
        defect = "    var x: Int32 = -2147483647\n    x -= 1\n    var y: Int32 = 0 - 1\n    println(x / y)"
    src = f"""fn main() -> Int32 {{
    println("before")
{defect}
    println("after")
    return 0
}}
"""
    return Case(f"trap-{family}-{i}", "trap", src)


# ------------------------------------------------------------------
# Mutation / garbage generation
# ------------------------------------------------------------------

MUTATION_BYTES = b"{}()[]<>=+-*/%!&|.,:;\"' \n\t0123456789abcdefxyz_"
TOKEN_SOUP = [
    "fn", "main", "val", "var", "if", "else", "loop", "pick", "scan",
    "over", "return", "shape", "choice", "ref", "mut", "move", "true",
    "false", "Int32", "String", "Vec", "Span", "println", "vec",
    "{", "}", "(", ")", "[", "]", "=", "==", "+", "-", "*", "/",
    ".", ",", ":", ";", "0", "1", "2147483647", '"cat"', "x", "data",
    "span()", "push", "len()", "to_string()", "as_str()", "Some",
    "None", "stop", "->", "..", "@derive(Show)",
]


def mutate(rng, base: bytes) -> bytes:
    data = bytearray(base)
    for _ in range(rng.randint(1, 3)):
        op = rng.randrange(9)
        if not data:
            data = bytearray(b"fn main() { }")
        pos = rng.randrange(len(data) + 1)
        if op == 0:  # truncate
            data = data[:rng.randrange(len(data) + 1)]
        elif op == 1:  # flip bytes
            for _ in range(rng.randint(1, 8)):
                if data:
                    data[rng.randrange(len(data))] = \
                        rng.choice(MUTATION_BYTES)
        elif op == 2:  # insert random bytes
            chunk = bytes(rng.choice(MUTATION_BYTES)
                          for _ in range(rng.randint(1, 24)))
            data[pos:pos] = chunk
        elif op == 3:  # delete a span
            end = min(len(data), pos + rng.randint(1, 40))
            del data[pos:end]
        elif op == 4:  # duplicate a line
            lines = bytes(data).split(b"\n")
            if lines:
                lines.insert(rng.randrange(len(lines) + 1),
                             rng.choice(lines))
                data = bytearray(b"\n".join(lines))
        elif op == 5:  # nesting wrap
            depth = rng.choice([8, 32, 128, 300])
            opener, closer = rng.choice([(b"(", b")"), (b"{", b"}"),
                                         (b"[", b"]"), (b"-", b"")])
            data[pos:pos] = opener * depth
            data += closer * depth
        elif op == 6:  # giant literal injection (moderate size)
            digits = rng.choice([100, 1000, 2000])
            data[pos:pos] = b"9" * digits
        elif op == 7:  # invalid UTF-8 / NUL bytes
            chunk = bytes(rng.choice([0, 0xFF, 0xFE, 0x80, 0xC3])
                          for _ in range(rng.randint(1, 8)))
            data[pos:pos] = chunk
        else:  # keyword swap
            text = bytes(data)
            for old, new in [(b"val ", b"var "), (b"var ", b"val "),
                             (b"if ", b"loop "), (b"return", b"stop")]:
                if old in text and rng.random() < 0.7:
                    text = text.replace(old, new, 1)
                    break
            data = bytearray(text)
    return bytes(data)


def gen_garbage(rng, i):
    if i % 2 == 0:
        size = rng.choice([0, 1, 16, 128, 512, 2048])
        source = bytes(rng.randrange(256) for _ in range(size))
    else:
        source = " ".join(rng.choice(TOKEN_SOUP)
                          for _ in range(rng.randint(5, 200)))
        source = source.encode()
    return Case(f"garbage-{i}", "garbage", source)


def load_corpus():
    manifest = json.loads((CORPUS_DIR / "corpus.json").read_text())
    cases = []
    for entry in manifest["cases"]:
        source = (CORPUS_DIR / entry["file"]).read_bytes()
        cases.append(Case(f"corpus-{entry['file']}",
                          "corpus-" + entry["expect"], source,
                          entry.get("stdout")))
    return cases


# ------------------------------------------------------------------
# Execution. Every subprocess is timeout-bounded; a signal death of
# the compiler itself (rc < 0) is always a failure, and for trap
# programs a signal is only acceptable with the named fatal trap.
# ------------------------------------------------------------------

def run_bounded(argv, timeout, cwd):
    try:
        result = subprocess.run(argv, capture_output=True,
                                timeout=timeout, cwd=cwd)
    except subprocess.TimeoutExpired:
        return None, f"timed out after {timeout}s: {' '.join(map(str, argv))}"
    except OSError as error:
        return None, f"cannot execute {argv[0]}: {error}"
    if len(result.stdout) + len(result.stderr) > MAX_OUTPUT:
        return result, (f"output flood: {len(result.stdout)} stdout + "
                        f"{len(result.stderr)} stderr bytes "
                        f"(cap {MAX_OUTPUT})")
    return result, None


def check_property(claw, case, work):
    """claw check must terminate with rc 0/1 and bounded diagnostics."""
    path = work / "case.cat"
    path.write_bytes(case.source)
    result, error = run_bounded([claw, "check", path], CHECK_TIMEOUT, work)
    if error:
        return error, None
    if result.returncode not in (0, 1):
        return (f"compiler died rc={result.returncode} "
                f"(signal {-result.returncode} if negative)\n"
                + result.stderr.decode("utf-8", "replace")[:1000]), result
    output = result.stdout + result.stderr
    diagnostics = output.count(b"error[") + output.count(b"warning[")
    if diagnostics > MAX_DIAGNOSTICS:
        return f"diagnostic flood: {diagnostics} diagnostics", result
    return None, result


def execute_case(claw, case, check_only):
    with tempfile.TemporaryDirectory(prefix="cat-fuzz-") as td:
        work = pathlib.Path(td)
        if case.kind in ("mutate", "garbage", "reject",
                         "corpus-check-fail", "corpus-check-pass"):
            error, result = check_property(claw, case, work)
            if error:
                return error
            if case.kind == "reject" or case.kind == "corpus-check-fail":
                if result.returncode != 1:
                    return "dangerous program was accepted by check"
                if b"error[CAT" not in result.stdout + result.stderr:
                    return "rejected without a coded CAT diagnostic"
            if case.kind == "corpus-check-pass" and result.returncode != 0:
                return ("corpus pass case now rejected:\n"
                        + result.stderr.decode("utf-8", "replace")[:1000])
            if case.kind == "mutate" and result.returncode == 0 \
                    and not check_only and case.build_mutant:
                # Accepted mutant: codegen must not crash on it.
                # Build only; never execute mutated code.
                built, error = run_bounded(
                    [claw, "build", work / "case.cat", work / "case.exe"],
                    BUILD_TIMEOUT, work)
                if error:
                    return "accepted mutant: " + error
                if built.returncode not in (0, 1):
                    return (f"accepted mutant: compiler died "
                            f"rc={built.returncode} during build\n"
                            + built.stderr.decode("utf-8", "replace")[:1000])
            return None

        # valid / trap / corpus-run / corpus-trap
        path = work / "case.cat"
        path.write_bytes(case.source)
        if check_only:
            error, result = check_property(claw, case, work)
            if error:
                return error
            if result.returncode != 0:
                return ("structured program rejected by check:\n"
                        + result.stderr.decode("utf-8", "replace")[:1000])
            return None
        built, error = run_bounded([claw, "build", path, work / "case.exe"],
                                   BUILD_TIMEOUT, work)
        if error:
            return error
        if built.returncode != 0:
            return ("structured program rejected at build "
                    f"rc={built.returncode}:\n"
                    + built.stderr.decode("utf-8", "replace")[:1000])
        ran, error = run_bounded([work / "case.exe"], RUN_TIMEOUT, work)
        if error:
            return error
        stdout = ran.stdout.decode("utf-8", "replace")
        stderr = ran.stderr.decode("utf-8", "replace")
        if case.kind in ("trap", "corpus-trap"):
            if ran.returncode == 0:
                return f"trap program exited 0, stdout={stdout!r}"
            if "fatal:" not in stderr:
                return (f"silent crash rc={ran.returncode} without a "
                        f"named fatal trap; stderr={stderr[:500]!r}")
            if "after" in stdout:
                return "execution continued past the defect"
            if "before" not in stdout:
                return f"marker before defect missing, stdout={stdout!r}"
            return None
        if ran.returncode != 0:
            return (f"valid program died rc={ran.returncode}; "
                    f"stderr={stderr[:500]!r} stdout={stdout[:500]!r}")
        if stderr:
            return f"valid program wrote stderr: {stderr[:500]!r}"
        if case.stdout is not None and stdout != case.stdout:
            return f"stdout mismatch: got {stdout!r}, want {case.stdout!r}"
        return None


def build_cases(seed, scale):
    cases = []
    counts = {"valid": 40, "reject": 50, "trap": 32,
              "mutate": 240, "garbage": 60}
    valid_sources = []
    rng = random.Random(seed ^ 0xA11CE)
    for i in range(counts["valid"] * scale):
        case = gen_valid(rng, i)
        cases.append(case)
        valid_sources.append(case.source)
    rng = random.Random(seed ^ 0xBEEF)
    for i in range(counts["reject"] * scale):
        cases.append(gen_reject(rng, i))
    rng = random.Random(seed ^ 0x7A9)
    for i in range(counts["trap"] * scale):
        cases.append(gen_trap(rng, i))
    corpus = load_corpus()
    cases.extend(corpus)
    mutation_bases = valid_sources + [c.source for c in corpus
                                      if c.kind == "corpus-check-pass"]
    rng = random.Random(seed ^ 0x9A7E)
    mutant_builds = 0
    for i in range(counts["mutate"] * scale):
        base = mutation_bases[rng.randrange(len(mutation_bases))]
        case = Case(f"mutate-{i}", "mutate", mutate(rng, base))
        # Deterministic sampling of mutants eligible for a build if
        # check accepts them (acceptance itself is data-dependent,
        # the eligibility flag is not).
        case.build_mutant = mutant_builds < MAX_MUTANT_BUILDS * scale \
            and i % 5 == 0
        if case.build_mutant:
            mutant_builds += 1
        cases.append(case)
    rng = random.Random(seed ^ 0x6A9B)
    for i in range(counts["garbage"] * scale):
        cases.append(gen_garbage(rng, i))
    return cases


def resolve_compiler(configured):
    candidates = [pathlib.Path(configured)] if configured else [
        pathlib.Path(os.environ["CLAW_EXE"])] if os.environ.get("CLAW_EXE") else [
        ROOT / "build" / "claw",
        ROOT / "build-product" / "claw",
    ]
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return str(candidate.resolve())
    print("property-fuzz gate: missing compiler; pass --compiler "
          "or set CLAW_EXE", file=sys.stderr)
    sys.exit(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler")
    parser.add_argument("--seed", type=int, default=20261223)
    parser.add_argument("--scale", type=int, default=1,
                        help="multiply generated case counts")
    parser.add_argument("--check-only", action="store_true",
                        help="skip build/run (no-LLVM frontend build)")
    parser.add_argument("--jobs", type=int,
                        default=min(8, (os.cpu_count() or 2)))
    parser.add_argument("--artifacts",
                        help="directory for failing case sources")
    parser.add_argument("--time-budget", type=float, default=540,
                        help="overall wall-clock budget in seconds")
    args = parser.parse_args()
    if args.scale < 1:
        parser.error("--scale must be >= 1")

    claw = resolve_compiler(args.compiler)
    cases = build_cases(args.seed, args.scale)
    by_kind = {}
    for case in cases:
        by_kind[case.kind] = by_kind.get(case.kind, 0) + 1

    started = time.monotonic()
    failures = []
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        futures = {pool.submit(execute_case, claw, case,
                               args.check_only): case for case in cases}
        for future in concurrent.futures.as_completed(futures):
            case = futures[future]
            error = future.result()
            if error:
                failures.append((case, error))
    elapsed = time.monotonic() - started
    failures.sort(key=lambda item: item[0].id)

    summary = ", ".join(f"{kind}={by_kind[kind]}"
                        for kind in sorted(by_kind))
    print(f"property-fuzz gate: seed={args.seed} scale={args.scale} "
          f"check_only={args.check_only} cases={len(cases)} "
          f"({summary}) jobs={args.jobs} elapsed={elapsed:.1f}s "
          f"budget={args.time_budget:.0f}s")
    if elapsed > args.time_budget:
        failures.append((None, f"time budget exceeded: "
                               f"{elapsed:.1f}s > {args.time_budget:.0f}s"))
    if failures:
        artifacts = pathlib.Path(args.artifacts) if args.artifacts \
            else pathlib.Path(tempfile.mkdtemp(prefix="cat-fuzz-fail-"))
        artifacts.mkdir(parents=True, exist_ok=True)
        for case, error in failures[:20]:
            print(f"[fuzz/fail] {case.id if case else 'budget'}: {error}",
                  file=sys.stderr)
            if case is not None:
                saved = artifacts / f"{case.id}.cat"
                saved.write_bytes(case.source)
                print(f"  source saved to {saved} "
                      f"(seed={args.seed}, reproduce: {claw} check "
                      f"{saved})", file=sys.stderr)
        if len(failures) > 20:
            print(f"... and {len(failures) - 20} more failures",
                  file=sys.stderr)
        print(f"property-fuzz gate: {len(failures)} failure(s) / "
              f"{len(cases)} cases", file=sys.stderr)
        return 1
    print(f"property-fuzz gate: all {len(cases)} cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
