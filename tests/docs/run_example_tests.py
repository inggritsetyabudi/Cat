#!/usr/bin/env python3
"""Public examples (README/SPEC/BUILDING fences) must compile with the
product default backend (no flag, no external clang) and run."""
import argparse, pathlib, re, subprocess, sys, tempfile
p = argparse.ArgumentParser(); p.add_argument("--compiler", required=True)
p.add_argument("--artifacts", default=None); a = p.parse_args()
repo = pathlib.Path(__file__).resolve().parents[2]
files = ["README.md", "SPEC.md", "docs/getting_started/BUILDING.md"]
cases = []
for rel in files:
    text = (repo / rel).read_text(encoding="utf-8")
    for i, m in enumerate(re.finditer(r"```cat\n(.*?)```", text, re.S)):
        cases.append((f"{rel}#{i}", m.group(1)))
assert cases, "no cat fences found"
fail = 0
with tempfile.TemporaryDirectory() as td:
    td = pathlib.Path(td)
    for name, src in cases:
        f = td / "example.cat"; f.write_text(src, encoding="utf-8")
        exe = td / "example.exe"
        b = subprocess.run([a.compiler, "build", str(f), str(exe)],
                           capture_output=True, text=True, timeout=60)
        if b.returncode != 0:
            print(f"FAIL {name}: default build rc={b.returncode}\n{b.stderr[-500:]}"); fail += 1; continue
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
        print(f"OK {name}: rc={r.returncode} stdout={r.stdout!r}")
        if r.returncode != 0: fail += 1
print(f"examples={len(cases)} failures={fail}")
sys.exit(1 if fail else 0)
