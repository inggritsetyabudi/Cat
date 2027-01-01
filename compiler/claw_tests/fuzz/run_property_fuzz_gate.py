#!/usr/bin/env python3
"""Deterministic property/fuzz gate for the Cat compiler.

This is the gate form of evidence class 6 in
docs/design/memory-safety-invariants.md. It is *not* a
coverage-guided fuzzing campaign: every case is generated from a
fixed seed (default 20261223) so a failure reproduces byte-for-byte
with the same command, and the case count is sized to finish inside
a CI job. The original families keep their exact case stream; the
2026-12-24 and 2026-12-25 extension families draw from their own
seeded streams appended after them (628 cases before the
2026-12-25 extension, 778 after it, 850 after the constant-hash
shape-key slice and 922 after the choice/generic constant-hash
key slice the same day, at scale 1; the first 850 stay
byte-identical). The coverage-guided complement is
run_coverage_fuzz_gate.py (libFuzzer harness, fixed seed and run
count, seed corpus generated from this gate's valid sources);
this gate stays the structured exact-oracle half. Families:

- valid    structured programs (ownership/move/drop, borrow/span,
           definite assignment, choice payloads, boundary
           arithmetic/indexing) with an exact expected stdout.
           Property: an accepted program runs to completion with
           exactly that output and no stderr.
- valid-release / trap-release
           the valid and trap properties under `claw build
           --release` (optimized; warnings stay warnings), so overflow,
           bounds, division, stack-guard, pool-full, stale/OOB id,
           and second-`take()` traps must stay named in release too.
           A sampled slice of the module/arena-pool/closure valid
           families also builds `--release` (kind suffix
           `-release`).
- reject   structured dangerous programs (use after move, double
           move, live borrow across mutation, use before definite
           assignment, move out of a container, non-exhaustive
           pick, ...). Property: `claw check` rejects each with a
           coded CAT diagnostic, never a crash or hang.
- trap     programs whose defect is a runtime trap by design
           (integer overflow, out-of-bounds index, division by
           zero). Property: build succeeds, the run stops at the
           defect, stderr carries the named `fatal:`/`panic:` trap
           (pinned per case where the family knows it), and the
           marker after the defect never prints. A silent signal
           (crash without the named trap) is a failure.
- module-valid / module-reject
           multi-module workspaces (`main.cat` + `src/lib.cat`,
           sometimes a third module and `claw.toml`) exercising
           `share`/`import` (alias and group forms), cross-module
           borrow results (`Span`/`ref` returned by a shared
           method) used safely, and the dangerous twins: the same
           borrow live across owner mutation/move, use after move
           into a shared function, private name/field access, and
           a borrow-capture closure escaping through a shared
           storing function. Valid cases run with exact stdout;
           reject cases must fail with a coded CAT diagnostic.
- arena-pool-valid / arena-pool-reject
           `Arena[T]`/`Pool[T, N]` generators: alloc/get/get_mut/
           try_alloc/try_get/try_get_mut/reset/len, self-reference
           through `Id[T]`, stale and foreign ids discriminated
           through `ArenaError`, pool-full as `try_alloc` None,
           owned payloads dropped by reset, and static `Pool`
           `take()`. Reject twins keep a `get` borrow live across
           reset/alloc or return a borrow out of its arena.
- closure-valid / closure-reject
           closure generators: borrow capture used locally and
           through a parameter, `move` capture of owned values,
           mutated move captures persisting across calls, returned
           and stored move closures, per-iteration owners. Reject
           twins are escapes and misuse: a borrow-capture closure
           returned/stored/pushed/assigned outside its owner's
           scope, captured by a returned move closure, passed
           through a generic identity, owner reused after a `move`
           capture, and mutating a borrow capture. Every closure
           reject family rejects at `check` with a coded CAT
           diagnostic (the param-escape summary closed the
           admission-only stored-through-a-parameter family, and
           its instantiation-sensitive bound dispatch closed the
           stored-through-a-bound family, both on 24 Des 2026;
           the valid twin instantiates the same bound at a
           call-only implementation with a storing one present);
           the generic `-reject-build` kind remains
           for a future family whose rejection lives at native
           admission rather than `check`.
- coll-model-valid
           Set/Map/Queue random operation sequences (insert /
           contains / remove / get / push / try_push / pop over
           small key domains, Int32 and owned String elements)
           checked op-by-op against a Python model, ending in a
           scan that pins insertion order (Set/Map) or FIFO
           order (Queue).
- zero-size-valid / zero-size-reject
           zero-size elements (`Empty`, `OnlyUnit`, nested and
           generic `Wrap[Empty]`) across Vec/Array/Span/Set/Map
           (key and value)/Queue/Arena/Pool with modelled
           counts (Set holds one, Map[Empty, V] one key, pool
           full, stale arena id); reject twins mutate the owner
           under a live scan/span/get borrow -- zero-size gets
           no borrow exception.
- bare-case-valid / bare-case-reject
           bare case elements of vec/array/set literals and
           map key/value pools resolved from a determining
           sibling in either order (payload case, ambiguous
           name, shadowed variable); reject twins are all-bare
           literals, a sibling determining another choice, map
           pools cross-determining, a single bare element, and
           a numeric sibling.
- carrier-merge-valid / carrier-merge-reject
           a carrier result from a call whose provenance is the
           candidate may-set (contract method through a generic
           bound, both borrow inputs naming one owner) merged
           with a payload-less branch (`None`, `Fail(...)`,
           static `Str`) in `if`/`pick`, `Some(call)`, and
           `Ok(call)` forms, mutating a non-candidate owner
           while live; reject twins mutate the sole candidate,
           mutate one of two distinct may-set candidates
           (including nested), or name a branch-local
           candidate.
- closure-bound-valid / closure-bound-reject
           borrow-capture closure through bound dispatch beyond
           the single forwarding shape: two forwarding hops,
           generic-impl `Wrap[T]` forwarding (nested), an owned
           String capture, a bound method with an extra
           argument, and two bounds in one generic function --
           always with a storing implementation in the program
           receiving a `move` closure; the storing
           instantiation of each shape is the reject twin.
- mutate   seeded mutations of valid sources (truncation, byte
           flips/insertions/deletions, token duplication, nesting,
           giant literals, invalid UTF-8). Property: `claw check`
           terminates quickly with rc 0 or 1, bounded output, and
           a bounded diagnostic count. Mutations that check accepts
           are additionally compiled (build only, never executed:
           a mutated loop bound may legitimately run long) to catch
           codegen crashes on accepted input.
- mutate-structured
           the same mutation property over the module/arena-pool/
           closure valid sources (one file of the workspace
           mutated, entry checked/built as a whole), so the newer
           syntax is mutation-covered too.
- mutate-extended
           the same mutation property over the 2026-12-25 valid
           sources (coll-model / zero-size / bare-case /
           carrier-merge / closure-bound).
- const-hash-key-valid (+ -release twin for every case)
           Set/Map over shape keys whose hand-written Hash is
           constant (total collision; only the hand-written
           Equal discriminates, on a subset of the fields, so a
           duplicate carries a different owned payload than the
           stored key). Random insert/contains/remove/get
           sequences against a Python model, closing scan pins
           insertion order and that the first key/payload is
           kept; subfamilies cover two-field Equal with
           zero-size/Unit fields, a zero-size OnlyUnit key with
           manual impls, a nested owned Vec[String] payload in
           the key (drop on duplicate/remove/replace), and
           growth to 36-60 colliding keys with mass removal and
           reinsertion. Every case runs debug and --release with
           the same exact stdout.
- trap-const-hash-key (+ -release twin for every case)
           a trapping hand-written Hash (UInt64 overflow on
           insert or on a contains/remove/get probe) or Equal
           (division by zero when a duplicate insert compares
           equal ids) must stop at its named fatal trap in both
           modes, never a silent crash or a wrong answer.
- mutate-const-hash-key
           the same mutation property over the constant-hash
           valid sources.
- choice-hash-key-valid / generic-hash-key-valid
           (+ -release twin for every case)
           Set/Map over constant-hash choice keys (hand-written
           Hash/Equal; Equal discriminates variant then id, the
           alpha tag code is outside Equal, so alpha(k) and
           beta(k) coexist and a duplicate alpha keeps the stored
           tag code; the owned-payload form alpha(String) uses
           the writable variant-only Equal (kept as a generator-
           coverage choice; pick-ref since integration batch 28 binds an
           owned payload as `ref payload`, so a discriminating
           Equal is writable too) --
           with the derived Show scan pinning the kept payload)
           and generic Wrap[T] keys (unconditional generic
           Hash/Equal over T; only the id discriminates, across
           Wrap[String], Wrap[Int32], zero-size Wrap[Empty],
           nested Wrap[Vec[String]] and Wrap[Wrap[String]]).
           Random insert/contains/remove/get sequences against a
           Python model, closing scan pins insertion order and
           the kept first key/payload; choice growth churns
           alpha/beta pairs sharing ids plus the gamma singleton.
- trap-choice-generic-hash-key (+ -release twin for every case)
           a trapping hand-written Hash/Equal on a choice or
           generic key (overflow in the alpha Hash branch or the
           generic Hash, division by zero in an Equal only
           same-variant/same-id comparisons reach, on insert and
           on contains/get probes) must stop at its named fatal
           trap in both modes.
- mutate-choice-generic-hash-key
           the same mutation property over the choice/generic
           valid sources.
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
are the sibling slice's run_robustness_tests.py cases; this gate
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
    def __init__(self, case_id, kind, source=None, stdout=None,
                 files=None, entry="case.cat", expect_text=None):
        self.id = case_id
        # valid|valid-release|reject|trap|trap-release|module-*|
        # arena-pool-*|closure-*|mutate|mutate-structured|garbage|
        # corpus-*; a `-release` suffix builds with --release and a
        # `-reject-build` suffix is rejected at native admission.
        self.kind = kind
        self.entry = entry
        if files is not None:
            self.files = {
                rel: (body if isinstance(body, bytes)
                      else body.encode("utf-8"))
                for rel, body in files.items()
            }
            self.source = self.files[entry]
        else:
            self.source = source if isinstance(source, bytes) \
                else source.encode("utf-8")
            self.files = {entry: self.source}
        self.stdout = stdout
        self.expect_text = expect_text
        self.build_mutant = False

    @property
    def release(self):
        return self.kind.endswith("-release")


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
# Extension generators (2026-12-24): release mode, multi-module
# share/import, Arena/Pool, closures. Each family draws from its own
# seeded stream in build_cases, appended after the original stream
# so the original 427 cases stay byte-identical for a given seed.
# Expected stdout is computed in Python, never copied from compiler
# output. Valid families are dead-code clean (no unused bindings or
# imports) because the valid property demands exactly the expected
# stdout and no stderr in every profile, release included.
# ------------------------------------------------------------------

def gen_trap_release(rng, i):
    """Named traps that must stay named under --release."""
    family = i % 11
    k = rng.randint(1, 100)
    if family == 0:
        defect = (f"    var x: Int32 = 2147483647 - {k}\n"
                  f"    x += {k + 1}\n    println(x)")
        expect_text = "fatal: integer overflow"
    elif family == 1:
        defect = (f"    var x: Int32 = {rng.randint(100000, 200000)}\n"
                  f"    println(x * x)")
        expect_text = "fatal: integer overflow"
    elif family == 2:
        xs = ", ".join(str(rng.randint(1, 9)) for _ in range(3))
        defect = (f"    val values = [{xs}]\n"
                  f"    var idx: USize = 2 + {rng.randint(1, 5)}\n"
                  f"    println(values[idx])")
        expect_text = "fatal: index out of bounds"
    elif family == 3:
        defect = ("    var data = vec[1, 2, 3]\n"
                  "    val view: Span[Int32] = data.span()\n"
                  f"    var idx: USize = 2 + {rng.randint(1, 5)}\n"
                  "    println(view[idx])")
        expect_text = "fatal: index out of bounds"
    elif family == 4:
        defect = (f"    var x: Int32 = {rng.randint(1, 1000)}\n"
                  f"    var y: Int32 = {k} - {k}\n"
                  "    println(x / y)")
        expect_text = "fatal: integer division or remainder by zero"
    elif family == 5:
        defect = (f"    var x: Int32 = {rng.randint(1, 1000)}\n"
                  f"    var shift: Int32 = 30 + {rng.randint(2, 9)}\n"
                  "    println(x << shift)")
        expect_text = "fatal: shift count"
    elif family == 6:
        # Branching recursion the release optimizer cannot turn
        # into a loop; the stack guard must name the exhaustion
        # (bounded by RUN_TIMEOUT, exits 101 via the guard).
        src = """fn dive(n: Int64) -> Int64 {
    return dive(n + 1) + dive(n + 2)
}
fn main() -> Int32 {
    println("before")
    println(dive(0))
    println("after")
    return 0
}
"""
        return Case(f"trap-release-{family}-{i}", "trap-release", src,
                    expect_text="fatal: stack overflow")
    elif family == 7:
        defect = ("    var pool: Pool[Int32, 1] = Pool[Int32, 1].new()\n"
                  f"    val first = pool.alloc({k})\n"
                  "    println(pool.get(first))\n"
                  f"    val second = pool.alloc({k + 1})\n"
                  "    println(pool.get(second))")
        expect_text = "fatal: Pool is full"
    elif family == 8:
        src = """static pool: Pool[Int32, 2] = Pool[Int32, 2].new()
fn main() -> Int32 {
    var taken = pool.take()
    println("before")
    println(taken.len())
    var again = pool.take()
    println(again.len())
    println("after")
    return 0
}
"""
        return Case(f"trap-release-{family}-{i}", "trap-release", src,
                    expect_text="panic: static value was already taken")
    elif family == 9:
        # Release `get` keeps only the bounds check: an id past
        # the live length after reset+realloc panics with the
        # combined invalid-id message (the same text debug prints
        # for the stale generation; neither mode claims the other
        # mode's cause).
        defect = ("    var pool: Pool[Int32, 2] = Pool[Int32, 2].new()\n"
                  f"    val first = pool.alloc({k})\n"
                  f"    val second = pool.alloc({k + 1})\n"
                  "    println(pool.get(first))\n"
                  "    pool.reset()\n"
                  f"    val fresh = pool.alloc({k + 2})\n"
                  "    println(pool.get(fresh))\n"
                  "    println(pool.get(second))")
        expect_text = "panic: pool id is invalid for this pool: it is stale"
    else:
        # Stale arena id with no realloc: release bounds check
        # fires (index past the reset length) with the combined
        # invalid-id message debug prints for staleness, still a
        # named panic, never a silent read.
        defect = ("    var arena: Arena[Int32] = Arena[Int32].new()\n"
                  f"    val id = arena.alloc({k})\n"
                  "    println(arena.get(id))\n"
                  "    arena.reset()\n"
                  "    println(arena.get(id))")
        expect_text = "panic: arena id is invalid for this arena: it is stale"
    src = f"""fn main() -> Int32 {{
    println("before")
{defect}
    println("after")
    return 0
}}
"""
    return Case(f"trap-release-{family}-{i}", "trap-release", src,
                expect_text=expect_text)


MODULE_LIB = """share shape Holder {
    share values: Vec[Int32]
    share value: Int32
}
implements Holder {
    share fn view(self: ref) -> Span[Int32] {
        return self.values.span()
    }
    share fn get(self: ref) -> ref Int32 {
        return ref self.value
    }
    share fn view_of(self: ref, other: ref Vec[Int32]) -> Span[Int32] {
        return other.span()
    }
}
share fn make_holder() -> Holder {
    return Holder { values: vec[%VALUES%], value: %VALUE% }
}
share fn compute(x: Int32) -> Int32 {
    return x * %A% + %B%
}
share fn consume(text: String) -> USize {
    return text.len()
}
share fn ident[T](value: T) -> T {
    return value
}
share shape FnHolder {
    share f: fn() -> USize
}
share fn stash(f: fn() -> USize) -> FnHolder {
    return FnHolder { f: f }
}
"""


def module_lib(values, value, a, b, extra=""):
    return (MODULE_LIB.replace("%VALUES%", ", ".join(map(str, values)))
            .replace("%VALUE%", str(value))
            .replace("%A%", str(a)).replace("%B%", str(b)) + extra)


def gen_module_valid(rng, i):
    family = i % 6
    values = [rng.randint(1, 30) for _ in range(3)]
    value, a, b = rng.randint(1, 90), rng.randint(2, 9), rng.randint(1, 20)
    lib = module_lib(values, value, a, b)
    if family == 0:  # alias import of a shared function
        x, y = rng.randint(1, 50), rng.randint(1, 50)
        main = f"""import src.lib as lib
fn main() -> Int32 {{
    println(lib.compute({x}))
    println(lib.compute({y}))
    return 0
}}
"""
        return Case(f"module-valid-{family}-{i}", "module-valid",
                    files={"main.cat": main, "src/lib.cat": lib},
                    entry="main.cat",
                    stdout=f"{x * a + b}\n{y * a + b}\n")
    if family == 1:  # cross-module Span borrow, mutate after last use
        extra = rng.randint(1, 30)
        main = f"""import src.lib.{{ Holder, make_holder }}
fn main() -> Int32 {{
    var holder = make_holder()
    val view = holder.view()
    println(view[0] + view[2])
    println(view.len())
    holder.values.push({extra})
    println(holder.values.len())
    println(holder.values[3])
    return 0
}}
"""
        return Case(f"module-valid-{family}-{i}", "module-valid",
                    files={"main.cat": main, "src/lib.cat": lib},
                    entry="main.cat",
                    stdout=f"{values[0] + values[2]}\n3\n4\n{extra}\n")
    if family == 2:  # borrow of a caller argument through a shared method
        xs = [rng.randint(1, 30) for _ in range(3)]
        extra = rng.randint(1, 30)
        main = f"""import src.lib.{{ Holder, make_holder }}
fn main() -> Int32 {{
    var holder = make_holder()
    var data = vec[{", ".join(map(str, xs))}]
    val view = holder.view_of(ref data)
    println(view[1])
    println(view.len())
    data.push({extra})
    println(data.len())
    println(data[3])
    return 0
}}
"""
        return Case(f"module-valid-{family}-{i}", "module-valid",
                    files={"main.cat": main, "src/lib.cat": lib},
                    entry="main.cat",
                    stdout=f"{xs[1]}\n3\n4\n{extra}\n")
    if family == 3:  # cross-module ref borrow, assign after last use
        updated = value + rng.randint(1, 50)
        main = f"""import src.lib.{{ Holder, make_holder }}
fn main() -> Int32 {{
    var holder = make_holder()
    val current = holder.get()
    println(current)
    holder.value = {updated}
    println(holder.value)
    return 0
}}
"""
        return Case(f"module-valid-{family}-{i}", "module-valid",
                    files={"main.cat": main, "src/lib.cat": lib},
                    entry="main.cat", stdout=f"{value}\n{updated}\n")
    if family == 4:  # owned move into shared fn + generic identity
        word = rng.choice(["alpha", "beta", "gamma", "delta"])
        word2 = rng.choice(["one", "two", "three"])
        n = rng.randint(1, 99)
        main = f"""import src.lib.{{ consume, ident }}
fn main() -> Int32 {{
    val text = "{word}".to_string()
    println(consume(text))
    println(ident({n}))
    println(ident("{word2}".to_string()))
    return 0
}}
"""
        return Case(f"module-valid-{family}-{i}", "module-valid",
                    files={"main.cat": main, "src/lib.cat": lib},
                    entry="main.cat",
                    stdout=f"{len(word)}\n{n}\n{word2}\n")
    # Three modules: main -> src.mid -> src.leaf. The project
    # manifest is written explicitly on alternating rounds and
    # synthesized by write_case on the others; both must load
    # the same project.
    x, c = rng.randint(1, 50), rng.randint(1, 20)
    files = {
        "main.cat": f"""import src.mid.{{ score }}
fn main() -> Int32 {{
    println(score({x}))
    return 0
}}
""",
        "src/mid.cat": f"""import src.leaf.{{ base }}
share fn score(x: Int32) -> Int32 {{
    return base(x) + {c}
}}
""",
        "src/leaf.cat": f"""share fn base(x: Int32) -> Int32 {{
    return x * {a} + {b}
}}
""",
    }
    if (i // 6) % 2 == 0:
        files["claw.toml"] = ('[project]\nname = "fuzz-module"\n'
                              'version = "0.1.0"\nedition = "0.3"\n'
                              '[dependencies]\n')
    return Case(f"module-valid-{family}-{i}", "module-valid",
                files=files, entry="main.cat",
                stdout=f"{x * a + b + c}\n")


def gen_module_reject(rng, i):
    family = i % 8
    values = [rng.randint(1, 30) for _ in range(3)]
    value, a, b = rng.randint(1, 90), rng.randint(2, 9), rng.randint(1, 20)
    word = rng.choice(["alpha", "beta", "gamma"])
    extra = ""
    if family == 0:  # Span live across owner push (realloc)
        main = """import src.lib.{ Holder, make_holder }
