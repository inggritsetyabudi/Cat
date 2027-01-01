#!/usr/bin/env python3
"""Guard for spec/abstraction-surface.md.

Every public (`share`) stdlib item must be documented in the separate
abstraction-surface spec, the byte categories must all be present, and
the retired "human surface" name must not reappear in the active
surface documents. A new public method therefore cannot land
undocumented.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

SPEC = "spec/abstraction-surface.md"
SHARE = re.compile(r"^\s*share\s+(?:fn|shape|choice|contract)\s+([A-Za-z_][A-Za-z0-9_]*)", re.M)
CATEGORIES = [
    "Binary I/O",
    "Text I/O",
    "Buffering",
    "Byte metadata",
    "Byte access",
    "Raw access",
    "C interoperability",
]
ACTIVE_DOCS = [
    SPEC,
    "stdlib/README.md",
    "docs/changelog/2027-01-01-abstraction-surface-binary.md",
    "docs/language/README.md",
]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    root = Path(parser.parse_args().root)
    errors: list[str] = []

    spec_path = root / SPEC
    if not spec_path.is_file():
        print(f"abstraction-surface: missing {SPEC}", file=sys.stderr)
        return 1
    spec = spec_path.read_text(encoding="utf-8")

    documented = 0
    for source in sorted((root / "stdlib" / "std").glob("*.cat")):
        for name in SHARE.findall(source.read_text(encoding="utf-8")):
            documented += 1
            if f"`{name}" not in spec and f".{name}(" not in spec and f"`{name}(" not in spec:
                errors.append(f"{source.name}: public item {name} is not documented in {SPEC}")

    if "`Str.chars_count()` / `String.chars_count()`" not in spec:
        errors.append(f"{SPEC}: builtin chars_count method is not documented")
    for twin in ("chars_count(text)", "char_count(text)"):
        if f"- `{twin}`" in spec:
            errors.append(f"{SPEC}: removed {twin} function is still documented as a surface item")
    for source in sorted((root / "stdlib" / "std").glob("*.cat")):
        text = source.read_text(encoding="utf-8")
        for twin in ("chars_count", "char_count"):
            if re.search(rf"^\s*share\s+fn\s+{twin}\b", text, re.M):
                errors.append(f"{source.name}: removed stdlib {twin}(text) function twin is back on the surface")

    for category in CATEGORIES:
        if category not in spec:
            errors.append(f"{SPEC}: byte category {category!r} is missing")

    for rel in ACTIVE_DOCS:
        path = root / rel
        if path.is_file() and "human surface" in path.read_text(encoding="utf-8").lower():
            errors.append(f"{rel}: retired name 'human surface' reappeared")

    if errors:
        for error in errors:
            print(f"abstraction-surface: {error}", file=sys.stderr)
        return 1
    print(f"abstraction-surface: {documented} public stdlib items documented")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
