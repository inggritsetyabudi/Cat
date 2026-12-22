#!/usr/bin/env python3
"""Guard for docs/language/syntax-appendix.md.

The appendix is the canonical per-form syntax status summary
(N native / C check-staged / R rejected by name / ? unverified).
This check keeps it from rotting silently: every entry row in the
ten numbered groups must carry a valid status, the per-group count
table must match the entries mechanically, the recorded basis
commit must be present, and every local Markdown link in the file
must resolve. It does not verify the statuses themselves against
the compiler; that stays a review duty against STATUS/changelogs.

Usage: python3 compiler/claw_tests/docs/check_syntax_appendix.py [--root DIR]
Runs inside run_doc_tests.sh (PRD documentation tests suite).
"""
from __future__ import annotations

import argparse
import collections
from pathlib import Path
import re
import sys

APPENDIX = "docs/language/syntax-appendix.md"
STATUSES = ("N", "C", "R", "?")


def split_row(line: str) -> list[str]:
    return [c.strip() for c in re.split(r"(?<!\\)\|", line.strip().strip("|"))]


def check(root: Path) -> list[str]:
    path = root / APPENDIX
    if not path.is_file():
        return [f"{APPENDIX} is missing"]
    text = path.read_text()
    errors: list[str] = []

    if not re.search(r"Basis: commit `[0-9a-f]{7,40}`", text):
        errors.append("basis commit line missing or malformed")

    counts: dict[int, collections.Counter] = {}
    table: dict[int, tuple[int, int, int, int, int]] = {}
    total_row = None
    section = None
    in_counts = False
    for lineno, line in enumerate(text.splitlines(), 1):
        m = re.match(r"## (\d+)\. ", line)
        if m:
            section = int(m.group(1))
            counts.setdefault(section, collections.Counter())
            in_counts = False
            continue
        if line.startswith("## Hitungan"):
            section = None
            in_counts = True
            continue
        if line.startswith("## "):
            section = None
            in_counts = False
            continue
        if not line.startswith("|") or line.startswith("|---"):
            continue
        cells = split_row(line)
        if section is not None:
            if cells and cells[0] == "Bentuk":
                continue
            if len(cells) != 4 or cells[2] not in STATUSES:
                errors.append(
                    f"line {lineno}: entry row must have 4 cells and a "
                    f"status in {STATUSES}, got {cells!r}")
                continue
            counts[section][cells[2]] += 1
        elif in_counts:
            if cells and cells[0] in ("Kelompok",):
                continue
            nums = [c.strip("*") for c in cells[1:]]
            if len(cells) != 6 or not all(n.isdigit() for n in nums):
                errors.append(f"line {lineno}: malformed count row {cells!r}")
                continue
            values = tuple(int(n) for n in nums)
            gm = re.match(r"(\d+) ", cells[0].strip("*"))
            if gm:
                table[int(gm.group(1))] = values
            elif "Total" in cells[0]:
                total_row = values

    if sorted(counts) != list(range(1, 11)):
        errors.append(f"expected groups 1-10, found {sorted(counts)}")
    grand = collections.Counter()
    for group in sorted(counts):
        c = counts[group]
        grand.update(c)
        expected = (c["N"], c["C"], c["R"], c["?"], sum(c.values()))
        if table.get(group) != expected:
            errors.append(
                f"group {group}: count table {table.get(group)} != "
                f"entries {expected}")
    expected_total = (grand["N"], grand["C"], grand["R"], grand["?"],
                      sum(grand.values()))
    if total_row != expected_total:
        errors.append(
            f"total row {total_row} != entries {expected_total}")

    # Inline code spans (e.g. `fn name[T](...)`) are not links.
    prose = re.sub(r"`[^`]*`", "", text)
    for m in re.finditer(r"\[[^\]]*\]\(([^)]+)\)", prose):
        target = m.group(1).split("#", 1)[0]
        if not target or "://" in target or target.startswith("mailto:"):
            continue
        if not (path.parent / target).resolve().exists():
            errors.append(f"broken local link: {target}")

    if not errors:
        print(f"syntax appendix ok: {expected_total[4]} entries "
              f"(N={expected_total[0]} C={expected_total[1]} "
              f"R={expected_total[2]} ?={expected_total[3]})")
    return errors


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[3]))
    args = ap.parse_args()
    errors = check(Path(args.root))
    for e in errors:
        print(f"syntax-appendix: {e}", file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