fn main() -> Int32 {
    var holder = make_holder()
    val view = holder.view()
    holder.values.push(4)
    println(view[0])
    return 0
}
"""
    elif family == 1:  # argument borrow live across caller push
        main = """import src.lib.{ Holder, make_holder }
fn main() -> Int32 {
    var holder = make_holder()
    var data = vec[7, 8, 9]
    val view = holder.view_of(ref data)
    data.push(10)
    println(view[0])
    return 0
}
"""
    elif family == 2:  # ref borrow live across owner assignment
        main = f"""import src.lib.{{ Holder, make_holder }}
fn main() -> Int32 {{
    var holder = make_holder()
    val current = holder.get()
    holder.value = {value + 1}
    println(current)
    return 0
}}
"""
    elif family == 3:  # Span live across owner move
        main = """import src.lib.{ Holder, make_holder }
fn main() -> Int32 {
    var holder = make_holder()
    val view = holder.view()
    val moved = holder
    println(view[0])
    println(moved.value)
    return 0
}
"""
    elif family == 4:  # use after move into a shared function
        main = f"""import src.lib.{{ consume }}
fn main() -> Int32 {{
    val text = "{word}".to_string()
    println(consume(text))
    println(text.as_str())
    return 0
}}
"""
    elif family == 5:  # importing a private (non-share) function
        extra = "\nfn hidden(x: Int32) -> Int32 {\n    return x + 100\n}\n"
        main = """import src.lib.{ hidden }
fn main() -> Int32 {
    println(hidden(1))
    return 0
}
"""
    elif family == 6:  # reading a private field of a shared shape
        lib = module_lib(values, value, a, b).replace(
            "    share value: Int32\n}",
            "    share value: Int32\n    secret: Int32\n}").replace(
            f"value: {value} }}", f"value: {value}, secret: 7 }}")
        main = """import src.lib.{ Holder, make_holder }
fn main() -> Int32 {
    val holder = make_holder()
    println(holder.secret)
    return 0
}
"""
        return Case(f"module-reject-{family}-{i}", "module-reject",
                    files={"main.cat": main, "src/lib.cat": lib},
                    entry="main.cat")
    else:  # borrow-capture closure escaping through a shared stash
        main = f"""import src.lib.{{ stash, FnHolder }}
fn make() -> FnHolder {{
    val text = "{word}".to_string()
    return stash(|| text.len())
}}
fn main() -> Int32 {{
    val holder = make()
    println(holder.f())
    return 0
}}
"""
    lib = module_lib(values, value, a, b, extra)
    return Case(f"module-reject-{family}-{i}", "module-reject",
                files={"main.cat": main, "src/lib.cat": lib},
                entry="main.cat")


def gen_arena_pool_valid(rng, i):
    family = i % 6
    if family == 0:  # Arena self-reference chain through Id[Node]
        x, y, z, d = (rng.randint(1, 90) for _ in range(4))
        src = f"""shape Node {{
    value: Int32
    next: Maybe[Id[Node]]
}}
fn main() -> Int32 {{
    var arena: Arena[Node] = Arena[Node].new()
    val first = arena.alloc(Node {{ value: {x}, next: None }})
    val second = arena.alloc(Node {{ value: {y}, next: Some(first) }})
    val third = arena.alloc(Node {{ value: {z}, next: Some(second) }})
    println(arena.get(third).value)
    pick arena.get(third).next {{
        Some(id) {{ println(arena.get(id).value) }}
        None {{ println(-1) }}
    }}
    pick arena.get(second).next {{
        Some(id) {{ println(arena.get(id).value) }}
        None {{ println(-1) }}
    }}
    arena.get_mut(first).value = {x + d}
    println(arena.get(first).value)
    println(arena.len())
    return 0
}}
"""
        return Case(f"arena-pool-valid-{family}-{i}", "arena-pool-valid",
                    src, f"{z}\n{y}\n{x}\n{x + d}\n3\n")
    if family == 1:  # owned payload, reset, stale id via try_get
        word1 = rng.choice(["alpha", "beta", "gamma"])
        word2 = rng.choice(["one", "two", "three", "four"])
        src = f"""fn main() -> Int32 {{
    var arena: Arena[String] = Arena[String].new()
    val id = arena.alloc("{word1}".to_string())
    println(arena.get(id).as_str())
    arena.reset()
    println(arena.len())
    pick arena.try_get(id) {{
        Ok(text) {{ println(text.as_str()) }}
        Fail(error) {{
            pick error {{
                StaleId {{ println("stale") }}
                ForeignId {{ println("foreign") }}
                OutOfBounds {{ println("oob") }}
            }}
        }}
    }}
    val fresh = arena.alloc("{word2}".to_string())
    println(arena.get(fresh).as_str())
    println(arena.len())
    return 0
}}
"""
        return Case(f"arena-pool-valid-{family}-{i}", "arena-pool-valid",
                    src, f"{word1}\n0\nstale\n{word2}\n1\n")
    if family == 2:  # pool full try_alloc, foreign id, get_mut write
        x, y, d = (rng.randint(1, 90) for _ in range(3))
        src = f"""shape Node {{
    value: Int32
}}
fn main() -> Int32 {{
    var pool: Pool[Node, 2] = Pool[Node, 2].new()
    val first = pool.alloc(Node {{ value: {x} }})
    val second = pool.alloc(Node {{ value: {y} }})
    pick pool.try_alloc(Node {{ value: {x + y} }}) {{
        Some(id) {{ println(pool.get(id).value) }}
        None {{ println("full") }}
    }}
    var other: Pool[Node, 2] = Pool[Node, 2].new()
    val foreign_id = other.alloc(Node {{ value: {d} }})
    pick pool.try_get(foreign_id) {{
        Ok(node) {{ println(node.value) }}
        Fail(error) {{
            pick error {{
                StaleId {{ println("stale") }}
                ForeignId {{ println("foreign") }}
                OutOfBounds {{ println("oob") }}
            }}
        }}
    }}
    pool.get_mut(first).value = {x + d}
    println(pool.get(first).value + pool.get(second).value)
    println(pool.len())
    println(other.get(foreign_id).value)
    return 0
}}
"""
        return Case(f"arena-pool-valid-{family}-{i}", "arena-pool-valid",
                    src, f"full\nforeign\n{x + d + y}\n2\n{d}\n")
    if family == 3:  # static Pool take(), reset staleness, reuse
        x, y, z = (rng.randint(1, 90) for _ in range(3))
        src = f"""static pool: Pool[Int32, 3] = Pool[Int32, 3].new()
fn main() -> Int32 {{
    var taken = pool.take()
    val first = taken.alloc({x})
    val second = taken.alloc({y})
    println(taken.get(first) + taken.get(second))
    taken.reset()
    println(taken.len())
    pick taken.try_get(first) {{
        Ok(value) {{ println(value) }}
        Fail(_) {{ println("stale") }}
    }}
    val fresh = taken.alloc({z})
    println(taken.get(fresh))
    println(taken.len())
    return 0
}}
"""
        return Case(f"arena-pool-valid-{family}-{i}", "arena-pool-valid",
                    src, f"{x + y}\n0\nstale\n{z}\n1\n")
    if family == 4:  # try_alloc / try_get_mut / foreign arena id
        x, y, d = (rng.randint(1, 90) for _ in range(3))
        src = f"""shape Node {{
    value: Int32
}}
fn main() -> Int32 {{
    var arena: Arena[Node] = Arena[Node].new()
    val first = arena.alloc(Node {{ value: {x} }})
    pick arena.try_alloc(Node {{ value: {y} }}) {{
        Some(id) {{ println(arena.get(id).value) }}
        None {{ println(-1) }}
    }}
    pick arena.try_get_mut(first) {{
        Ok(node) {{ node.value = {x + d} }}
        Fail(_) {{ println(-1) }}
    }}
    println(arena.get(first).value)
    var other: Arena[Node] = Arena[Node].new()
    val foreign_id = other.alloc(Node {{ value: {d} }})
    pick arena.try_get(foreign_id) {{
        Ok(node) {{ println(node.value) }}
        Fail(error) {{
            pick error {{
                StaleId {{ println("stale") }}
                ForeignId {{ println("foreign") }}
                OutOfBounds {{ println("oob") }}
            }}
        }}
    }}
    println(arena.len())
    return 0
}}
"""
        return Case(f"arena-pool-valid-{family}-{i}", "arena-pool-valid",
                    src, f"{y}\n{x + d}\nforeign\n2\n")
    # Owned pool payloads: full try_alloc drops its payload, reset
    # drops the live prefix, slots reusable afterwards.
    word1 = rng.choice(["alpha", "beta", "gamma"])
    word2 = rng.choice(["one", "two", "three"])
    word3 = rng.choice(["red", "green", "blue", "violet"])
    src = f"""fn main() -> Int32 {{
    var pool: Pool[String, 2] = Pool[String, 2].new()
    val first = pool.alloc("{word1}".to_string())
    val second = pool.alloc("{word2}".to_string())
    pick pool.try_alloc("{word3}".to_string()) {{
        Some(id) {{ println(pool.get(id).as_str()) }}
        None {{ println("full") }}
    }}
    println(pool.get(first).len() + pool.get(second).len())
    pool.reset()
    println(pool.len())
    val fresh = pool.alloc("{word3}".to_string())
    println(pool.get(fresh).as_str())
    return 0
}}
"""
    return Case(f"arena-pool-valid-{family}-{i}", "arena-pool-valid",
                src, f"full\n{len(word1) + len(word2)}\n0\n{word3}\n")


def gen_arena_pool_reject(rng, i):
    family = i % 5
    x = rng.randint(1, 90)
    if family == 0:  # get borrow live across reset
        src = f"""shape Node {{
    value: Int32
}}
fn main() -> Int32 {{
    var arena: Arena[Node] = Arena[Node].new()
    val id = arena.alloc(Node {{ value: {x} }})
    val node = arena.get(id)
    arena.reset()
    println(node.value)
    return 0
}}
"""
    elif family == 1:  # get borrow live across alloc
        src = f"""shape Node {{
    value: Int32
}}
fn main() -> Int32 {{
    var pool: Pool[Node, 4] = Pool[Node, 4].new()
    val id = pool.alloc(Node {{ value: {x} }})
    val borrowed = pool.get(id)
    val other = pool.alloc(Node {{ value: {x + 1} }})
    println(borrowed.value)
    println(pool.get(other).value)
    return 0
}}
"""
    elif family == 2:  # borrow returned out of its arena
        src = f"""shape Node {{
    value: Int32
}}
fn make() -> ref Node {{
    var arena: Arena[Node] = Arena[Node].new()
    val id = arena.alloc(Node {{ value: {x} }})
    return arena.get(id)
}}
fn main() -> Int32 {{
    println(make().value)
    return 0
}}
"""
    elif family == 3:  # get_mut borrow live across alloc
        src = f"""shape Node {{
    value: Int32
}}
fn main() -> Int32 {{
    var arena: Arena[Node] = Arena[Node].new()
    val id = arena.alloc(Node {{ value: {x} }})
    val node = arena.get_mut(id)
    val other = arena.alloc(Node {{ value: {x + 1} }})
    node.value = {x + 2}
    println(arena.get(other).value)
    return 0
}}
"""
    else:  # get_mut borrow live across reset
        src = f"""shape Node {{
    value: Int32
}}
fn main() -> Int32 {{
    var pool: Pool[Node, 4] = Pool[Node, 4].new()
    val id = pool.alloc(Node {{ value: {x} }})
    val node = pool.get_mut(id)
    pool.reset()
    node.value = {x + 1}
    println(node.value)
    println(pool.len())
    return 0
}}
"""
    return Case(f"arena-pool-reject-{family}-{i}", "arena-pool-reject", src)


def gen_closure_valid(rng, i):
    family = i % 7
    if family == 6:  # bound dispatch at a call-only implementation
        # A storing implementation of the same contract exists
        # in the program; the borrow closure is only ever
        # instantiated at the call-only one (and a `move`
        # closure stores through the bound), so the
        # instantiation-sensitive summary must not reject it.
        base, n = rng.randint(1, 90), rng.randint(1, 9)
        src = f"""contract Runner {{
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32
}}
shape Caller {{ n: Int32 }}
implements Caller with Runner {{
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32 {{
        return f(1) + self.n
    }}
}}
shape Stash {{
    fs: Vec[fn(Int32) -> Int32]
}}
implements Stash with Runner {{
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32 {{
        self.fs.push(f)
        return 0
    }}
}}
fn run_bound[T](v: ref mut T, f: fn(Int32) -> Int32) -> Int32 with T: Runner {{
    return v.run(f)
}}
fn main() -> Int32 {{
    val base = {base}
    var caller = Caller {{ n: {n} }}
    var stash = Stash {{ fs: vec[] }}
    println(run_bound(ref mut caller, |x: Int32| x + base))
    println(run_bound(ref mut stash, move |x: Int32| x + base))
    println(stash.fs[0](1))
    return 0
}}
"""
        return Case(f"closure-valid-{family}-{i}", "closure-valid", src,
                    f"{base + 1 + n}\n0\n{base + 1}\n")
    if family == 0:  # borrow capture local + through a parameter
        word = rng.choice(["alpha", "beta", "gamma", "delta"])
        k = rng.randint(1, 20)
        src = f"""fn apply(f: fn() -> USize) -> USize {{
    return f()
}}
fn main() -> Int32 {{
    val text = "{word}".to_string()
    val bonus: USize = {k}
    val measure = || text.len() + bonus
    println(measure())
    println(apply(measure))
    println(text.as_str())
    println(text.len())
    return 0
}}
"""
        return Case(f"closure-valid-{family}-{i}", "closure-valid", src,
                    f"{len(word) + k}\n{len(word) + k}\n{word}\n"
                    f"{len(word)}\n")
    if family == 1:  # mutated move capture + move capture of owned
        x, y = rng.randint(1, 50), rng.randint(1, 50)
        word = rng.choice(["hello", "cat", "closure"])
        src = f"""fn main() -> Int32 {{
    var total = 0
    val bump = move |amount: Int32| -> {{
        total = total + amount
        return total
    }}
    println(bump({x}))
    println(bump({y}))
    val text = "{word}".to_string()
    val measure = move || text.len()
    println(measure())
    println(measure())
    return 0
}}
"""
        return Case(f"closure-valid-{family}-{i}", "closure-valid", src,
                    f"{x}\n{x + y}\n{len(word)}\n{len(word)}\n")
    if family == 2:  # returned move closure + stored in a Vec
        a, b, c, v = (rng.randint(1, 50) for _ in range(4))
        src = f"""fn make_adder(base: Int32) -> fn(Int32) -> Int32 {{
    return move |x| x + base
}}
fn main() -> Int32 {{
    val adder = make_adder({a})
    println(adder({v}))
    var fs: Vec[fn(Int32) -> Int32] = vec[]
    fs.push(move |x| x + {b})
    fs.push(make_adder({c}))
    println(fs.len())
    println(fs[0]({v}))
    println(fs[1]({v}))
    return 0
}}
"""
        return Case(f"closure-valid-{family}-{i}", "closure-valid", src,
                    f"{a + v}\n2\n{b + v}\n{c + v}\n")
    if family == 3:  # per-iteration owners, borrow + move closures
        word = rng.choice(["cat", "dog", "bird"])
        n = rng.randint(3, 6)
        total = sum(len(word) + step + len(word) for step in range(n))
        src = f"""fn main() -> Int32 {{
    var total: USize = 0
    var step = 0
    loop step < {n} {{
        val borrowed_word = "{word}".to_string()
        val offset: USize = step as USize
        val measure = || borrowed_word.len() + offset
        val owned_word = "{word}".to_string()
        val owned_len = move || owned_word.len()
        total = total + measure() + owned_len()
        step = step + 1
    }}
    println(total)
    return 0
}}
"""
        return Case(f"closure-valid-{family}-{i}", "closure-valid", src,
                    f"{total}\n")
    if family == 4:  # aggregate borrow + nested borrow inside move
        word = rng.choice(["owned", "label", "shape"])
        weight = rng.randint(1, 20)
        base = rng.choice(["base", "root", "core"])
        src = f"""shape Label {{
    text: String
    weight: USize
}}
fn main() -> Int32 {{
    val label = Label {{ text: "{word}".to_string(), weight: {weight} }}
    val label_size = || label.text.len() + label.weight
    println(label_size())
    println(label.text.as_str())
    val root = "{base}".to_string()
    val outer = move || -> {{
        val inner = || root.len()
        return inner() + 1
    }}
    println(outer())
    println(outer())
    return 0
}}
"""
        return Case(f"closure-valid-{family}-{i}", "closure-valid", src,
                    f"{len(word) + weight}\n{word}\n{len(base) + 1}\n"
                    f"{len(base) + 1}\n")
    # Move closure stored in a shape field + passed to a parameter.
    word = rng.choice(["field", "holder", "stored"])
    word2 = rng.choice(["param", "apply", "call"])
    src = f"""shape Holder {{
    f: fn() -> USize
}}
fn apply(f: fn() -> USize) -> USize {{
    return f()
}}
fn main() -> Int32 {{
    val text = "{word}".to_string()
    val holder = Holder {{ f: move || text.len() }}
    println(holder.f())
    println(holder.f())
    val other = "{word2}".to_string()
    println(apply(move || other.len()))
    return 0
}}
"""
    return Case(f"closure-valid-{family}-{i}", "closure-valid", src,
                f"{len(word)}\n{len(word)}\n{len(word2)}\n")


# Every closure reject family rejects at `claw check`: same-scope
# Vec/Arena stores (families 8/10) by sema CAT0114, the
# parameter store (family 9) by the frontend param-escape
# summary CAT0202, and the bound-dispatch store (family 11) by
# the same summary resolved per instantiation, all since
# 24 Des 2026.


def gen_closure_reject(rng, i):
    family = i % 12
    word = rng.choice(["alpha", "beta", "gamma"])
    if family == 0:  # escape: returned through a storing function
        src = f"""shape Holder {{
    f: fn() -> USize
}}
fn stash(f: fn() -> USize) -> Holder {{
    return Holder {{ f: f }}
}}
fn make() -> Holder {{
    val text = "{word}".to_string()
    return stash(|| text.len())
}}
fn main() -> Int32 {{
    val holder = make()
    println(holder.f())
    return 0
}}
"""
    elif family == 1:  # escape: assigned to an outer variable
        src = f"""fn main() -> Int32 {{
    var f: fn() -> USize = || 0 as USize
    if true {{
        val text = "{word}".to_string()
        f = || text.len()
    }}
    println(f())
    return 0
}}
"""
    elif family == 2:  # escape: pushed into an outer Vec
        src = f"""fn main() -> Int32 {{
    var fs: Vec[fn() -> USize] = vec[]
    if true {{
        val text = "{word}".to_string()
        fs.push(|| text.len())
    }}
    println(fs[0]())
    return 0
}}
"""
    elif family == 3:  # owner reused after a move capture
        src = f"""fn main() -> Int32 {{
    val text = "{word}".to_string()
    val measure = move || text.len()
    println(text.as_str())
    println(measure())
    return 0
}}
"""
    elif family == 4:  # mutating a borrow capture
        src = """fn main() -> Int32 {
    var n = 0
    val bump = || -> {
        n = n + 1
        return n
    }
    println(bump())
    println(n)
    return 0
}
"""
    elif family == 5:  # borrow closure captured by returned move closure
        src = f"""fn make() -> fn() -> USize {{
    val text = "{word}".to_string()
    val inner = || text.len()
    return move || inner()
}}
fn main() -> Int32 {{
    val f = make()
    println(f())
    return 0
}}
"""
    elif family == 6:  # escape: stored in a field of an outer holder
        src = f"""shape Holder {{
    f: fn() -> USize
}}
fn main() -> Int32 {{
    var holder = Holder {{ f: || 0 as USize }}
    if true {{
        val text = "{word}".to_string()
        holder = Holder {{ f: || text.len() }}
    }}
    println(holder.f())
    return 0
}}
"""
    elif family == 7:  # escape: returned through a generic identity
        src = f"""fn ident[T](value: T) -> T {{
    return value
}}
fn make() -> fn() -> USize {{
    val text = "{word}".to_string()
    return ident(|| text.len())
}}
fn main() -> Int32 {{
    val f = make()
    println(f())
    return 0
}}
"""
    elif family == 8:  # escape: stored in a same-scope Vec
        # The store itself is the escape (the fn type does not
        # distinguish borrow from move captures), so `check`
        # rejects it CAT0114 even though the owner is in scope.
        src = f"""fn main() -> Int32 {{
    var fs: Vec[fn() -> USize] = vec[]
    val text = "{word}".to_string()
    fs.push(|| text.len())
    println(fs[0]())
    println(text.as_str())
    return 0
}}
"""
    elif family == 9:  # escape: stored through a parameter
        # The frontend param-escape summary sees the callee's
        # store and rejects it at `check` as a coded CAT0202.
        base = rng.randint(1, 90)
        src = f"""fn store(f: fn(Int32) -> Int32) -> Vec[fn(Int32) -> Int32] {{
    var fs: Vec[fn(Int32) -> Int32] = vec[]
    fs.push(f)
    return fs
}}
fn main() -> Int32 {{
    val base = {base}
    val fs = store(|x: Int32| x + base)
    println(fs[0](1))
    return 0
}}
"""
    elif family == 10:  # escape: stored in an Arena
        # Same store escape as family 8: `check` rejects CAT0114.
        src = f"""fn make() -> Arena[fn() -> USize] {{
    var arena: Arena[fn() -> USize] = Arena[fn() -> USize].new()
    val text = "{word}".to_string()
    val id = arena.alloc(|| text.len())
    println(arena.get(id)())
    return arena
}}
fn main() -> Int32 {{
    val arena = make()
    println(arena.len())
    return 0
}}
"""
    elif family == 11:  # escape: stored through bound dispatch
        # The template names no implementation; the concrete
        # instantiation is the storing one, so the
        # instantiation-sensitive summary rejects it at `check`
        # as a coded CAT0202 (the call-only implementation in
        # the same program does not save it).
        base = rng.randint(1, 90)
        src = f"""contract Runner {{
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32
}}
shape Caller {{ n: Int32 }}
implements Caller with Runner {{
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32 {{
        return f(1) + self.n
    }}
}}
shape Stash {{
    fs: Vec[fn(Int32) -> Int32]
}}
implements Stash with Runner {{
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32 {{
        self.fs.push(f)
        return 0
    }}
}}
fn run_bound[T](v: ref mut T, f: fn(Int32) -> Int32) -> Int32 with T: Runner {{
    return v.run(f)
}}
fn main() -> Int32 {{
    val base = {base}
    var stash = Stash {{ fs: vec[] }}
    println(run_bound(ref mut stash, |x: Int32| x + base))
    println(stash.fs[0](1))
    return 0
}}
"""
    return Case(f"closure-reject-{family}-{i}", "closure-reject", src)


# ------------------------------------------------------------------
# Extension generators (2026-12-25): Set/Map/Queue model ops,
# zero-size containers, bare-case collection siblings, carrier
# merge with a payload-less branch, and closure escape through
# bound dispatch beyond the single forwarding shape. Own seeded
# streams appended after the 628-case stream, which stays
# byte-identical. Expected stdout is computed by the Python
# model in each generator, never copied from compiler output.
# Valid families are dead-code clean because the valid property
# demands no stderr in every profile, release included.
# ------------------------------------------------------------------

def _bool(value):
    return "true" if value else "false"


def probe_value(lines):
    """Last `probe = N` assignment in generated lines (model aid)."""
    value = 0
    for line in lines:
        stripped = line.strip()
        if stripped.startswith("probe = "):
            value = int(stripped.removeprefix("probe = "))
    return value


def probe_word(lines):
    word = "a"
    for line in lines:
        stripped = line.strip()
        if stripped.startswith('probe = "'):
            word = stripped.split('"')[1]
    return word


def gen_coll_model_valid(rng, i):
    """Random Set/Map/Queue op sequences checked against a model.

    Small key domains force duplicates, removal of absent keys,
    and reinsertion; the final scan pins insertion order (Set/Map)
    or FIFO order (Queue), not just membership.
    """
    family = i % 4
    lines, out = [], []
    if family == 0:  # Set[Int32]
        init = [rng.randint(0, 6) for _ in range(5)]
        model = []
        for key in init:
            if key not in model:
                model.append(key)
        lines.append(f"    var values = set({', '.join(map(str, init))})")
        lines.append("    var probe: Int32 = 0")
        lines.append("    println(values.len())")
        out.append(str(len(model)))
        for _ in range(12):
            op, key = rng.randrange(4), rng.randint(0, 6)
            if op == 0:
                lines.append(f"    println(values.insert({key}))")
                out.append(_bool(key not in model))
                if key not in model:
                    model.append(key)
            elif op == 1:
                lines.append(f"    probe = {key}")
                lines.append("    println(values.contains(ref probe))")
                out.append(_bool(key in model))
            elif op == 2:
                lines.append(f"    probe = {key}")
                lines.append("    println(values.remove(ref probe))")
                out.append(_bool(key in model))
                if key in model:
                    model.remove(key)
            else:
                lines.append("    println(values.len())")
                out.append(str(len(model)))
        lines.append("    scan item over values {")
        lines.append("        println(item)")
        lines.append("    }")
        out.extend(map(str, model))
        lines.append("    println(values.is_empty())")
        out.append(_bool(not model))
        lines.append("    println(probe)")
        out.append(str(probe_value(lines)))
    elif family == 1:  # Map[Int32, Int32]
        init = [(rng.randint(0, 5), rng.randint(10, 99))
                for _ in range(4)]
        model = {}
        for key, value in init:
            model[key] = value
        literal = ", ".join(f"{k}: {v}" for k, v in init)
        lines.append(f"    var table = map{{{literal}}}")
        lines.append("    var probe: Int32 = 0")
        lines.append("    println(table.len())")
        out.append(str(len(model)))
        for _ in range(12):
            op, key = rng.randrange(5), rng.randint(0, 5)
            if op == 0:
                value = rng.randint(10, 99)
                lines.append(
                    f"    pick table.insert({key}, {value}) {{")
                lines.append("        Some(old) { println(old) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                out.append(str(model.get(key, -1)))
                model[key] = value
            elif op == 1:
                lines.append(f"    probe = {key}")
                lines.append("    pick table.get(ref probe) {")
                lines.append("        Some(value) { println(value) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                out.append(str(model.get(key, -1)))
            elif op == 2:
                lines.append(f"    probe = {key}")
                lines.append("    println(table.contains(ref probe))")
                out.append(_bool(key in model))
            elif op == 3:
                lines.append(f"    probe = {key}")
                lines.append("    pick table.remove(ref probe) {")
                lines.append("        Some(value) { println(value) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                out.append(str(model.pop(key, -1)))
            else:
                lines.append("    println(table.len())")
                out.append(str(len(model)))
        lines.append("    scan entry over table {")
        lines.append("        println(entry.0)")
        lines.append("        println(entry.1)")
        lines.append("    }")
        for key, value in model.items():
            out.append(str(key))
            out.append(str(value))
        lines.append("    println(table.is_empty())")
        out.append(_bool(not model))
        lines.append("    println(probe)")
        out.append(str(probe_value(lines)))
    elif family == 2:  # Queue[Int32] FIFO
        model = [rng.randint(1, 90) for _ in range(3)]
        lines.append("    var queue = Queue[Int32].default()")
        for value in model:
            lines.append(f"    queue.push({value})")
        lines.append("    println(queue.len())")
        out.append(str(len(model)))
        for _ in range(12):
            op = rng.randrange(5)
            if op == 0:
                value = rng.randint(1, 90)
                lines.append(f"    queue.push({value})")
                lines.append("    println(queue.len())")
                model.append(value)
                out.append(str(len(model)))
            elif op == 1:
                value = rng.randint(1, 90)
                lines.append(f"    pick queue.try_push({value}) {{")
                lines.append("        Some(item) { println(item) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                model.append(value)
                out.append("-1")
            elif op == 2:
                lines.append("    pick queue.pop() {")
                lines.append("        Some(item) { println(item) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                out.append(str(model.pop(0) if model else -1))
            elif op == 3:
                lines.append("    println(queue.len())")
                out.append(str(len(model)))
            else:
                lines.append("    println(queue.is_empty())")
                out.append(_bool(not model))
        lines.append("    scan item over queue {")
        lines.append("        println(item)")
        lines.append("    }")
        out.extend(map(str, model))
    else:  # owned String elements in all three containers
        words = ["a", "bb", "ccc", "dd", "e"]
        set_model, map_model, queue_model = [], {}, []
        lines.append("    var words = Set[String].default()")
        lines.append("    var table = Map[String, Int32].default()")
        lines.append("    var queue = Queue[String].default()")
        lines.append('    var probe = "a".to_string()')
        for _ in range(14):
            op, word = rng.randrange(6), rng.choice(words)
            if op == 0:
                lines.append(
                    f'    println(words.insert("{word}".to_string()))')
                out.append(_bool(word not in set_model))
                if word not in set_model:
                    set_model.append(word)
            elif op == 1:
                lines.append(f'    probe = "{word}".to_string()')
                lines.append("    println(words.contains(ref probe))")
                out.append(_bool(word in set_model))
            elif op == 2:
                lines.append(f'    probe = "{word}".to_string()')
                lines.append("    println(words.remove(ref probe))")
                out.append(_bool(word in set_model))
                if word in set_model:
                    set_model.remove(word)
            elif op == 3:
                value = rng.randint(10, 99)
                lines.append(
                    f'    pick table.insert("{word}".to_string(), '
                    f"{value}) {{")
                lines.append("        Some(old) { println(old) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                out.append(str(map_model.get(word, -1)))
                map_model[word] = value
            elif op == 4:
                lines.append(f'    probe = "{word}".to_string()')
                lines.append("    pick table.get(ref probe) {")
                lines.append("        Some(value) { println(value) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                out.append(str(map_model.get(word, -1)))
            else:
                if rng.random() < 0.5:
                    lines.append(f'    queue.push("{word}".to_string())')
                    lines.append("    println(queue.len())")
                    queue_model.append(word)
                    out.append(str(len(queue_model)))
                else:
                    lines.append(f"    val popped_{len(out)} = queue.pop()")
                    lines.append(f"    pick popped_{len(out)} {{")
                    lines.append(
                        "        Some(item) { println(item.len()) }")
                    lines.append("        None { println(-1) }")
                    lines.append("    }")
                    out.append(str(len(queue_model.pop(0))
                                   if queue_model else -1))
        lines.append("    scan item over words {")
        lines.append("        println(item.len())")
        lines.append("    }")
        out.extend(str(len(word)) for word in set_model)
        lines.append("    scan entry over table {")
        lines.append("        println(entry.0.len())")
        lines.append("        println(entry.1)")
        lines.append("    }")
        for word, value in map_model.items():
            out.append(str(len(word)))
            out.append(str(value))
        lines.append("    scan item over queue {")
        lines.append("        println(item.len())")
        lines.append("    }")
        out.extend(str(len(word)) for word in queue_model)
        lines.append("    println(words.len() + table.len() "
                     "+ queue.len())")
        out.append(str(len(set_model) + len(map_model)
                       + len(queue_model)))
        lines.append("    println(probe.len())")
        out.append(str(len(probe_word(lines))))
    src = ("fn main() -> Int32 {\n" + "\n".join(lines)
           + "\n    return 0\n}\n")
    return Case(f"coll-model-valid-{family}-{i}", "coll-model-valid",
                src, "\n".join(out) + "\n")


ZERO_HEADER = """@derive(Hash, Equal, Show, Default)
shape Empty {}

