# Static overflow analysis stage 1+2 — 2027-01-02

Interval range analysis over MIR
(`compiler/claw_ir/mir/analysis/range_analysis/`). An overflow
guard is dropped only when the interval proof shows the result
fits the type on every path; the panic-on-overflow policy
(PRD section 22 point 13) is unchanged, and there is no new
syntax, flag, or annotation.

Stage 1: literals, type ranges, widening casts, modulo bounds,
len/capacity non-negativity, branch refinement (including
short-circuit `and` provenance). Stage 2: scan induction ranges
and bounded accumulation over a scan whose iteration count and
element interval are proven from literal + push construction.

Measured on the vec benchmark: the accumulation add and the
widening cast lose their guards, binary 7200 -> 7048 bytes,
wall median 45 -> 40 ms interleaved on this VM. Fib's recursive
add keeps its guard (unbounded n must still panic); adversarial
probes for parameter overflow and unbounded accumulation still
abort with the integer-overflow diagnostic.

Stage 3: module-local return summaries. A non-recursive callee
(user fn or outlined closure) is re-analyzed with the call
site's argument intervals; the summary run never marks guards,
so a proof at one call site cannot relax another. Delayed
widening keeps modulo-accumulator bounds. The loop benchmark's
accumulation add now loses its guard through the closure
summary; fib's recursive add keeps it.

Correction (same day, audit finding): the accumulator cap was
unsound for a long literal scan whose mathematical bound leaves
the accumulator type (`total = total + 100000` over `0..100000`
in Int32 wrapped silently instead of trapping). The capped
variable was exempt from widening yet only met with its cap, so
the header interval advanced one increment per dataflow
iteration; the 64-iteration budget expired unconverged and
marking still ran on the too-narrow state. The cap is now only
claimed when the bound fits the type, the store is the
variable's only mutation, the init is a proven constant, the
scan cannot be re-entered, and the increment interval is proven
per iteration; capped variables widen straight to the bound,
and an unconverged analysis marks nothing and reports no return
summary. Regression traps cover the literal, neighbouring
multiply, double-store, reassign-before-scan, and re-entered
scan forms in debug and release.
