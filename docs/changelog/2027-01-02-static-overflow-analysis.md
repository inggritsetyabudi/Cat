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
