# compiler/claw_ir/mir/analysis/move_analysis

Dataflow keadaan move per binding di atas CFG MIR (`mir_move_analysis.{h,cpp}`,
19 Des 2026): keadaan may {Uninitialized, Live, Moved, Dropped} per
bindingKey, join = union, temuan definite hanya bila singleton.
Menangkap use-after-move dan drop-after-move sebagai gate pipeline di
batas MIR -> LIR dan mode internal `claw mir-check`; temuan "maybe"
hanya catatan.

Prasyarat yang dulu belum ada sekarang ada: operand MIR membawa
penanda kategori tempat (`MirPlaceKind` di `compiler/claw_ir/mir/mir.h`,
di-stamp saat lowering dari tipe teresolusi) dan penanda pemakaian
eksplisit (`MirUseKind` untuk `ref`/`ref mut`). Klasifikasi operand
per instruksi ada di `compiler/claw_ir/mir/analysis/mir_uses.{h,cpp}`:
posisi konsumtif (init binding, nilai store, return, payload choice)
mem-move tempat owned; argumen call mengikuti kategori parameter
callee bila callee teresolusi di dalam program.

Batas jujur slice ini: argumen ke callee builtin/foreign/tidak
teresolusi dihitung untracked dan tidak diinfer move-nya; konsumsi
scrutinee pick/try/scan tidak diinfer; partial move tidak ada di
level MIR. Pengecekan move utama dengan diagnostik tutor tetap di
`compiler/claw_ownership` (AST/sema); temuan definite di sini adalah bug
compiler, bukan error pemakai.