@derive(Hash, Equal, Show, Default)
shape OnlyUnit {
    u: Unit
}

@derive(Hash, Equal, Show, Default)
shape Nested {
    e: Empty
    o: OnlyUnit
}

@derive(Hash, Equal, Show, Default)
shape Wrap[T] {
    v: T
}
"""


def gen_zero_size_valid(rng, i):
    family = i % 3
    lines, out = [], []
    if family == 0:  # Vec / Set / Map[Empty, V] counts
        n = rng.randint(3, 9)
        pops = rng.randint(0, n + 2)
        v1, v2, v3 = (rng.randint(10, 99) for _ in range(3))
        lines.append("    val probe = Empty {}")
        lines.append("    var values: Vec[Empty] = vec[]")
        for _ in range(n):
            lines.append("    values.push(Empty {})")
        lines.append("    println(values.len())")
        out.append(str(n))
        remaining = n
        for step in range(pops):
            lines.append(f"    val popped_{step} = values.pop()")
            lines.append(f"    pick popped_{step} {{")
            lines.append("        Some(item) { "
                         "println(item.equal(ref probe)) }")
            lines.append("        None { println(false) }")
            lines.append("    }")
            out.append(_bool(remaining > 0))
            remaining = max(0, remaining - 1)
        lines.append("    var scanned: Int32 = 0")
        lines.append("    scan item over values {")
        lines.append("        if item.equal(ref probe) "
                     "{ scanned += 1 }")
        lines.append("    }")
        lines.append("    println(scanned)")
        out.append(str(remaining))
        lines.append("    var set_values = set(Empty {}, Empty {})")
        lines.append("    println(set_values.len())")
        out.append("1")
        lines.append("    println(set_values.insert(Empty {}))")
        out.append("false")
        lines.append("    println(set_values.remove(ref probe))")
        out.append("true")
        lines.append("    println(set_values.insert(Empty {}))")
        out.append("true")
        lines.append("    println(set_values.len())")
        out.append("1")
        lines.append(f"    var table: Map[Empty, Int32] = "
                     f"map{{Empty {{}}: {v1}, Empty {{}}: {v2}}}")
        lines.append("    println(table.len())")
        out.append("1")
        lines.append("    pick table.get(ref probe) {")
        lines.append("        Some(value) { println(value) }")
        lines.append("        None { println(-1) }")
        lines.append("    }")
        out.append(str(v2))
        lines.append(f"    pick table.insert(Empty {{}}, {v3}) {{")
        lines.append("        Some(old) { println(old) }")
        lines.append("        None { println(-1) }")
        lines.append("    }")
        out.append(str(v2))
        lines.append("    pick table.remove(ref probe) {")
        lines.append("        Some(value) { println(value) }")
        lines.append("        None { println(-1) }")
        lines.append("    }")
        out.append(str(v3))
        lines.append("    println(table.is_empty())")
        out.append("true")
    elif family == 1:  # Queue / Pool / Arena zero-size payloads
        n = rng.randint(2, 7)
        pops = rng.randint(0, n + 2)
        cap = rng.randint(2, 4)
        lines.append("    val probe = Empty {}")
        lines.append("    var queue = Queue[Empty].default()")
        for _ in range(n):
            lines.append("    queue.push(Empty {})")
        lines.append("    val tried = queue.try_push(Empty {})")
        lines.append("    pick tried {")
        lines.append("        Some(_) { println(-1) }")
        lines.append("        None { println(queue.len()) }")
        lines.append("    }")
        out.append(str(n + 1))
        remaining = n + 1
        for step in range(pops):
            lines.append(f"    val popped_{step} = queue.pop()")
            lines.append(f"    pick popped_{step} {{")
            lines.append("        Some(item) { "
                         "println(item.equal(ref probe)) }")
            lines.append("        None { println(false) }")
            lines.append("    }")
            out.append(_bool(remaining > 0))
            remaining = max(0, remaining - 1)
        lines.append("    println(queue.len())")
        out.append(str(remaining))
        lines.append(f"    var pool: Pool[Empty, {cap}] = "
                     f"Pool[Empty, {cap}].new()")
        lines.append(f"    scan step over 0..{cap} {{")
        lines.append("        val id = pool.alloc(Empty {})")
        lines.append("        if step < 0 { println(-1) }")
        lines.append("        println(pool.get(id).equal(ref probe))")
        lines.append("    }")
        out.extend(["true"] * cap)
        lines.append("    val tried_alloc = pool.try_alloc(Empty {})")
        lines.append("    pick tried_alloc {")
        lines.append("        Some(id) { "
                     "println(pool.get(id).equal(ref probe)) }")
        lines.append("        None { println(false) }")
        lines.append("    }")
        out.append("false")
        lines.append("    pool.reset()")
        lines.append("    println(pool.len())")
        out.append("0")
        lines.append("    val fresh = pool.alloc(Empty {})")
        lines.append("    println(pool.get(fresh).equal(ref probe))")
        out.append("true")
        lines.append("    var arena: Arena[Empty] = Arena[Empty].new()")
        lines.append("    val first = arena.alloc(Empty {})")
        extra = rng.randint(1, 4)
        lines.append(f"    scan step over 0..{extra} {{")
        lines.append("        val id = arena.alloc(Empty {})")
        lines.append("        if step < 0 { println(-1) }")
        lines.append("        println(arena.get(id).equal(ref probe))")
        lines.append("    }")
        out.extend(["true"] * extra)
        lines.append("    println(arena.len())")
        out.append(str(1 + extra))
        lines.append("    arena.reset()")
        lines.append("    val stale = arena.try_get(first)")
        lines.append("    pick stale {")
        lines.append("        Ok(item) { "
                     "println(item.equal(ref probe)) }")
        lines.append("        Fail(error) {")
        lines.append("            pick error {")
        lines.append("                StaleId { println(\"stale\") }")
        lines.append("                ForeignId { println(\"foreign\") }")
        lines.append("                OutOfBounds { println(\"oob\") }")
        lines.append("            }")
        lines.append("        }")
        lines.append("    }")
        out.append("stale")
    else:  # Array/Span, nested, generic, Map[K, Empty]
        n = rng.randint(2, 5)
        keys = [rng.randint(0, 5) for _ in range(4)]
        model = []
        for key in keys:
            if key not in model:
                model.append(key)
        lines.append("    val probe = Empty {}")
        literal = ", ".join(["Empty {}"] * n)
        lines.append(f"    var fixed: Array[Empty, {n}] = [{literal}]")
        lines.append("    println(fixed.len())")
        out.append(str(n))
        lines.append("    var scanned: Int32 = 0")
        lines.append(f"    scan item over fixed.span(1, {n}) {{")
        lines.append("        if item.equal(ref probe) "
                     "{ scanned += 1 }")
        lines.append("    }")
        lines.append("    println(scanned)")
        out.append(str(n - 1))
        lines.append("    fixed[0] = Empty {}")
        lines.append("    println(fixed[0].equal(ref probe))")
        out.append("true")
        lines.append("    var nesteds: Vec[Nested] = "
                     "vec[Nested.default()]")
        lines.append("    nesteds.push(Nested { e: Empty {}, "
                     "o: OnlyUnit { u: () } })")
        lines.append("    println(nesteds.len())")
        out.append("2")
        lines.append("    val nested_probe = Nested.default()")
        lines.append("    scan item over nesteds {")
        lines.append("        println(item.equal(ref nested_probe))")
        lines.append("    }")
        out.extend(["true", "true"])
        lines.append("    val collected = collect(Empty {}, "
                     "Empty {}, Empty {})")
        lines.append("    println(collected.len())")
        out.append("3")
        lines.append("    val collected_set = collect_set(Empty {}, "
                     "Empty {})")
        out.extend(["true", "false"])  # collect_set insert prints
        lines.append("    println(collected_set.len())")
        out.append("1")
        lines.append("    var wraps: Vec[Wrap[Empty]] = "
                     "vec[Wrap { v: Empty {} }, Wrap[Empty].default()]")
        lines.append("    println(wraps.len())")
        out.append("2")
        lines.append("    val wrap_probe: Wrap[Empty] = "
                     "Wrap { v: Empty {} }")
        lines.append("    scan item over wraps {")
        lines.append("        println(item.equal(ref wrap_probe))")
        lines.append("    }")
        out.extend(["true", "true"])
        entries = ", ".join(f"{key}: Empty {{}}" for key in keys)
        lines.append(f"    var table: Map[Int32, Empty] = "
                     f"map{{{entries}}}")
        lines.append("    println(table.len())")
        out.append(str(len(model)))
        lines.append("    scan entry over table {")
        lines.append("        println(entry.0)")
        lines.append("        println(entry.1.equal(ref probe))")
        lines.append("    }")
        for key in model:
            out.append(str(key))
            out.append("true")
        lines.append("    var units = Queue[OnlyUnit].default()")
        lines.append("    units.push(OnlyUnit { u: () })")
        lines.append("    units.push(OnlyUnit.default())")
        lines.append("    val popped_unit = units.pop()")
        lines.append("    pick popped_unit {")
        lines.append("        Some(item) { println(item.show()) }")
        lines.append("        None { println(\"none\") }")
        lines.append("    }")
        out.append("OnlyUnit { u: () }")
        lines.append("    println(units.len())")
        out.append("1")
    helpers = ""
    header = ZERO_HEADER if family == 2 else """@derive(Hash, Equal, Show, Default)
shape Empty {}

