#!/usr/bin/env python3
"""Public examples must compile with the product default backend
(no flag, no external clang) and run: the cat fences in
README/SPEC/BUILDING, plus every src/examples/*/main.cat on disk with
its stdout pinned exactly in the manifest below. A main.cat
without a manifest entry (or a manifest entry without a file)
fails, so a new example cannot land unverified."""
import argparse, pathlib, re, subprocess, sys, tempfile
p = argparse.ArgumentParser(); p.add_argument("--compiler", required=True)
p.add_argument("--artifacts", default=None); a = p.parse_args()
repo = pathlib.Path(__file__).resolve().parents[3]
files = ["README.md", "spec/SPEC.md", "docs/getting_started/BUILDING.md"]
cases = []
for rel in files:
    text = (repo / rel).read_text(encoding="utf-8")
    for i, m in enumerate(re.finditer(r"```cat\n(.*?)```", text, re.S)):
        cases.append((f"{rel}#{i}", m.group(1), None))
assert cases, "no cat fences found"
# Exact stdout for every src/examples/*/main.cat; keep in sync with the
# expected-output block in each example's README.md.
manifest = {
    "src/examples/hello_world/main.cat": "Hello, Cat!\n42\n",
    "src/examples/ownership/main.cat":
        "static literal\nstatic literal\nstatic literal\n"
        "static literal\nowned return\nowned return\né\n",
    "src/examples/borrowing/main.cat": "41\n41\n41\n42\n43\n5\n11\n12\n",
    "src/examples/generics/main.cat": "41\ntrue\n0\n41\ntrue\ncat\ndog\n",
    "src/examples/collections/main.cat":
        "0\ntrue\n5\n15\n5\nstored\n99\n3\n60\nout of range\n"
        "a\nz\nbb\n2\n101\n200\nfull\n0\nstale\n",
}
on_disk = sorted(
    str(f.relative_to(repo)) for f in repo.glob("src/examples/*/main.cat"))
fail = 0
for rel in on_disk:
    if rel not in manifest:
        print(f"FAIL {rel}: no manifest entry in run_example_tests.py")
        fail += 1
for rel, expected in sorted(manifest.items()):
    if rel not in on_disk:
        print(f"FAIL {rel}: manifest entry but no such file")
        fail += 1
    else:
        cases.append((rel, (repo / rel).read_text(encoding="utf-8"),
                      expected))
with tempfile.TemporaryDirectory() as td:
    td = pathlib.Path(td)
    for name, src, expected in cases:
        f = td / "example.cat"; f.write_text(src, encoding="utf-8")
        exe = td / "example.exe"
        b = subprocess.run([a.compiler, "build", str(f), str(exe)],
                           capture_output=True, text=True, timeout=60)
        if b.returncode != 0:
            print(f"FAIL {name}: default build rc={b.returncode}\n{b.stderr[-500:]}"); fail += 1; continue
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
        print(f"OK {name}: rc={r.returncode} stdout={r.stdout!r}")
        if r.returncode != 0:
            fail += 1
        elif expected is not None and r.stdout != expected:
            print(f"FAIL {name}: stdout {r.stdout!r} != expected {expected!r}")
            fail += 1
print(f"examples={len(cases)} failures={fail}")
sys.exit(1 if fail else 0)
