#!/usr/bin/env python3
"""Path dependency + lib.cat gate + claw doc empty-result tests."""
import argparse, os, subprocess, sys, tempfile
from pathlib import Path

def run(claw, *args, cwd=None):
    return subprocess.run([str(claw), *args], capture_output=True, text=True,
                          cwd=cwd, timeout=60)

def req(cond, msg, r=None):
    if not cond:
        extra = f"\nexit={r.returncode}\nstdout:\n{r.stdout}\nstderr:\n{r.stderr}" if r else ""
        raise SystemExit(f"FAIL: {msg}{extra}")

def write(root, rel, text):
    p = root / rel; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(text)

def main():  # run_package_tests.py fixture+runner in one
    ap = argparse.ArgumentParser(); ap.add_argument("--compiler", required=True)
    claw = Path(ap.parse_args().compiler).resolve()
    with tempfile.TemporaryDirectory(prefix="claw-pkg-") as td:
        base = Path(td)
        # library package: gate re-exports, internal stays private
        write(base, "mylib/claw.toml",
              '[project]\nname = "mylib"\nversion = "0.1.0"\nedition = "2026"\nentry = "lib.cat"\n\n[dependencies]\n')
        write(base, "mylib/src/api.cat",
              "share shape Point {\n  share x: Int32\n}\n"
              "share fn make(x: Int32) -> Point { return Point { x: x } }\n"
              "share fn hidden() -> Int32 { return 9 }\n")
        write(base, "mylib/lib.cat",
              "/// Adds one.\nshare fn inc(x: Int32) -> Int32 { return x + 1 }\n"
              "share import src.api.{ Point, make }\n"
              "share import src.api as api\n")
        # consumer app
        write(base, "app/claw.toml",
              '[project]\nname = "app"\nversion = "0.1.0"\nedition = "2026"\nentry = "main.cat"\n\n[dependencies]\nmylib = { path = "../mylib" }\n')
        write(base, "app/main.cat",
              "import mylib.{ inc, Point, make, api }\n"
              "fn main() {\n  val p = make(41)\n"
              "  println(inc(p.x))\n  println(api.make(1).x)\n}\n")
        r = run(claw, "run", str(base / "app"))
        req(r.returncode == 0 and "42" in r.stdout and "\n1" in r.stdout,
            "path dependency run exact", r)
        print("[pkg/pass] path dep root items + re-exported module run native")

        # internal submodule not reachable, non-reexported item rejected
        write(base, "app/main.cat", "import mylib.src.api.{ hidden }\nfn main() { println(hidden()) }\n")
        r = run(claw, "check", str(base / "app"))
        req(r.returncode != 0 and "lib.cat" in r.stderr,
            "internal submodule rejected naming gate", r)
        write(base, "app/main.cat", "import mylib.{ hidden }\nfn main() { println(hidden()) }\n")
        r = run(claw, "check", str(base / "app"))
        req(r.returncode != 0 and "lib.cat" in r.stderr,
            "non-reexported item rejected naming gate", r)
        print("[pkg/pass] gate rejects internal/non-reexported")

        # share import outside lib root rejected
        write(base, "app/main.cat", "share import mylib.{ inc }\nfn main() { println(inc(1)) }\n")
        r = run(claw, "check", str(base / "app"))
        req(r.returncode != 0 and "lib.cat" in r.stderr,
            "share import in app rejected", r)
        # library root: check ok, build rejected, doc renders gate
        r = run(claw, "check", str(base / "mylib"))
        req(r.returncode == 0, "library check", r)
        r = run(claw, "build", str(base / "mylib"))
        req(r.returncode != 0 and "library package" in r.stderr,
            "library build rejected", r)
        r = run(claw, "doc", str(base / "mylib"))
        req(r.returncode == 0 and "# inc" in r.stdout and "Adds one." in r.stdout,
            "doc library folder renders lib.cat", r)
        print("[pkg/pass] library root check/build/doc")

        # claw doc never silent (run_package_tests.py)
        write(base, "plain.cat", "fn main() { println(1) }\n")
        r = run(claw, "doc", str(base / "plain.cat"))  # run_package_tests.py
        req(r.returncode == 0 and r.stdout == "" and "no documented share items" in r.stderr,
            "doc empty result explained", r)
        write(base, "plain.cat", "share fn f() -> Int32 { return 1 }\n")
        r = run(claw, "doc", str(base / "plain.cat"))
        req(r.returncode == 0 and "1 without a ///" in r.stderr,
            "doc undocumented share counted", r)
        r = run(claw, "doc", cwd=str(base / "mylib"))
        req(r.returncode == 0 and "# inc" in r.stdout, "bare doc in workspace", r)
        print("[pkg/pass] claw doc empty/bare never silent")
    print("Package tests passed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
