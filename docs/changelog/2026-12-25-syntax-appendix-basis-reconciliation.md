# Rekonsiliasi header lampiran sintaks ke basis batch integrasi 23+bare-case — 25 Des 2026

Slice dokumentasi di atas `1d6a88a` (bare-case elemen literal
koleksi, di atas batch integrasi 23): header
`docs/language/syntax-appendix.md` masih menyebut basis PR #121
(`941f1e1`) padahal isi entrinya sudah sampai batch integrasi 23 +
bare-case, dan paragraf hitungannya masih menyebut rantai basis
lama. Tidak ada perubahan semantik, entri, status, atau hitungan:
total tetap 191 entri (121N/6C/62R/2?) sebelum dan sesudah.

## Yang disamakan

- Header Basis, paragraf hitungan, dan catatan dua `?` kini
  menyebut basis `1d6a88a`; definisi singkatan sumber dilengkapi
  CL24/CL25 (CL24 sebelumnya dipakai tiga entri tanpa definisi).
- Ledger G2 dihitung ulang mekanis dari kolom Label pada basis
  ini: 509 ID = 101 `[diterima compiler]` / 284 `[diputuskan]` /
  124 `[diusulkan]`, sama dengan ringkasan ledger (ringkasan itu
  tetap menyebut gate Set/Map/Queue 24 Des 2026 sebagai kapan
  hitungan terakhir berubah; itu masih benar dan tidak diubah).
- Dokumen lain di luar changelog historis tidak mengutip
  hitungan lampiran (grep di `docs/`/`spec/`/`README.md`), jadi
  tidak ada kutipan basi lain; changelog bertanggal adalah
  catatan saat itu dan tidak ditulis ulang.

## Probe ulang entri `?`/`C` (binary basis `1d6a88a`)

- Dua `?` tetap `?`: baca field non-`share` `view shape` hasil
  factory lintas modul tetap lolos `claw check` (kontras field
  non-`share` shape biasa ditolak `CAT0110`); `val of = 41` tetap
  lolos dan bentuk generic `of` tetap parse error generik
  `CAT0002`. Ratifikasi keduanya tetap keputusan desain teratifikasi.
- Enam `C` tetap `C`: deklarasi `contract` (dispatch native
  exact, MIR hanya tag `contract=`), doc comment `///`
  (`claw doc` Markdown), `Send`/`Sync` turunan (bound lolos,
  implementasi manual ditolak `CAT0109`), gerbang MIR (cek kedua,
  residual untracked sama menurut STATUS), `@test` (runner belum
  ada, `claw test` perintah tak dikenal), `@deprecated` (warning
  `CAT0118` di call site). Dua redaksi entri disamakan ke bukti
  probe tanpa mengubah status: tag `contract=` di MIR, dan
  konflik borrow hasil call closure fixture terpin yang kini
  ditolak `claw check` berkode aktual `CAT0201` (redaksi lama
  menyebut `CAT0202` di gerbang MIR saja).

## Checker anti-basi

`check_syntax_appendix.py` sebelumnya hanya memeriksa format
baris Basis, jadi header basi lolos. Kini: sebutan basis sebelum
bagian Delta wajib sama dengan baris Basis; bila riwayat git
tersedia dan objek basis ada di dalamnya, basis wajib leluhur
HEAD dan setiap commit first-parent sesudah basis yang menyentuh
lampiran — termasuk edit belum ter-commit — wajib mengubah baris
Basis di commit yang sama (slice yang mengubah entri menaikkan
basis ke basis slice-nya). Checkout dangkal CI (fetch-depth 1)
melewati bagian git. Atas file sebelum rekonsiliasi, checker baru
gagal persis pada kebasiannya: sebutan basis hitungan lama beda
dari header, dan tujuh commit sesudah basis lama menyentuh
lampiran tanpa mengubah baris Basis.

## Gate

Appendix checker hijau (191 entri, 121/6/62/2); doc tests hijau
(83 tes unittest OK + appendix checker + diagnostic codes + PRD
doc-test COMPLETE, langkah terakhir dengan `CLAW_EXE` binary
basis `1d6a88a`) dan frontend suite hijau (1180 counted cases,
binary basis yang sama) karena checker-nya berubah. Batas jujur: checker tidak
memverifikasi status entri terhadap compiler — itu tetap tugas
review terhadap STATUS/changelog, dan bagian git-nya tidak aktif
di checkout dangkal CI.
