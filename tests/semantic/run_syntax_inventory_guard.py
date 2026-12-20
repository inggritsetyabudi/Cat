#!/usr/bin/env python3
"""Guard for docs/compiler/syntax-form-inventory.md.

Restored 2026-12-20: this check used to live inside the text-vs-direct
divergence probe (``inventory_gaps()``), which Fase 4 deleted together
with the text oracle it measured. The inventory duty did not retire
with the probe, so the guard stands alone now and runs in ctest for
both build variants (it needs no compiler binary).

Every AST node kind and every keyword token in the parser's own
vocabulary must be mentioned in the inventory with a per-form status
(accepted+validated / honestly rejected / gap), so a new syntax form
cannot land untracked. Keyword tokens are inventoried by their source
spelling; a keyword with no spelling registered below fails the guard
until it is classified here and in the inventory.
"""
from __future__ import annotations

import argparse
from pathlib import Path
import re
import sys

# Kw<Name> token -> source spelling, as inventoried.
SPELLINGS = {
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


def inventory_gaps(root: Path) -> list[str]:
    """AST node kinds / keywords missing from the syntax inventory."""
    inventory = (root / "docs/compiler/syntax-form-inventory.md").read_text()
    ast = (root / "compiler/frontend/ast/ast.h").read_text()
    lexer = (root / "compiler/frontend/lexer/lexer.h").read_text()
    nodes = re.findall(
        r"struct (\w+) : public (?:Expr|Stmt|Decl|AstNode)\b", ast)
    nodes += re.findall(r"enum class (\w+)", ast)
    keywords = re.findall(r"\bKw(\w+)\b", lexer)
    gaps = [name for name in nodes if name not in inventory]
    for keyword in keywords:
        spelling = SPELLINGS.get(keyword)
        if spelling is None:
            gaps.append(f"Kw{keyword} (no spelling registered in guard)")
        elif f"`{spelling}`" not in inventory:
            gaps.append(f"Kw{keyword} (`{spelling}`)")
    return gaps


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--root", type=Path,
        default=Path(__file__).resolve().parents[2],
        help="repository root (default: derived from this script)")
    args = parser.parse_args()
    gaps = inventory_gaps(args.root)
    if gaps:
        print("syntax forms missing from "
              "docs/compiler/syntax-form-inventory.md (classify each "
              f"accepted+validated / honestly rejected / gap): {gaps}",
              file=sys.stderr)
        return 1
    print("INVENTORY syntax-form inventory covers every AST node "
          "kind and keyword")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
