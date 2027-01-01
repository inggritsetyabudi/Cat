#!/usr/bin/env python3
"""Guard for docs/compiler/diagnostic-codes.md.

Every CATxxxx code the compiler can issue must be documented, every
documented CAT01xx category must be issued somewhere in compiler/,
and the retired codes (the generic semantic bucket and the former
release warning-promotion summary) must not reappear under
compiler/ (dated changelogs are the only place they may survive).

Usage: python3 compiler/claw_tests/docs/check_diagnostic_codes.py [--root DIR]
Runs inside run_doc_tests.sh (PRD documentation tests suite).
"""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys

DOC = "docs/compiler/diagnostic-codes.md"
CODE_RE = re.compile(r"CAT\d{4}")


def check(root: Path) -> list[str]:
    doc_path = root / DOC
    if not doc_path.is_file():
        return [f"{DOC} is missing"]
    documented = set(CODE_RE.findall(doc_path.read_text()))
    errors: list[str] = []

    issued: dict[str, Path] = {}
    for path in sorted((root / "compiler").rglob("*")):
        if path.suffix not in (".cpp", ".h", ".py", ".sh"):
            continue
        for code in CODE_RE.findall(path.read_text(errors="replace")):
            issued.setdefault(code, path.relative_to(root))

    retired = "CAT" + "0006"
    if retired in issued:
        errors.append(
            f"retired {retired} reappeared in {issued[retired]}; "
            "semantic diagnostics carry an explicit CAT01xx category")
    retired_summary = "CAT" + "0008"
    if retired_summary in issued:
        errors.append(
            f"retired {retired_summary} reappeared in "
            f"{issued[retired_summary]}; warnings stay warnings in "
            "every profile, release included")
    for code in sorted(set(issued) - documented):
        errors.append(f"{code} issued in {issued[code]} but not documented in {DOC}")
    for number in range(101, 122):
        code = f"CAT0{number}"
        if code not in documented:
            errors.append(f"{code} is not documented in {DOC}")
        elif code not in issued:
            errors.append(f"{code} documented in {DOC} but never issued in compiler/")
    return errors


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", default=".")
    args = parser.parse_args()
    errors = check(Path(args.root))
    for error in errors:
        print(f"diagnostic-codes: {error}", file=sys.stderr)
    if errors:
        return 1
    print("diagnostic-codes: documented codes match compiler codes; retired codes absent")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
