# Definite assignment operand kanan short-circuit (23 Des 2026)

False-accept dari audit dataflow 23 Des 2026, terbukti di
tree main `80c39a6`: assign ke `var`/`val` tanpa
inisialisasi di operand kanan `and`/`or` dianggap pasti
oleh frontend, jadi baca sesudahnya lolos `claw check`;
`mir-check` hanya mencatat note maybe-use (`definite=0`),
dan backend menolaknya sebagai unsupported
ownership-state verification. Sepuluh varian audit
(and/or, baca call-arg/return/binary/store/compound,
owned `String` receiver, owned tanpa baca drop
scope-exit) semuanya false-accept di level check. Tanpa
sintaks atau semantik baru; lampiran sintaks dan ledger
G2 tidak berubah label (bukti baris definite assignment
diperbarui).

## Akar

`OwnershipChecker::checkExpr` untuk `and`/`or`
(`compiler/claw_ownership/ownership_expressions.cpp`)
hanya menangani move kondisional (owned `Initialized`
menjadi `Moved` ditolak bernama); selain itu state
sesudah operand kanan dipertahankan apa adanya, seolah
operand kanan selalu dievaluasi. Jalur skip (hasil sudah
pasti dari operand kiri) tidak pernah di-join, jadi
`Uninitialized` menjadi `Initialized` di operand kanan
terbaca definite. Asimetri audit persis dari sini:
rebind borrow, move, dan double-assign `val` di posisi
sama ditolak jalur lain, hanya DA-baca yang bocor.

## Perbaikan

State sesudah operator adalah join jalur skip dan jalur
evaluasi, merge yang sama dengan `if` tanpa `else`
(`mergeTrackedState` atas binding yang ada sebelum
operand kanan): assign hanya di operand kanan menjadi
maybe-uninitialized, baca sesudahnya `error[CAT0200]`
possibly-uninitialized bertutor di `check` untuk `var`,
deferred `val`, dan owned; assign `val` lagi sesudahnya
"may already be initialized"; owned yang hanya
di-assign di operand kanan drop kondisional lewat drop
flag di scope exit. Operand kiri literal (termasuk
`not false`/`not true`, lewat `literalBoolCondition`
yang sama dengan if-expr) tetap definite: kanan pasti
dievaluasi atau pasti tidak. Jalur skip selalu mengalir
keluar, termasuk bila operand kanan divergen
(return/stop di semua jalur evaluasi).

## Bukti

Fixture negatif baru:
`revise_bad_uninit_short_circuit_and`, `..._or`,
`revise_bad_uninit_val_short_circuit`,
`revise_bad_uninit_short_circuit_owned`,
`revise_bad_uninit_val_short_circuit_reassign` — semua
`CAT0200` di check. Fixture native sah
`revise_uninit_short_circuit_native.cat`: assign sebelum
operator, di operand kiri, di balik literal kiri, kedua
sisi, baca hanya di dalam operand kanan, owned drop
kondisional, owned/`var` di-overwrite sesudahnya —
stdout exact debug+release. Sepuluh varian audit
diprobe ulang: sembilan baca ditolak `CAT0200` di
check, varian owned tanpa baca jalan exact dua jalur
(drop kondisional, `mir-check definite=0 notes=0`;
release menolaknya hanya karena warning unused
`CAT0301` jadi error, aturan dead-code). Probe
tambahan: bersarang, `pick` di operand kanan, move
owned sesudahnya ditolak; pasangan sah assign-sebelum,
kedua sisi, baca-di-dalam, nested-reassign, loop, dan
`val` literal jalan exact debug+release.

Gate lokal (Linux x86_64, LLVM SDK 23.1.3, clang SDK
23.1.3 sesudah VM reset menghapus clang apt; CI bersih
membuktikan clang 18): build produk 0 warning;
frontend 977 counted cases; ctest produk 12/12 (satu
test timeout 240 detik di bawah beban parallel work,
rerun sendiri lolos 218,6 detik); build no-LLVM
0 warning, ctest 4/4.

Residual jujur: korelasi kondisi tidak dibuktikan
(`flag and x == 1` sesudah assign hanya-bila-flag tetap
ditolak konservatif, sama seperti cabang); assign lewat
`ref mut` parameter ke binding belum terisi tetap
ditolak sebagai baca uninitialized (parameter bisa
membaca dulu); MIR tetap gerbang kedua, note maybe-use
untuk program yang ditolak frontend tidak lagi tercapai
karena check menolak lebih dulu.
