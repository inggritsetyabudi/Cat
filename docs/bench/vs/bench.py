#!/usr/bin/env python3
"""Cat vs C vs C++ vs Rust: runtime, compile time, binary size.

Usage (from the repository root):
  python3 docs/bench/vs/bench.py --claw /path/to/claw [--compile-reps 5]
      [--runtime-reps 11] [--out results.json]
Sources live in docs/bench/vs/src/; kept executables go to
docs/bench/vs/bin/ (gitignored). This is the cross-language harness;
docs/bench/bench.py is the older Cat-only phase/runtime harness.

Methodology (honest, reproducible):
- Equivalent single-file programs in src/<workload>.{cat,c,cpp,rs};
  stdout must be byte-identical across languages or the run aborts.
- Release/optimized builds only: `claw build --release`,
  `gcc/g++ -O2 -s`, `rustc -O -C strip=symbols`.
  No -march=native anywhere (portable baseline for every language).
- Compile time = CPU time (user+sys) of a *clean* build in a fresh directory
  (Cat's fingerprint cache therefore never hits), median of N.
- Runtime = CPU time (user+sys) per process run, languages interleaved
  round-robin; median and min of N. CPU time, not wall: this VM is
  shared with parallel build lanes, so wall time would measure the
  neighbours. Startup/process-spawn overhead is included in both.
- Binary size = stripped release executable bytes (dynamic libc/libstdc++
  for C/C++/Cat; Rust links its std statically by default -- that is the
  normal Rust artifact, stated rather than hidden).
- C has no standard hash map, so `map` has no C entry; a hand-rolled C
  table would not be a stdlib comparison.
- Semantic notes: Cat Map preserves insertion order and checks integer
  overflow (panic) in release too; Rust -O wraps on overflow in release
  (debug checks off) and its HashMap uses SipHash; C/C++ overflow is UB.
  Workloads avoid overflow so results are identical.
"""
import argparse, json, os, resource, shutil, statistics, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "src")
WORKLOADS = ["hello", "loop", "vec", "map", "string", "fib"]
LANGS = ["cat", "c", "cpp", "rust"]
EXT = {"cat": "cat", "c": "c", "cpp": "cpp", "rust": "rs"}


def compile_cmd(lang, src, out, claw):
    if lang == "cat":
        return [claw, "build", "--release", src]
    if lang == "c":
        return ["gcc", "-O2", "-s", "-o", out, src]
    if lang == "cpp":
        return ["g++", "-O2", "-s", "-o", out, src]
    return ["rustc", "-O", "-C", "strip=symbols", "-o", out, src]


def cpu_now():
    r = resource.getrusage(resource.RUSAGE_CHILDREN)
    return r.ru_utime + r.ru_stime


def build_once(lang, workload, claw, workdir):
    """Clean build in workdir; returns (cpu_seconds, exe_path, size).
    CPU time (user+sys of children), not wall: on a shared/contended
    machine wall time measures the neighbours, CPU time measures the
    compiler. Sequential runs make the RUSAGE_CHILDREN delta exact."""
    # copy source in: claw writes build/<name> next to the source file
    src = os.path.join(workdir, f"{workload}.{EXT[lang]}")
    shutil.copy2(os.path.join(SRC, f"{workload}.{EXT[lang]}"), src)
    out = os.path.join(workdir, f"{workload}-{lang}")
    t0 = cpu_now()
    r = subprocess.run(compile_cmd(lang, src, out, claw), cwd=workdir,
                       capture_output=True, text=True)
    dt = cpu_now() - t0
    if r.returncode != 0:
        sys.exit(f"compile failed {lang}/{workload}:\n{r.stdout}\n{r.stderr}")
    exe = os.path.join(workdir, "build", workload) if lang == "cat" else out
    return dt, exe, os.path.getsize(exe)


def run_once(exe):
    t0 = cpu_now()
    r = subprocess.run([exe], capture_output=True, text=True)
    dt = cpu_now() - t0
    if r.returncode != 0:
        sys.exit(f"run failed {exe}: rc={r.returncode} {r.stderr}")
    return dt, r.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--claw", required=True)
    ap.add_argument("--compile-reps", type=int, default=5)
    ap.add_argument("--runtime-reps", type=int, default=11)
    ap.add_argument("--out", default=os.path.join(HERE, "results.json"))
    args = ap.parse_args()
    claw = os.path.abspath(args.claw)

    versions = {}
    for name, cmd in [("claw", [claw, "--version"]), ("gcc", ["gcc", "--version"]),
                      ("g++", ["g++", "--version"]), ("rustc", ["rustc", "--version"])]:
        versions[name] = subprocess.run(cmd, capture_output=True, text=True).stdout.splitlines()[0]
    load = os.getloadavg()
    results = {"versions": versions, "loadavg_at_start": load,
               "compile_reps": args.compile_reps, "runtime_reps": args.runtime_reps,
               "workloads": {}}
    print(json.dumps(versions, indent=1), "loadavg", load)

    for workload in WORKLOADS:
        langs = [l for l in LANGS if os.path.exists(os.path.join(SRC, f"{workload}.{EXT[l]}"))]
        entry = {}
        exes = {}
        # compile timing: fresh dir per rep, interleaved by rep
        compile_times = {l: [] for l in langs}
        sizes = {}
        for rep in range(args.compile_reps):
            for lang in langs:
                with tempfile.TemporaryDirectory() as td:
                    dt, exe, size = build_once(lang, workload, claw, td)
                    compile_times[lang].append(dt)
                    sizes[lang] = size
                    if rep == 0:
                        keep = os.path.join(HERE, "bin", f"{workload}-{lang}")
                        os.makedirs(os.path.dirname(keep), exist_ok=True)
                        shutil.copy2(exe, keep)
                        exes[lang] = keep
        # runtime: interleaved round-robin, stdout must match
        runtime = {l: [] for l in langs}
        outputs = {}
        for rep in range(args.runtime_reps):
            for lang in langs:
                dt, out = run_once(exes[lang])
                runtime[lang].append(dt)
                outputs.setdefault(lang, out)
                if outputs[lang] != out:
                    sys.exit(f"nondeterministic stdout {lang}/{workload}")
        uniq = set(outputs.values())
        if len(uniq) != 1:
            sys.exit(f"stdout mismatch {workload}: {outputs}")
        for lang in langs:
            entry[lang] = {
                "compile_median_s": statistics.median(compile_times[lang]),
                "compile_min_s": min(compile_times[lang]),
                "runtime_median_s": statistics.median(runtime[lang]),
                "runtime_min_s": min(runtime[lang]),
                "binary_bytes": sizes[lang],
            }
            e = entry[lang]
            print(f"{workload:7s} {lang:5s} compile med {e['compile_median_s']:.3f}s "
                  f"min {e['compile_min_s']:.3f}s | runtime med {e['runtime_median_s']*1000:.2f}ms "
                  f"min {e['runtime_min_s']*1000:.2f}ms | {e['binary_bytes']} B")
        entry["stdout"] = uniq.pop().strip()
        results["workloads"][workload] = entry

    results["loadavg_at_end"] = os.getloadavg()
    with open(args.out, "w") as f:
        json.dump(results, f, indent=1)
    print("wrote", args.out, "loadavg end", results["loadavg_at_end"])


if __name__ == "__main__":
    main()
