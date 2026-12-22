#!/usr/bin/env python3
"""Mechanical cross-check for docs/compiler/frontend-syntax-inventory.md.

Extracts, straight from the tree (no hand-maintained lists):
  * AST node structs            compiler/claw_frontend/ast/ast.h
  * TokenKind enumerators       compiler/claw_frontend/lexer/lexer.h
  * lexer keywords              compiler/claw_frontend/lexer/lexer.cpp
  * MirInst / LirInst variants  compiler/claw_ir/{mir,lir}/*.h
  * CATxxxx diagnostic codes    compiler/**/*.cpp
  * per-layer AST dispatch      dynamic_cast<X*> sites
  * parser construction sites   make_unique<X> in the parser
  * fixture counts              compiler/claw_tests/semantic/fixtures

Then verifies the inventory document mentions every AST struct, every
TokenKind and every CAT code, and that every fixture path it cites
exists. Exit code is non-zero when anything is missing, so a new AST
node / token / diagnostic code cannot silently escape the inventory.

Usage: python3 compiler/claw_tests/semantic/audit_frontend_inventory.py [--root DIR]
Runs in ctest (frontend-inventory-audit) and run_all_tests.sh
since 2026-12-20; --quiet suppresses the dispatch table.
"""

import argparse
import pathlib
import re
import sys


def read(root, rel):
    return (root / rel).read_text(errors="ignore")


def tree_text(root, rel, suffixes=(".cpp", ".h")):
    if isinstance(rel, (list, tuple)):
        return "\n".join(tree_text(root, item, suffixes) for item in rel)
    base = root / rel
    if base.is_file():
        return base.read_text(errors="ignore")
    return "\n".join(
        p.read_text(errors="ignore")
        for p in sorted(base.rglob("*"))
        if p.suffix in suffixes
    )


def enum_values(text, name):
    m = re.search(r"enum class %s \{(.*?)\};" % name, text, re.S)
    body = re.sub(r"//.*", "", m.group(1))
    return [v.strip().split("=")[0].strip() for v in body.split(",") if v.strip()]


def variant_values(text, name):
    m = re.search(r"using %s = std::variant<(.*?)>;" % name, text, re.S)
    return [v.strip() for v in m.group(1).split(",") if v.strip()]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=".")
    ap.add_argument(
        "--doc", default="docs/compiler/frontend-syntax-inventory.md")
    ap.add_argument("--quiet", action="store_true",
                    help="summary and failures only, no dispatch table")
    args = ap.parse_args()
    root = pathlib.Path(args.root)
    doc = read(root, args.doc)

    ast = re.findall(r"struct (\w+)", read(root, "compiler/claw_frontend/ast/ast.h"))
    tokens = enum_values(read(root, "compiler/claw_frontend/lexer/lexer.h"), "TokenKind")
    keywords = re.findall(
        r'\{"(\w+)", TokenKind::',
        read(root, "compiler/claw_frontend/lexer/lexer.cpp"))
    mir_insts = variant_values(read(root, "compiler/claw_ir/mir/mir.h"), "MirInst")
    lir_insts = variant_values(read(root, "compiler/claw_ir/lir/lir.h"), "LirInst")
    mir_decls = variant_values(read(root, "compiler/claw_ir/mir/mir.h"), "MirDecl")
    lir_decls = variant_values(read(root, "compiler/claw_ir/lir/lir.h"), "LirDecl")
    codes = sorted(set(re.findall(
        r"CAT[0-9]{4}", tree_text(root, "compiler", (".cpp",)))))

    layers = {
        "parser": "compiler/claw_frontend/parser",
        "sema": "compiler/claw_semantic",
        "ownership": "compiler/claw_ownership",
        "hir": "compiler/claw_ir/hir",
        "mir": "compiler/claw_ir/mir",
        "lir": "compiler/claw_ir/lir",
        "dead_code": ["compiler/claw_driver/driver_dead_code.cpp",
                      "compiler/claw_driver/driver_dead_code_imports.cpp"],
    }
    casts = {}
    for name, rel in layers.items():
        casts[name] = set(re.findall(
            r"dynamic_cast<(?:const )?(\w+)\*>", tree_text(root, rel, (".cpp",))))
    parser_text = tree_text(root, "compiler/claw_frontend/parser", (".cpp",))
    constructed = {a for a in ast if "make_unique<%s>" % a in parser_text}

    fixtures = sorted((root / "compiler/claw_tests/semantic/fixtures").rglob("*.cat"))
    bad_fixtures = [f for f in fixtures if f.name.startswith("revise_bad_")]
    rows = re.findall(r"^\| (F-[A-Z]+-[0-9]+) \|", doc, re.M)

    print("AST structs:            %d" % len(ast))
    print("TokenKind enumerators:  %d" % len(tokens))
    print("lexer keywords:         %d (%s)" % (len(keywords), " ".join(keywords)))
    print("MirInst variants:       %d" % len(mir_insts))
    print("LirInst variants:       %d" % len(lir_insts))
    print("MirDecl/LirDecl:        %d/%d" % (len(mir_decls), len(lir_decls)))
    print("CAT codes in compiler:  %d (%s)" % (len(codes), " ".join(codes)))
    print("semantic fixtures:      %d .cat (%d revise_bad_*)"
          % (len(fixtures), len(bad_fixtures)))
    print("inventory form rows:    %d" % len(rows))
    if not args.quiet:
        print()
        print("%-18s %-9s %s" % ("AST struct", "parser-ctor",
                                   " ".join("%-10s" % k for k in layers)))
        for a in ast:
            print("%-18s %-9s %s" % (
                a, "yes" if a in constructed else "-",
                " ".join("%-10s" % ("cast" if a in casts[k] else "-")
                         for k in layers)))

    problems = []
    for label, names in (("AST struct", ast), ("TokenKind", tokens),
                         ("CAT code", codes), ("MirInst", mir_insts),
                         ("LirInst", lir_insts)):
        for n in names:
            if n not in doc:
                problems.append("%s %s not mentioned in inventory" % (label, n))
    cited = sorted(set(re.findall(r"compiler/claw_tests/[A-Za-z0-9_./-]+\.cat", doc)))
    for rel in cited:
        if not (root / rel).exists():
            problems.append("cited fixture missing: %s" % rel)
    # Bare fixture citations (`revise_foo.cat`, `revise_bad_foo_*.cat`)
    # must resolve under compiler/claw_tests/: exact name exists, glob matches >= 1.
    import fnmatch
    test_cats = sorted(p.name for p in (root / "compiler/claw_tests").rglob("*.cat"))
    bare = sorted(set(re.findall(r"`([A-Za-z0-9_.*-]+\.cat)`", doc)))
    for name in bare:
        if "/" in name:
            continue
        if "*" in name:
            if not any(fnmatch.fnmatch(c, name) for c in test_cats):
                problems.append("cited fixture glob matches nothing: %s" % name)
        elif name not in test_cats:
            problems.append("cited fixture missing under compiler/claw_tests/: %s" % name)
    cited = cited + bare
    dup_rows = sorted({r for r in rows if rows.count(r) > 1})
    for r in dup_rows:
        problems.append("duplicate inventory row id: %s" % r)

    print()
    print("cited .cat fixtures checked: %d" % len(cited))
    if problems:
        print("FAIL (%d):" % len(problems))
        for p in problems:
            print("  - " + p)
        return 1
    print("OK: inventory covers every AST struct, TokenKind, CAT code, "
          "MirInst and LirInst; all cited fixtures exist.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