"""
    if family == 2:
        helpers = """fn collect[T](first: T, second: T, third: T) -> Vec[T] {
    var values = vec[first, second]
    values.push(third)
    return values
}
fn collect_set[T](first: T, second: T) -> Set[T] with T: Hash, T: Equal {
    var values = Set[T].default()
    println(values.insert(first))
    println(values.insert(second))
    return values
}
"""
    src = (header + helpers + "fn main() -> Int32 {\n"
           + "\n".join(lines) + "\n    return 0\n}\n")
    return Case(f"zero-size-valid-{family}-{i}", "zero-size-valid",
                src, "\n".join(out) + "\n")


def gen_zero_size_reject(rng, i):
    """Zero-size elements get no borrow exception."""
    family = i % 6
    n = rng.randint(2, 5)
    literal = ", ".join(["Empty {}"] * n)
    bodies = [
        f"""    var values: Vec[Empty] = vec[{literal}]
    scan item over values {{
        values.push(Empty {{}})
        println(item.hash())
    }}""",
        f"""    var values: Vec[Empty] = vec[{literal}]
    val view = values.span()
    values.push(Empty {{}})
    println(view.len())""",
        """    val probe = Empty {}
    var table: Map[Empty, Int32] = map{Empty {}: 1}
    val got = table.get(ref probe)
    val old = table.insert(Empty {}, 2)
    pick got {
        Some(value) { println(value) }
        None { println(-1) }
    }
    pick old {
        Some(value) { println(value) }
        None { println(-1) }
    }""",
        """    var queue = Queue[Empty].default()
    queue.push(Empty {})
    queue.push(Empty {})
    scan item over queue {
        queue.push(Empty {})
        println(item.hash())
    }""",
        """    val probe = Empty {}
    var pool: Pool[Empty, 4] = Pool[Empty, 4].new()
    val id = pool.alloc(Empty {})
    val item = pool.get(id)
    pool.reset()
    println(item.equal(ref probe))""",
        """    val probe = Empty {}
    var values = set(Empty {})
    scan item over values {
        println(values.insert(Empty {}))
        println(item.equal(ref probe))
    }""",
    ]
    src = (ZERO_HEADER + "fn main() -> Int32 {\n" + bodies[family]
           + "\n    return 0\n}\n")
    return Case(f"zero-size-reject-{family}-{i}", "zero-size-reject",
                src)


COLOR_HEADER = """@derive(Show)
choice Color {
    red
    green
    blue
}
"""

COLOR_HASH_EQUAL = """implements Color with Hash {
    fn hash(self: ref) -> UInt64 {
        return pick self {
            red { 1 }
            green { 2 }
            blue { 3 }
        }
    }
}
implements Color with Equal {
    fn equal(self: ref, other: ref Color) -> Bool {
        return pick self {
            red { other is red }
            green { other is green }
            blue { other is blue }
        }
    }
}
"""

MAKE_COLOR = """fn make() -> Color {
    return red
}
"""


def gen_bare_case_valid(rng, i):
    """Bare case elements resolved from a determining sibling."""
    family = i % 6
    round_no = i // 6
    color = rng.choice(["green", "blue"])
    other = "blue" if color == "green" else "green"
    if family == 0:  # vec, both orders
        elems = (f"make(), {color}, {other}" if round_no % 2 == 0
                 else f"{color}, make(), {other}")
        order = (["red", color, other] if round_no % 2 == 0
                 else [color, "red", other])
        body = f"""    val values = vec[{elems}]
    scan item over values {{
        println(item.show())
    }}"""
        src = COLOR_HEADER + MAKE_COLOR + \
            "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        return Case(f"bare-case-valid-{family}-{i}",
                    "bare-case-valid", src,
                    "".join(f"{name}\n" for name in order))
    if family == 1:  # array, both orders
        elems = (f"make(), {color}, {other}" if round_no % 2 == 0
                 else f"{color}, make(), {other}")
        order = (["red", color, other] if round_no % 2 == 0
                 else [color, "red", other])
        body = f"""    val values = [{elems}]
    println(values[0].show())
    println(values[1].show())
    println(values[2].show())
    println(values.len())"""
        src = COLOR_HEADER + MAKE_COLOR + \
            "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        return Case(f"bare-case-valid-{family}-{i}",
                    "bare-case-valid", src,
                    f"{order[0]}\n{order[1]}\n{order[2]}\n3\n")
    if family == 2:  # set with a duplicate bare element
        elems = (f"make(), {color}, {color}, {other}"
                 if round_no % 2 == 0
                 else f"{color}, make(), {color}, {other}")
        order = (["red", color, other] if round_no % 2 == 0
                 else [color, "red", other])
        body = f"""    var values = set({elems})
    println(values.len())
    val probe: Color = {color}
    println(values.contains(ref probe))
    scan item over values {{
        println(item.show())
    }}"""
        src = COLOR_HEADER + COLOR_HASH_EQUAL + MAKE_COLOR + \
            "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        return Case(f"bare-case-valid-{family}-{i}",
                    "bare-case-valid", src,
                    f"3\ntrue\n{order[0]}\n{order[1]}\n{order[2]}\n")
    if family == 3:  # map value pool / map key pool
        value = rng.randint(10, 99)
        if round_no % 2 == 0:
            body = f"""    var table = map{{1: make(), 2: {color}, 3: {other}}}
    println(table.len())
    val two = 2
    pick table.get(ref two) {{
        Some(item) {{ println(item.show()) }}
        None {{ println("missing") }}
    }}"""
            src = COLOR_HEADER + MAKE_COLOR + \
                "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
            return Case(f"bare-case-valid-{family}-{i}",
                        "bare-case-valid", src, f"3\n{color}\n")
        body = f"""    var table = map{{make(): {value}, {color}: {value + 1}, {other}: {value + 2}}}
    println(table.len())
    val probe: Color = {color}
    pick table.get(ref probe) {{
        Some(item) {{ println(item) }}
        None {{ println(-1) }}
    }}"""
        src = COLOR_HEADER + COLOR_HASH_EQUAL + MAKE_COLOR + \
            "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        return Case(f"bare-case-valid-{family}-{i}",
                    "bare-case-valid", src, f"3\n{value + 1}\n")
    if family == 4:  # payload case beside a payload-less sibling
        level_value = rng.randint(1, 99)
        elems = (f"make_signal(), level({level_value})"
                 if round_no % 2 == 0
                 else f"level({level_value}), make_signal()")
        first, second = ((0, level_value) if round_no % 2 == 0
                         else (level_value, 0))
        body = f"""    val values = vec[{elems}]
    pick values[0] {{
        none {{ println(0) }}
        level(value) {{ println(value) }}
    }}
    pick values[1] {{
        none {{ println(0) }}
        level(value) {{ println(value) }}
    }}"""
        src = """choice Signal {
    none
    level(Int32)
}
fn make_signal() -> Signal {
    return none
}
""" + "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        return Case(f"bare-case-valid-{family}-{i}",
                    "bare-case-valid", src, f"{first}\n{second}\n")
    # Ambiguous name picked by the sibling; shadowed variable wins.
    if round_no % 2 == 0:
        body = """    val values = vec[make_shape(), none]
    println(values[0].show())
    println(values[1].show())"""
        src = """@derive(Show)
choice Shape {
    none
    other
}
fn make_shape() -> Shape {
    return other
}
""" + "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        return Case(f"bare-case-valid-{family}-{i}",
                    "bare-case-valid", src, "other\nnone\n")
    body = f"""    val third: Color = {color}
    println(third.show())
    val {color}: Color = {other}
    val values = vec[make(), {color}]
    println(values[0].show())
    println(values[1].show())"""
    src = COLOR_HEADER + MAKE_COLOR + \
        "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
    return Case(f"bare-case-valid-{family}-{i}", "bare-case-valid",
                src, f"{color}\nred\n{other}\n")


def gen_bare_case_reject(rng, i):
    family = i % 6
    color = rng.choice(["green", "blue"])
    other = "blue" if color == "green" else "green"
    if family == 0:  # every element bare: nothing determines
        header, body = COLOR_HEADER, f"""    val values = vec[{color}, {other}]
    println(values.len())"""
    elif family == 1:  # sibling determines a different choice
        header = COLOR_HEADER + """choice Shape {
    none
    other
}
fn make_shape() -> Shape {
    return other
}
"""
        body = f"""    val values = vec[make_shape(), {color}]
    println(values.len())"""
    elif family == 2:  # map key/value pools do not cross-determine
        header = COLOR_HEADER + COLOR_HASH_EQUAL + MAKE_COLOR
        body = f"""    val values = map{{{color}: make()}}
    println(values.len())"""
    elif family == 3:  # a single bare element has no sibling
        header, body = COLOR_HEADER, f"""    val values = vec[{color}]
    println(values.len())"""
    elif family == 4:  # numeric sibling does not declare the case
        header, body = COLOR_HEADER, f"""    val values = vec[{rng.randint(1, 9)}, {color}]
    println(values.len())"""
    elif i // 6 % 2 == 0:  # set of bare cases
        header = COLOR_HEADER + COLOR_HASH_EQUAL
        body = f"""    val values = set({color}, {other})
    println(values.len())"""
    else:  # array of bare cases
        header, body = COLOR_HEADER, f"""    val values = [{color}, {other}]
    println(values.len())"""
    src = header + "fn main() -> Int32 {\n" + body + \
        "\n    return 0\n}\n"
    return Case(f"bare-case-reject-{family}-{i}", "bare-case-reject",
                src)


CARRIER_INNER = """fn inner2(a: ref Vec[Int32], b: ref Vec[Int32], flag: Bool) -> Maybe[Span[Int32]] {
    var c: Maybe[Span[Int32]] = None
    if flag { c = Some(a.span()) } else { c = Some(b.span()) }
    return c
}
"""

CARRIER_SOLO = """contract Solo {
    fn maybe_view(self: ref) -> Maybe[Span[Int32]]
    fn span_view(self: ref) -> Span[Int32]
}
shape Holder {
    values: Vec[Int32]
}
implements Holder with Solo {
    fn maybe_view(self: ref) -> Maybe[Span[Int32]] {
        return Some(self.values.span())
    }
    fn span_view(self: ref) -> Span[Int32] {
        return self.values.span()
    }
}
"""


def gen_carrier_merge_valid(rng, i):
    """Call carrier merged with a payload-less branch, one owner.

    The flag alternates by round so both the carrier branch and
    the payload-less branch execute; mutating an owner outside
    the candidate set while the merged carrier is live is legal
    and part of every case.
    """
    family = i % 6
    live = (i // 6) % 2 == 0
    xs = [rng.randint(1, 30) for _ in range(3)]
    ys = [rng.randint(1, 30) for _ in range(3)]
    extra = rng.randint(1, 30)
    flag_expr = "other.len() == 3" if live else "other.len() == 99"
    if family in (0, 1, 2):
        grab = [
            """fn grab[T](h: ref T, flag: Bool) -> Maybe[Span[Int32]] with T: Solo {
    return if flag { h.maybe_view() } else { None }
}
""",
            """fn grab[T](h: ref T, input: Maybe[Int32]) -> Maybe[Span[Int32]] with T: Solo {
    return pick input {
        Some(_) { h.maybe_view() }
        None { None }
    }
}
""",
            """fn grab[T](h: ref T, flag: Bool) -> Maybe[Span[Int32]] with T: Solo {
    return if flag { Some(h.span_view()) } else { None }
}
""",
        ][family]
        call = ("grab(ref holder, flag)" if family != 1 else
                "grab(ref holder, Some(1))" if live else
                "grab(ref holder, None)")
        flag_line = "" if family == 1 else f"    val flag = {flag_expr}\n"
        body = f"""    var holder = Holder {{ values: vec[{", ".join(map(str, xs))}] }}
    var other = vec[{", ".join(map(str, ys))}]
{flag_line}    val merged = {call}
    other.push({extra})
    pick merged {{
        Some(view) {{ println(view[0] + view[2]) }}
        None {{ println(-1) }}
    }}
    println(other.len())
    println(other[3])
    println(holder.values[1])"""
        src = CARRIER_SOLO + grab + "fn main() -> Int32 {\n" + body \
            + "\n    return 0\n}\n"
        want = xs[0] + xs[2] if live else -1
        return Case(f"carrier-merge-valid-{family}-{i}",
                    "carrier-merge-valid", src,
                    f"{want}\n4\n{extra}\n{xs[1]}\n")
    if family == 3:  # both borrow inputs name the same owner
        body = f"""    var data = vec[{", ".join(map(str, xs))}]
    var other = vec[{", ".join(map(str, ys))}]
    val flag = {flag_expr}
    val merged: Maybe[Span[Int32]] = if flag {{ inner2(ref data, ref data, flag) }} else {{ None }}
    other.push({extra})
    pick merged {{
        Some(view) {{ println(view[0] + view[2]) }}
        None {{ println(-1) }}
    }}
    println(other[3])
    data.push({extra + 1})
    println(data[3])"""
        src = CARRIER_INNER + "fn main() -> Int32 {\n" + body \
            + "\n    return 0\n}\n"
        want = xs[0] + xs[2] if live else -1
        return Case(f"carrier-merge-valid-{family}-{i}",
                    "carrier-merge-valid", src,
                    f"{want}\n{extra}\n{extra + 1}\n")
    if family == 4:  # Ok(call) merged with Fail(...)
        value, other_value = rng.randint(1, 90), rng.randint(1, 90)
        flag_expr = (f"other.value == {other_value}" if live
                     else "other.value == -1")
        body = f"""    var holder = Holder {{ value: {value} }}
    var other = Holder {{ value: {other_value} }}
    val flag = {flag_expr}
    val merged: Result[ref Int32, ArenaError] = if flag {{ Ok(inner_ref(ref holder, ref holder, flag)) }} else {{ Fail(StaleId) }}
    other.value = {other_value + 1}
    pick merged {{
        Ok(item) {{ println(item + 1) }}
        Fail(_) {{ println(-1) }}
    }}
    println(other.value)"""
        src = """shape Holder {
    value: Int32
}
fn inner_ref(a: ref Holder, b: ref Holder, flag: Bool) -> ref Int32 {
    var r: ref Int32 = ref a.value
    if flag { r = ref a.value } else { r = ref b.value }
    return r
}
""" + "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        want = value + 1 if live else -1
        return Case(f"carrier-merge-valid-{family}-{i}",
                    "carrier-merge-valid", src,
                    f"{want}\n{other_value + 1}\n")
    # Maybe[Str] / Str merged with a static text branch.
    word = rng.choice(["alpha", "beta", "gamma"])
    other_word = rng.choice(["one", "two", "three"])
    header = """fn inner_str(a: ref String, b: ref String, flag: Bool) -> Str {
    var s: Str = a.as_str()
    if flag { s = a.as_str() } else { s = b.as_str() }
    return s
}
"""
    if i // 6 % 2 == 0:
        body = f"""    var text = "{word}".to_string()
    var other = "{other_word}".to_string()
    val flag = other.len() == {len(other_word)}
    val merged: Maybe[Str] = if flag {{ Some(inner_str(ref text, ref text, flag)) }} else {{ Some("static") }}
    other = "changed".to_string()
    pick merged {{
        Some(view) {{ println(view) }}
        None {{ println("none") }}
    }}
    println(other.as_str())
    println(text.len())"""
        want = word
    else:
        body = f"""    var text = "{word}".to_string()
    var other = "{other_word}".to_string()
    val flag = other.len() == 99
    val merged: Str = if flag {{ inner_str(ref text, ref text, flag) }} else {{ "static" }}
    other = "changed".to_string()
    println(merged)
    println(other.as_str())
    println(text.len())"""
        want = "static"
    src = header + "fn main() -> Int32 {\n" + body \
        + "\n    return 0\n}\n"
    return Case(f"carrier-merge-valid-{family}-{i}",
                "carrier-merge-valid", src,
                f"{want}\nchanged\n{len(word)}\n")


def gen_carrier_merge_reject(rng, i):
    family = i % 6
    xs = [rng.randint(1, 30) for _ in range(3)]
    ys = [rng.randint(1, 30) for _ in range(3)]
    if family == 0:  # mutate the sole candidate while live
        header = CARRIER_INNER
        body = f"""    var data = vec[{", ".join(map(str, xs))}]
    val flag = data.len() == 3
    val merged: Maybe[Span[Int32]] = if flag {{ inner2(ref data, ref data, flag) }} else {{ None }}
    data.push(4)
    pick merged {{
        Some(view) {{ println(view[0]) }}
        None {{ println(-1) }}
    }}"""
    elif family == 1:  # mutate one of two may-set candidates while live
        header = CARRIER_INNER
        body = f"""    var a = vec[{", ".join(map(str, xs))}]
    var b = vec[{", ".join(map(str, ys))}]
    val flag = a.len() == 3
    val merged: Maybe[Span[Int32]] = if flag {{ inner2(ref a, ref b, flag) }} else {{ None }}
    a.push(4)
    pick merged {{
        Some(view) {{ println(view[0]) }}
        None {{ println(-1) }}
    }}"""
    elif family == 2:  # branch-local candidate owner
        header = CARRIER_INNER
        body = f"""    var other = vec[{", ".join(map(str, ys))}]
    val flag = other.len() == 3
    val merged: Maybe[Span[Int32]] = if flag {{
        var local = vec[{", ".join(map(str, xs))}]
        if flag {{ inner2(ref local, ref local, flag) }} else {{ None }}
    }} else {{ None }}
    b.push(4)
    pick merged {{
        Some(view) {{ println(view[0]) }}
        None {{ println(-1) }}
    }}"""
    elif family == 3:  # write the candidate under an Ok merge
        value = rng.randint(1, 90)
        header = """shape Holder {
    value: Int32
}
fn inner_ref(a: ref Holder, b: ref Holder, flag: Bool) -> ref Int32 {
    var r: ref Int32 = ref a.value
    if flag { r = ref a.value } else { r = ref b.value }
    return r
}
"""
        body = f"""    var holder = Holder {{ value: {value} }}
    val flag = holder.value == {value}
    val merged: Result[ref Int32, ArenaError] = if flag {{ Ok(inner_ref(ref holder, ref holder, flag)) }} else {{ Fail(StaleId) }}
    holder.value = {value + 1}
    pick merged {{
        Ok(item) {{ println(item) }}
        Fail(_) {{ println(-1) }}
    }}"""
    elif family == 4:  # push the contract receiver's owner
        header = CARRIER_SOLO + """fn grab[T](h: ref T, flag: Bool) -> Maybe[Span[Int32]] with T: Solo {
    return if flag { h.maybe_view() } else { None }
}
"""
        body = f"""    var holder = Holder {{ values: vec[{", ".join(map(str, xs))}] }}
    val flag = holder.values.len() == 3
    val merged = grab(ref holder, flag)
    holder.values.push(4)
    pick merged {{
        Some(view) {{ println(view[0]) }}
        None {{ println(-1) }}
    }}"""
    else:  # nested two-candidate merge, mutate the other candidate
        header = CARRIER_INNER
        body = f"""    var a = vec[{", ".join(map(str, xs))}]
    var b = vec[{", ".join(map(str, ys))}]
    val flag = a.len() == 3
    val merged: Maybe[Span[Int32]] = if flag {{
        if flag {{ inner2(ref a, ref b, flag) }} else {{ None }}
    }} else {{ None }}
    b.push(4)
    pick merged {{
        Some(view) {{ println(view[0]) }}
        None {{ println(-1) }}
    }}"""
    src = header + "fn main() -> Int32 {\n" + body \
        + "\n    return 0\n}\n"
    return Case(f"carrier-merge-reject-{family}-{i}",
                "carrier-merge-reject", src)


def bound_header(wrap=False, forward2=False, amount=False):
    """Runner contract with a call-only and a storing impl."""
    if amount:
        header = """contract Runner {
    fn run(self: ref mut, f: fn(Int32) -> Int32, amount: Int32) -> Int32
}
shape Caller { n: Int32 }
implements Caller with Runner {
    fn run(self: ref mut, f: fn(Int32) -> Int32, amount: Int32) -> Int32 {
        return f(amount) + self.n
    }
}
shape Stash {
    fs: Vec[fn(Int32) -> Int32]
}
implements Stash with Runner {
    fn run(self: ref mut, f: fn(Int32) -> Int32, amount: Int32) -> Int32 {
        self.fs.push(f)
        return amount
    }
}
fn forward[T](v: ref mut T, f: fn(Int32) -> Int32, amount: Int32) -> Int32 with T: Runner {
    return v.run(f, amount)
}
"""
        return header
    header = """contract Runner {
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32
}
shape Caller { n: Int32 }
implements Caller with Runner {
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32 {
        return f(2) + self.n
    }
}
shape Stash {
    fs: Vec[fn(Int32) -> Int32]
}
implements Stash with Runner {
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32 {
        self.fs.push(f)
        return 0
    }
}
"""
    if wrap:
        header += """shape Wrap[T] { inner: T }
