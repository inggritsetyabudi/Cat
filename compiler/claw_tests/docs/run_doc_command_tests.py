#!/usr/bin/env python3
"""Golden CLI tests for top-level documentation comments and `claw doc`."""
from __future__ import annotations

import os
import subprocess
import sys
import tempfile
from pathlib import Path


def find_compiler(repo_root: Path) -> Path:
    configured = os.environ.get("CLAW_EXE")
    if configured:
        path = Path(configured)
        if path.is_file() and os.access(path, os.X_OK):
            return path.resolve()
        raise SystemExit(f"CLAW_EXE is not an executable file: {configured}")

    candidates = (
        repo_root / "build" / "claw",
        repo_root / "build-ucrt64-clang" / "claw.exe",
        repo_root / "build-ucrt64-clang" / "claw-codex.exe",
    )
    for path in candidates:
        if path.is_file() and os.access(path, os.X_OK):
            return path.resolve()
    raise SystemExit("compiler executable not found; build claw or set CLAW_EXE")


def run(compiler: Path, *args: str) -> subprocess.CompletedProcess[str]:
    try:
        return subprocess.run(
            [str(compiler), *args],
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=30,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as error:
        raise SystemExit(f"compiler invocation failed: {error}") from error


def require(condition: bool, message: str, result: subprocess.CompletedProcess[str] | None = None) -> None:
    if condition:
        return
    if result is not None:
        message += f"\nexit={result.returncode}\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}"
    raise SystemExit(f"FAIL: {message}")


def main() -> int:
    repo_root = Path(__file__).resolve().parents[3]
    compiler = find_compiler(repo_root)

    with tempfile.TemporaryDirectory(prefix="claw-doc-cli-") as temporary:
        temp = Path(temporary)

        render_source = temp / "render.cat"
        render_source.write_text(
            "/// First line\n"
            "\n"
            "// an ordinary line comment does not break attachment\n"
            "/* nor does a block comment */\n"
            "///  second line keeps one leading space\n"
            "share fn alpha() -> Int32 {\n"
            "    /// nested documentation remains an ordinary comment\n"
            "    return 1\n"
            "}\n"
            "\n"
            "/// Shape docs\n"
            "share shape PublicShape {\n"
            "  value: Int32\n"
            "}\n"
            "///Choice docs\n"
            "share choice PublicChoice {\n"
            "  ready\n"
            "  busy\n"
            "}\n"
            "share fn undocumented() { }\n",
            encoding="utf-8",
        )
        expected = (
            "# alpha\n\n"
            "First line\n"
            " second line keeps one leading space\n\n"
            "# PublicShape\n\n"
            "Shape docs\n\n"
            "# PublicChoice\n\n"
            "Choice docs\n"
        )
        result = run(compiler, "doc", str(render_source))
        require(result.returncode == 0, "documented shared declarations should render successfully", result)
        require(result.stdout == expected, "Markdown output differs from the golden", result)
        require(result.stderr == "", "clean documented source unexpectedly emitted diagnostics", result)
        repeated = run(compiler, "doc", str(render_source))
        require(repeated.returncode == 0 and repeated.stdout == expected and repeated.stderr == "",
                "repeated generation must be deterministic", repeated)
        check = run(compiler, "check", str(render_source))
        require(check.returncode == 0, "ordinary and nested comments must remain accepted by `claw check`", check)
        print("[doc-cli/pass] golden output, declaration order, repeated docs, spacing, and nested comments")

        nonshare_source = temp / "nonshare.cat"
        nonshare_source.write_text(
            "/// private summary\n"
            "fn private_fn() { }\n"
            "share fn public_without_docs() { }\n",
            encoding="utf-8",
        )
        result = run(compiler, "doc", str(nonshare_source))
        require(result.returncode == 0, "a non-share documentation warning must be non-fatal", result)
        require(result.stdout == "", "an undocumented shared item or non-share item must not render", result)
        require("warning[CAT0007]" in result.stderr and "non-share declaration 'private_fn'" in result.stderr,
                "expected warning for documentation attached to a non-share declaration", result)
        require(f"{nonshare_source}:1:1" in result.stderr, "warning should point to the doc comment location", result)
        require("# public_without_docs" not in result.stdout,
                "documentation must not falsely attach across an intervening declaration", result)
        check = run(compiler, "check", str(nonshare_source))
        require(check.returncode == 0 and "warning[CAT0007]" in check.stderr,
                "parser documentation warnings should also be surfaced by `claw check`", check)
        print("[doc-cli/pass] non-share warning is non-fatal and docs do not jump declarations")

        orphan_source = temp / "orphan.cat"
        orphan_source.write_text("/* block comment */\n/// orphan docs\n// trailing comment\n", encoding="utf-8")
        result = run(compiler, "doc", str(orphan_source))
        require(result.returncode == 0, "orphan documentation must warn rather than fail", result)
        require(result.stdout == "", "orphan documentation must not produce Markdown", result)
        require("warning[CAT0007]" in result.stderr and "no following top-level declaration" in result.stderr,
                "expected orphan documentation warning", result)
        require(f"{orphan_source}:2:1" in result.stderr, "orphan warning should point to its first doc line", result)
        print("[doc-cli/pass] orphan docs warn non-fatally with source location")

        import_doc_source = temp / "import-doc.cat"
        import_doc_source.write_text(
            "/// import summary\n"
            "import std.string.{ StringBuilder }\n"
            "/// Own docs.\n"
            "share fn own() -> Int32 { return 1 }\n",
            encoding="utf-8",
        )
        result = run(compiler, "doc", str(import_doc_source))
        require(result.returncode == 0, "doc above a plain import must warn non-fatally", result)
        require(result.stdout == "# own\n\nOwn docs.\n",
                "documentation must not jump over an import onto the next declaration", result)
        require("warning[CAT0007]" in result.stderr and "non-share import 'std.string'" in result.stderr,
                "expected warning for documentation attached to a non-share import", result)
        print("[doc-cli/pass] non-share import warning, docs do not jump imports")

        compat_source = temp / "compat.cat"
        compat_source.write_text(
            "/// Fresh thing.\n"
            "@since(version = \"0.4.0\", edition = \"0.4\", description = \"brand new\")\n"
            "share fn fresh() -> Int32 { return 1 }\n"
            "/// Old thing.\n"
            "@deprecated(since = \"0.4.0\", removed_in = \"0.5.0\", replacement = \"fresh\", description = \"migrate\")\n"
            "share fn old() -> Int32 { return 2 }\n"
            "@since(version = \"0.4.0\")\n"
            "share fn undocumented_but_dated() -> Int32 { return 3 }\n",
            encoding="utf-8",
        )
        result = run(compiler, "doc", str(compat_source))
        require(result.returncode == 0, "dated share items should render successfully", result)
        require(result.stdout == (
            "# fresh\n\nFresh thing.\n\n"
            "**Since** 0.4.0 (edition 0.4). brand new\n\n"
            "# old\n\nOld thing.\n\n"
            "**Deprecated** since 0.4.0, removed in 0.5.0. "
            "Use `fresh` instead. migrate\n\n"
            "# undocumented_but_dated\n\n**Since** 0.4.0.\n"),
            "claw doc must render since/deprecated lines, even without ///", result)
        print("[doc-cli/pass] since/deprecated dating renders, undocumented dated item included")

        gate = temp / "gate"
        (gate / "src").mkdir(parents=True)
        (gate / "claw.toml").write_text(
            '[project]\nname = "gate"\nversion = "0.1.0"\n'
            'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n',
            encoding="utf-8")
        (gate / "src" / "api.cat").write_text(
            "/// Old reader.\n"
            "@deprecated(since = \"0.4.0\", removed_in = \"0.5.0\", replacement = \"buffered\")\n"
            "share fn plain() -> Int32 { return 0 }\n",
            encoding="utf-8")
        (gate / "lib.cat").write_text(
            "share import src.api.{ plain }\n", encoding="utf-8")
        result = run(compiler, "doc", str(gate))
        require(result.returncode == 0, "library gate doc should render re-exports", result)
        require(result.stdout == (
            "# plain\n\nOld reader.\n\n"
            "**Deprecated** since 0.4.0, removed in 0.5.0. "
            "Use `buffered` instead.\n"),
            "re-exported item must keep its origin dating line", result)
        print("[doc-cli/pass] re-export keeps origin since/deprecated dating")

        methods_source = temp / "methods.cat"
        methods_source.write_text(
            "/// A widget.\n"
            "@since(version = \"0.4.0\", edition = \"0.4\")\n"
            "share shape Widget {\n"
            "  share size: Int32\n"
            "}\n"
            "implements Widget {\n"
            "  /// Makes one.\n"
            "  @since(version = \"0.4.0\", edition = \"0.4\")\n"
            "  share fn make(size: Int32) -> Widget {\n"
            "    return Widget { size: size }\n"
            "  }\n"
            "  /// Current size.\n"
            "  share fn size_of(self: ref) -> Int32 {\n"
            "    return self.size\n"
            "  }\n"
            "  share fn grow(self: ref mut, by: Int32) {\n"
            "    self.size = self.size + by\n"
            "  }\n"
            "  /// Old way.\n"
            "  @deprecated(since = \"0.4.0\", removed_in = \"0.5.0\", replacement = \"size_of\")\n"
            "  share fn old_size(self: ref) -> Int32 {\n"
            "    return self.size\n"
            "  }\n"
            "  fn helper(self: ref) -> Int32 { return self.size }\n"
            "}\n"
            "share choice Mode {\n"
            "  on\n"
            "  off\n"
            "}\n"
            "implements Mode {\n"
            "  /// Is on.\n"
            "  share fn is_on(self: ref) -> Bool {\n"
            "    pick self {\n"
            "      on { return true }\n"
            "      off { return false }\n"
            "    }\n"
            "  }\n"
            "}\n"
            "/// A box.\n"
            "share shape Box[T] {\n"
            "  value: T\n"
            "}\n"
            "implements Box[T] {\n"
            "  /// Borrow the value.\n"
            "  share fn get(self: ref) -> ref T {\n"
            "    return ref self.value\n"
            "  }\n"
            "}\n",
            encoding="utf-8",
        )
        expected_methods = (
            "# Widget\n\n"
            "A widget.\n\n"
            "**Since** 0.4.0 (edition 0.4).\n\n"
            "## Widget.make\n\n"
            "```cat\n"
            "share fn make(size: Int32) -> Widget\n"
            "```\n\n"
            "Makes one.\n\n"
            "**Since** 0.4.0 (edition 0.4).\n\n"
            "## Widget.size_of\n\n"
            "```cat\n"
            "share fn size_of(self: ref) -> Int32\n"
            "```\n\n"
            "Current size.\n\n"
            "## Widget.grow\n\n"
            "```cat\n"
            "share fn grow(self: ref mut, by: Int32)\n"
            "```\n\n"
            "## Widget.old_size\n\n"
            "```cat\n"
            "share fn old_size(self: ref) -> Int32\n"
            "```\n\n"
            "Old way.\n\n"
            "**Deprecated** since 0.4.0, removed in 0.5.0. "
            "Use `size_of` instead.\n\n"
            "# Mode\n\n"
            "## Mode.is_on\n\n"
            "```cat\n"
            "share fn is_on(self: ref) -> Bool\n"
            "```\n\n"
            "Is on.\n\n"
            "# Box\n\n"
            "A box.\n\n"
            "## Box.get\n\n"
            "```cat\n"
            "share fn get(self: ref) -> ref T\n"
            "```\n\n"
            "Borrow the value.\n"
        )
        result = run(compiler, "doc", str(methods_source))
        require(result.returncode == 0, "share methods should render under their owner", result)
        require(result.stdout == expected_methods,
                "method Markdown differs from the golden "
                "(undocumented share method keeps its signature, "
                "private method omitted, undocumented owner kept)", result)
        require(result.stderr == "", "documented methods unexpectedly emitted diagnostics", result)
        repeated = run(compiler, "doc", str(methods_source))
        require(repeated.stdout == expected_methods,
                "repeated method generation must be deterministic", repeated)
        check = run(compiler, "check", str(methods_source))
        require(check.returncode == 0, "documented-method fixture must pass `claw check`", check)
        print("[doc-cli/pass] share methods render with signature, docs, dating; undocumented kept, private omitted")

        method_warning_source = temp / "method-warning.cat"
        method_warning_source.write_text(
            "/// A widget.\n"
            "share shape Widget {\n"
            "  share size: Int32\n"
            "}\n"
            "implements Widget {\n"
            "  /// Private helper summary\n"
            "  fn helper(self: ref) -> Int32 { return self.size }\n"
            "  /// orphan method docs\n"
            "}\n",
            encoding="utf-8",
        )
        result = run(compiler, "doc", str(method_warning_source))
        require(result.returncode == 0, "method doc warnings must be non-fatal", result)
        require(result.stdout == "# Widget\n\nA widget.\n",
                "non-share and orphan method docs must not render", result)
        require("warning[CAT0007]" in result.stderr
                and "non-share method 'helper'" in result.stderr
                and "no following method declaration" in result.stderr,
                "expected CAT0007 for non-share and orphan method docs", result)
        require(f"{method_warning_source}:6:3" in result.stderr
                and f"{method_warning_source}:8:3" in result.stderr,
                "method doc warnings should point at the doc comments", result)
        print("[doc-cli/pass] non-share/orphan method docs warn CAT0007, never render")

        method_gate = temp / "method-gate"
        (method_gate / "src").mkdir(parents=True)
        (method_gate / "claw.toml").write_text(
            '[project]\nname = "method-gate"\nversion = "0.1.0"\n'
            'edition = "0.4"\nentry = "lib.cat"\n\n[dependencies]\n',
            encoding="utf-8")
        (method_gate / "src" / "api.cat").write_text(
            "/// A gadget.\n"
            "share shape Gadget {\n"
            "  share size: Int32\n"
            "}\n"
            "implements Gadget {\n"
            "  /// Current size.\n"
            "  @since(version = \"0.4.0\", edition = \"0.4\")\n"
            "  share fn size_of(self: ref) -> Int32 {\n"
            "    return self.size\n"
            "  }\n"
            "}\n",
            encoding="utf-8")
        (method_gate / "lib.cat").write_text(
            "share import src.api.{ Gadget }\n", encoding="utf-8")
        result = run(compiler, "doc", str(method_gate))
        require(result.returncode == 0, "gate doc should render re-exported methods", result)
        require(result.stdout == (
            "# Gadget\n\nA gadget.\n\n"
            "## Gadget.size_of\n\n"
            "```cat\n"
            "share fn size_of(self: ref) -> Int32\n"
            "```\n\n"
            "Current size.\n\n"
            "**Since** 0.4.0 (edition 0.4).\n"),
            "re-exported type must keep its origin method docs, "
            "signature, and dating", result)
        print("[doc-cli/pass] gate re-export keeps origin method documentation")

        constructor_source = temp / "constructor.cat"
        constructor_source.write_text(
            "/// A point.\n"
            "@constructor\n"
            "share shape Point {\n"
            "  share x: Int32\n"
            "  share y: Int32\n"
            "}\n",
            encoding="utf-8",
        )
        result = run(compiler, "doc", str(constructor_source))
        require(result.returncode == 0 and result.stdout == (
            "# Point\n\nA point.\n\n"
            "## Point.new\n\n"
            "```cat\n"
            "share fn new(x: Int32, y: Int32) -> Point\n"
            "```\n"),
            "generated @constructor new is public surface and "
            "renders by signature", result)
        print("[doc-cli/pass] generated @constructor new renders by signature")

        # The ratified stdlib surface: all 33 inherent share
        # methods render, through the lib.cat gate and per
        # module file alike, with no doc warnings.
        stdlib = repo_root / "stdlib"
        result = run(compiler, "doc", str(stdlib))
        require(result.returncode == 0 and result.stderr == "",
                "claw doc on the stdlib gate should be clean", result)
        gate_methods = [line[3:] for line in result.stdout.splitlines()
                        if line.startswith("## ")]
        require(len(gate_methods) == 33,
                f"stdlib gate must render 33 methods, got {len(gate_methods)}: {gate_methods}",
                result)
        per_owner: dict[str, int] = {}
        for heading in gate_methods:
            owner = heading.split(".", 1)[0]
            per_owner[owner] = per_owner.get(owner, 0) + 1
        require(per_owner == {
            "BufferedReader": 2, "BufferedWriter": 3,
            "DirEntry": 2, "File": 9, "IoError": 2,
            "Metadata": 5, "StringBuilder": 10,
        }, f"stdlib methods per owner differ: {per_owner}", result)
        for signature in (
            "share fn code(self: ref) -> Maybe[Int32]",
            "share fn write_binary(self: ref, data: ref Span[UInt8])"
            " -> Result[USize, IoError]",
            "share fn close(self) -> Result[Unit, IoError]",
            "share fn flush(self: ref mut) -> Result[Unit, IoError]",
            "share fn append_str(self: ref mut, text: Str)",
            "share fn finish(self) -> String",
        ):
            require(signature in result.stdout,
                    f"stdlib gate doc must contain signature: {signature}",
                    result)
        for module, expected_count in (
                ("fs", 18), ("io", 5), ("string", 10),
                ("process", 0), ("path", 0)):
            module_result = run(
                compiler, "doc", str(stdlib / "std" / f"{module}.cat"))
            count = sum(1 for line in module_result.stdout.splitlines()
                        if line.startswith("## "))
            require(module_result.returncode == 0
                    and module_result.stderr == ""
                    and count == expected_count,
                    f"claw doc std.{module} must render "
                    f"{expected_count} methods, got {count}",
                    module_result)
        print("[doc-cli/pass] stdlib gate renders all 33 share methods, per module 18/5/10/0/0")

        malformed_source = temp / "malformed.cat"
        malformed_source.write_text("/// malformed declaration\nshare fn broken( { }\n", encoding="utf-8")
        result = run(compiler, "doc", str(malformed_source))
        require(result.returncode == 1, "parse errors in `claw doc` must fail", result)
        require(result.stdout == "" and "error[CAT0002]" in result.stderr,
                "parse errors should be reported without Markdown output", result)
        print("[doc-cli/pass] malformed source exits nonzero")

        comments_source = temp / "comments-location.cat"
        comments_source.write_text("/* block header */\n// ordinary header\nfn broken( {\n", encoding="utf-8")
        result = run(compiler, "doc", str(comments_source))
        require(result.returncode == 1, "ordinary comments must not hide later syntax errors", result)
        require(f"{comments_source}:3:" in result.stderr,
                "ordinary comments must preserve later source line locations", result)
        print("[doc-cli/pass] ordinary comments retain parser source locations")

        result = run(compiler, "doc", str(render_source), str(temp / "ignored.md"))
        require(result.returncode == 1 and "claw doc [source.cat | project]" in result.stderr,
                "`claw doc` must reject an extra output argument", result)
        print("[doc-cli/pass] command argument contract")

    print("Documentation command CLI tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
