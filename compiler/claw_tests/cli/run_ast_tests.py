#!/usr/bin/env python3
"""Black-box tests for `claw ast [--json] [input] [output]`.

The AST dump is parse-stage inspection: colored text only on a
color terminal stdout, exact plain text through a pipe, under
NO_COLOR, or with TERM unset/empty/dumb; --json and an [output]
file are always plain with no escape bytes. One dump tree feeds
text and JSON, so both name the same nodes. A project entered
through its root main.cat dumps every loaded module; a module
file or standalone file dumps that one module. Invalid input
fails before any output file is touched, and an [output] that
names a source/input file is refused.
"""
from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
WINDOWS_NATIVE = os.name == "nt" or sys.platform.startswith(("msys", "cygwin"))


def compiler() -> Path:
    configured = os.environ.get("CLAW_EXE")
    candidates = [Path(configured)] if configured else [
        ROOT / "build" / "claw",
        ROOT / "build-ucrt64-clang" / "claw.exe",
    ]
    for candidate in candidates:
        if candidate.is_file() and (os.name == "nt" or os.access(candidate, os.X_OK)):
            return candidate.resolve()
    raise AssertionError("missing compiler executable; set CLAW_EXE")


CLAW = compiler()
ANSI = re.compile(rb"\x1b\[[0-9;]*m")


def run(*args: str | Path, cwd: Path,
        env_extra: dict[str, str | None] | None = None,
        ) -> subprocess.CompletedProcess[bytes]:
    env = dict(os.environ, TERM="xterm")
    env.pop("NO_COLOR", None)
    for key, value in (env_extra or {}).items():
        if value is None:
            env.pop(key, None)
        else:
            env[key] = value
    return subprocess.run(
        [str(CLAW), *(str(arg) for arg in args)],
        cwd=cwd, env=env, stdin=subprocess.DEVNULL,
        capture_output=True, timeout=60, check=False)


def fail(message: str, result: subprocess.CompletedProcess[bytes] | None = None) -> None:
    if result is not None:
        message += f"\nrc={result.returncode}\nstdout={result.stdout!r}\nstderr={result.stderr!r}"
    raise AssertionError(message)


def run_pty(args: list[str], cwd: Path,
            env_extra: dict[str, str | None]) -> tuple[int, bytes, bytes]:
    """Run claw with stdout on a raw pty, stderr captured apart."""
    import pty as pty_module
    import select
    import tty as tty_module
    master, slave = pty_module.openpty()
    tty_module.setraw(slave)
    env = dict(os.environ, TERM="xterm")
    env.pop("NO_COLOR", None)
    for key, value in env_extra.items():
        if value is None:
            env.pop(key, None)
        else:
            env[key] = value
    process = subprocess.Popen(
        [str(CLAW), *args], stdin=subprocess.DEVNULL, stdout=slave,
        stderr=subprocess.PIPE, cwd=cwd, env=env, close_fds=True)
    os.close(slave)
    output = bytearray()
    try:
        while True:
            ready, _, _ = select.select([master], [], [], 30)
            if not ready:
                process.kill()
                raise AssertionError(f"pty run timed out: {args}")
            try:
                chunk = os.read(master, 8192)
            except OSError:
                break
            if not chunk:
                break
            output.extend(chunk)
    finally:
        os.close(master)
    stderr = process.stderr.read() if process.stderr else b""
    return process.wait(), bytes(output), stderr


def kinds(node: object) -> list[str]:
    found: list[str] = []
    if isinstance(node, dict):
        if "kind" in node:
            found.append(node["kind"])
        for value in node.values():
            found.extend(kinds(value))
    elif isinstance(node, list):
        for value in node:
            found.extend(kinds(value))
    return found


HELLO = """\
fn add(left: Int32, right: Int32) -> Int32 {
    left + right
}

fn main() -> Int32 {
    val answer = add(20, 22)
    println("Hello, Cat!")
    return 0
}
"""