implements Wrap[T] with Runner with T: Runner {
    fn run(self: ref mut, f: fn(Int32) -> Int32) -> Int32 {
        return self.inner.run(f)
    }
}
"""
    header += """fn forward[T](v: ref mut T, f: fn(Int32) -> Int32) -> Int32 with T: Runner {
    return v.run(f)
}
"""
    if forward2:
        header += """fn forward2[T](v: ref mut T, f: fn(Int32) -> Int32) -> Int32 with T: Runner {
    return forward(v, f)
}
"""
    return header


BOUND_USIZE_HEADER = """contract Runner {
    fn run(self: ref mut, f: fn() -> USize) -> USize
}
shape Caller { n: USize }
implements Caller with Runner {
    fn run(self: ref mut, f: fn() -> USize) -> USize {
        return f() + self.n
    }
}
shape Stash {
    fs: Vec[fn() -> USize]
}
implements Stash with Runner {
    fn run(self: ref mut, f: fn() -> USize) -> USize {
        self.fs.push(f)
        return 0 as USize
    }
}
fn forward[T](v: ref mut T, f: fn() -> USize) -> USize with T: Runner {
    return v.run(f)
}
"""


def gen_closure_bound_valid(rng, i):
    """Borrow closure through bound dispatch that only calls it.

    A storing implementation of the same contract is always in
    the program and receives a `move` closure, so acceptance
    must come from the instantiation, not from the absence of
    a storing candidate.
    """
    family = i % 6
    base, n = rng.randint(1, 90), rng.randint(1, 9)
    if family == 0:  # two forwarding hops
        body = f"""    val base = {base}
    var caller = Caller {{ n: {n} }}
    var stash = Stash {{ fs: vec[] }}
    println(forward2(ref mut caller, |x: Int32| x + base))
    println(forward2(ref mut stash, move |x: Int32| x + base))
    println(stash.fs[0](2))
    println(base)"""
        src = bound_header(forward2=True) + \
            "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        out = f"{base + 2 + n}\n0\n{base + 2}\n{base}\n"
    elif family == 1:  # generic-impl forwarding, both impls
        body = f"""    val base = {base}
    var wrapped: Wrap[Caller] = Wrap {{ inner: Caller {{ n: {n} }} }}
    var wrapped_stash: Wrap[Stash] = Wrap {{ inner: Stash {{ fs: vec[] }} }}
    println(forward(ref mut wrapped, |x: Int32| x + base))
    println(forward(ref mut wrapped_stash, move |x: Int32| x + base))
    println(wrapped_stash.inner.fs[0](2))
    println(base)"""
        src = bound_header(wrap=True) + \
            "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        out = f"{base + 2 + n}\n0\n{base + 2}\n{base}\n"
    elif family == 2:  # nested generic impl + forwarding hop
        body = f"""    val base = {base}
    var wrapped: Wrap[Wrap[Caller]] = Wrap {{ inner: Wrap {{ inner: Caller {{ n: {n} }} }} }}
    var stash = Stash {{ fs: vec[] }}
    println(forward2(ref mut wrapped, |x: Int32| x + base))
    println(forward2(ref mut stash, move |x: Int32| x + base))
    println(stash.fs[0](2))
    println(base)"""
        src = bound_header(wrap=True, forward2=True) + \
            "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        out = f"{base + 2 + n}\n0\n{base + 2}\n{base}\n"
    elif family == 3:  # owned String capture, USize signature
        word = rng.choice(["alpha", "beta", "gamma", "delta"])
        word2 = rng.choice(["one", "two", "three"])
        body = f"""    val text = "{word}".to_string()
    val bonus: USize = {n}
    var caller = Caller {{ n: {n} }}
    var stash = Stash {{ fs: vec[] }}
    println(forward(ref mut caller, || text.len() + bonus))
    val owned = "{word2}".to_string()
    println(forward(ref mut stash, move || owned.len()))
    println(stash.fs[0]())
    println(text.as_str())"""
        src = BOUND_USIZE_HEADER + "fn main() -> Int32 {\n" + body \
            + "\n    return 0\n}\n"
        out = f"{len(word) + 2 * n}\n0\n{len(word2)}\n{word}\n"
    elif family == 4:  # bound method with an extra argument
        amount = rng.randint(1, 9)
        body = f"""    val base = {base}
    var caller = Caller {{ n: {n} }}
    var stash = Stash {{ fs: vec[] }}
    println(forward(ref mut caller, |x: Int32| x + base, {amount}))
    println(forward(ref mut stash, move |x: Int32| x + base, {amount + 1}))
    println(stash.fs[0](2))
    println(base)"""
        src = bound_header(amount=True) + \
            "fn main() -> Int32 {\n" + body + "\n    return 0\n}\n"
        out = f"{base + amount + n}\n{amount + 1}\n{base + 2}\n{base}\n"
    else:  # two bounds in one generic function
        header = bound_header().replace(
            """fn forward[T](v: ref mut T, f: fn(Int32) -> Int32) -> Int32 with T: Runner {
    return v.run(f)
}
""",
            """fn run_both[T, U](a: ref mut T, b: ref mut U, f: fn(Int32) -> Int32, g: fn(Int32) -> Int32) -> Int32 with T: Runner, U: Runner {
    return a.run(f) + b.run(g)
}
""")
        body = f"""    val base = {base}
    var caller = Caller {{ n: {n} }}
    var stash = Stash {{ fs: vec[] }}
    println(run_both(ref mut caller, ref mut stash, |x: Int32| x + base, move |x: Int32| x + base + 1))
    println(stash.fs[0](2))
    println(base)"""
        src = header + "fn main() -> Int32 {\n" + body \
            + "\n    return 0\n}\n"
        out = f"{base + 2 + n}\n{base + 3}\n{base}\n"
    return Case(f"closure-bound-valid-{family}-{i}",
                "closure-bound-valid", src, out)


def gen_closure_bound_reject(rng, i):
    """The storing instantiation of the same shapes must reject."""
    family = i % 6
    base = rng.randint(1, 90)
    if family == 0:
        header = bound_header()
        body = f"""    val base = {base}
    var stash = Stash {{ fs: vec[] }}
    println(forward(ref mut stash, |x: Int32| x + base))
    println(stash.fs[0](2))"""
    elif family == 1:
        header = bound_header(forward2=True)
        body = f"""    val base = {base}
    var stash = Stash {{ fs: vec[] }}
    println(forward2(ref mut stash, |x: Int32| x + base))
    println(stash.fs[0](2))"""
    elif family == 2:
        header = bound_header(wrap=True)
        body = f"""    val base = {base}
    var wrapped: Wrap[Stash] = Wrap {{ inner: Stash {{ fs: vec[] }} }}
    println(forward(ref mut wrapped, |x: Int32| x + base))
    println(wrapped.inner.fs[0](2))"""
    elif family == 3:
        header = bound_header(wrap=True, forward2=True)
        body = f"""    val base = {base}
    var wrapped: Wrap[Wrap[Stash]] = Wrap {{ inner: Wrap {{ inner: Stash {{ fs: vec[] }} }} }}
    println(forward2(ref mut wrapped, |x: Int32| x + base))
    println(wrapped.inner.inner.fs[0](2))"""
    elif family == 4:
        word = rng.choice(["alpha", "beta", "gamma"])
        header = BOUND_USIZE_HEADER
        body = f"""    val text = "{word}".to_string()
    var stash = Stash {{ fs: vec[] }}
    println(forward(ref mut stash, || text.len()))
    println(stash.fs[0]())"""
    else:
        header = bound_header().replace(
            """fn forward[T](v: ref mut T, f: fn(Int32) -> Int32) -> Int32 with T: Runner {
    return v.run(f)
}
""",
            """fn run_both[T, U](a: ref mut T, b: ref mut U, f: fn(Int32) -> Int32, g: fn(Int32) -> Int32) -> Int32 with T: Runner, U: Runner {
    return a.run(f) + b.run(g)
}
""")
        body = f"""    val base = {base}
    var caller = Caller {{ n: 1 }}
    var stash = Stash {{ fs: vec[] }}
    println(run_both(ref mut caller, ref mut stash, |x: Int32| x + base, |x: Int32| x + base + 1))
    println(stash.fs[0](2))"""
    src = header + "fn main() -> Int32 {\n" + body \
        + "\n    return 0\n}\n"
    return Case(f"closure-bound-reject-{family}-{i}",
                "closure-bound-reject", src)


# ------------------------------------------------------------------
# Extension generators (2026-12-25, second slice): shape keys with a
# hand-written constant Hash (total collision: every key lands in
# the same hash slot, so only the hand-written Equal discriminates)
# in Set/Map, modelled op-by-op in Python. Own seeded stream
# appended after the 778-case stream, which stays byte-identical.
# Every valid case is emitted twice -- debug and an exact-stdout
# --release twin -- because the property under test is that total
# collision semantics (duplicate keeps the first key, replacement
# keeps key and position, removal shifts, reinsertion appends,
# scan is insertion order, owned payloads drop) are identical in
# both modes, not sampled. Trap twins pin the named trap a
# trapping hand-written Hash/Equal must surface in both modes.
# ------------------------------------------------------------------

CONST_HASH_WORDS = ["a", "bb", "ccc", "dddd", "ee", "ffffff"]
CONST_HASH_VALUES = [0, 7, 42, 18446744073709551615]


def _key_header(const):
    return f"""shape Key {{
    id: Int32
    tag: String
}}

implements Key with Hash {{
    fn hash(self: ref) -> UInt64 {{
        return {const}
    }}
}}

implements Key with Equal {{
    fn equal(self: ref, other: ref Key) -> Bool {{
        return self.id == other.id
    }}
}}

"""


def _key_expr(key_id, tag):
    return f'Key {{ id: {key_id}, tag: "{tag}".to_string() }}'


def gen_const_hash_key_valid(rng, i):
    """Set/Map over constant-hash shape keys vs a Python model.

    Equal discriminates on a subset of the fields, so a duplicate
    insert carries a different owned payload than the stored key:
    the scan proves the first key (and its payload) is kept, the
    incoming duplicate dropped. Small id domains force duplicates,
    absent removes, and reinsertion under total collision.
    """
    family = i % 6
    const = rng.choice(CONST_HASH_VALUES)
    lines, out = [], []
    header = _key_header(const)
    if family == 0:  # Set[Key], Equal on id only
        init = [(rng.randint(0, 5), rng.choice(CONST_HASH_WORDS))
                for _ in range(4)]
        model = []
        for key_id, tag in init:
            if key_id not in [entry[0] for entry in model]:
                model.append((key_id, tag))
        literal = ", ".join(_key_expr(k, t) for k, t in init)
        lines.append(f"    var values = set({literal})")
        lines.append(f"    var probe = {_key_expr(0, 'p')}")
        probe_id = 0
        lines.append("    println(probe.hash())")
        out.append(str(const))
        lines.append(f"    val same = {_key_expr(0, 'zz')}")
        lines.append("    println(probe.equal(ref same))")
        out.append("true")
        lines.append("    println(values.len())")
        out.append(str(len(model)))
        for _ in range(14):
            op, key_id = rng.randrange(4), rng.randint(0, 5)
            if op == 0:
                tag = rng.choice(CONST_HASH_WORDS)
                lines.append(
                    f"    println(values.insert({_key_expr(key_id, tag)}))")
                present = key_id in [entry[0] for entry in model]
                out.append(_bool(not present))
                if not present:
                    model.append((key_id, tag))
            elif op == 1:
                probe_id = key_id
                lines.append(f"    probe = {_key_expr(key_id, 'q')}")
                lines.append("    println(values.contains(ref probe))")
                out.append(_bool(
                    key_id in [entry[0] for entry in model]))
            elif op == 2:
                probe_id = key_id
                lines.append(f"    probe = {_key_expr(key_id, 'q')}")
                lines.append("    println(values.remove(ref probe))")
                present = key_id in [entry[0] for entry in model]
                out.append(_bool(present))
                if present:
                    model = [entry for entry in model
                             if entry[0] != key_id]
            else:
                lines.append("    println(values.len())")
                out.append(str(len(model)))
        lines.append("    scan item over values {")
        lines.append("        println(item.id)")
        lines.append("        println(item.tag.len())")
        lines.append("    }")
        for key_id, tag in model:
            out.append(str(key_id))
            out.append(str(len(tag)))
        lines.append("    println(values.is_empty())")
        out.append(_bool(not model))
        lines.append("    println(probe.id)")
        out.append(str(probe_id))
    elif family == 1:  # Map[Key, String], Equal on id only
        init = [(rng.randint(0, 5), rng.choice(CONST_HASH_WORDS),
                 rng.choice(CONST_HASH_WORDS)) for _ in range(3)]
        model = {}
        for key_id, tag, value in init:
            if key_id in model:
                model[key_id] = (model[key_id][0], value)
            else:
                model[key_id] = (tag, value)
        literal = ", ".join(
            f'{_key_expr(k, t)}: "{v}".to_string()'
            for k, t, v in init)
        lines.append(f"    var table = map{{{literal}}}")
        lines.append(f"    var probe = {_key_expr(0, 'p')}")
        probe_id = 0
        lines.append("    println(probe.hash())")
        out.append(str(const))
        lines.append("    println(table.len())")
        out.append(str(len(model)))
        counter = 0
        for _ in range(14):
            op, key_id = rng.randrange(5), rng.randint(0, 5)
            if op == 0:
                tag = rng.choice(CONST_HASH_WORDS)
                value = rng.choice(CONST_HASH_WORDS)
                lines.append(
                    f"    val old_{counter} = table.insert("
                    f'{_key_expr(key_id, tag)}, "{value}".to_string())')
                lines.append(f"    pick old_{counter} {{")
                lines.append(
                    "        Some(old) { println(old.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(model[key_id][1]))
                           if key_id in model else "-1")
                if key_id in model:
                    model[key_id] = (model[key_id][0], value)
                else:
                    model[key_id] = (tag, value)
            elif op == 1:
                probe_id = key_id
                lines.append(f"    probe = {_key_expr(key_id, 'q')}")
                lines.append(
                    f"    val got_{counter} = table.get(ref probe)")
                lines.append(f"    pick got_{counter} {{")
                lines.append(
                    "        Some(value) { println(value.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(model[key_id][1]))
                           if key_id in model else "-1")
            elif op == 2:
                probe_id = key_id
                lines.append(f"    probe = {_key_expr(key_id, 'q')}")
                lines.append("    println(table.contains(ref probe))")
                out.append(_bool(key_id in model))
            elif op == 3:
                probe_id = key_id
                lines.append(f"    probe = {_key_expr(key_id, 'q')}")
                lines.append(
                    f"    val gone_{counter} = "
                    "table.remove(ref probe)")
                lines.append(f"    pick gone_{counter} {{")
                lines.append(
                    "        Some(value) { println(value.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(model.pop(key_id)[1]))
                           if key_id in model else "-1")
            else:
                lines.append("    println(table.len())")
                out.append(str(len(model)))
        lines.append("    scan entry over table {")
        lines.append("        println(entry.0.id)")
        lines.append("        println(entry.0.tag.len())")
        lines.append("        println(entry.1.len())")
        lines.append("    }")
        for key_id, (tag, value) in model.items():
            out.append(str(key_id))
            out.append(str(len(tag)))
            out.append(str(len(value)))
        lines.append("    println(table.is_empty())")
        out.append(_bool(not model))
        lines.append("    println(probe.id)")
        out.append(str(probe_id))
    elif family == 2:  # two-field Equal + zero-size fields
        header = f"""@derive(Equal)
shape Empty {{}}

shape Pair {{
    a: Int32
    b: Int32
    u: Unit
    e: Empty
}}

implements Pair with Hash {{
    fn hash(self: ref) -> UInt64 {{
        return {const}
    }}
}}

implements Pair with Equal {{
    fn equal(self: ref, other: ref Pair) -> Bool {{
        return self.a == other.a and self.b == other.b and self.u.equal(ref other.u) and self.e.equal(ref other.e)
    }}
}}

"""
        def pair_expr(a, b):
            return (f"Pair {{ a: {a}, b: {b}, u: (), "
                    "e: Empty {} }")
        set_model, map_model = [], {}
        lines.append("    var values = Set[Pair].default()")
        lines.append("    var table = Map[Pair, Int32].default()")
        lines.append(f"    var probe = {pair_expr(0, 0)}")
        probe_pair = (0, 0)
        lines.append("    println(probe.hash())")
        out.append(str(const))
        lines.append(f"    val partial = {pair_expr(0, 1)}")
        lines.append("    println(probe.equal(ref partial))")
        out.append("false")
        counter = 0
        for _ in range(16):
            op = rng.randrange(6)
            pair = (rng.randint(0, 2), rng.randint(0, 2))
            if op == 0:
                lines.append(
                    f"    println(values.insert({pair_expr(*pair)}))")
                out.append(_bool(pair not in set_model))
                if pair not in set_model:
                    set_model.append(pair)
            elif op == 1:
                probe_pair = pair
                lines.append(f"    probe = {pair_expr(*pair)}")
                lines.append("    println(values.contains(ref probe))")
                out.append(_bool(pair in set_model))
            elif op == 2:
                probe_pair = pair
                lines.append(f"    probe = {pair_expr(*pair)}")
                lines.append("    println(values.remove(ref probe))")
                out.append(_bool(pair in set_model))
                if pair in set_model:
                    set_model.remove(pair)
            elif op == 3:
                value = rng.randint(10, 99)
                lines.append(
                    f"    val old_{counter} = table.insert("
                    f"{pair_expr(*pair)}, {value})")
                lines.append(f"    pick old_{counter} {{")
                lines.append("        Some(old) { println(old) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(map_model.get(pair, -1)))
                map_model[pair] = value
            elif op == 4:
                probe_pair = pair
                lines.append(f"    probe = {pair_expr(*pair)}")
                lines.append(
                    f"    val got_{counter} = table.get(ref probe)")
                lines.append(f"    pick got_{counter} {{")
                lines.append(
                    "        Some(value) { println(value) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(map_model.get(pair, -1)))
            else:
                probe_pair = pair
                lines.append(f"    probe = {pair_expr(*pair)}")
                lines.append(
                    f"    val gone_{counter} = "
                    "table.remove(ref probe)")
                lines.append(f"    pick gone_{counter} {{")
                lines.append(
                    "        Some(value) { println(value) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(map_model.pop(pair, -1)))
        lines.append("    scan item over values {")
        lines.append("        println(item.a)")
        lines.append("        println(item.b)")
        lines.append("    }")
        for a, b in set_model:
            out.append(str(a))
            out.append(str(b))
        lines.append("    scan entry over table {")
        lines.append("        println(entry.0.a)")
        lines.append("        println(entry.0.b)")
        lines.append("        println(entry.1)")
        lines.append("    }")
        for (a, b), value in map_model.items():
            out.append(str(a))
            out.append(str(b))
            out.append(str(value))
        lines.append("    println(values.len() + table.len())")
        out.append(str(len(set_model) + len(map_model)))
        lines.append("    println(probe.a + probe.b)")
        out.append(str(probe_pair[0] + probe_pair[1]))
    elif family == 3:  # zero-size Unit key, manual constant Hash
        header = f"""shape OnlyUnit {{
    u: Unit
}}

implements OnlyUnit with Hash {{
    fn hash(self: ref) -> UInt64 {{
        return {const}
    }}
}}

implements OnlyUnit with Equal {{
    fn equal(self: ref, other: ref OnlyUnit) -> Bool {{
        return self.u.equal(ref other.u)
    }}
}}

"""
        set_model, map_model = False, None
        lines.append("    var values = Set[OnlyUnit].default()")
        lines.append(
            "    var table = Map[OnlyUnit, String].default()")
        lines.append("    val probe = OnlyUnit { u: () }")
        lines.append("    println(probe.hash())")
        out.append(str(const))
        lines.append("    println(probe.equal(ref probe))")
        out.append("true")
        counter = 0
        for _ in range(12):
            op = rng.randrange(6)
            if op == 0:
                lines.append(
                    "    println(values.insert(OnlyUnit { u: () }))")
                out.append(_bool(not set_model))
                set_model = True
            elif op == 1:
                lines.append("    println(values.contains(ref probe))")
                out.append(_bool(set_model))
            elif op == 2:
                lines.append("    println(values.remove(ref probe))")
                out.append(_bool(set_model))
                set_model = False
            elif op == 3:
                value = rng.choice(CONST_HASH_WORDS)
                lines.append(
                    f"    val old_{counter} = table.insert("
                    f'OnlyUnit {{ u: () }}, "{value}".to_string())')
                lines.append(f"    pick old_{counter} {{")
                lines.append(
                    "        Some(old) { println(old.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(map_model))
                           if map_model is not None else "-1")
                map_model = value
            elif op == 4:
                lines.append(
                    f"    val got_{counter} = table.get(ref probe)")
                lines.append(f"    pick got_{counter} {{")
                lines.append(
                    "        Some(value) { println(value.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(map_model))
                           if map_model is not None else "-1")
            else:
                lines.append(
                    f"    val gone_{counter} = "
                    "table.remove(ref probe)")
                lines.append(f"    pick gone_{counter} {{")
                lines.append(
                    "        Some(value) { println(value.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(map_model))
                           if map_model is not None else "-1")
                map_model = None
        lines.append("    var scanned: Int32 = 0")
        lines.append("    scan item over values {")
        lines.append(
            "        if item.equal(ref probe) { scanned += 1 }")
        lines.append("    }")
        lines.append("    println(scanned)")
        out.append(str(1 if set_model else 0))
        lines.append("    scan entry over table {")
        lines.append(
            "        println(entry.0.equal(ref probe))")
        lines.append("        println(entry.1.len())")
        lines.append("    }")
        if map_model is not None:
            out.append("true")
            out.append(str(len(map_model)))
        lines.append("    println(values.len() + table.len())")
        out.append(str((1 if set_model else 0)
                       + (1 if map_model is not None else 0)))
        lines.append("    println(values.is_empty())")
        out.append(_bool(not set_model))
        lines.append("    println(table.is_empty())")
        out.append(_bool(map_model is None))
    elif family == 4:  # nested owned payload in the key (drop)
        header = f"""shape BagKey {{
    id: Int32
    items: Vec[String]
}}

