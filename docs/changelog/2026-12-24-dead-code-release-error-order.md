# Dead code release tidak lagi menutupi error sema — 24 Des 2026

Kebijakan dead code teratifikasi (19 Des) tidak berubah: `CAT0301`
warning amber di check/debug, `error[CAT0301]` di
`build --release` sampai diperbaiki. Yang diperbaiki hanya
penutupan errornya di driver, di atas main `d7e21e1` (PR #127).

## Probe sebelum perubahan (basis `d7e21e1`)

Matriks program berisi fungsi tak terpakai, dijalankan
`check` / `build` / `build --release`:

- Dead code saja: check rc 0 + `warning[CAT0301]`; build debug
  rc 0 + warning + Completed; release rc 1 +
  `error[CAT0301]` + ringkasan `error[CAT0008]`, tanpa artefak.
  Benar.
- Dead + error tipe (`val n: Int32 = "not a number"`): check dan
  build debug menampilkan keduanya (warning dulu, lalu
  `error[CAT0101]`), rc 1. Release hanya menampilkan
  `error[CAT0301]` + `CAT0008` — error tipe hilang total.
- Dead + konflik borrow: sama; `error[CAT0202]: Cannot create
  ref mut view of \`x\` while \`x\` is still borrowed.` hilang di
  release.
- Dead di modul impor (`unused_in_lib` di `src/lib.cat`) + error
  tipe di `main.cat`: release hanya `CAT0301` modul impor;
  error `main.cat` hilang.
- Tiga dead (dua fungsi + satu variabel) + dua error tipe:
  release hanya tiga `CAT0301` + `CAT0008`; kedua `CAT0101`
  hilang.
- Dead + escape borrow temporary yang hanya ditangkap gerbang
  MIR (`part = Some(make().view())`, `CAT0202`): hilang juga di
  release.

Akar masalah: `compiler/claw_driver/main.cpp` mempromosikan
warning proyek menjadi error dan `return 1` segera sesudah
`collectProjectWarnings`, sebelum validasi entry, analisis
semantik, ownership, gerbang MIR, dan admission berjalan. Jadi
warning apa pun (dead code termasuk) menelan semua error tahap
berikutnya khusus di release; di check/debug warning dicetak
lebih dulu sehingga urutannya pun warning-sebelum-error.

## Perubahan

Satu berkas, `compiler/claw_driver/main.cpp`; kebijakan
dead code, teks diagnostik, dan kode tidak berubah:

- Warning proyek dikumpulkan sekali sesudah project dimuat,
  lalu diemisikan tepat sekali (`emitProjectWarnings`) sesudah
  diagnostik utama: di blok catch sesudah error tahap
  (entry/sema/ownership/MIR/admission) dicetak, atau tepat
  sebelum keluaran sukses (`Check passed`, Completed, teks
  HIR/MIR/LIR/LLVM, validate) bila tidak ada error.
- Urutan deterministik di semua mode: error tahap dulu (berkode,
  span, tutor), lalu warning proyek — di release terpromosi
  `error[CAT0301]` dengan ringkasan `error[CAT0008]` paling
  akhir; di check/debug tetap `warning[CAT0301]`. Tidak ada
  duplikasi (emitter sekali-jalan), exit code tidak berubah:
  dead saja check/debug rc 0, release rc 1 tanpa artefak;
  dead + error rc 1 di semua mode.
- Gate release kini di cabang build sesudah validasi yang sama
  dengan yang dilakukan `buildNativeExecutable` sebelum
  menyentuh artefak: lowering LIR (gerbang MIR di dalamnya) +
  admission native, dengan kata-kata batas subset yang sama.
  Program yang lolos semua tahap itu baru ditolak karena
  warning-nya saja; program yang gagal tahap mana pun
  melaporkan error tahap itu dulu, lalu `CAT0301` terpromosi.

Catatan jujur: warning semantik per-unit (bukan warning proyek)
tetap dicetak saat analisis unit berjalan dan tidak ikut
terpromosi di release — perilaku lama, di luar cakupan slice
ini. Error sema unit pertama tetap menghentikan unit berikutnya
(perilaku pipeline lama); yang ditutup irisan ini hanya
penutupan oleh dead code/warning proyek.

## Bukti

Matriks probe yang sama sesudah perubahan: dead saja identik
dengan sebelum; dead + tipe/borrow/MIR/impor/banyak di release
kini `error[CAT0101]`/`error[CAT0202]` dulu (span + tutor utuh),
lalu `error[CAT0301]` tiap dead tepat sekali, lalu `CAT0008`,
rc 1, tanpa artefak; check/build debug urutan sama dengan
`warning[CAT0301]`.

Regresi terpaku di `run_build_ux_tests.py`
(`run_dead_code_error_order_tests`): dead+tipe di
check/build/release, dead+borrow dan dead+MIR di release,
dead modul impor + error main (path `lib.cat:1:4`), tiga dead +
dua error tipe, dan dead saja lolos check rc 0 — semuanya
menegaskan teks persis, tepat sekali, dan urutannya.

Gate (clang SDK LLVM 23.1.3 + ninja lokal, Release): build
produk rc 0, 0 warning compiler; `run_build_ux_tests.py`,
`run_cli_status_tests.sh` (termasuk PTY amber CAT0301 +
Running), dan `run_diagnostic_format_tests.sh` lulus; ctest
`diagnostic-quality` + `syntax-form-inventory` +
`frontend-inventory-audit` 3/3; frontend suite 1142 counted
cases lulus; `main.cpp` lolos `-fsyntax-only -Wall -Wextra`
tanpa `CLAW_ENABLE_LLVM_OBJECT` (jalur varian frontend-only).
