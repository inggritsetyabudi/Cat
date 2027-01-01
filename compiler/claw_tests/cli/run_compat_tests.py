#!/usr/bin/env python3
"""Compatibility edition + @since/@deprecated CLI contract tests.

Covers the 2027-01-01 ratified policy: known editions in claw.toml
(absent = current), @since gating against the project edition,
@deprecated one-release warning that stays a warning in --release,
removal as an error once the edition reaches removed_in, annotation
field validation, cross-module metadata, and `claw doc` rendering.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


def find_compiler(arg: str | None) -> Path:
    configured = arg or os.environ.get("CLAW_EXE")
    if configured:
        path = Path(configured)
        if path.is_file() and os.access(path, os.X_OK):
            return path.resolve()
        raise SystemExit(f"compiler is not an executable file: {configured}")
    repo = Path(__file__).resolve().parents[3]
    for candidate in (repo / "build-product" / "claw", repo / "build" / "claw"):
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate.resolve()
    raise SystemExit("compiler executable not found; pass --compiler or set CLAW_EXE")


class Suite:
    def __init__(self, compiler: Path) -> None:
        self.compiler = compiler
        self.count = 0

    def run(self, *args: str, env: dict[str, str] | None = None) -> subprocess.CompletedProcess[str]:
        merged = None
        if env is not None:
            merged = dict(os.environ)
            merged.update(env)
        return subprocess.run(
            [str(self.compiler), *args], capture_output=True, text=True,
            timeout=120, env=merged)

    def require(self, condition: bool, message: str,
                result: subprocess.CompletedProcess[str] | None = None) -> None:
        self.count += 1
        if condition:
            return
        detail = ""
        if result is not None:
            detail = f"\nexit={result.returncode}\nstdout:\n{result.stdout}\nstderr:\n{result.stderr}"
        raise SystemExit(f"FAIL: {message}{detail}")

    def single(self, root: Path, name: str, source: str) -> subprocess.CompletedProcess[str]:
        path = root / name
        path.write_text(source, encoding="utf-8")
        return self.run("check", str(path))

    def project(self, root: Path, name: str, edition: str | None,
                main: str, lib: str | None = None) -> Path:
        folder = root / name
        (folder / "src").mkdir(parents=True)
        edition_line = f'edition = "{edition}"\n' if edition is not None else ""
        (folder / "claw.toml").write_text(
            f'[project]\nname = "{name}"\nversion = "0.1.0"\n{edition_line}'
            'entry = "main.cat"\n\n[dependencies]\n', encoding="utf-8")
        (folder / "main.cat").write_text(main, encoding="utf-8")
        if lib is not None:
            (folder / "src" / "lib.cat").write_text(lib, encoding="utf-8")
        return folder


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--compiler")
    args = parser.parse_args()
    suite = Suite(find_compiler(args.compiler))
    version = suite.run("--version")
    frontend_only = "no-LLVM" in version.stdout

    with tempfile.TemporaryDirectory(prefix="claw-compat-") as temporary:
        root = Path(temporary)

        result = suite.single(root, "since_ok.cat", """
@since(version = "0.4.0", edition = "0.4", description = "new api")
fn fresh() -> Int32 { return 1 }
@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement = "fresh", description = "use fresh")
fn old() -> Int32 { return 2 }
fn main() -> Int32 { println(fresh() + old()) return 0 }
""")
        suite.require(result.returncode == 0 and "warning[CAT0118]" in result.stderr
                      and "'old' is deprecated" in result.stderr
                      and "fresh" in result.stderr and "0.5.0" in result.stderr,
                      "@since ok + @deprecated fields warn with replacement/removed_in", result)

        result = suite.single(root, "since_future.cat", """
@since(version = "0.5.0")
fn future() -> Int32 { return 1 }
fn main() -> Int32 { println(future()) return 0 }
""")
        suite.require(result.returncode != 0 and "error[CAT0120]" in result.stderr
                      and "0.5.0" in result.stderr,
                      "@since newer than the edition target is CAT0120", result)

        since_main = """
