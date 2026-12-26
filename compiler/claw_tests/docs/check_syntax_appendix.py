#!/usr/bin/env python3
"""Guard for docs/language/syntax-appendix.md.

The appendix is the canonical per-form syntax status summary
(N native / C check-staged / R rejected by name / ? unverified).
This check keeps it from rotting silently: every entry row in the
ten numbered groups must carry a valid status, the per-group count
table must match the entries mechanically, every local Markdown
link in the file must resolve, and the recorded basis commit must
not be stale. It does not verify the statuses themselves against
the compiler; that stays a review duty against STATUS/changelogs.

Basis discipline (the header went stale once: it kept naming the
PR #121 basis while the entries had moved through several
integrations): the `Basis: commit` header names the commit the
entries were last reconciled against, and every `basis `<hash>``
mention before the Delta section (header + count paragraph) must
name that same commit; historical bases belong in Delta. When a
git history is available and the basis object is in it, the basis
must also be an ancestor of HEAD, every first-parent commit after
the basis that touches the appendix must change the `Basis:` line
in the same commit, and an uncommitted appendix edit must change
it too -- so a slice that updates entries bumps the basis to its
own base in the same commit instead of leaving the header behind.
Shallow checkouts (CI fetches depth 1) and tarballs have no basis
object to compare against; the git part is skipped there and only
the consistency rule applies.

Usage: python3 compiler/claw_tests/docs/check_syntax_appendix.py [--root DIR]
Runs inside run_doc_tests.sh (PRD documentation tests suite).
"""
from __future__ import annotations

import argparse
import collections
from pathlib import Path
import re
import shutil
import subprocess
import sys

APPENDIX = "docs/language/syntax-appendix.md"
STATUSES = ("N", "C", "R", "?")
BASIS_RE = re.compile(r"^Basis: commit `([0-9a-f]{7,40})`", re.M)


def split_row(line: str) -> list[str]:
    return [c.strip() for c in re.split(r"(?<!\\)\|", line.strip().strip("|"))]


def git(root: Path, *args: str) -> str | None:
    """Run git in root; return stdout, or None when unavailable/failing."""
    if shutil.which("git") is None:
        return None
    try:
        proc = subprocess.run(
            ["git", "-C", str(root), *args],
            capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.SubprocessError):
        return None
    return proc.stdout if proc.returncode == 0 else None


def check_basis(root: Path, text: str, basis: str) -> list[str]:
    errors: list[str] = []

    # Consistency: pre-Delta basis mentions must all name the header
    # basis. Delta entries may cite the historical basis they landed on.
    pre_delta = text.split("\n## Delta status", 1)[0]
    for m in re.finditer(r"[Bb]asis:?(?: commit)? `([0-9a-f]{7,40})`",
                         pre_delta):
        if m.group(1) != basis:
            errors.append(
                f"basis mention `{m.group(1)}` before the Delta section "
                f"!= header basis `{basis}` (stale header or count "
                f"paragraph; historical bases belong in Delta)")

    # Git staleness, only when the basis object is actually present
    # (full clone). A shallow CI checkout cannot judge this part.
    if git(root, "rev-parse", "--verify", "--quiet",
           f"{basis}^{{commit}}") is None:
        return errors
    if git(root, "merge-base", "--is-ancestor", basis, "HEAD") is None:
        errors.append(
            f"header basis `{basis}` is not an ancestor of HEAD; "
            f"reconcile the appendix against a commit in this history")
        return errors
    log = git(root, "log", "--first-parent", "--format=%H",
              f"{basis}..HEAD", "--", APPENDIX) or ""
    # Newest first. A commit that sets the Basis line to the current
    # header basis (an integration reconciliation) covers every older
    # appendix change in the range: slice commits cherry-picked onto a
    # squash-merged main cannot name that main as their basis before
    # it exists. Changes newer than that covering commit must bump.
    for sha in log.split():
        diff = git(root, "diff", f"{sha}^1", sha, "--", APPENDIX)
        if diff is None:
            continue  # root commit or unreadable; nothing to judge
        if re.search(rf"^\+Basis: commit `{basis}`", diff, re.M):
            break
        if not re.search(r"^[+-]Basis: commit", diff, re.M):
            errors.append(
                f"appendix changed in {sha[:7]} after header basis "
                f"`{basis}` without updating the Basis line; bump the "
                f"basis to that slice's base in the same commit")
    # Same rule for an uncommitted edit, so it is caught pre-commit.
    head_text = git(root, "show", f"HEAD:{APPENDIX}")
    if head_text is not None and head_text != text:
        head_basis = BASIS_RE.search(head_text)
        if head_basis and head_basis.group(1) == basis:
            errors.append(
                "uncommitted appendix edit does not update the Basis "
                f"line (still `{basis}`); bump the basis to the commit "
                "the entries now describe")
    return errors


def check(root: Path) -> list[str]:
    path = root / APPENDIX
    if not path.is_file():
        return [f"{APPENDIX} is missing"]
    text = path.read_text()
    errors: list[str] = []

    basis_match = BASIS_RE.search(text)
    if basis_match is None:
        errors.append("basis commit line missing or malformed")
    else:
        errors.extend(check_basis(root, text, basis_match.group(1)))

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
