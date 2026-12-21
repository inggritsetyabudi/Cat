# compiler/claw_ir/mir/analysis/drop_analysis

Slice awal nyata (18 Des 2026): `mir_drop_analysis.{h,cpp}` — dataflow
keadaan drop per binding (`bindingKey`) di atas CFG MIR
(`compiler/claw_ir/mir/analysis/mir_cfg.{h,cpp}`: successor/predecessor,
reachability, reverse postorder, immediate dominator). Temuan definite
(double-drop, use-after-drop, drop/use-of-uninitialized) memblokir
pipeline di batas MIR -> LIR; temuan "maybe" hanya catatan di
`claw mir-check`.

Batas jujur: move tidak diinferensi (operand MIR belum membawa penanda
pass-kind/move), temporary tanpa binding identity tidak terlacak
(dihitung di statistik laporan), borrow/lifetime utama masih di
`compiler/claw_ownership/` atas AST/sema. Error ke pemakai tanpa istilah
lifetime.