@since(version = "0.4.0", edition = "0.4")
fn fresh() -> Int32 { return 1 }
fn main() -> Int32 { println(fresh()) return 0 }
"""
        folder = suite.project(root, "p03", "0.3", since_main)
        result = suite.run("check", str(folder))
        suite.require(result.returncode != 0 and "error[CAT0120]" in result.stderr
                      and "0.3" in result.stderr and "0.4" in result.stderr,
                      "edition 0.3 project cannot use a 0.4.0/0.4 API", result)
        folder = suite.project(root, "p04", "0.4", since_main)
        result = suite.run("check", str(folder))
        suite.require(result.returncode == 0, "edition 0.4 project can use a 0.4.0 API", result)
        folder = suite.project(root, "pnone", None, since_main)
        result = suite.run("check", str(folder))
        suite.require(result.returncode == 0,
                      "absent edition defaults to the current edition", result)
        folder = suite.project(root, "pbad", "0.9", "fn main() -> Int32 { return 0 }\n")
        result = suite.run("check", str(folder))
        suite.require(result.returncode != 0 and "0.9" in result.stderr
                      and "0.4" in result.stderr,
                      "unknown edition is an error naming the known editions", result)
        # While Cat is 0.x editions are named by language
        # version; annual names start at 1.0, so a year is not
        # an edition alias.
        folder = suite.project(root, "pyear", "2026",
                               "fn main() -> Int32 { return 0 }\n")
        result = suite.run("check", str(folder))
        suite.require(result.returncode != 0
                      and "unknown project edition '2026'" in result.stderr.lower()
                      and '"0.3", "0.4"' in result.stderr,
                      "annual edition name is rejected while Cat is 0.x",
                      result)

        result = suite.single(root, "removed.cat", """
@deprecated(since = "0.3.0", removed_in = "0.4.0", replacement = "fresh")
fn gone() -> Int32 { return 1 }
fn main() -> Int32 { println(gone()) return 0 }
""")
        suite.require(result.returncode != 0 and "error[CAT0121]" in result.stderr
                      and "0.4.0" in result.stderr and "fresh" in result.stderr,
                      "use at/after removed_in is CAT0121", result)

        if frontend_only:
            print("[compat/skip] --release artifact check needs the product build")
        else:
            source = root / "release.cat"
            source.write_text("""
@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement = "fresh")
fn old() -> Int32 { return 2 }
fn main() -> Int32 { println(old()) return 0 }
""", encoding="utf-8")
            output = root / "release.exe"
            result = suite.run("build", "--release", str(source), str(output))
            suite.require(result.returncode == 0 and output.exists()
                          and "warning[CAT0118]" in result.stderr
                          and "error[CAT0118]" not in result.stderr
                          and "error[CAT" "0008]" not in result.stderr,
                          "deprecation stays a warning in --release and the build succeeds",
                          result)

        doc_source = root / "doc.cat"
        doc_source.write_text("""
