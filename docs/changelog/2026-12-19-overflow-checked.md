# Overflow panic semua mode + aritmetika eksplisit (keputusan final poin 13)

Tanggal: 2026-12-19. Acuan: PRD §22 butir 13 (keputusan desain final teratifikasi
19 Des 2026), menggantikan kebijakan lama debug-defect/release-wrap
(§6/§18/§19/§20).

## Yang berubah

- Operator integer biasa `+ - *`, negasi, compound assignment, dan
  cast `as` yang hasilnya di luar rentang tipe tujuan kini defect
  runtime `claw.runtime.defect.integer_overflow` dengan pesan
  `fatal: integer overflow; the result is outside the range of the
  integer type.` — di semua mode, termasuk `--release`. Tidak ada
  saklar per mode.
- `MIN / -1` adalah overflow dan defect; `MIN % -1` tepat 0 (dalam
  rentang) dan tetap menghasilkan 0. Pembagian/remainder dengan nol
  tetap defect pembagi-nol yang sudah ada.
- Cast `as` antar-integer diperiksa ke segala arah: penyempitan,
  perubahan tanda lebar-sama, dan negatif signed ke unsigned yang
  lebih lebar semuanya defect bila di luar rentang. Cast yang terbukti
  muat tidak dicek. Cast float→integer tetap saturasi (NaN menjadi 0)
  dan float mengikuti IEEE 754 tanpa panic.
- Keluarga method eksplisit untuk 11 tipe integer
  (`Int8`..`Int128`, `UInt8`..`UInt128`, `USize`):
  `checked_add/sub/mul/div/rem/neg` mengembalikan `Maybe[T]`
  (`None` pada overflow atau pembagi nol; `checked_rem(MIN, -1)` =
  `Some(0)`), `wrapping_*` melingkar, `saturating_*` tertahan di
  batas. `wrapping_*`/`saturating_*` div/rem dengan nol tetap defect
  pembagi-nol; `saturating_div(MIN, -1)` = `MAX`.
- Kedua backend identik: default `llvm-direct-lld` (runtime IR) dan
  legacy `--native-backend=clang` (emitter teks yang sama + simbol
  defect baru di runtime C; paritas perilaku, bukan fitur C baru).
- Fixture `revise_cast_literal.cat` tidak lagi mengharapkan truncate
  (`300 as UInt8`, `-1 as UInt32` kini defect); runner pembagian
  mengharapkan trap overflow untuk `MIN / -1`.

## Batas jujur

- `x.to[T]()` (§20 butir 2) belum terimplementasi.
- Elisi cek yang terbukti aman hanya dilakukan optimizer LLVM; belum
  ada representasi proven-safe di MIR/LIR.
- Receiver `ref T`/`ref mut T` untuk method eksplisit ditolak sema;
  receiver literal tanpa suffix juga ditolak.
- Biaya cek overflow belum diukur.
- Overflow ekspresi konstanta tidak di-fold compile-time: ia panic
  runtime saat dieksekusi, konsisten dengan preseden pembagi nol.

## Bukti

- `compiler/claw_tests/codegen/native/run_overflow_tests.py`: 3 run valid exact,
  56 trap defect (14 bentuk × legacy/default × debug/`--release`).
- `run_division_by_zero_tests.py`: matriks lebar penuh, `MIN / -1`
  trap overflow, `MIN % -1` = 0.
- Frontend 605 kasus terhitung, termasuk fixture method eksplisit
  positif dan penolakan receiver float / argumen salah tipe.
- Label `G2-PRD-22-OVERFLOW` naik ke `[diterima compiler]` untuk
  irisan ini saja; bukan klaim bebas bug atau kesiapan lowering
  produksi.
