# compiler/ir/mir/analysis/move_analysis

Staged: analisis move utama berbasis CFG/dataflow direncanakan di MIR;
saat ini ownership checker di compiler/ownership (AST/sema).
Prasyarat yang belum ada: operand MIR belum membawa penanda
pass-kind/move, jadi pemakaian konsumtif tidak bisa dibedakan dari
borrow di MIR. Fondasi CFG + dataflow drop sudah ada di
`compiler/ir/mir/analysis/mir_cfg.{h,cpp}` dan
`drop_analysis/mir_drop_analysis.{h,cpp}` (18 Des 2026).
