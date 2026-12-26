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
mem-move tempat owned; argumen call dan receiver builtin mengikuti
kategori parameter yang di-stamp lowering dari signature teresolusi
(builtin/foreign/closure/print/user sama), scrutinee pick/try yang
mengonsumsi mem-move tempat owned-nya (drop pembuangan wildcard
bukan drop-after-move), dan scan meminjam pemilik iterable selama
body (23 Des 2026).

Batas jujur irisan ini: kategori parameter yang tidak bisa di-stamp
dihitung untracked dan tidak diinfer move-nya; partial move tidak
ada di level MIR. Pengecekan move utama dengan diagnostik tutor tetap di
`compiler/claw_ownership` (AST/sema); temuan definite di sini adalah bug
compiler, bukan error pemakai.
