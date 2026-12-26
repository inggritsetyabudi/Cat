# MIR CFG + validation + drop dataflow slice (2026-12-18)

First real MIR analysis slice under the ratified ownership-check contract
(simple/early diagnostics in semantic+HIR; main CFG/dataflow/variable
-use checks in MIR; user errors never discuss lifetimes).

New: MIR CFG construction (`compiler/claw_ir/mir/analysis/mir_cfg.{h,cpp}` —
successors/predecessors, reachability, reverse postorder, immediate
dominators; `try` modeled as a mid-block split edge), structural MIR
validation (`compiler/claw_ir/mir/validation/`), and drop-state dataflow
per tracked binding (`compiler/claw_ir/mir/analysis/drop_analysis/` —
may-state {Uninitialized, Live, Dropped} joins over the CFG, edge
definitions for pick/scan/try bindings). Definite findings
(double-drop, use-after-drop, drop/use-of-uninitialized, missing jump
target, duplicate label, instruction after terminator, unresolved
stop/skip, empty pick, try without fail target) gate the pipeline at
the MIR -> LIR boundary (`buildLirProgram`) as internal compiler
errors; maybe-* findings and structural notes (unreachable block,
missing terminator, duplicate temporary) are reported only by the new
internal `claw mir-check` mode. `claw mir` stays a pure dump.

Honest limits: moves are not inferred (MIR operands carry no
pass-kind/move marker yet), temporaries without a binding identity
are untracked and counted in the report, conditional choice-payload
drop expansion yields maybe-* notes by construction, and the main
move/borrow/lifetime checking remains the AST ownership pass.

Gate: unit tests over hand-built MIR (ctest `mir-analysis`, both
variants), `compiler/claw_tests/ir/run_mir_check_tests.sh` in run_all, MIR golden
suite unchanged, corpus sweep of 411 test/example `.cat` files:
253 reach MIR and report definite=0, 158 are rejected by earlier
stages (negative fixtures), note background maybe-use-of-uninitialized
27 / unreachable-block 12 / missing-terminator 11 / maybe-double-drop
3 / maybe-drop-of-uninitialized 2 / duplicate-temp-definition 1.