implements BagKey with Hash {{
    fn hash(self: ref) -> UInt64 {{
        return {const}
    }}
}}

implements BagKey with Equal {{
    fn equal(self: ref, other: ref BagKey) -> Bool {{
        return self.id == other.id
    }}
}}

"""
        def bag_expr(key_id, words):
            items = ", ".join(f'"{w}".to_string()' for w in words)
            return f"BagKey {{ id: {key_id}, items: vec[{items}] }}"
        def bag_model(words):
            return (len(words), sum(len(w) for w in words))
        set_model, map_model = {}, {}
        lines.append("    var values = Set[BagKey].default()")
        lines.append("    var table = Map[BagKey, String].default()")
        lines.append(f"    var probe = {bag_expr(0, [])}")
        probe_id = 0
        lines.append("    println(probe.hash())")
        out.append(str(const))
        counter = 0
        for _ in range(14):
            op, key_id = rng.randrange(6), rng.randint(0, 5)
            if op == 0:
                words = [rng.choice(CONST_HASH_WORDS)
                         for _ in range(rng.randint(0, 3))]
                lines.append(
                    f"    println(values.insert("
                    f"{bag_expr(key_id, words)}))")
                out.append(_bool(key_id not in set_model))
                if key_id not in set_model:
                    set_model[key_id] = bag_model(words)
            elif op == 1:
                probe_id = key_id
                lines.append(f"    probe = {bag_expr(key_id, ['z'])}")
                lines.append("    println(values.contains(ref probe))")
                out.append(_bool(key_id in set_model))
            elif op == 2:
                probe_id = key_id
                lines.append(f"    probe = {bag_expr(key_id, ['z'])}")
                lines.append("    println(values.remove(ref probe))")
                out.append(_bool(key_id in set_model))
                set_model.pop(key_id, None)
            elif op == 3:
                words = [rng.choice(CONST_HASH_WORDS)
                         for _ in range(rng.randint(0, 3))]
                value = rng.choice(CONST_HASH_WORDS)
                lines.append(
                    f"    val old_{counter} = table.insert("
                    f'{bag_expr(key_id, words)}, "{value}".to_string())')
                lines.append(f"    pick old_{counter} {{")
                lines.append(
                    "        Some(old) { println(old.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(map_model[key_id][2]))
                           if key_id in map_model else "-1")
                if key_id in map_model:
                    kept = map_model[key_id]
                    map_model[key_id] = (kept[0], kept[1], value)
                else:
                    count, total = bag_model(words)
                    map_model[key_id] = (count, total, value)
            elif op == 4:
                probe_id = key_id
                lines.append(f"    probe = {bag_expr(key_id, ['z'])}")
                lines.append(
                    f"    val got_{counter} = table.get(ref probe)")
                lines.append(f"    pick got_{counter} {{")
                lines.append(
                    "        Some(value) { println(value.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(map_model[key_id][2]))
                           if key_id in map_model else "-1")
            else:
                probe_id = key_id
                lines.append(f"    probe = {bag_expr(key_id, ['z'])}")
                lines.append(
                    f"    val gone_{counter} = "
                    "table.remove(ref probe)")
                lines.append(f"    pick gone_{counter} {{")
                lines.append(
                    "        Some(value) { println(value.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(map_model.pop(key_id)[2]))
                           if key_id in map_model else "-1")
        lines.append("    scan item over values {")
        lines.append("        println(item.id)")
        lines.append("        println(item.items.len())")
        lines.append("        var total: USize = 0")
        lines.append("        scan word over item.items {")
        lines.append("            total += word.len()")
        lines.append("        }")
        lines.append("        println(total)")
        lines.append("    }")
        for key_id, (count, total) in set_model.items():
            out.append(str(key_id))
            out.append(str(count))
            out.append(str(total))
        lines.append("    scan entry over table {")
        lines.append("        println(entry.0.id)")
        lines.append("        println(entry.0.items.len())")
        lines.append("        println(entry.1.len())")
        lines.append("    }")
        for key_id, (count, total, value) in map_model.items():
            out.append(str(key_id))
            out.append(str(count))
            out.append(str(len(value)))
        lines.append("    println(values.len() + table.len())")
        out.append(str(len(set_model) + len(map_model)))
        lines.append("    println(probe.id)")
        out.append(str(probe_id))
    else:  # growth under total collision: permuted Set + loop Map
        # Insertion order is the arithmetic permutation
        # (step * stride) % prime, computed identically by the
        # generated loop and the Python model, so the source
        # stays small (an unrolled 60-insert main builds too
        # slowly under --release for the gate timeout) while
        # growth, mass removal, and reinsertion still run over
        # 36-60 totally colliding keys.
        prime = rng.choice([61, 67, 71, 73, 79, 83, 89, 97])
        n = rng.randint(36, prime - 1)
        stride = rng.randint(2, prime - 2)
        ids = [(step * stride) % prime for step in range(n)]
        word = rng.choice(CONST_HASH_WORDS)
        word2 = rng.choice(
            [w for w in CONST_HASH_WORDS if len(w) != len(word)])
        lines.append("    var values = Set[Key].default()")
        lines.append("    var inserted: Int32 = 0")
        lines.append(f"    scan step over 0..{n} {{")
        lines.append(
            f"        val key_id = (step * {stride}) % {prime}")
        lines.append(
            f'        if values.insert(Key {{ id: key_id, '
            f'tag: "{word}".to_string() }})'
            " { inserted += 1 }")
        lines.append("    }")
        lines.append("    println(inserted)")
        out.append(str(n))
        lines.append("    var again: Int32 = 0")
        lines.append(f"    scan step over 0..{n} {{")
        lines.append(
            f"        val key_id = (step * {stride}) % {prime}")
        lines.append(
            f'        if values.insert(Key {{ id: key_id, '
            f'tag: "{word2}".to_string() }})'
            " { again += 1 }")
        lines.append("    }")
        lines.append("    println(again)")
        out.append("0")
        removed = ids[::2]
        lines.append("    var removed_count: Int32 = 0")
        lines.append(f"    scan step over 0..{n} {{")
        lines.append("        if step % 2 == 0 {")
        lines.append(
            f"            val key_id = (step * {stride}) % {prime}")
        lines.append(
            f'            val probe = Key {{ id: key_id, '
            f'tag: "{word2}".to_string() }}')
        lines.append(
            "            if values.remove(ref probe)"
            " { removed_count += 1 }")
        lines.append("        }")
        lines.append("    }")
        lines.append("    println(removed_count)")
        out.append(str(len(removed)))
        lines.append("    println(values.len())")
        out.append(str(n - len(removed)))
        for key_id in (ids[1], removed[0], prime + n):
            lines.append(
                f"    val check_{key_id} = "
                f"{_key_expr(key_id, 'q')}")
            lines.append(
                f"    println(values.contains(ref check_{key_id}))")
            out.append(_bool(key_id in ids[1::2]))
        # Reinsert the removed ids in reverse step order with
        # the second tag, appended after the survivors.
        reinsert_order = [ids[step] for step in range(n - 1, -1, -1)
                          if step % 2 == 0]
        lines.append("    var reinserted: Int32 = 0")
        lines.append(f"    scan step over 0..{n} {{")
        lines.append(f"        val rev = {n - 1} - step")
        lines.append("        if rev % 2 == 0 {")
        lines.append(
            f"            val key_id = (rev * {stride}) % {prime}")
        lines.append(
            f'            if values.insert(Key {{ id: key_id, '
            f'tag: "{word2}".to_string() }})'
            " { reinserted += 1 }")
        lines.append("        }")
        lines.append("    }")
        lines.append("    println(reinserted)")
        out.append(str(len(removed)))
        lines.append("    scan item over values {")
        lines.append("        println(item.id)")
        lines.append("        println(item.tag.len())")
        lines.append("    }")
        for key_id in ids[1::2]:
            out.append(str(key_id))
            out.append(str(len(word)))
        for key_id in reinsert_order:
            out.append(str(key_id))
            out.append(str(len(word2)))
        # Map growth by loop: sequential ids, even removal, even
        # reinsertion appended after the odds, exact scan.
        m = rng.randint(30, 50)
        mul = rng.randint(2, 9)
        word = rng.choice(CONST_HASH_WORDS)
        lines.append("    var table = Map[Key, Int32].default()")
        lines.append("    var replaced: Int32 = 0")
        lines.append(f"    scan step over 0..{m} {{")
        lines.append(
            f'        val old = table.insert('
            f'Key {{ id: step, tag: "{word}".to_string() }}, '
            f"step * {mul})")
        lines.append("        pick old {")
        lines.append(
            "            Some(previous) { replaced += previous"
            " - previous + 1 }")
        lines.append("            None { replaced += 0 }")
        lines.append("        }")
        lines.append("    }")
        lines.append("    println(replaced)")
        out.append("0")
        lines.append("    println(table.len())")
        out.append(str(m))
        lines.append(f"    scan step over 0..{m} {{")
        lines.append("        if step % 2 == 0 {")
        lines.append(
            f'            val probe = Key {{ id: step, '
            f'tag: "{word}".to_string() }}')
        lines.append(
            "            val gone = table.remove(ref probe)")
        lines.append("            pick gone {")
        lines.append(
            "                Some(value) { println(value) }")
        lines.append("                None { println(-1) }")
        lines.append("            }")
        lines.append("        }")
        lines.append("    }")
        out.extend(str(step * mul) for step in range(0, m, 2))
        lines.append(f"    scan step over 0..{m} {{")
        lines.append("        if step % 2 == 0 {")
        lines.append(
            f'            val old = table.insert('
            f'Key {{ id: step, tag: "{word}".to_string() }}, '
            f"step * {mul} + 1)")
        lines.append("            pick old {")
        lines.append(
            "                Some(previous) { println(previous) }")
        lines.append("                None { println(-1) }")
        lines.append("            }")
        lines.append("        }")
        lines.append("    }")
        out.extend("-1" for _ in range(0, m, 2))
        lines.append("    scan entry over table {")
        lines.append("        println(entry.0.id)")
        lines.append("        println(entry.0.tag.len())")
        lines.append("        println(entry.1)")
        lines.append("    }")
        for step in list(range(1, m, 2)) + list(range(0, m, 2)):
            out.append(str(step))
            out.append(str(len(word)))
            out.append(str(step * mul + (1 if step % 2 == 0 else 0)))
        lines.append("    println(table.len())")
        out.append(str(m))
    src = (header + "fn main() -> Int32 {\n" + "\n".join(lines)
           + "\n    return 0\n}\n")
    return Case(f"const-hash-key-valid-{family}-{i}",
                "const-hash-key-valid", src, "\n".join(out) + "\n")


def gen_const_hash_key_trap(rng, i):
    """A trapping hand-written Hash/Equal surfaces its named trap.

    The defect is inside the user's contract implementation, not
    the container: overflow in Hash on insert or on a lookup probe,
    division by zero in Equal when a duplicate insert compares
    equal ids under total collision. Both modes must stop at the
    named fatal trap, never a silent crash or a wrong answer.
    """
    family = i % 3
    k = rng.randint(1, 9)
    if family == 0:  # Hash overflow on insert
        header = """shape Key {
    id: Int32
}

implements Key with Hash {
    fn hash(self: ref) -> UInt64 {
        return (self.id as UInt64) + 18446744073709551615
    }
}

implements Key with Equal {
    fn equal(self: ref, other: ref Key) -> Bool {
        return self.id == other.id
    }
}

"""
        body = f"""    var values = Set[Key].default()
    println(values.insert(Key {{ id: 0 }}))
    println(values.len())
    println(values.insert(Key {{ id: {k} }}))"""
        expect_text = "fatal: integer overflow"
    elif family == 1:  # Equal division by zero on duplicate insert
        const = rng.choice(CONST_HASH_VALUES)
        header = f"""shape Key {{
    id: Int32
}}

implements Key with Hash {{
    fn hash(self: ref) -> UInt64 {{
        return {const}
    }}
}}

implements Key with Equal {{
    fn equal(self: ref, other: ref Key) -> Bool {{
        val diff = self.id - other.id
        val quotient = 100 / diff
        if quotient == 999 {{
            return true
        }}
        return false
    }}
}}

"""
        other = k + rng.randint(1, 9)
        body = f"""    var values = Set[Key].default()
    println(values.insert(Key {{ id: {k} }}))
    println(values.insert(Key {{ id: {other} }}))
    println(values.len())
    println(values.insert(Key {{ id: {k} }}))"""
        expect_text = "fatal: integer division or remainder by zero"
    else:  # Hash overflow on a lookup probe (contains/remove/get)
        header = """shape Key {
    id: Int32
}

implements Key with Hash {
    fn hash(self: ref) -> UInt64 {
        return (self.id as UInt64) + 18446744073709551615
    }
}

implements Key with Equal {
    fn equal(self: ref, other: ref Key) -> Bool {
        return self.id == other.id
    }
}

"""
        probe_op = rng.randrange(3)
        if probe_op == 0:
            body = f"""    var values = Set[Key].default()
    println(values.insert(Key {{ id: 0 }}))
    val probe = Key {{ id: {k} }}
    println(values.contains(ref probe))"""
        elif probe_op == 1:
            body = f"""    var values = Set[Key].default()
    println(values.insert(Key {{ id: 0 }}))
    val probe = Key {{ id: {k} }}
    println(values.remove(ref probe))"""
        else:
            body = f"""    var table = Map[Key, Int32].default()
    val inserted = table.insert(Key {{ id: 0 }}, {k})
    pick inserted {{
        Some(old) {{ println(old) }}
        None {{ println(-1) }}
    }}
    val probe = Key {{ id: {k} }}
    val got = table.get(ref probe)
    pick got {{
        Some(value) {{ println(value) }}
        None {{ println(-1) }}
    }}"""
        expect_text = "fatal: integer overflow"
    src = (header + "fn main() -> Int32 {\n"
           '    println("before")\n' + body
           + '\n    println("after")\n    return 0\n}\n')
    return Case(f"trap-const-hash-key-{family}-{i}",
                "trap-const-hash-key", src, expect_text=expect_text)


# ------------------------------------------------------------------
# Extension generators (2026-12-25, third slice): constant-hash
# choice keys and generic Wrap[T] keys in Set/Map. The shape-key
# slice recorded these as residual: a choice derives neither Hash
# nor Equal, so both are hand-written and Equal must discriminate
# variant first and payload subset second (alpha(1, tag) and
# beta(1) share a hash and an id yet are distinct keys; a duplicate
# alpha carries a different tag code and the stored one is kept).
# The owned-payload form alpha(String) can be picked through a
# ref since integration batch 28 (pick-ref binds the owned payload as a
# read-only `ref payload`), so a discriminating Equal over its
# payload is writable; that family keeps the variant-only Equal
# via `is` as a generator-coverage choice and pins the kept
# owned payload with the derived Show scan.
# The generic key's hand-written Hash/Equal are unconditional over
# T (no T: Hash bound), so Wrap[String], Wrap[Vec[String]],
# Wrap[Wrap[String]], and zero-size Wrap[Empty] all collide in one
# slot and only the id discriminates. Own seeded streams appended
# after the 850-case stream, which stays byte-identical. Every
# valid/trap case also runs as an exact --release twin.
# ------------------------------------------------------------------

def _choice_key_header(const):
    return """choice Key {
    alpha(Int32, Int32)
    beta(Int32)
    gamma
}

implements Key with Hash {
    fn hash(self: ref) -> UInt64 {
        return %d
    }
}

implements Key with Equal {
    fn equal(self: ref, other: ref Key) -> Bool {
        pick self {
            alpha(id, _) {
                pick other {
                    alpha(other_id, _) { return id == other_id }
                    beta(_) { return false }
                    gamma { return false }
                }
            }
            beta(id) {
                pick other {
                    alpha(_, _) { return false }
                    beta(other_id) { return id == other_id }
                    gamma { return false }
                }
            }
            gamma {
                pick other {
                    alpha(_, _) { return false }
                    beta(_) { return false }
                    gamma { return true }
                }
            }
        }
    }
}

fn key_code(key: ref Key) -> Int32 {
    pick key {
        alpha(_, _) { return 1 }
        beta(_) { return 2 }
        gamma { return 3 }
    }
}

fn key_id(key: ref Key) -> Int32 {
    pick key {
        alpha(id, _) { return id }
        beta(id) { return id }
        gamma { return -1 }
    }
}

fn key_tag(key: ref Key) -> Int32 {
    pick key {
        alpha(_, tag) { return tag }
        beta(_) { return -1 }
        gamma { return -1 }
    }
}

