# Rebind bersarang di scan must-enter + downgrade temporary (23 Des 2026)

Dua false-reject dari laporan batch integrasi 10, keduanya terbukti
di binary basis `978c742` sebelum diperbaiki. Tanpa sintaks
atau semantik baru; lampiran sintaks tetap 188 entri
(114 N / 8 C / 64 R / 2 ?) dan ledger G2 tetap 92/507.

## Rebind carrier bersarang di badan scan

Program sah yang diterima checker AST ditolak gerbang MIR
sebagai definite `mutate-while-borrowed` (`CAT0000` internal
di `claw build`) bila rebind carrier di dalam scan `Array`
must-enter tidak berupa statement teratas badan scan:

```cat
var view: Span[Int32] = data.span()
println(view[0])
data.push(4)
scan n over fixed {
    if n == 10 {
        view = data.span()
    } else {
        view = data.span()
    }
    println(n)
}
println(view[3])
```

Bentuk sekelas yang sama-sama definite palsu di basis:
rebind di semua cabang `pick`, di loop tak-kondisional dalam,
di scan must-enter bersarang, cabang stop/skip/return
sesudah rebind, carrier `ref` skalar pemilik sama, dan scan
atas literal `Array`. Sebabnya: liveness header must-enter
hanya memfilter liveness edge-exit dengan kill `Define` di
blok badan teratas, jadi rebind bersarang tak terlihat.

Perbaikan di akar
(`compiler/claw_ir/mir/analysis/borrow_check/mir_borrow_check.cpp`):
liveness header dipisah per kedatangan. Edge exit tak pernah
diambil pada kedatangan pertama, jadi pendahulu entry hanya
melihat liveness badan scan; back-edge dari dalam badan
(akhir iterasi/`skip`) melihat liveness header biasa
termasuk bacaan sesudah scan. Rebind di jalur mana pun yang
selalu dilewati sebelum bacaan itu membunuh borrow lama,
sedangkan jalur `skip`/`stop` yang mencapai bacaan sesudah
scan tanpa rebind tetap definite (dan tetap ditolak AST
`CAT0202`). Unit test MIR hand-built: rebind kedua cabang
bersih, skip/stop sebelum rebind definite (merah dulu tepat
satu kegagalan: bentuk cabang).

## Downgrade `ref mut` -> `ref` temporary bersarang

Residual yang dicatat changelog ref-array-return:
`read_all(downgrade(ref mut other))` ditolak `CAT0202`
karena token hasil `ref` di-acquire sebelum argumen
dievaluasi, lalu borrow `ref mut` sumber di dalam call
bersarang konflik dengan token hasilnya sendiri. Bentuk
sekelas: downgrade berantai
(`read_all(identity(downgrade(ref mut other)))`), skalar,
carrier `Span` hasil `ref mut Vec`, dan downgrade sebagai
argumen pertama diikuti argumen bersama pemilik sama.

Perbaikan di akar
(`compiler/claw_ownership/ownership_calls.cpp`,
`ownership_expressions.cpp` untuk operand operator): token
borrow argumen/operand di-acquire sesudah ekspresinya
dievaluasi — nilai borrow baru ada sesudah call bersarang
kembali dan borrow `ref mut` sumbernya berakhir — lalu
tetap dipegang selama argumen berikutnya dan call-nya.
Guard aliasing nyata tetap `CAT0202`: downgrade dievaluasi
di bawah view bersama yang sudah hidup untuk call luar
(kalau callee downgrade memutasi lewat `ref mut`-nya, view
itu alias), alias bernama yang hidup menyeberangi call,
downgrade diikuti argumen `ref mut` pemilik sama, dan dua
downgrade pemilik sama dalam satu call.

## Bukti

Fixture positif `revise_borrow_scan_rebind_nested.cat`
(delapan segmen; di basis `definite=8`) dan
`revise_downgrade_temporary_nested.cat` (di basis
`CAT0202`) lolos check, `mir-check definite=0`, dan jalan
exact debug+release di suite direct
(`borrow-scan-rebind-nested`, `downgrade-temporary-nested`).
Guard negatif baru: skip/stop sebelum rebind, downgrade di
bawah view bersama hidup, downgrade di bawah alias hidup,
downgrade diikuti argumen `ref mut`.

Gate lokal (Linux x86_64, LLVM SDK 23.1.3, clang SDK):
build produk 0 warning; frontend 966 counted cases
(959 + 2 positif + 5 guard); ctest produk 12/12; unit
mir-analysis hijau; sweep korpus `mir-check` 1.231 file,
470 mencapai MIR, borrow terlacak 866, untracked 0,
scan-borrows 104, definite 1 (true positive escape closure
yang sudah dikenal, bukan penolakan baru).

Residual jujur tidak berubah: MIR tetap gerbang kedua,
bukan checker utama; borrow hasil call closure dan proyeksi
temporary anonim tetap untracked terhitung; carrier yang
disebut closure / didefinisikan di luar loop-scan tempat
release diminta / shadowed tetap penolakan leksikal
konservatif.
