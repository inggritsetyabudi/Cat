# Residual borrow: sumber ekspor presisi + return carrier — 24 Des 2026

Menutup residual audit borrow ulang 24 Des 2026 di atas main
`cec05de` (PR #117).

## Presisi sumber borrow ekspor

Ringkasan ekspor kini membuktikan sumber borrow dari badan
pendefinisi dengan walk provenance sintaktis
(`workspace_borrow_provenance.cpp`): `view_of` yang
mengembalikan span argumennya tidak lagi mengikat receiver,
`label` yang mengembalikan teks statis tidak mengikat owner
mana pun, dan `pick_second` mengikat argumen kedua saja.
Sumber proven ditandai `viewReturnSourceProven`; ownership
checker hanya percaya sumber proven itu. Yang tidak terbukti
— metode kontrak (implementasi boleh meminjam kandidat
lain), ekspor yang walk-nya tidak membuktikan satu sumber,
closure — tetap konservatif mengikat semua kandidat owner.
Forwarding sumber tak-terbukti menulari tanda proven fungsi
penerusnya, jadi `grab` lewat generic bound kontrak tetap
mengikat receiver dan argumennya.

Validasi adversarial independen atas irisan ini menemukan
enam kelas lubang lagi, semuanya ditutup di slice yang sama:

1. Walk provenance hanya mengenal nama metode: metode
   receiver impor/generik yang namanya sama dengan metode
   lokal dibuktikan dari badan metode lokal itu. Registry
   kini berkunci `Tipe.metode` dan env walk membawa tipe
   nominal receiver; receiver tak dikenal mengikat semua
   kandidat.
2. Metode user bernama builtin (`span`/`get`/`as_str`) di
   tipe non-builtin dianggap builtin receiver-only. Kini
   hanya receiver bertipe builtin yang receiver-sourced.
3. Assignment carrier di cabang `if`/`pick`/loop/
   short-circuit hilang dari provenance ekspor dan dari
   sumber signature lokal (termasuk assignment lurus
   `s = b.span()` yang tidak memperbarui sumber). Assignment
   kondisional dengan sumber berbeda menandai sumber ambigu:
   signature unproven, pemanggil mengikat semua kandidat.
4. `Vec[Maybe[Span]]`/`Vec[Maybe[Str]]` menyimpan carrier
   tanpa mengikat owner, termasuk lewat substitusi generik
   `Vec[T]`. Carrier bersarang di konstruktor tipe lain
   ditolak di literal, binding, assignment, dan return;
   view scoped bernama (`Box[Name[s]]`) tetap sah.
5. Payload `Ok(ref self.values.span()[i])` menunjuk spill
   di release. Borrow elemen bersama lewat Span temporer
   kini menurunkan alamat elemen owner di MIR.
6. Forwarding `Result[ref T, ArenaError]` by-value lewat
   variabel gagal internal MIR drop-after-move; klasifikasi
   carrier MIR kini mencakup Result carrier seperti
   ownership checker.

## Return carrier dan forwarding

`Maybe[Span[T]]`, `Maybe[Str]`, dan
`Result[ref T, ArenaError]` kini boleh dikembalikan dari
metode/fungsi: sumber payload menembus `Some`/`Ok`, jalur
`None`/`Fail` meminjam owner mana pun, dan forwarding
`return h.view()` — termasuk lewat generic bound kontrak —
menjaga owner yang sama. Sebelumnya ketiganya false-reject
di modul pendefinisi.

Payload `Ok(ref place)` menyimpan alamat place owner:
borrow bersama atas proyeksi field/indeks kini menurunkan
alamat place di MIR (seperti `ref mut` sebelumnya), bukan
salinan load. Sebelumnya payload menunjuk spill lokal yang
mati dan release membaca nilai salah (41 menjadi 1).
Admission menerima alamat place `ref` bersama; alamat
mutable tetap hanya dari receiver `ref mut`.

## Koreksi angka

Dokumen invariant dan changelog audit ulang: 157 probe =
123 berbahaya + 34 sah/konservatif (sebelumnya tertulis
122/35).

## Bukti

22 probe adversarial slice + 94 probe validasi independen
(80 ditolak `check`, 14 lolos dan exact debug+release
kecuali satu probe sah yang gagal release karena dead-field
probe itu sendiri), fixture
`revise_cross_module_borrow_precision`,
`revise_borrow_carrier_returns`,
`revise_bad_borrow_carrier_owner_push`,
`revise_bad_borrow_branch_assign`,
`revise_bad_vec_borrow_carrier`,
`revise_bad_generic_nested_carrier`,
`revise_bad_cross_module_sibling_collision`. Frontend 1033
counted cases, ctest produk 14/14, no-LLVM 6/6, build
0 warning (clang SDK LLVM 23.1.3).
