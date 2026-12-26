# Pembersihan nama metode/konstruktor mati — 23 Des 2026

Aturan desain teratifikasi: penolakan bernama untuk nama legacy adalah soft
delete — nama yang bukan bagian Cat dihapus total dari permukaan
aktif, bukan diiklankan sebagai fitur yang ditolak bernama.
Slice ini menerapkan aturan itu ke kelas (a) audit klasifikasi
A3–A7 (nama disebut sekali di sini hanya sebagai peristiwa
penghapusan): `Str.slice`/`Span.slice`, `Arena.pool(...)`,
`Vec.new`/`Vec.from`, `Set.new`/`Set.from`, `Map.new`/`Map.from`,
hint kata polos `inline` menuju `@inline`, dan entri lampiran
sintaks legacy (`realm`/`hold`/`look`/`edit`/`Rune`/`air`/`oir`/
`Bits`/`lift`). Catatan historis (changelog lama, arsip, rencana
bertanggal) tidak ditulis ulang; daftar guardrail internal di
`AGENTS.md` dipertahankan.

## Yang dihapus / diganti

- A3: registrasi staged sub-view di `Span` dan cabang pesan
  khusus dihapus. Method tak dikenal di `Span` sekarang error
  umum bertutor `values.span(start, end)` /
  `values.try_span(start, end)` dari owner (atau index/`scan`
  span itu); di `Str` error umum bertutor search/scan/range
  view. Near-miss sub-view di `Vec`/`Array`/`String` tetap
  bertutor `span`/`try_span`/range — itu hint generik, bukan
  registrasi.
- A4: cabang khusus associated/instance di Arena dihapus;
  nama associated tak dikenal adalah error konstruktor generik
  bertutor `Arena[T].new()`, method instance tak dikenal error
  method umum. `Arena.bump(...)` ragu, tidak disentuh: tetap
  ditolak bernama.
- A5: cabang khusus konstruktor Vec/Set/Map dihapus (PRD §2:
  literal saja). Nama associated tak dikenal jatuh ke error
  tipe builtin generik bertutor literal (`vec[...]` untuk Vec;
  literal/storage staged untuk Set/Map). `Queue.new()` staged
  tidak disentuh.
- A6: hint kata polos `inline` dihapus; kata polos bukan nama
  anotasi builtin di posisi deklarasi adalah error deklarasi
  generik. `@inline` tetap anotasi tak dikenal (daftar
  tertutup), dan nama anotasi builtin tanpa `@` tetap
  ditutorkan.
- A7: entri R lampiran sintaks legacy dihapus dan hitungan
  dihitung ulang di tree gabungan integration batch 13 (main
  `daebbab` + irisan ini): 192 entri (117 N / 8 C / 65 R /
  2 ?), dari 194 (117/8/67/2) — entri sub-view bernama
  kelompok 4 ikut dihapus. Kata legacy adalah identifier biasa / penolakan
  kontekstual generik.
- Wording: pesan admission `Show`/`Default` untuk
  `Id`/`Arena`/`Pool` tidak lagi mengelompokkannya sebagai
  staged. Keputusan desain teratifikasi 23 Des 2026: ketiganya tidak bisa
  `Show` — `Id` handle opaque, Arena/Pool tanpa ekspresi
  konstruksi penama elemen — diagnostik menunjuk mengambil
  elemen lewat `get(id)`/`try_get(id)` lalu men-`Show` elemen
  atau field-nya; `Default` menunjuk konstruksi eksplisit
  `Arena[T].new()`/`Pool[T, N].new()` (handle hanya dari
  `alloc`/`try_alloc`) atau wrapper sendiri. Kalimat SPEC
  soal varian shift eksplisit (`checked_shl` dkk.) yang dulu
  mengklaim ditolak bernama kini jujur: belum diputuskan,
  tidak ada method-nya, error method umum yang berlaku.
- Fixture pin bernama diganti pin generik
  (`revise_bad_span_unknown_method.cat`,
  `revise_builtin_rejected_span_unknown_method.cat`,
  `revise_bad_arena_final_unknown_constructor.cat`,
  `revise_bad_vec_unknown_constructor.cat`); near-miss yang
  dipertahankan dipin dengan nama netral
  (`revise_bad_string_subview_method.cat`,
  `revise_bad_vec_subview_method.cat`). Docs aktif/BM/
  inventaris/STATUS/PRD/SPEC dibersihkan tanpa nama mati.
  Ledger -1 baris yang hanya ada untuk memin nama terhapus
  (`G2-PRD-14-LEGACY-SLICE`): 509 ID (96 diterima / 289
  diputuskan / 124 diusulkan) di tree gabungan integration batch 13,
  dari 510 (97/289/124) di main `daebbab`; atoms dan source
  index diselaraskan.

Yang sengaja tidak disentuh (ragu/staged kelas lain):
`String.from` (slice aktif), `String.to_string`,
`Arena.bump`, `Queue.new`, re-export, aritmetika `Char`,
`Self`/`Fn`/`Tuple`/`Never`, entri raw-string/semicolon/blok,
alias CLI hidup, flag native-backend.

## Gate

Dicatat mentah di laporan slice: build produk + no-LLVM
0 warning (clang++ SDK LLVM 23.1.3), frontend, ctest produk +
no-LLVM, doc tests + appendix guard, probe tiap nama sesudah
penghapusan (error generik; pengganti `span`/`try_span`/
literal/range jalan), dan grep akhir permukaan aktif nol di
luar historis/changelog ini, near-miss generik yang
dipertahankan, dan nama kind internal IR/layout.