/// Fresh thing.
@since(version = "0.4.0", edition = "0.4", description = "brand new")
share fn fresh() -> Int32 { return 1 }
/// Old thing.
@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement = "fresh", description = "migrate")
share fn old() -> Int32 { return 2 }
@since(version = "0.4.0")
share fn undocumented_but_dated() -> Int32 { return 3 }
fn main() -> Int32 { return 0 }
""", encoding="utf-8")
        result = suite.run("doc", str(doc_source))
        suite.require(result.returncode == 0 and "**Since** 0.4.0" in result.stdout
                      and "edition 0.4" in result.stdout
                      and "**Deprecated** since 0.4.0, removed in 0.5.0" in result.stdout
                      and "Use `fresh` instead" in result.stdout
                      and "# undocumented_but_dated" in result.stdout,
                      "claw doc renders since/deprecated, even without a /// comment", result)

        negatives = {
            "unknown-field": '@since(version = "0.4.0", bogus = "x")\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "bad-version": '@since(version = "0.4")\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "dup-field": '@since(version = "0.4.0", version = "0.4.0")\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "since-empty": '@since()\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "since-description-only": '@since(description = "x")\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "removed-not-after": '@deprecated(since = "0.5.0", removed_in = "0.5.0")\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "one-release": '@deprecated(since = "0.4.0", removed_in = "0.6.0")\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "bad-edition": '@since(edition = "0.9")\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "non-string": '@since(version = 4)\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "unknown-annotation": '@sparkle\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "since-on-implements": 'shape P { x: Int32 }\n@since(version = "0.4.0")\nimplements P { fn get(self: ref) -> Int32 { return self.x } }\nfn main() -> Int32 { return 0 }\n',
            "edition-version-mismatch": '@since(version = "0.4.0", edition = "0.3")\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
        }
        for name, source in negatives.items():
            result = suite.single(root, f"neg_{name}.cat", source)
            suite.require(result.returncode != 0, f"negative {name} is rejected", result)

        # The tutor example itself must name a known edition:
        # while Cat is 0.x that is the language version, never
        # an annual name like "2026".
        since_form = ('@since(version = "0.4.0", edition = "0.4", '
                      'description = "...")')
        for name, source in {
            "since-bare": '@since\nfn f() -> Int32 { return 1 }\nfn main() -> Int32 { return f() }\n',
            "since-empty-tutor": negatives["since-empty"],
        }.items():
            result = suite.single(root, f"neg_{name}.cat", source)
            suite.require(result.returncode != 0
                          and since_form in result.stderr
                          and 'edition = "2026"' not in result.stderr,
                          f"negative {name} tutors the current edition form",
                          result)

        result = suite.single(root, "bare.cat",
                              "@deprecated\nfn old() -> Int32 { return 1 }\n"
                              "fn main() -> Int32 { println(old()) return 0 }\n")
        suite.require(result.returncode == 0 and "warning[CAT0118]" in result.stderr,
                      "bare @deprecated still warns", result)

        result = suite.single(root, "shape.cat", """
@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement = "NewPoint")
shape OldPoint { x: Int32 }
fn main() -> Int32 { val p: OldPoint = OldPoint { x: 1 } println(p.x) return 0 }
""")
        suite.require(result.returncode == 0 and "warning[CAT0118]" in result.stderr
                      and "NewPoint" in result.stderr,
                      "deprecated shape use warns", result)
        result = suite.single(root, "shape_since.cat", """
@since(version = "0.9.0")
shape Future { x: Int32 }
fn main() -> Int32 { val p: Future = Future { x: 1 } println(p.x) return 0 }
""")
        suite.require(result.returncode != 0 and "error[CAT0120]" in result.stderr,
                      "@since shape newer than the edition is CAT0120", result)

        folder = suite.project(
            root, "pimp", "0.4",
            "import src.lib.{ old_add }\nfn main() -> Int32 { println(old_add(1, 2)) return 0 }\n",
            lib='@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement = "add")\n'
                'share fn old_add(a: Int32, b: Int32) -> Int32 { return a + b }\n')
        result = suite.run("check", str(folder))
        suite.require(result.returncode == 0 and "warning[CAT0118]" in result.stderr
                      and "add" in result.stderr and "0.5.0" in result.stderr,
                      "imported deprecated share fn warns with its metadata", result)

        result = suite.single(root, "method.cat", """
shape P { x: Int32 }
implements P {
    @deprecated(since = "0.4.0", removed_in = "0.5.0", replacement = "get")
    fn old_get(self: ref) -> Int32 { return self.x }
}
fn main() -> Int32 { val p: P = P { x: 3 } println(p.old_get()) return 0 }
""")
        suite.require(result.returncode == 0 and "warning[CAT0118]" in result.stderr,
                      "deprecated method warns", result)
        result = suite.single(root, "generic.cat", """
