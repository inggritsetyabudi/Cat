# Pembersihan permukaan method posisi byte — 23 Des 2026

Ditegaskan dalam keputusan desain lagi 23 Des 2026: nama method posisi byte lama
(`byte_at`, `first_byte`, `last_byte`, `find_byte`, `count_byte`,
`contains_byte` — disebut sekali di sini hanya sebagai peristiwa
penghapusan, bukan permukaan bahasa) masih terpampang di tabel
builtin/sema, diagnostik khusus, docs aktif, lampiran, dan fixture
penolakan bernama sejak penolakan 20 Des 2026. Itu bertentangan
Simple: yang bukan bagian Cat tidak diiklankan sebagai fitur yang
ditolak bernama. Slice ini menghapus nama-nama itu dari seluruh
permukaan aktif; catatan historis (changelog lama, arsip ide, dan
rencana bertanggal 11 Des 2026 yang berbanner historis) tidak
ditulis ulang.

## Yang dihapus / diganti

- `builtin_methods.cpp`: registrasi staged keenam nama di `Str`
  dan cabang pesan khusus di `unratifiedBuiltinMethodMessage`
  dihapus. Pemakaian nama lama sekarang jatuh ke error method
  tidak dikenal umum (`Type 'Str' does not provide method '...'.`)
  yang hanya menggemakan tulisan pemanggil sendiri, ditambah tutor
  generik untuk receiver `Str`/`String`: bandingkan teks utuh
  dengan `starts_with`/`ends_with`/`contains` di view `Str`
  (`String` pinjam dulu lewat `as_str()`), jelajahi byte eksplisit
  dengan `scan byte over text { ... }` (`UInt8`), atau ambil view
  range byte `text[start..end]`. Tutor yang sama berlaku untuk
  method teks tak dikenal apa pun, bukan daftar nama lama.
- Fixture penolakan bernama (6 semantic + 2 native) dan pin-nya di
  runner frontend/direct-sweep/direct-tests dihapus. Penggantinya:
  `revise_bad_str_unknown_method.cat` (error umum + tutor terpin)
  dan probe pengganti native `revise_str_text_walk.cat`.
- Docs aktif dibersihkan tanpa menyebut nama lama: `AGENTS.md`,
  `STATUS.md`, `builtin-methods.md` (dua baris tabel dihapus),
  kedua inventaris sintaks, lampiran sintaks (entri R sub-view
  bernama itu kemudian dihapus total oleh pembersihan nama
  mati; total gabungan integration batch 13 192 = 117 N / 8 C / 65 R /
  2 ?), matriks penerimaan, ledger `G2-SCALAR-FINAL` (redaksi saja,
  tanpa label baru), PRD §22 butir 12, `SPEC.md`, dan
  `spec/semantics/README.md`. Komentar admission dan nama lambda
  internal C++ yang menyerupai nama lama ikut diganti; fungsi
  pengguna di fixture span diganti namanya agar tidak mengiklankan
  nama itu.

## Probe pengganti (exact debug+release)

`revise_str_text_walk.cat` atas `"hello"` mencetak
`true/true/h/o/104/111/2/2/true`: awal/akhir lewat
`starts_with("h")`/`ends_with("o")`, view range `text[0..1]` dan
`text[4..5]`, scan eksplisit (indeks manual) mengambil byte pertama/terakhir,
indeks pertama `l` (2) dan hitungannya (2), dan
`contains("ell")` disamakan hasil scan. Jadi tiap use case lama —
awal, akhir, cari, hitung, mengandung — punya jalan sah yang
terbukti native hari ini.

Celah yang tersisa bukan byte: iterasi scalar yang menghasilkan
`Char` belum diputuskan, jadi pertanyaan per-karakter (bukan
per-byte) tetap menunggu keputusan itu; irisan ini tidak mengarang
method byte/Char baru. `starts_with`/`ends_with`/`contains`/
`is_empty`/`print` hidup dan native tetapi belum diratifikasi
tertulis; pembersihan ini tidak meratifikasinya sepihak.

## Gate

Dicatat mentah di laporan slice: build produk + no-LLVM 0 warning,
frontend, ctest produk + no-LLVM, doc tests + appendix guard, dan
grep akhir permukaan aktif nol (sisa hit hanya historis di
changelog lama/arsip/rencana bertanggal dan sebutan penghapusan di
changelog ini).
