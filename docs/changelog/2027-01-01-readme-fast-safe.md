# README: fast compile, safety without lifetimes, measured speed — 2027-01-01

The main README now explains, up front and without requiring a trip
through the folders: how memory safety works without lifetime syntax
on the surface (one owner, explicit `ref`/`ref mut` borrows, inferred
provenance proven by MIR dataflow, tutor diagnostics that never
discuss lifetimes, deterministic drop, no GC, `raw`/`foreign c` as
the auditable boundary, and the stated scope of the written
memory-safety argument), how fast compile is pursued (in-process
LLVM+LLD, fingerprint no-op cache hit, link-only object reuse,
bounded multi-version object index, stripped release binaries), and
measured numbers taken from `docs/bench/RESULTS.md` plus independent
cache testing, each labeled as early and re-measurable.

The Cat snippet in the new section was executed with the i73 compiler
and prints `42` then `owned text`, exit 0. The Fast bullet no longer
says no benchmark claim is made; it points at the measured section.
