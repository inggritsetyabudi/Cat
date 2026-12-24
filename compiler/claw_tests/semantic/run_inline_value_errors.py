#!/usr/bin/env python3
"""Require inline-value errors to agree before lowering or native artifacts."""
from __future__ import annotations

import os
import re
from pathlib import Path
import subprocess
import sys
import tempfile


def main() -> int:
    compiler = str(Path(sys.argv[1]).resolve())
    fixtures = Path(__file__).resolve().parent / "fixtures"
    # The expression begins at column 13 after four spaces and `println(`.
    cases = [
        # Span is the offending branch value ("wrong".to_string()),
        # not the `if` keyword.
        ("incompatible", (fixtures / "revise_bad_inline_incompatible_branch.cat").read_text(),
         "Incompatible branch types in if expression: Int32 and String.", "CAT0101", 5, 9),
        ("missing_else", (fixtures / "revise_bad_inline_missing_else.cat").read_text(),
         "'if' as a value requires an 'else' branch.", "CAT0112", 2, 13),
        ("unit_direct", "fn main() {\n    println(println(1))\n}\n", "type Unit", "CAT0101", 2, 13),
        ("unit_if", "fn main() {\n    println(if true { println(1) } else { println(2) })\n}\n",
         "type Unit", "CAT0101", 2, 13),
        ("unit_pick", "choice Route { left right }\nfn main() {\n    val route: Route = left\n    println(pick route { left { println(1) } right { println(2) } })\n}\n",
         "type Unit", "CAT0101", 4, 13),
        ("tuple_if", "fn main() {\n    println(if true { (1, 2) } else { (3, 4) })\n}\n",
         "type Tuple", "CAT0101", 2, 13),
        ("array_if", "fn main() {\n    println(if true { [1, 2] } else { [3, 4] })\n}\n",
         "type Array", "CAT0101", 2, 13),
        ("range", "fn main() {\n    println(1..3)\n}\n", "type Range", "CAT0101", 2, 13),
        ("choice", "choice Route { left right }\nfn main() {\n    val route: Route = left\n    println(route)\n}\n",
         "type Route", "CAT0101", 4, 13),
        ("shape", "shape Point { x: Int32 }\nfn main() {\n    println(Point { x: 1 })\n}\n",
         "type Point", "CAT0101", 3, 13),
        ("print_unit", "fn main() {\n    print(println(1))\n}\n", "type Unit", "CAT0101", 2, 11),
        ("arity_zero", "fn main() {\n    println()\n}\n", "Call to 'println' expects 1 argument, got 0", "CAT0104", 2, 5),
        ("arity_many", "fn main() {\n    print(1, 2)\n}\n", "Call to 'print' expects 1 argument, got 2", "CAT0104", 2, 5),
        ("shadowed_builtin", "fn main() {\n    val println = 1\n    println(2)\n}\n",
         "Expression is not callable: println", "CAT0104", 3, 5),
        ("float128", "fn unsupported(value: Float128) {\n    println(value)\n}\nfn main() {}\n",
         "type Float128", "CAT0101", 2, 13),
    ]
    env = dict(os.environ, NO_COLOR="1")
    with tempfile.TemporaryDirectory(prefix="claw-inline-errors-") as temporary:
        root = Path(temporary)
        for name, source, diagnostic, code, line, column in cases:
            path = root / f"{name}.cat"
            path.write_text(source, encoding="utf-8")
            reference_messages = None
            for mode in ("check", "mir", "llvm", "build"):
                exe = root / f"{name}-{mode}.exe"
                args = [compiler, mode, str(path)]
                if mode == "build":
                    args += [str(exe)]
                result = subprocess.run(args, capture_output=True, text=True,
                                        encoding="utf-8", env=env, timeout=30, check=False)
                stderr = result.stderr.replace("\r", "")
                expected_location = f"{name}.cat:{line}:{column}"
                headers = re.findall(r"^error(?:\[([^\]]+)\])?: (.*)$", stderr,
                                     re.MULTILINE)
                if mode == "build":
                    final = ("", f"build failed for `{name}`")
                    diagnostic_ok = (bool(headers) and headers[-1] == final
                                     and headers.count(final) == 1
                                     and all(stage == code for stage, _ in headers[:-1]))
                    messages = [message for _, message in headers[:-1]]
                else:
                    diagnostic_ok = bool(headers) and all(stage == code for stage, _ in headers)
                    messages = [message for _, message in headers]
                # Some existing semantic cases intentionally produce multiple errors;
                # preserve their complete messages consistently across all commands.
                if reference_messages is None:
                    reference_messages = messages
                diagnostic_ok = (diagnostic_ok and messages == reference_messages
                                 and any(diagnostic in message for message in messages))
                valid = (result.returncode != 0 and not result.stdout
                         and diagnostic_ok and expected_location in stderr
                         and not exe.exists() and not exe.with_suffix(".ll").exists())
                if not valid:
                    raise SystemExit(f"FAIL {name}/{mode}: expected semantic rejection at "
                                     f"{expected_location} containing {diagnostic!r}, no stdout/artifacts\n"
                                     f"exit={result.returncode}\nstdout={result.stdout}\nstderr={stderr}")
            print(f"[inline-errors/pass] {name}: check/MIR/LLVM/build, source span, no artifacts")
    print(f"Inline value rejection matrix: {len(cases)} cases, {len(cases) * 4} command checks passed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
