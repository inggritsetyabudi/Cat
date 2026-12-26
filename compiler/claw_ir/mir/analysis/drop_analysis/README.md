# compiler/claw_ir/mir/analysis/drop_analysis

Slice awal nyata (18 Des 2026): `mir_drop_analysis.{h,cpp}` — dataflow
keadaan drop per binding (`bindingKey`) di atas CFG MIR
(`compiler/claw_ir/mir/analysis/mir_cfg.{h,cpp}`: successor/predecessor,
reachability, reverse postorder, immediate dominator). Temuan definite
(double-drop, use-after-drop, drop/use-of-uninitialized) memblokir
pipeline di batas MIR -> LIR; temuan "maybe" hanya catatan di
`claw mir-check`.

Batas jujur kini: operand MIR membawa penanda kategori tempat/pemakaian
dan provenance carrier (termasuk temporary anonim ber-root slotnya
sendiri), move-state dan borrow-conflict dataflow berjalan di gerbang
yang sama (`analysis/move_analysis/`, `analysis/borrow_check/`), dan
sumber tanpa stamp provenance yang bisa diikuti dihitung eksplisit di
laporan `claw mir-check` sebagai residual untracked. Checker utama
dengan diagnostik tutor tetap di `compiler/claw_ownership/` atas
AST/sema; MIR adalah gerbang kedua, belum checker utama. Error ke
pemakai tanpa istilah lifetime.
