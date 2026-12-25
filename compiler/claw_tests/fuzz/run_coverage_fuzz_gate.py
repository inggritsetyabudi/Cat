#!/usr/bin/env python3
"""Coverage-guided fuzz gate (libFuzzer), deterministic form.

The property gate (run_property_fuzz_gate.py) is structured and
seeded but not coverage-guided: its mutations are blind. This gate
is the coverage-guided complement, sized and pinned so it can sit
in ctest next to it without becoming a flaky campaign:

- The harness (fuzz_check.cpp, built only with
  -DCLAW_BUILD_FUZZ_HARNESS=ON in a dedicated build directory)
  drives one source through lex/parse/sema/ownership/MIR/LIR with
  ASan+UBSan (no-recover) and SanitizerCoverage feedback. The only
  expected rejection is the coded DiagnosticError path; a crash,
  sanitizer report, or hang is a finding with a saved artifact.
- The seed corpus is generated, not committed as loose files: the
  single-file valid sources of the property gate at its fixed seed
  (plus the regression corpus/), deduplicated and size-capped.
  Regenerating it is byte-identical, so the corpus cannot drift
  from the generators it seeds.
- libFuzzer runs single-process with a fixed -seed and a fixed
  -runs count (both recorded in the summary line), a per-input
  timeout, and an RSS cap. Seeds are passed as an explicit
  ordered list. Measured on the same binary, identical seed/runs
  drifted in cov/ft/corpus under ASLR (pointer-hash iteration
  order inside the compiler changes coverage feedback) and
  replayed exactly with ASLR disabled, so the driver probes
  `setarch -R` and uses it when available, recording aslr=off/on
  in the summary; the harness build also disables
  trace-cmp/indirect-calls so no pointer-derived dictionary
  operands enter the campaign. The canonical reproduction of a
  finding is the saved artifact run standalone
  (`claw-fuzz-check <artifact>`), which does not depend on
  campaign replay at all.
- The corpus directory libFuzzer grows during the run is a fresh
  temporary directory: gate runs never write into the repo, and a
  longer local campaign is `--runs N` (or libFuzzer directly with
  a persistent corpus directory), not a different gate.

Usage:
  python3 run_coverage_fuzz_gate.py [--harness PATH] [--seed N]
      [--runs N] [--max-len N] [--artifacts DIR] [--time-budget S]

Exit code 0 iff the campaign completes the pinned run count with
no finding inside the time budget.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]

# Property-gate seed the seed corpus is generated from. Independent
# of the campaign seed: changing the campaign seed explores
# differently from the same starting corpus.
CORPUS_SEED = 20261223
# Single-file valid families whose sources seed the corpus: every
# structured surface the generators know, so coverage feedback
# starts from programs that reach sema/ownership/MIR/LIR instead
# of spending the run budget rediscovering the grammar. Release
# twins are byte-identical sources and dedupe away.
SEED_KINDS = {
    "valid", "arena-pool-valid", "closure-valid",
    "coll-model-valid", "zero-size-valid", "bare-case-valid",
    "carrier-merge-valid", "closure-bound-valid",
    "const-hash-key-valid", "choice-hash-key-valid",
    "generic-hash-key-valid", "corpus-check-pass", "corpus-run",
}


def load_property_gate():
    spec = importlib.util.spec_from_file_location(
        "run_property_fuzz_gate", HERE / "run_property_fuzz_gate.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def seed_corpus(max_len):
    """Deterministic seed units: (name, bytes) sorted by content."""
    gate = load_property_gate()
    units = {}
    for case in gate.build_cases(CORPUS_SEED, 1):
        if case.kind not in SEED_KINDS or len(case.files) != 1:
            continue
        if len(case.source) > max_len:
            continue
        digest = hashlib.sha256(case.source).hexdigest()
        units.setdefault(digest, case.source)
    ordered = [units[digest] for digest in sorted(units)]
    return [(f"seed-{index:04d}.cat", body)
            for index, body in enumerate(ordered)]


def resolve_harness(configured):
    candidates = [pathlib.Path(configured)] if configured else [
        pathlib.Path(os.environ["CLAW_FUZZ_EXE"])] \
        if os.environ.get("CLAW_FUZZ_EXE") else [
            ROOT / "build-fuzz" / "claw-fuzz-check"]
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return str(candidate.resolve())
    print("coverage-fuzz gate: missing harness; build it with "
          "-DCLAW_BUILD_FUZZ_HARNESS=ON in a dedicated directory "
          "(see compiler/claw_tests/fuzz/README.md) or pass "
          "--harness / set CLAW_FUZZ_EXE", file=sys.stderr)
    sys.exit(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--harness")
    parser.add_argument("--seed", type=int, default=20261225)
    parser.add_argument("--runs", type=int, default=6000,
                        help="pinned libFuzzer input count")
    parser.add_argument("--max-len", type=int, default=8192)
    parser.add_argument("--input-timeout", type=int, default=5,
                        help="per-input timeout in seconds")
    parser.add_argument("--artifacts",
                        help="directory for crash artifacts")
    parser.add_argument("--time-budget", type=float, default=300,
                        help="overall wall-clock budget in seconds")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be >= 1")

    harness = resolve_harness(args.harness)
    seeds = seed_corpus(args.max_len)
    artifacts = pathlib.Path(args.artifacts) if args.artifacts \
        else pathlib.Path(tempfile.mkdtemp(prefix="cat-covfuzz-"))
    artifacts.mkdir(parents=True, exist_ok=True)

    # ASLR is the measured source of campaign drift on identical
    # seed/runs (pointer-hash iteration order inside the compiler
    # changes coverage feedback); with ASLR disabled via setarch
    # the same binary replays cov/ft/corpus exactly. Probe it:
    # where setarch/personality is unavailable the campaign still
    # runs, and the summary records aslr=on so the weaker replay
    # guarantee is never silent. A finding's canonical repro is
    # the artifact standalone either way.
    aslr_off = False
    prefix = []
    setarch = shutil.which("setarch")
    if setarch and platform.system() == "Linux":
        probe = subprocess.run(
            [setarch, platform.machine(), "-R", harness, "-help=1"],
            capture_output=True, timeout=30)
        if probe.returncode == 0:
            aslr_off = True
            prefix = [setarch, platform.machine(), "-R"]

    with tempfile.TemporaryDirectory(prefix="cat-covfuzz-corpus-") \
            as corpus_dir, \
            tempfile.TemporaryDirectory(prefix="cat-covfuzz-seeds-") \
            as seed_dir:
        # Seeds are passed as an explicit ordered list, not read
        # back from a directory: readdir order is not part of the
        # pinned campaign.
        seed_paths = []
        for name, body in seeds:
            path = pathlib.Path(seed_dir) / name
            path.write_bytes(body)
            seed_paths.append(str(path))
        seed_list = pathlib.Path(seed_dir) / "seeds.txt"
        seed_list.write_text(",".join(seed_paths))
        argv = prefix + [
            harness, corpus_dir,
            f"-seed_inputs=@{seed_list}",
            f"-seed={args.seed}",
            f"-runs={args.runs}",
            f"-max_len={args.max_len}",
            f"-timeout={args.input_timeout}",
            "-rss_limit_mb=2048",
            # Determinism pins: no value profiling, no corpus
            # reload timing. The harness build likewise disables
            # trace-cmp/indirect-calls (pointer-derived dictionary
            # operands made identical seed/runs drift under ASLR);
            # counter coverage plus the generated seed corpus is
            # what the pinned seed replays.
            "-use_value_profile=0",
            "-reload=0",
            "-print_final_stats=1",
            f"-artifact_prefix={artifacts}/",
        ]
        started = time.monotonic()
        try:
            result = subprocess.run(
                argv, capture_output=True,
                timeout=args.time_budget + 30)
            output = (result.stdout + result.stderr).decode(
                "utf-8", "replace")
            returncode = result.returncode
        except subprocess.TimeoutExpired as expired:
            output = ((expired.stdout or b"")
                      + (expired.stderr or b"")).decode(
                          "utf-8", "replace")
            returncode = None
        elapsed = time.monotonic() - started
        grown = len(list(pathlib.Path(corpus_dir).iterdir()))

    done = re.search(r"#\d+\s+DONE\s+cov:\s+(\d+)\s+ft:\s+(\d+)",
                     output) or re.search(
                         r"cov:\s+(\d+)\s+ft:\s+(\d+)(?!.*cov:)",
                         output, re.S)
    executed = re.search(
        r"stat::number_of_executed_units:\s+(\d+)", output)
    coverage = (f"cov={done.group(1)} ft={done.group(2)}"
                if done else "cov=? ft=?")
    units = executed.group(1) if executed else "?"
    print(f"coverage-fuzz gate: seed={args.seed} "
          f"corpus_seed={CORPUS_SEED} seeds={len(seeds)} "
          f"corpus_grown={grown} runs={args.runs} "
          f"executed={units} {coverage} "
          f"max_len={args.max_len} "
          f"aslr={'off' if aslr_off else 'on'} "
          f"elapsed={elapsed:.1f}s "
          f"budget={args.time_budget:.0f}s")
    if returncode != 0 or elapsed > args.time_budget:
        tail = "\n".join(output.splitlines()[-40:])
        print(f"coverage-fuzz gate: FAILED rc={returncode} "
              f"elapsed={elapsed:.1f}s\n{tail}", file=sys.stderr)
        saved = sorted(artifacts.glob("*"))
        for path in saved:
            print(f"  artifact: {path} (reproduce: "
                  f"{harness} {path})", file=sys.stderr)
        if not saved:
            print("  no artifact saved; replay the campaign with "
                  f"the seed above: {' '.join(argv)}",
                  file=sys.stderr)
        return 1
    print(f"coverage-fuzz gate: {args.runs} inputs, no finding")
    return 0


if __name__ == "__main__":
    sys.exit(main())