""" % const


def _choice_key_expr(variant, key_id, tag):
    if variant == 1:
        return f"alpha({key_id}, {tag})"
    if variant == 2:
        return f"beta({key_id})"
    return "gamma"


def _choice_key_model(variant, key_id, tag):
    # (variant, id, stored tag code); identity is (variant, id).
    if variant == 1:
        return (1, key_id, tag)
    if variant == 2:
        return (2, key_id, -1)
    return (3, -1, -1)


def gen_choice_hash_key_valid(rng, i):
    """Set/Map over constant-hash choice keys vs a Python model.

    Equal discriminates variant, then id; the alpha tag code is
    payload outside Equal, so a duplicate alpha proves the stored
    key is kept, while alpha(k) and beta(k) prove variant
    discrimination under total collision. The fourth family is
    the owned-payload form (alpha(String)): pick-ref (integration batch 28)
    binds its owned payload as `ref payload`, so a discriminating
    Equal is writable; the family keeps the variant-only form as
    a coverage choice and the derived Show scan pins which owned
    payload was kept.
    """
    family = i % 4
    const = rng.choice(CONST_HASH_VALUES)
    header = _choice_key_header(const)
    lines, out = [], []
    if family == 0:  # Set[Key] random ops
        init = [(1, rng.randint(0, 4), rng.randint(10, 99)),
                (2, rng.randint(0, 4), -1),
                (3, -1, -1)]
        model = []
        for variant, key_id, tag in init:
            entry = _choice_key_model(variant, key_id, tag)
            if entry[:2] not in [e[:2] for e in model]:
                model.append(entry)
        literal = ", ".join(_choice_key_expr(v, k, t)
                            for v, k, t in init)
        lines.append(f"    var values: Set[Key] = set({literal})")
        lines.append("    var probe: Key = gamma")
        probe = (3, -1, -1)
        lines.append("    println(probe.hash())")
        out.append(str(const))
        lines.append("    val same: Key = alpha(-1, 77)")
        lines.append("    println(probe.equal(ref same))")
        out.append("false")
        lines.append("    val twin: Key = gamma")
        lines.append("    println(probe.equal(ref twin))")
        out.append("true")
        lines.append("    println(values.len())")
        out.append(str(len(model)))
        for _ in range(16):
            op = rng.randrange(4)
            variant = rng.choice([1, 1, 2, 2, 3])
            key_id = rng.randint(0, 4)
            tag = rng.randint(10, 99)
            entry = _choice_key_model(variant, key_id, tag)
            if op == 0:
                lines.append(
                    "    println(values.insert("
                    f"{_choice_key_expr(variant, key_id, tag)}))")
                present = entry[:2] in [e[:2] for e in model]
                out.append(_bool(not present))
                if not present:
                    model.append(entry)
            elif op == 1:
                probe = entry
                lines.append(
                    f"    probe = {_choice_key_expr(variant, key_id, 55)}")
                lines.append("    println(values.contains(ref probe))")
                out.append(_bool(entry[:2] in [e[:2] for e in model]))
            elif op == 2:
                probe = entry
                lines.append(
                    f"    probe = {_choice_key_expr(variant, key_id, 55)}")
                lines.append("    println(values.remove(ref probe))")
                present = entry[:2] in [e[:2] for e in model]
                out.append(_bool(present))
                if present:
                    model = [e for e in model if e[:2] != entry[:2]]
            else:
                lines.append("    println(values.len())")
                out.append(str(len(model)))
        lines.append("    scan item over values {")
        lines.append("        println(key_code(ref item))")
        lines.append("        println(key_id(ref item))")
        lines.append("        println(key_tag(ref item))")
        lines.append("    }")
        for variant, key_id, tag_len in model:
            out.extend([str(variant), str(key_id), str(tag_len)])
        lines.append("    println(values.is_empty())")
        out.append(_bool(not model))
        lines.append("    println(key_code(ref probe))")
        out.append(str(probe[0]))
        lines.append("    println(key_id(ref probe))")
        out.append(str(probe[1]))
    elif family == 1:  # Map[Key, String] random ops
        init = [(1, rng.randint(0, 4), rng.randint(10, 99),
                 rng.choice(CONST_HASH_WORDS)),
                (2, rng.randint(0, 4), -1,
                 rng.choice(CONST_HASH_WORDS)),
                (3, -1, -1, rng.choice(CONST_HASH_WORDS))]
        model = {}
        for variant, key_id, tag, value in init:
            entry = _choice_key_model(variant, key_id, tag)
            if entry[:2] in model:
                model[entry[:2]] = (model[entry[:2]][0], value)
            else:
                model[entry[:2]] = (entry, value)
        literal = ", ".join(
            f'{_choice_key_expr(v, k, t)}: "{value}".to_string()'
            for v, k, t, value in init)
        lines.append(f"    var table: Map[Key, String] = map{{{literal}}}")
        lines.append("    var probe: Key = beta(0)")
        probe = (2, 0, -1)
        lines.append("    println(probe.hash())")
        out.append(str(const))
        lines.append("    println(table.len())")
        out.append(str(len(model)))
        counter = 0
        for _ in range(16):
            op = rng.randrange(5)
            variant = rng.choice([1, 1, 2, 2, 3])
            key_id = rng.randint(0, 4)
            tag = rng.randint(10, 99)
            entry = _choice_key_model(variant, key_id, tag)
            if op == 0:
                value = rng.choice(CONST_HASH_WORDS)
                lines.append(
                    f"    val old_{counter} = table.insert("
                    f'{_choice_key_expr(variant, key_id, tag)}, '
                    f'"{value}".to_string())')
                lines.append(f"    pick old_{counter} {{")
                lines.append("        Some(old) { println(old.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(model[entry[:2]][1]))
                           if entry[:2] in model else "-1")
                if entry[:2] in model:
                    model[entry[:2]] = (model[entry[:2]][0], value)
                else:
                    model[entry[:2]] = (entry, value)
            elif op in (1, 2, 3):
                probe = entry
                lines.append(
                    f"    probe = {_choice_key_expr(variant, key_id, 55)}")
                if op == 1:
                    lines.append(
                        f"    val got_{counter} = table.get(ref probe)")
                    lines.append(f"    pick got_{counter} {{")
                    lines.append(
                        "        Some(value) { println(value.len()) }")
                    lines.append("        None { println(-1) }")
                    lines.append("    }")
                    counter += 1
                    out.append(str(len(model[entry[:2]][1]))
                               if entry[:2] in model else "-1")
                elif op == 2:
                    lines.append(
                        "    println(table.contains(ref probe))")
                    out.append(_bool(entry[:2] in model))
                else:
                    lines.append(
                        f"    val gone_{counter} = "
                        "table.remove(ref probe)")
                    lines.append(f"    pick gone_{counter} {{")
                    lines.append(
                        "        Some(value) { println(value.len()) }")
                    lines.append("        None { println(-1) }")
                    lines.append("    }")
                    counter += 1
                    out.append(str(len(model.pop(entry[:2])[1]))
                               if entry[:2] in model else "-1")
            else:
                lines.append("    println(table.len())")
                out.append(str(len(model)))
        lines.append("    scan entry over table {")
        lines.append("        println(key_code(ref entry.0))")
        lines.append("        println(key_id(ref entry.0))")
        lines.append("        println(key_tag(ref entry.0))")
        lines.append("        println(entry.1.len())")
        lines.append("    }")
        for entry, value in model.values():
            out.extend([str(entry[0]), str(entry[1]), str(entry[2]),
                        str(len(value))])
        lines.append("    println(table.is_empty())")
        out.append(_bool(not model))
        lines.append("    println(key_code(ref probe) + key_id(ref probe))")
        out.append(str(probe[0] + probe[1]))
    elif family == 2:  # growth: alpha/beta share ids, churn
        n = rng.choice([24, 30, 36])
        stride = rng.choice([7, 11, 13])
        prime = 37
        word = rng.randint(10, 99)
        lines.append("    var values: Set[Key] = Set[Key].default()")
        lines.append(f"    scan step over 0..{n} {{")
        lines.append(f"        val key_id = (step * {stride}) % {prime}")
        lines.append(
            f"        println(values.insert(alpha(key_id, {word})))")
        lines.append("        println(values.insert(beta(key_id)))")
        lines.append("    }")
        out.extend(["true", "true"] * n)
        lines.append("    println(values.insert(gamma))")
        out.append("true")
        lines.append("    println(values.insert(gamma))")
        out.append("false")
        lines.append("    println(values.len())")
        out.append(str(2 * n + 1))
        # Remove every alpha whose id is even; beta twins stay.
        lines.append(f"    scan step over 0..{n} {{")
        lines.append(f"        val key_id = (step * {stride}) % {prime}")
        lines.append("        if key_id % 2 == 0 {")
        lines.append(
            "            var probe: Key = alpha(key_id, 55)")
        lines.append("            println(values.remove(ref probe))")
        lines.append("        }")
        lines.append("    }")
        order = [(step * stride) % prime for step in range(n)]
        out.extend("true" for key_id in order if key_id % 2 == 0)
        lines.append("    println(values.len())")
        remaining = [k for k in order if k % 2 == 1]
        out.append(str(n + 1 + len(remaining)))
        # Reinsert the removed alphas with a second tag: appended.
        lines.append(f"    scan step over 0..{n} {{")
        lines.append(f"        val key_id = (step * {stride}) % {prime}")
        lines.append("        if key_id % 2 == 0 {")
        lines.append(
            "            println(values.insert(alpha(key_id, 66)))")
        lines.append("        }")
        lines.append("    }")
        removed = [k for k in order if k % 2 == 0]
        out.extend("true" for _ in removed)
        lines.append("    scan item over values {")
        lines.append("        println(key_code(ref item))")
        lines.append("        println(key_id(ref item))")
        lines.append("        println(key_tag(ref item))")
        lines.append("    }")
        model = []
        for key_id in order:
            if key_id % 2 == 1:
                model.append((1, key_id, word))
            model.append((2, key_id, -1))
        model.append((3, -1, -1))
        model.extend((1, key_id, 66) for key_id in removed)
        for variant, key_id, tag_len in model:
            out.extend([str(variant), str(key_id), str(tag_len)])
        lines.append("    println(values.len())")
        out.append(str(len(model)))
    else:  # owned String payload key, variant-only Equal
        # Pick-ref (integration batch 28) binds an owned payload through a
        # `ref` scrutinee as a read-only `ref payload`, so a
        # discriminating Equal over the payload is writable; this
        # family keeps variant-only Equal via `is` as a generator-
        # coverage choice, with the stored key pinned by the
        # derived Show scan. Duplicate inserts with
        # a different owned payload prove the first key is kept
        # and the incoming payload dropped under total collision.
        header = """@derive(Show)
choice TextKey {
    alpha(String)
    beta(Int32)
    gamma
}

implements TextKey with Hash {
    fn hash(self: ref) -> UInt64 {
        return %d
    }
}

implements TextKey with Equal {
    fn equal(self: ref, other: ref TextKey) -> Bool {
        if self is alpha {
            return other is alpha
        }
        if self is beta {
            return other is beta
        }
        return other is gamma
    }
}

""" % const

        def text_expr(variant, payload):
            if variant == 1:
                return f'alpha("{payload}".to_string())'
            if variant == 2:
                return f"beta({payload})"
            return "gamma"

        def text_show(variant, payload):
            if variant == 1:
                return f"alpha({payload})"
            if variant == 2:
                return f"beta({payload})"
            return "gamma"

        init = [(1, rng.choice(CONST_HASH_WORDS)),
                (2, rng.randint(0, 9)),
                (3, 0)]
        model = {}
        for variant, payload in init:
            model.setdefault(variant, text_show(variant, payload))
        literal = ", ".join(text_expr(v, p) for v, p in init)
        lines.append(
            f"    var values: Set[TextKey] = set({literal})")
        lines.append("    var probe: TextKey = gamma")
        probe_variant = 3
        lines.append("    println(probe.hash())")
        out.append(str(const))
        lines.append(
            '    val other: TextKey = alpha("zz".to_string())')
        lines.append("    println(probe.equal(ref other))")
        out.append("false")
        lines.append("    println(values.len())")
        out.append(str(len(model)))
        for _ in range(16):
            op = rng.randrange(4)
            variant = rng.choice([1, 1, 2, 2, 3])
            payload = rng.choice(CONST_HASH_WORDS) \
                if variant == 1 else rng.randint(0, 9)
            if op == 0:
                lines.append(
                    "    println(values.insert("
                    f"{text_expr(variant, payload)}))")
                out.append(_bool(variant not in model))
                if variant not in model:
                    model[variant] = text_show(variant, payload)
            elif op in (1, 2):
                probe_variant = variant
                probe_payload = "q" if variant == 1 else 55
                lines.append(
                    f"    probe = {text_expr(variant, probe_payload)}")
                if op == 1:
                    lines.append(
                        "    println(values.contains(ref probe))")
                    out.append(_bool(variant in model))
                else:
                    lines.append(
                        "    println(values.remove(ref probe))")
                    out.append(_bool(variant in model))
                    model.pop(variant, None)
            else:
                lines.append("    println(values.len())")
                out.append(str(len(model)))
        lines.append("    scan item over values {")
        lines.append("        println(item.show())")
        lines.append("    }")
        out.extend(model.values())
        lines.append("    println(values.is_empty())")
        out.append(_bool(not model))
        lines.append("    println(probe.show())")
        out.append(text_show(
            probe_variant,
            "q" if probe_variant == 1 else
            55 if probe_variant == 2 else 0))
    src = (header + "fn main() -> Int32 {\n" + "\n".join(lines)
           + "\n    return 0\n}\n")
    return Case(f"choice-hash-key-valid-{family}-{i}",
                "choice-hash-key-valid", src, "\n".join(out) + "\n")


def _generic_key_header(const, extra=""):
    return """shape Wrap[T] {
    id: Int32
    value: T
}

implements Wrap[T] with Hash {
    fn hash(self: ref) -> UInt64 {
        return %d
    }
}

implements Wrap[T] with Equal {
    fn equal(self: ref, other: ref Wrap[T]) -> Bool {
        return self.id == other.id
    }
}

fn probe_contains[T](values: ref Set[Wrap[T]], key: ref Wrap[T]) -> Bool {
    return values.contains(ref key)
}

%s""" % (const, extra)


def _str_expr(word):
    return f'"{word}".to_string()'


def _wrap_expr(key_id, value_expr):
    return f"Wrap {{ id: {key_id}, value: {value_expr} }}"


def gen_generic_hash_key_valid(rng, i):
    """Set/Map over constant-hash Wrap[T] keys vs a Python model.

    The generic Hash/Equal impls are unconditional over T, so the
    payload type never discriminates: duplicates with a different
    owned payload keep the stored key, and the same id under a
    different T is a different container's key, never a collision
    the model confuses.
    """
    family = i % 3
    const = rng.choice(CONST_HASH_VALUES)
    lines, out = [], []
    if family == 0:  # Set[Wrap[String]] + generic probe helper
        header = _generic_key_header(const)
        init = [(rng.randint(0, 5), rng.choice(CONST_HASH_WORDS))
                for _ in range(4)]
        model = []
        for key_id, tag in init:
            if key_id not in [e[0] for e in model]:
                model.append((key_id, tag))
        literal = ", ".join(
            _wrap_expr(k, f'"{t}".to_string()') for k, t in init)
        lines.append(
            f"    var values: Set[Wrap[String]] = set({literal})")
        lines.append(
            f"    var probe: Wrap[String] = {_wrap_expr(0, _str_expr('p'))}")
        probe_id = 0
        lines.append("    println(probe.hash())")
        out.append(str(const))
        lines.append(
            f"    val same: Wrap[String] = {_wrap_expr(0, _str_expr('zz'))}")
        lines.append("    println(probe.equal(ref same))")
        out.append("true")
        lines.append("    println(probe_contains(ref values, ref probe))")
        out.append(_bool(0 in [e[0] for e in model]))
        lines.append("    println(values.len())")
        out.append(str(len(model)))
        for _ in range(14):
            op, key_id = rng.randrange(4), rng.randint(0, 5)
            if op == 0:
                tag = rng.choice(CONST_HASH_WORDS)
                lines.append(
                    "    println(values.insert("
                    f"{_wrap_expr(key_id, _str_expr(tag))}))")
                present = key_id in [e[0] for e in model]
                out.append(_bool(not present))
                if not present:
                    model.append((key_id, tag))
            elif op == 1:
                probe_id = key_id
                lines.append(
                    f"    probe = {_wrap_expr(key_id, _str_expr('q'))}")
                lines.append(
                    "    println(probe_contains(ref values, ref probe))")
                out.append(_bool(key_id in [e[0] for e in model]))
            elif op == 2:
                probe_id = key_id
                lines.append(
                    f"    probe = {_wrap_expr(key_id, _str_expr('q'))}")
                lines.append("    println(values.remove(ref probe))")
                present = key_id in [e[0] for e in model]
                out.append(_bool(present))
                if present:
                    model = [e for e in model if e[0] != key_id]
            else:
                lines.append("    println(values.len())")
                out.append(str(len(model)))
        lines.append("    scan item over values {")
        lines.append("        println(item.id)")
        lines.append("        println(item.value.len())")
        lines.append("    }")
        for key_id, tag in model:
            out.extend([str(key_id), str(len(tag))])
        lines.append("    println(values.is_empty())")
        out.append(_bool(not model))
        lines.append("    println(probe.id)")
        out.append(str(probe_id))
    elif family == 1:  # Map[Wrap[Int32], String] + Wrap[Empty] set
        header = _generic_key_header(const, """@derive(Equal)
shape Empty {}

""")
        model = {}
        lines.append(
            "    var table: Map[Wrap[Int32], String] = "
            "Map[Wrap[Int32], String].default()")
        lines.append(
            f"    var probe: Wrap[Int32] = {_wrap_expr(0, '0')}")
        probe_id = 0
        lines.append("    println(probe.hash())")
        out.append(str(const))
        counter = 0
        for _ in range(14):
            op, key_id = rng.randrange(5), rng.randint(0, 5)
            if op == 0:
                payload = rng.randint(100, 999)
                value = rng.choice(CONST_HASH_WORDS)
                lines.append(
                    f"    val old_{counter} = table.insert("
                    f'{_wrap_expr(key_id, str(payload))}, '
                    f'"{value}".to_string())')
                lines.append(f"    pick old_{counter} {{")
                lines.append("        Some(old) { println(old.len()) }")
                lines.append("        None { println(-1) }")
                lines.append("    }")
                counter += 1
                out.append(str(len(model[key_id][1]))
                           if key_id in model else "-1")
                if key_id in model:
                    model[key_id] = (model[key_id][0], value)
                else:
                    model[key_id] = (payload, value)
            elif op in (1, 2, 3):
                probe_id = key_id
                lines.append(f"    probe = {_wrap_expr(key_id, '7')}")
                if op == 1:
                    lines.append(
                        f"    val got_{counter} = table.get(ref probe)")
                    lines.append(f"    pick got_{counter} {{")
                    lines.append(
                        "        Some(value) { println(value.len()) }")
                    lines.append("        None { println(-1) }")
                    lines.append("    }")
                    counter += 1
                    out.append(str(len(model[key_id][1]))
                               if key_id in model else "-1")
                elif op == 2:
                    lines.append(
                        "    println(table.contains(ref probe))")
                    out.append(_bool(key_id in model))
                else:
                    lines.append(
                        f"    val gone_{counter} = "
                        "table.remove(ref probe)")
                    lines.append(f"    pick gone_{counter} {{")
                    lines.append(
                        "        Some(value) { println(value.len()) }")
                    lines.append("        None { println(-1) }")
                    lines.append("    }")
                    counter += 1
                    out.append(str(len(model.pop(key_id)[1]))
                               if key_id in model else "-1")
            else:
                lines.append("    println(table.len())")
                out.append(str(len(model)))
        lines.append("    scan entry over table {")
        lines.append("        println(entry.0.id)")
        lines.append("        println(entry.0.value)")
        lines.append("        println(entry.1.len())")
        lines.append("    }")
        for key_id, (payload, value) in model.items():
            out.extend([str(key_id), str(payload), str(len(value))])
        # Zero-size payload: distinct ids coexist under the same
        # constant hash; the payload itself never discriminates.
        zero_ids = [rng.randint(0, 3) for _ in range(5)]
        zero_model = []
        lines.append(
            "    var zeros: Set[Wrap[Empty]] = Set[Wrap[Empty]].default()")
        for key_id in zero_ids:
            lines.append(
                "    println(zeros.insert("
                f"{_wrap_expr(key_id, 'Empty {}')}))")
            out.append(_bool(key_id not in zero_model))
            if key_id not in zero_model:
                zero_model.append(key_id)
        lines.append("    val empty_probe = Empty {}")
        lines.append("    scan item over zeros {")
        lines.append("        println(item.id)")
        lines.append(
            "        println(item.value.equal(ref empty_probe))")
        lines.append("    }")
        for key_id in zero_model:
            out.extend([str(key_id), "true"])
        lines.append(
            "    val zero_probe: Wrap[Empty] = "
            f"{_wrap_expr(zero_ids[0], 'Empty {}')}")
        lines.append(
            "    println(probe_contains(ref zeros, ref zero_probe))")
        out.append("true")
        lines.append("    println(zeros.len() + table.len())")
        out.append(str(len(zero_model) + len(model)))
        lines.append("    println(probe.id)")
        out.append(str(probe_id))
    else:  # nested owned payloads: Wrap[Vec[String]], Wrap[Wrap[String]]
        header = _generic_key_header(const)
        vec_model = []
        lines.append(
            "    var bags: Set[Wrap[Vec[String]]] = "
            "Set[Wrap[Vec[String]]].default()")
        lines.append(
            f"    var probe: Wrap[Vec[String]] = {_wrap_expr(0, 'vec[' + _str_expr('p') + ']')}")
        probe_id = 0
        lines.append("    println(probe.hash())")
        out.append(str(const))
        # Deterministic probe_contains use: the random ops below
        # may never draw the contains branch, and an unused
        # private function is a release dead-code error.
        lines.append(
            "    println(probe_contains(ref bags, ref probe))")
        out.append("false")
        for _ in range(12):
            op, key_id = rng.randrange(4), rng.randint(0, 4)
            if op == 0:
                words = [rng.choice(CONST_HASH_WORDS)
                         for _ in range(rng.randint(0, 3))]
                literal = ", ".join(
                    f'"{word}".to_string()' for word in words)
                lines.append(
                    "    println(bags.insert("
                    f"{_wrap_expr(key_id, 'vec[' + literal + ']')}))")
                present = key_id in [e[0] for e in vec_model]
                out.append(_bool(not present))
                if not present:
                    vec_model.append(
                        (key_id, [len(word) for word in words]))
            elif op == 1:
                probe_id = key_id
                lines.append(
                    f"    probe = {_wrap_expr(key_id, 'vec[' + _str_expr('q') + ']')}")
                lines.append(
                    "    println(probe_contains(ref bags, ref probe))")
                out.append(_bool(key_id in [e[0] for e in vec_model]))
            elif op == 2:
                probe_id = key_id
                lines.append(
                    f"    probe = {_wrap_expr(key_id, 'vec[' + _str_expr('q') + ']')}")
                lines.append("    println(bags.remove(ref probe))")
                present = key_id in [e[0] for e in vec_model]
                out.append(_bool(present))
                if present:
                    vec_model = [e for e in vec_model
                                 if e[0] != key_id]
            else:
                lines.append("    println(bags.len())")
                out.append(str(len(vec_model)))
        lines.append("    scan item over bags {")
        lines.append("        println(item.id)")
        lines.append("        println(item.value.len())")
        lines.append("        scan word over item.value {")
        lines.append("            println(word.len())")
        lines.append("        }")
        lines.append("    }")
        for key_id, word_lens in vec_model:
            out.append(str(key_id))
            out.append(str(len(word_lens)))
            out.extend(str(n) for n in word_lens)
        # Nested generic key in a Map: outer id discriminates, the
        # inner Wrap[String] payload is kept from the first insert.
        nested_model = {}
        lines.append(
            "    var nested: Map[Wrap[Wrap[String]], Int32] = "
            "Map[Wrap[Wrap[String]], Int32].default()")
        counter = 0
        for _ in range(10):
            key_id = rng.randint(0, 4)
            inner_id = rng.randint(0, 9)
            tag = rng.choice(CONST_HASH_WORDS)
            value = rng.randint(10, 99)
            inner = _wrap_expr(
                inner_id, f'"{tag}".to_string()')
            lines.append(
                f"    val old_{counter} = nested.insert("
                f"{_wrap_expr(key_id, inner)}, {value})")
            lines.append(f"    pick old_{counter} {{")
            lines.append("        Some(old) { println(old) }")
            lines.append("        None { println(-1) }")
            lines.append("    }")
            counter += 1
            out.append(str(nested_model[key_id][2])
                       if key_id in nested_model else "-1")
            if key_id in nested_model:
                kept = nested_model[key_id]
                nested_model[key_id] = (kept[0], kept[1], value)
            else:
                nested_model[key_id] = (inner_id, tag, value)
        lines.append("    scan entry over nested {")
        lines.append("        println(entry.0.id)")
        lines.append("        println(entry.0.value.id)")
        lines.append("        println(entry.0.value.value.len())")
        lines.append("        println(entry.1)")
        lines.append("    }")
        for key_id, (inner_id, tag, value) in nested_model.items():
            out.extend([str(key_id), str(inner_id), str(len(tag)),
                        str(value)])
        lines.append("    println(bags.len() + nested.len())")
        out.append(str(len(vec_model) + len(nested_model)))
        lines.append("    println(probe.id)")
        out.append(str(probe_id))
    src = (header + "fn main() -> Int32 {\n" + "\n".join(lines)
           + "\n    return 0\n}\n")
    return Case(f"generic-hash-key-valid-{family}-{i}",
                "generic-hash-key-valid", src, "\n".join(out) + "\n")


def gen_choice_generic_hash_key_trap(rng, i):
    """Trapping hand-written Hash/Equal on choice/generic keys.

    The defect is inside the user's contract implementation, on
    the variant/instantiation that carries it: overflow in a
    choice Hash branch or a generic Hash, division by zero in an
    Equal that only same-variant/same-id comparisons reach. Both
    modes must stop at the named fatal trap.
    """
    family = i % 6
    k = rng.randint(1, 9)
    const = rng.choice(CONST_HASH_VALUES)
    if family == 0:  # choice Hash overflow on the alpha branch
        header = """choice Key {
    alpha(Int32, Int32)
    beta(Int32)
    gamma
}