RICH = """\
/// A point.
share shape Point {
    x: Int32,
    y: Int32,
}

choice Maybe2 {
    None,
    Some(Int32),
}

static LIMIT: Int32 = 10

fn pick_value(value: Maybe2) -> Int32 {
    pick value {
        Some(inner) { return inner }
        None { return 0 }
    }
}

fn main() -> Int32 {
    var total = 0
    scan i over 0..3 {
        total = total + i
    }
    val point = Point { x: 1, y: 2 }
    val label = f"total={total}"
    println(label)
    return point.x
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="claw-ast-") as temporary:
        root = Path(temporary)
        hello = root / "hello.cat"
        hello.write_text(HELLO)

        # Single file, piped: exact plain text, no escapes, exit 0.
        plain = run("ast", hello, cwd=root)
        if plain.returncode != 0 or plain.stderr:
            fail("piped claw ast must succeed on stdout only", plain)
        if b"\x1b" in plain.stdout:
            fail("piped claw ast must contain no escape bytes", plain)
        for needle in (b'Module name="hello"', b'FnDecl', b'name="main"',
                       b'BindingStmt', b'name="answer"', b'CallExpr',
                       b'IdentExpr name="add"', b'IntExpr value="20"',
                       b'StringExpr value="Hello, Cat!"', b'ReturnStmt'):
            if needle not in plain.stdout:
                fail(f"plain AST missing {needle!r}", plain)
        print("[ast/pass] single file plain pipe dump")

        # The emit-ast alias is the same command, byte for byte.
        alias = run("emit-ast", hello, cwd=root)
        if alias.returncode != 0 or alias.stdout != plain.stdout:
            fail("emit-ast must equal ast exactly", alias)
        print("[ast/pass] emit-ast alias identical")

        # --json: clean JSON, no ANSI, same tree as the text form.
        as_json = run("ast", "--json", hello, cwd=root)
        if as_json.returncode != 0 or as_json.stderr:
            fail("claw ast --json must succeed on stdout only", as_json)
        if b"\x1b" in as_json.stdout:
            fail("--json must contain no escape bytes", as_json)
        parsed = json.loads(as_json.stdout)
        modules = parsed["modules"]
        if len(modules) != 1 or modules[0]["kind"] != "Module" \
                or modules[0]["name"] != "hello":
            fail(f"--json module shape wrong: {modules!r}")
        json_kinds = kinds(parsed)
        for kind in ("FnDecl", "BindingStmt", "CallExpr", "IntExpr",
                     "StringExpr", "ReturnStmt"):
            if kind not in json_kinds:
                fail(f"--json missing node kind {kind}")
            if kind.encode() not in plain.stdout:
                fail(f"text dump missing node kind {kind}")
        decls = modules[0]["declarations"]
        if [d["name"] for d in decls] != ["add", "main"]:
            fail(f"--json declarations wrong: {decls!r}")
        if decls[0]["params"][0]["name"] != "left" \
                or decls[0]["returnType"]["name"] != "Int32" \
                or decls[0]["span"]["line"] != 1:
            fail(f"--json fn detail wrong: {decls[0]!r}")
        print("[ast/pass] --json clean, same tree as text")

        # Rich source: every declaration/statement family is named,
        # nothing silently dropped to an Unknown* kind.
        rich = root / "rich.cat"
        rich.write_text(RICH)
        rich_json = run("ast", "--json", rich, cwd=root)
        if rich_json.returncode != 0:
            fail("rich claw ast --json must succeed", rich_json)
        rich_kinds = kinds(json.loads(rich_json.stdout))
        for kind in ("ShapeDecl", "ShapeField", "ChoiceDecl",
                     "ChoiceVariant", "StaticDecl", "PickExpr",
                     "PickBranch", "PickPattern", "ScanStmt",
                     "ShapeInitExpr", "ShapeInitField", "FStringExpr",
                     "FStringPart", "AssignStmt", "BinaryExpr"):
            if kind not in rich_kinds:
                fail(f"rich AST missing node kind {kind}: {rich_kinds}")
        if any(kind.startswith("Unknown") for kind in rich_kinds):
            fail(f"rich AST has Unknown kinds: {rich_kinds}")
        print("[ast/pass] rich source covers node families, no Unknown")

        # [output] file: plain text identical to the pipe form,
        # stdout empty; --json file identical to --json stdout.
        out_file = root / "hello.ast"
        to_file = run("ast", hello, out_file, cwd=root)
        if to_file.returncode != 0 or to_file.stdout or to_file.stderr:
            fail("claw ast [output] must succeed silently", to_file)
        if out_file.read_bytes() != plain.stdout:
            fail("[output] file must equal the plain pipe text")
        json_file = root / "hello.json"
        to_json_file = run("ast", "--json", hello, json_file, cwd=root)
        if to_json_file.returncode != 0 or to_json_file.stdout:
            fail("claw ast --json [output] must succeed silently",
                 to_json_file)
        if json_file.read_bytes() != as_json.stdout:
            fail("--json [output] file must equal --json stdout")
        json.loads(json_file.read_bytes())
        print("[ast/pass] [output] file plain text and JSON")

        # An existing regular output file is replaced exactly.
        out_file.write_text("stale\n")
        again = run("ast", hello, out_file, cwd=root)
        if again.returncode != 0 or out_file.read_bytes() != plain.stdout:
            fail("existing [output] file must be replaced", again)
        print("[ast/pass] existing output replaced")

        # TTY: colored text; stripping ANSI yields the plain text.
        # NO_COLOR / dumb / unset TERM on the same TTY stay plain.
        # --json on a TTY stays clean JSON.
        if not WINDOWS_NATIVE:
            rc, tty_out, tty_err = run_pty(["ast", str(hello)], root, {})
            if rc != 0 or tty_err:
                raise AssertionError(f"tty ast failed rc={rc} err={tty_err!r}")
            if b"\x1b[1;36mModule\x1b[0m" not in tty_out:
                raise AssertionError(f"tty ast must color node kinds: {tty_out!r}")
            if ANSI.sub(b"", tty_out) != plain.stdout:
                raise AssertionError("tty ast stripped of ANSI must equal plain text")
            print("[ast/pass] TTY colored, strip equals plain")
            for label, extra in (("NO_COLOR", {"NO_COLOR": "1"}),
                                 ("TERM=dumb", {"TERM": "dumb"}),
                                 ("TERM unset", {"TERM": None}),
                                 ("TERM empty", {"TERM": ""})):
                rc, out, err = run_pty(["ast", str(hello)], root, extra)
                if rc != 0 or b"\x1b" in out or out != plain.stdout:
                    raise AssertionError(
                        f"{label} tty ast must be exact plain text: {out!r}")
            print("[ast/pass] NO_COLOR/dumb/unset/empty TERM plain on TTY")
            rc, out, err = run_pty(["ast", "--json", str(hello)], root, {})
            if rc != 0 or b"\x1b" in out or out != as_json.stdout:
                raise AssertionError(f"tty --json must stay clean: {out!r}")
            print("[ast/pass] --json clean on TTY")
            # [output] file from a TTY invocation is still plain.
            tty_file = root / "tty.ast"
            rc, out, err = run_pty(["ast", str(hello), str(tty_file)],
                                   root, {})
            if rc != 0 or out or tty_file.read_bytes() != plain.stdout:
                raise AssertionError("[output] from TTY must be plain file")
            print("[ast/pass] [output] plain from TTY")

        # Workspace: project root dumps every loaded module; a
        # module file dumps that one module in project context.
        project = root / "app"
        (project / "src").mkdir(parents=True)
        (project / "claw.toml").write_text(
            '[project]\nname = "app"\nversion = "0.1.0"\n'
            'edition = "0.3"\nentry = "main.cat"\n\n'
            "[dependencies]\n")
        (project / "main.cat").write_text(
            "import src.math.{ double }\n\n"
            "fn main() -> Int32 {\n"
            "    return double(21)\n"
            "}\n")
        (project / "src" / "math.cat").write_text(
            "share fn double(value: Int32) -> Int32 {\n"
            "    value * 2\n"
            "}\n")
        workspace = run("ast", "--json", project, cwd=root)
        if workspace.returncode != 0:
            fail("workspace claw ast must succeed", workspace)
        ws_modules = json.loads(workspace.stdout)["modules"]
        ws_names = sorted(m["name"] for m in ws_modules)
        if len(ws_modules) != 2 or b"double" not in workspace.stdout:
            fail(f"workspace AST must dump both modules: {ws_names}")
        module_only = run("ast", "--json", project / "src" / "math.cat",
                          cwd=root)
        if module_only.returncode != 0:
            fail("module-file claw ast must succeed", module_only)
        only_modules = json.loads(module_only.stdout)["modules"]
        if len(only_modules) != 1 \
                or only_modules[0]["declarations"][0]["name"] != "double":
            fail(f"module AST must dump one module: {only_modules!r}")
        print("[ast/pass] workspace all modules, module file one module")

        # Parse-stage honesty: a semantically invalid program still
        # dumps (check is the semantic gate); a parse-invalid one
        # fails with a diagnostic, no stdout, and an existing
        # [output] file left byte-identical.
        semantic_bad = root / "semantic_bad.cat"
        semantic_bad.write_text(
            "fn main() -> Int32 {\n    return missing_name\n}\n")
        dumped = run("ast", semantic_bad, cwd=root)
        if dumped.returncode != 0 or b"missing_name" not in dumped.stdout:
            fail("ast must dump parse-valid, semantic-invalid source",
                 dumped)
        checked = run("check", semantic_bad, cwd=root)
        if checked.returncode == 0:
            fail("check must reject the semantic-invalid source", checked)
        print("[ast/pass] parse-stage dump, check stays semantic gate")

        invalid = root / "invalid.cat"
        invalid.write_text("fn main( -> Int32 {\n")
        guarded = root / "guarded.ast"
        guarded.write_text("keep me\n")
        bad = run("ast", invalid, guarded, cwd=root)
        if bad.returncode != 1 or bad.stdout or b"error" not in bad.stderr:
            fail("parse-invalid ast must fail on stderr, exit 1", bad)
        if guarded.read_text() != "keep me\n":
            fail("failed ast must not touch the [output] file")
        missing = run("ast", root / "nope.cat", cwd=root)
        if missing.returncode != 1 or missing.stdout:
            fail("missing input ast must fail, exit 1", missing)
        print("[ast/pass] invalid input fails, output untouched")

        # [output] never names a source/input file; a folder or a
        # missing parent folder is a named error, exit 1.
        before = hello.read_bytes()
        clobber = run("ast", hello, hello, cwd=root)
        if clobber.returncode != 1 or clobber.stdout \
                or b"source/input file" not in clobber.stderr:
            fail("ast output over source must be refused", clobber)
        if hello.read_bytes() != before:
            fail("refused ast must leave the source byte-identical")
        folder = run("ast", hello, project, cwd=root)
        if folder.returncode != 1 or b"it is a folder" not in folder.stderr:
            fail("ast output folder must be a named error", folder)
        no_parent = run("ast", hello, root / "nope" / "x.ast", cwd=root)
        if no_parent.returncode != 1 \
                or b"cannot write AST output" not in no_parent.stderr:
            fail("ast output in missing folder must error", no_parent)
        print("[ast/pass] output guards: source, folder, missing parent")

        # No [input] means the current folder (batch 50): bare
        # ast in the project root dumps every module exactly
        # like the explicit folder, and bare ast in a folder
        # without claw.toml rejects with the tutor instead of a
        # missing-input usage error.
        bare = run("ast", "--json", cwd=project)
        if bare.returncode != 0 or bare.stderr \
                or bare.stdout != workspace.stdout:
            fail("bare claw ast in a project root must match the "
                 "explicit folder form exactly", bare)
        bare_single = run("ast", cwd=root)
        if bare_single.returncode != 1 or bare_single.stdout \
                or b"has no claw.toml" not in bare_single.stderr \
                or b"claw init" not in bare_single.stderr:
            fail("bare claw ast without claw.toml must tutor",
                 bare_single)

        # Usage errors exact: extra positional, unknown option,
        # duplicate --json, --release not for ast.
        for argv, needle in (
                (("ast", "a.cat", "b.ast", "c.ast"),
                 b"unexpected extra argument 'c.ast' for 'claw ast'"),
                (("ast", "--bogus", "a.cat"),
                 b"unknown option --bogus for 'claw ast'"),
                (("ast", "--json", "--json", "a.cat"),
                 b"option --json was given more than once"),
                (("ast", "--release", "a.cat"),
                 b"unknown option --release for 'claw ast'")):
            result = run(*argv, cwd=root)
            if result.returncode != 1 or result.stdout \
                    or needle not in result.stderr \
                    or b"claw ast [--json] [input] [output]" not in result.stderr:
                fail(f"claw {' '.join(argv)} usage error wrong", result)
        print("[ast/pass] usage errors named with the one usage form")

        # Help: three spellings identical, name the one form.
        helps = [run(*argv, cwd=root) for argv in
                 (("ast", "--help"), ("ast", "-h"), ("help", "ast"),
                  ("help", "emit-ast"))]
        for result in helps:
            if result.returncode != 0 or result.stderr \
                    or result.stdout != helps[0].stdout \
                    or b"\x1b" in result.stdout:
                fail("ast help spellings must agree, plain, exit 0", result)
        for needle in (b"claw ast [--json] [input] [output]", b"--json",
                       b"not a semantic check", b"never a",
                       b"source/input file"):
            if needle not in helps[0].stdout:
                fail(f"ast help missing {needle!r}", helps[0])
        global_help = run("--help", cwd=root)
        if b"claw ast [--json] [input] [output]" not in global_help.stdout \
                or b"emit-ast" not in global_help.stdout:
            fail("global help must list ast and emit-ast", global_help)
        print("[ast/pass] help spellings and global listing")

    print("all claw ast tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
