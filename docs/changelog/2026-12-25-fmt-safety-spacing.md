# fmt aman: validasi parse, traversal bersih, spacing rapi — 25 Des 2026

Temuan audit adversarial CLI (basis integration batch 27): `claw fmt`
melaporkan sukses pada sumber tidak valid sambil tetap menulisnya,
memformat pohon `target/` dan folder tersembunyi, dan hanya
merapikan indentasi (`fn main( )->int32{`, `val x=1`,
`println( x )` lolos apa adanya). Ketiganya terbukti ulang sebelum
irisan ini, lalu diperbaiki di akarnya.

## Yang berubah

- Formatter pindah dari `main.cpp` ke modul driver sendiri:
  `driver_fmt.cpp` (shell keamanan) dan `driver_fmt_format.cpp`
  (mesin format). `main.cpp` tinggal mendelegasikan.
- Setiap berkas divalidasi parse sebelum ada yang ditulis, dan
  hasil format di-parse ulang sebelum ditulis. Sumber tidak valid
  adalah error Inggris berkode (`error[CAT0002]` dan kawan-kawan,
  span sama seperti `check`), keluar nonzero, dan tidak ada berkas
  yang berubah — semua-atau-tidak-sama-sekali per pemanggilan,
  termasuk mode `--check`. Penulisan atomik lewat berkas sementara
  + rename dengan izin berkas dipertahankan; symlink yang disebut
  eksplisit ditulis tembus agar tautannya utuh.
- Traversal folder melewati `target/`, `build/`, folder dan berkas
  tersembunyi, dan symlink, di kedalaman mana pun. Folder yang
  tidak terbaca adalah error jujur, bukan lewatan diam-diam.
  Berkas/folder yang disebut eksplisit diformat apa adanya,
  termasuk di dalam `target/`.
- Spacing antar-token dirapikan mengikuti gaya dominan fixture:
  `fn main() -> int32 {`, `val x = 1`, `println(x)`, `vec[int32]`,
  `Point { x: 1 }`, `0..10`, `|x| x * 2`, `a | b`,
  `import src.lib.{ a, b }`. Indentasi 4 spasi per level kurung
  kurawal/biasa/siku plus satu level continuation di luar kurung;
  baris kosong ganda diringkas; CRLF menjadi LF; tepat satu newline
  akhir. Hanya whitespace antar-token yang berubah: isi
  string/char/f-string (termasuk interpolasi) dan komentar —
  termasuk interior komentar blok multi-baris — dipertahankan
  byte-per-byte, nama builtin tetap bentuk kecil, dan nama import
  mempertahankan kapitalnya persis. Batasan jujur: pemenggalan
  baris karya penulis dipertahankan (bukan formatter AST penuh),
  jadi pernyataan sebaris tetap sebaris.
- Dokumentasi diselaraskan: tabel command di
  `docs/getting_started/CLI.md` dan
  `compiler/claw_tools/formatter/README.md` tidak lagi menyebut
  fmt brace-indent saja.

## Bukti

- Probe sebelum (binary basis, kode fmt identik): berkas
  `val x = ;` keluar 0, `Formatted 1 file`, dan `Int32` tetap
  ditulis menjadi `int32`; folder proyek memformat 4 berkas
  termasuk `target/debug/` dan `.hidden/`; spacing jelek lolos.
- Probe sesudah: berkas yang sama keluar 1 dengan
  `error[CAT0002]` + `no files were changed` dan byte-identik;
  traversal proyek yang sama memformat tepat 1 berkas sumber;
  `fn main( )->int32{` menjadi `fn main() -> int32 {` dengan isi
  terindentasi dan `--check` berikutnya bersih.
- Stress salinan 1.542 berkas `.cat` fixture semantic/native/
  contoh: 1.343 terformat, 133 valid tak berubah, 66 tidak valid
  byte-identik, 0 penolakan formatter-bug, 0 tidak idempoten.
- Fixture harness CLI baru di `run_cli_status_tests.sh`: invalid
  (tulis + `--check`) byte-identik berkode, satu berkas invalid
  memblokir seluruh proyek, traversal melewati
  `target/`/`build/`/hidden/symlink, berkas eksplisit di `target/`
  tetap diformat, folder kosong, spacing eksak + idempoten +
  lolos `check`, interior komentar blok utuh, kapital import utuh,
  CRLF menjadi LF.
- Gate lokal (basis `01a75566`, SDK LLVM 23.1.3, clang++ SDK,
  Release, Unix Makefiles karena ninja/clang sistem hilang sesudah
  VM reset): build semua target rc=0, 0 warning; CLI status tests
  penuh lolos (`All CLI status tests passed.`); frontend 1.289
  kasus terhitung lolos; ctest 15/15 lolos (162,01 dtk; jalan
  pertama 13/15 + 2 Not Run karena target tes belum dibuild,
  diulang penuh sesudah build semua target).
  Ledger G2 tidak berubah: atom fmt roadmap tetap `[diusulkan]`
  sampai diratifikasi; irisan ini menutup perilaku berbahaya,
  bukan mengklaim ratifikasi desain fmt.