implements Key with Hash {
    fn hash(self: ref) -> UInt64 {
        pick self {
            alpha(id, _) {
                return (id as UInt64) + 18446744073709551615
            }
            beta(_) { return 0 }
            gamma { return 0 }
        }
    }
}

implements Key with Equal {
    fn equal(self: ref, other: ref Key) -> Bool {
        pick self {
            alpha(id, _) {
                pick other {
                    alpha(other_id, _) { return id == other_id }
                    beta(_) { return false }
                    gamma { return false }
                }
            }
            beta(id) {
                pick other {
                    alpha(_, _) { return false }
                    beta(other_id) { return id == other_id }
                    gamma { return false }
                }
            }
            gamma {
                pick other {
                    alpha(_, _) { return false }
                    beta(_) { return false }
                    gamma { return true }
                }
            }
        }
    }
}

"""
        body = f"""    var values: Set[Key] = Set[Key].default()
    println(values.insert(gamma))
    println(values.insert(beta({k})))
    println(values.len())
    println(values.insert(alpha({k}, 1)))"""
        expect_text = "fatal: integer overflow"
    elif family == 1:  # choice Equal div-by-zero on duplicate alpha
        header = _choice_key_header(const).replace(
            """            alpha(id, _) {
                pick other {
                    alpha(other_id, _) { return id == other_id }""",
            """            alpha(id, _) {
                pick other {
                    alpha(other_id, _) {
                        val diff = id - other_id
                        val quotient = 100 / diff
                        if quotient == 999 {
                            return true
                        }
                        return false
                    }""")
        # The helper functions are unused in this trap body; drop
        # them so release dead-code does not mask the trap.
        header = header.split("fn key_code")[0]
        body = f"""    var values: Set[Key] = Set[Key].default()
    println(values.insert(gamma))
    println(values.insert(alpha({k}, 1)))
    println(values.insert(beta({k})))
    println(values.len())
    println(values.insert(alpha({k}, 2)))"""
        expect_text = "fatal: integer division or remainder by zero"
    elif family == 2:  # generic Hash overflow on insert
        header = _generic_key_header(0).replace(
            "        return 0\n",
            "        return (self.id as UInt64) "
            "+ 18446744073709551615\n")
        header = header.split("fn probe_contains")[0]
        body = f"""    var values: Set[Wrap[String]] = Set[Wrap[String]].default()
    println(values.insert(Wrap {{ id: 0, value: "a".to_string() }}))
    scan item over values {{
        println(item.value.len())
    }}
    println(values.len())
    println(values.insert(Wrap {{ id: {k}, value: "bb".to_string() }}))"""
        expect_text = "fatal: integer overflow"
    elif family == 3:  # generic Equal div-by-zero on duplicate id
        header = _generic_key_header(const).replace(
            "        return self.id == other.id\n",
            """        val diff = self.id - other.id
        val quotient = 100 / diff
        if quotient == 999 {
            return true
        }
        return false
""")
        header = header.split("fn probe_contains")[0]
        other = k + rng.randint(1, 9)
        body = f"""    var values: Set[Wrap[Int32]] = Set[Wrap[Int32]].default()
    println(values.insert(Wrap {{ id: {k}, value: 1 }}))
    println(values.insert(Wrap {{ id: {other}, value: 2 }}))
    scan item over values {{
        println(item.value)
    }}
    println(values.len())
    println(values.insert(Wrap {{ id: {k}, value: 3 }}))"""
        expect_text = "fatal: integer division or remainder by zero"
    elif family == 4:  # choice Equal div-by-zero on contains probe
        header = _choice_key_header(const).replace(
            """            alpha(id, _) {
                pick other {
                    alpha(other_id, _) { return id == other_id }""",
            """            alpha(id, _) {
                pick other {
                    alpha(other_id, _) {
                        val diff = id - other_id
                        val quotient = 100 / diff
                        if quotient == 999 {
                            return true
                        }
                        return false
                    }""")
        header = header.split("fn key_code")[0]
        body = f"""    var values: Set[Key] = Set[Key].default()
    println(values.insert(gamma))
    println(values.insert(alpha({k}, 1)))
    println(values.insert(beta({k})))
    val probe: Key = alpha({k}, 55)
    println(values.contains(ref probe))"""
        expect_text = "fatal: integer division or remainder by zero"
    else:  # generic Hash overflow on a Map get probe
        header = _generic_key_header(0).replace(
            "        return 0\n",
            "        return (self.id as UInt64) "
            "+ 18446744073709551615\n")
        header = header.split("fn probe_contains")[0]
        body = f"""    var table: Map[Wrap[Int32], Int32] = Map[Wrap[Int32], Int32].default()
    val inserted = table.insert(Wrap {{ id: 0, value: 1 }}, {k})
    pick inserted {{
        Some(old) {{ println(old) }}
        None {{ println(-1) }}
    }}
    scan entry over table {{
        println(entry.0.value)
    }}
    val probe: Wrap[Int32] = Wrap {{ id: {k}, value: 2 }}
    val got = table.get(ref probe)
    pick got {{
        Some(value) {{ println(value) }}
        None {{ println(-1) }}
    }}"""
        expect_text = "fatal: integer overflow"
    src = (header + "fn main() -> Int32 {\n"
           '    println("before")\n' + body
           + '\n    println("after")\n    return 0\n}\n')
    return Case(f"trap-choice-generic-hash-key-{family}-{i}",
                "trap-choice-generic-hash-key", src,
                expect_text=expect_text)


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


def write_case(work, case):
    """Materialize every file of the case; return the entry path.

    A case with more than one .cat file is a project, so it
    carries claw.toml like any user workspace (without one,
    only a single .cat file loads and local imports are
    rejected); a case that writes its own claw.toml keeps it.
    """
    files = dict(case.files)
    cat_files = [rel for rel in files if rel.endswith(".cat")]
    if len(cat_files) > 1 and "claw.toml" not in files:
        files["claw.toml"] = (
            '[project]\nname = "fuzz-case"\nversion = "0.1.0"\n'
            'edition = "0.3"\nentry = "main.cat"\n\n'
            '[dependencies]\n').encode()
    for rel, body in files.items():
        path = work / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(body)
    return work / case.entry


def check_property(claw, case, work):
    """claw check must terminate with rc 0/1 and bounded diagnostics."""
    path = write_case(work, case)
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
        check_kinds = ("mutate", "mutate-structured",
                       "mutate-extended", "mutate-const-hash-key",
                       "mutate-choice-generic-hash-key",
                       "garbage",
                       "reject", "module-reject", "arena-pool-reject",
                       "closure-reject", "zero-size-reject",
                       "bare-case-reject", "carrier-merge-reject",
                       "closure-bound-reject", "corpus-check-fail",
                       "corpus-check-pass")
        if case.kind in check_kinds or case.kind.endswith("-reject-build"):
            error, result = check_property(claw, case, work)
            if error:
                return error
            if case.kind.endswith("-reject") \
                    or case.kind == "corpus-check-fail":
                if result.returncode != 1:
                    return "dangerous program was accepted by check"
                if b"error[CAT" not in result.stdout + result.stderr:
                    return "rejected without a coded CAT diagnostic"
                return None
            if case.kind == "corpus-check-pass":
                if result.returncode != 0:
                    return ("corpus pass case now rejected:\n"
                            + result.stderr.decode("utf-8", "replace")[:1000])
                return None
            if case.kind.endswith("-reject-build"):
                # Rejection lives at native admission, past `check`.
                # The frontend-only build cannot see it; the product
                # build must reject with a coded CAT diagnostic and
                # produce no executable to run.
                if check_only:
                    return None
                entry = work / case.entry
                built, error = run_bounded(
                    [claw, "build", entry, work / "case.exe"],
                    BUILD_TIMEOUT, work)
                if error:
                    return error
                if built.returncode == 0:
                    return ("dangerous program was accepted by build "
                            "(admission let it through)")
                if built.returncode != 1:
                    return (f"compiler died rc={built.returncode} "
                            f"during build\n"
                            + built.stderr.decode("utf-8", "replace")[:1000])
                output = built.stdout + built.stderr
                if case.expect_text is not None:
                    if case.expect_text.encode() not in output:
                        return ("rejected at build without the pinned "
                                f"diagnostic {case.expect_text!r}:\n"
                                + built.stderr.decode("utf-8",
                                                      "replace")[:1000])
                if b"error[CAT" not in output:
                    return ("rejected at build without a coded CAT "
                            "diagnostic:\n"
                            + built.stderr.decode("utf-8", "replace")[:1000])
                return None
            # mutate / mutate-structured / garbage: check property
            # only, plus a capped build of accepted mutants.
            if case.kind.startswith("mutate") \
                    and result.returncode == 0 \
                    and not check_only and case.build_mutant:
                # Accepted mutant: codegen must not crash on it.
                # Build only; never execute mutated code.
                built, error = run_bounded(
                    [claw, "build", work / case.entry, work / "case.exe"],
                    BUILD_TIMEOUT, work)
                if error:
                    return "accepted mutant: " + error
                if built.returncode not in (0, 1):
                    return (f"accepted mutant: compiler died "
                            f"rc={built.returncode} during build\n"
                            + built.stderr.decode("utf-8", "replace")[:1000])
            return None

        # Run kinds: valid / trap families (incl. -release variants
        # and the module/arena-pool/closure valid families) and
        # corpus-run / corpus-trap.
        if check_only:
            error, result = check_property(claw, case, work)
            if error:
                return error
            if result.returncode != 0:
                return ("structured program rejected by check:\n"
                        + result.stderr.decode("utf-8", "replace")[:1000])
            return None
        path = write_case(work, case)
        build_argv = [claw, "build"]
        if case.release:
            build_argv.append("--release")
        build_argv += [path, work / "case.exe"]
        built, error = run_bounded(build_argv, BUILD_TIMEOUT, work)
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
        if case.kind.startswith("trap") or case.kind == "corpus-trap":
            if ran.returncode == 0:
                return f"trap program exited 0, stdout={stdout!r}"
            if "fatal:" not in stderr and "panic:" not in stderr:
                return (f"silent crash rc={ran.returncode} without a "
                        f"named trap; stderr={stderr[:500]!r}")
            if case.expect_text is not None \
                    and case.expect_text not in stderr:
                return (f"trap fired but not the pinned one: want "
                        f"{case.expect_text!r} in stderr={stderr[:500]!r}")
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

    # --- Extension families (2026-12-24), own seeded streams. ---
    # Release mode over the valid/trap properties.
    rng = random.Random(seed ^ 0xE1EA5E)
    for i in range(16 * scale):
        case = gen_valid(rng, i)
        if i % 8 == 2:
            # The definite-assignment family binds an unused pick
            # payload: a CAT0301 warning in every profile, which
            # would break the valid property's no-stderr rule.
            # The release copy renames it to `_`; the original
            # valid stream is untouched.
            case.source = case.source.replace(b"Some(v)", b"Some(_)")
            case.files = {case.entry: case.source}
        case.id = f"valid-release-{i % 8}-{i}"
        case.kind = "valid-release"
        cases.append(case)
    rng = random.Random(seed ^ 0x7EA9E1)
    for i in range(22 * scale):
        cases.append(gen_trap_release(rng, i))
    # Multi-module, Arena/Pool, and closure generators. A sampled
    # slice of each valid family builds --release instead of debug
    # (same case, kind suffix), so release coverage spans the new
    # syntax without doubling the build count.
    structured_bases = []
    for gen, count, stream in (
            (gen_module_valid, 18, 0x40D01E),
            (gen_arena_pool_valid, 18, 0xA9E4A),
            (gen_closure_valid, 18, 0xC10509E)):
        rng = random.Random(seed ^ stream)
        for i in range(count * scale):
            case = gen(rng, i)
            structured_bases.append(case)
            if i % 4 == 3:
                case.kind += "-release"
                case.id += "-release"
            cases.append(case)
    for gen, count, stream in (
            (gen_module_reject, 24, 0x40D02E),
            (gen_arena_pool_reject, 15, 0xA9E4B),
            (gen_closure_reject, 22, 0xC10509F)):
        rng = random.Random(seed ^ stream)
        for i in range(count * scale):
            cases.append(gen(rng, i))
    # Mutations of the structured sources: one .cat file of the
    # workspace mutated, the entry checked (and, for a capped
    # sample of accepted mutants, built -- never executed).
    rng = random.Random(seed ^ 0x57A9C7)
    structured_builds = 0
    for i in range(48 * scale):
        base = structured_bases[rng.randrange(len(structured_bases))]
        rels = sorted(rel for rel in base.files
                      if rel.endswith(".cat"))
        rel = rels[rng.randrange(len(rels))]
        files = dict(base.files)
        files[rel] = mutate(rng, files[rel])
        case = Case(f"mutate-structured-{i}", "mutate-structured",
                    files=files, entry=base.entry)
        case.build_mutant = structured_builds < 8 * scale \
            and i % 6 == 0
        if case.build_mutant:
            structured_builds += 1
        cases.append(case)

    # --- Extension families (2026-12-25), own seeded streams. ---
    # Set/Map/Queue model ops, zero-size containers, bare-case
    # collection siblings, carrier merge, closure bound dispatch:
    # families with no generator coverage in the 628-case stream.
    # A sampled slice of each valid family builds --release.
    extended_bases = []
    for gen, count, stream, sample in (
            (gen_coll_model_valid, 24, 0xC011EC7, (3, 2)),
            (gen_zero_size_valid, 12, 0x2E90512E, (4, 3)),
            (gen_bare_case_valid, 12, 0xBA9ECA5E, (4, 3)),
            (gen_carrier_merge_valid, 12, 0xCA99E9, (4, 3)),
            (gen_closure_bound_valid, 12, 0xB09D5, (4, 3))):
        rng = random.Random(seed ^ stream)
        for i in range(count * scale):
            case = gen(rng, i)
            extended_bases.append(case)
            # The coll family cycles with period 4, so its
            # release slice samples period 3 to rotate families.
            if i % sample[0] == sample[1]:
                case.kind += "-release"
                case.id += "-release"
            cases.append(case)
    for gen, count, stream in (
            (gen_zero_size_reject, 6, 0x2E90512F),
            (gen_bare_case_reject, 12, 0xBA9ECA5F),
            (gen_carrier_merge_reject, 12, 0xCA99EA),
            (gen_closure_bound_reject, 12, 0xB09D6)):
        rng = random.Random(seed ^ stream)
        for i in range(count * scale):
            cases.append(gen(rng, i))
    # Mutations of the extended valid sources, same property and
    # capped accepted-mutant builds as mutate-structured.
    rng = random.Random(seed ^ 0xE87E9D)
    extended_builds = 0
    for i in range(36 * scale):
        base = extended_bases[rng.randrange(len(extended_bases))]
        case = Case(f"mutate-extended-{i}", "mutate-extended",
                    mutate(rng, base.source))
        case.build_mutant = extended_builds < 6 * scale \
            and i % 6 == 0
        if case.build_mutant:
            extended_builds += 1
        cases.append(case)

    # --- Extension families (2026-12-25, constant-hash keys). ---
    # Shape keys with a hand-written constant Hash (total
    # collision) and a discriminating hand-written Equal in
    # Set/Map, modelled op-by-op. Every valid/trap case also
    # runs as an exact --release twin (kind suffix), so the
    # collision semantics and the named Hash/Equal traps are
    # pinned in both modes for every generated case.
    const_hash_bases = []
    rng = random.Random(seed ^ 0xC04A57)
    for i in range(24 * scale):
        case = gen_const_hash_key_valid(rng, i)
        const_hash_bases.append(case)
        cases.append(case)
        cases.append(Case(case.id + "-release",
                          case.kind + "-release",
                          case.source, case.stdout))
    rng = random.Random(seed ^ 0xC04A58)
    for i in range(6 * scale):
        case = gen_const_hash_key_trap(rng, i)
        cases.append(case)
        cases.append(Case(case.id + "-release",
                          case.kind + "-release",
                          case.source,
                          expect_text=case.expect_text))
    # Mutations of the constant-hash valid sources, same check
    # property and capped accepted-mutant builds as above.
    rng = random.Random(seed ^ 0xC04A59)
    const_hash_builds = 0
    for i in range(12 * scale):
        base = const_hash_bases[rng.randrange(len(const_hash_bases))]
        case = Case(f"mutate-const-hash-key-{i}",
                    "mutate-const-hash-key",
                    mutate(rng, base.source))
        case.build_mutant = const_hash_builds < 3 * scale \
            and i % 4 == 0
        if case.build_mutant:
            const_hash_builds += 1
        cases.append(case)

    # --- Extension families (2026-12-25, choice/generic keys). --
    # Constant-hash choice keys (hand-written Hash/Equal, variant
    # then id discriminates) and generic Wrap[T] keys
    # (unconditional generic Hash/Equal, only the id
    # discriminates) in Set/Map, modelled op-by-op. Every
    # valid/trap case also runs as an exact --release twin, as in
    # the shape-key slice: the property is identical collision
    # semantics and named traps in both modes.
    choice_generic_bases = []
    for gen, stream in ((gen_choice_hash_key_valid, 0xC401CE),
                        (gen_generic_hash_key_valid, 0x6E9E91C)):
        rng = random.Random(seed ^ stream)
        for i in range(12 * scale):
            case = gen(rng, i)
            choice_generic_bases.append(case)
            cases.append(case)
            cases.append(Case(case.id + "-release",
                              case.kind + "-release",
                              case.source, case.stdout))
    rng = random.Random(seed ^ 0xC401CF)
    for i in range(6 * scale):
        case = gen_choice_generic_hash_key_trap(rng, i)
        cases.append(case)
        cases.append(Case(case.id + "-release",
                          case.kind + "-release",
                          case.source,
                          expect_text=case.expect_text))
    # Mutations of the choice/generic valid sources, same check
    # property and capped accepted-mutant builds as above.
    rng = random.Random(seed ^ 0xC401D0)
    choice_generic_builds = 0
    for i in range(12 * scale):
        base = choice_generic_bases[
            rng.randrange(len(choice_generic_bases))]
        case = Case(f"mutate-choice-generic-hash-key-{i}",
                    "mutate-choice-generic-hash-key",
                    mutate(rng, base.source))
        case.build_mutant = choice_generic_builds < 3 * scale \
            and i % 4 == 0
        if case.build_mutant:
            choice_generic_builds += 1
        cases.append(case)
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
                if len(case.files) == 1:
                    saved = artifacts / f"{case.id}.cat"
                    saved.write_bytes(case.source)
                    entry = saved
                else:
                    saved = artifacts / case.id
                    for rel, body in case.files.items():
                        target = saved / rel
                        target.parent.mkdir(parents=True, exist_ok=True)
                        target.write_bytes(body)
                    entry = saved / case.entry
                print(f"  source saved to {saved} "
                      f"(seed={args.seed}, reproduce: {claw} check "
                      f"{entry})", file=sys.stderr)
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