@deprecated(since = "0.4.0", removed_in = "0.5.0", replacement = "identity")
fn old_id[T](value: T) -> T { return value }
fn main() -> Int32 { println(old_id(7)) return 0 }
""")
        suite.require(result.returncode == 0 and "warning[CAT0118]" in result.stderr,
                      "deprecated generic fn warns", result)

        # Union with the package lanes: each package gates
        # against its own manifest edition. A dependency on
        # edition 0.3 cannot use its own 0.4.0/0.4 API
        # internally, even for a 0.4 consumer; the same
        # dependency on edition 0.4 can, while a 0.3
        # consumer still cannot call the dated API directly.
        dated_lib = (
            '@since(version = "0.4.0", edition = "0.4")\n'
            'share fn fresh() -> Int32 { return 1 }\n'
            'share fn use_fresh() -> Int32 { return fresh() }\n')
        for dep_edition, consumer_edition, main_source, ok, label in (
            ("0.3", "0.4",
             "import dated.{ use_fresh }\nfn main() -> Int32 { println(use_fresh()) return 0 }\n",
             False, "dependency gates against its own edition 0.3"),
            ("0.4", "0.4",
             "import dated.{ use_fresh }\nfn main() -> Int32 { println(use_fresh()) return 0 }\n",
             True, "dependency on edition 0.4 uses its 0.4.0 API"),
            ("0.4", "0.3",
             "import dated.{ fresh }\nfn main() -> Int32 { println(fresh()) return 0 }\n",
             False, "edition 0.3 consumer cannot call a 0.4.0 dependency API"),
        ):
            case = root / f"dep_{dep_edition}_{consumer_edition}_{ok}"
            dep = case / "dated"
            dep.mkdir(parents=True)
            (dep / "claw.toml").write_text(
                '[project]\nname = "dated"\nversion = "0.1.0"\n'
                f'edition = "{dep_edition}"\nentry = "lib.cat"\n\n[dependencies]\n',
                encoding="utf-8")
            (dep / "lib.cat").write_text(dated_lib, encoding="utf-8")
            app = case / "app"
            app.mkdir()
            (app / "claw.toml").write_text(
                '[project]\nname = "app"\nversion = "0.1.0"\n'
                f'edition = "{consumer_edition}"\nentry = "main.cat"\n\n'
                '[dependencies]\ndated = { path = "../dated" }\n',
                encoding="utf-8")
            (app / "main.cat").write_text(main_source, encoding="utf-8")
            result = suite.run("check", str(app))
            suite.require(
                (result.returncode == 0) == ok
                and (ok or "error[CAT0120]" in result.stderr),
                label, result)

        # The bundled stdlib is the official `std` package:
        # its units gate against stdlib/claw.toml, not a
        # hard-coded current edition. A copied stdlib package
        # declaring edition 0.3 rejects an internal use of a
        # 0.4.0/0.4 API; the shipped edition 0.4 accepts it.
        repo_stdlib = Path(__file__).resolve().parents[3] / "stdlib"
        uses_std = root / "uses_std.cat"
        uses_std.write_text(
            "import std.string.{ StringBuilder }\n"
            "fn main() -> Int32 { var b = StringBuilder.new() "
            "b.append_str(\"claw\") println(b.finish()) return 0 }\n",
            encoding="utf-8")
        for std_edition, ok in (("0.3", False), ("0.4", True)):
            copied = root / f"stdlib_{std_edition}"
            shutil.copytree(repo_stdlib, copied)
            manifest = copied / "claw.toml"
            manifest.write_text(
                manifest.read_text(encoding="utf-8").replace(
                    'edition = "0.4"', f'edition = "{std_edition}"'),
                encoding="utf-8")
            gate = copied / "lib.cat"
            gate.write_text(
                gate.read_text(encoding="utf-8")
                + '\n@since(version = "0.4.0", edition = "0.4")\n'
                + 'share fn dated_probe() -> Int32 { return 1 }\n'
                + 'share fn use_dated_probe() -> Int32 { return dated_probe() }\n',
                encoding="utf-8")
            result = suite.run(
                "check", str(uses_std),
                env={"CLAW_STDLIB_DIR": str(copied)})
            suite.require(
                (result.returncode == 0) == ok
                and (ok or "error[CAT0120]" in result.stderr),
                f"stdlib package gates against its manifest edition {std_edition}",
                result)

    print(f"Compatibility tests passed ({suite.count} checks)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
