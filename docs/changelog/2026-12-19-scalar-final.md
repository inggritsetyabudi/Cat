# Char/String/Unit dan overflow final — 19 Des 2026

Final ratified design decision (PRD §22 butir 12–13): `Char` satu Unicode
scalar, `String` UTF-8 tak bisa diindeks bilangan, `Unit`/`()` nilai
penuh; overflow panic semua mode termasuk release, perilaku lain
eksplisit lewat `checked_*`/`wrapping_*`/`saturating_*`, cek keamanan
dipertahankan di release.

## Irisan ini

- `Unit` nilai tersimpan di frontend: binding (termasuk inferensi dari
  `()`), parameter, field shape, payload choice, elemen tuple,
  `Maybe[Unit]`/`Result[Unit, E]`, payload `Arena[Unit]`/`Pool[Unit, N]`,
  `ref Unit`, `static x: Unit = ()`, kesetaraan `==`/`!=` (konstan di
  kedua backend). Elemen koleksi `Vec[Unit]`/`Span[Unit]`/
  `Array[Unit, N]` tetap staged bernama mengikuti batas elemen butir 5,
  dan lowering `Unit` tersimpan tetap ditolak bernama di admission
  langsung (pelacakan frontend saja). `println(Unit)`, aritmetika dan
  perbandingan urutan `Unit` tetap error.
- Teks UTF-8: indeks bilangan atas `Str`/`String` dicabut total
  (sebelumnya `Str[0]` mengembalikan byte `UInt8` — perubahan
  permukaan yang disengaja) dan ditolak dengan diagnostik eksplisit
  yang menunjuk `scan byte over text` (byte `UInt8`), `text.byte_at(i)`
  (byte), dan view range byte `text[a..b]` pada `Str` (`String` lewat
  `as_str()`). Dua fixture lama dimigrasi ke `byte_at(0)`.
- Overflow operator panic semua mode di kedua backend (direct dan
  legacy): `+`, `-`, `*`, `/`, `%`, negasi, compound assignment, dan
  konversi `as` integer-ke-integer di luar rentang, termasuk
  `MIN / -1` yang sebelumnya membungkus; `MIN % -1` = 0 dan
  `checked_rem(MIN, -1)` = `Some(0)` (diratifikasi desain 19 Des 2026). Defect baru
  `claw.runtime.defect.integer_overflow` dengan pesan fatal yang
  menunjuk keluarga method eksplisit. Pelebaran cast yang aman dan
  literal ternegasi yang sudah diperiksa rentangnya tidak diguard;
  elisi cek terbukti aman belum dikerjakan dan biayanya belum diukur.
- Method eksplisit pada receiver integer (semua lebar + `USize`,
  literal default `Int32`): `checked_add/sub/mul/div/rem/neg`
  mengembalikan `Maybe[T]` (`None` saat overflow dan pembagi nol,
  must-use), `wrapping_*` melingkar (`MIN.wrapping_div(-1)` = `MIN`,
  remainder 0), `saturating_*` tertahan di batas. `wrapping_`/
  `saturating_` div/rem nol tetap panic. Receiver non-integer
  (Bool/Char/float/Str/String/Unit) ditolak bernama; varian shift
  (`checked_shl` dan sejenisnya) belum diputuskan dan tidak dibuat.
  Aritmetika `Char` tetap terbuka (butir 12).
- MIR/LIR menandai operasi bercek overflow `[overflow-check]` dan tag
  builtin `Int32.checked_add` dan sejenisnya; HIR membawa tipe
  `Unit`/`Maybe[T]`.

## Bukti

- Fixture `compiler/claw_tests/semantic/fixtures/scalar_final/`: 5 positif
  (termasuk migrasi dua fixture Unit lama yang kini sah) dan 12
  negatif, terpin di runner frontend beserta assertion HIR/MIR/LIR.
- `compiler/claw_tests/codegen/native/run_overflow_tests.py` (ctest
  `native-overflow`): program sukses exact (checked/wrapping/
  saturating termasuk `MIN / -1`, kesetaraan Unit, iterasi byte
  String) dan 12 kasus panic overflow exact, masing-masing di backend
  direct dan legacy, debug dan `--release`.
- Suite divisi diperbarui: `MIN / -1` kini trap overflow,
  `MIN % -1` = 0
  overflow exact, bukan wrapping sukses.
- Angka gate: build product dan no-LLVM 0 warning; frontend 621 counted cases;
  MIR golden 31 (15 diregenerasi, hanya suffix `[overflow-check]`);
  overflow runtime 4 sukses + 48 panic exact (direct+legacy,
  debug+release); divisi 702 sukses + 592 trap exact (sanitizer
  skip: runtime ASan/UBSan clang tidak tersedia sesudah reset VM);
  validator FEATURE-STATUS PASS (493 atom, 65 diterima).

Catatan rekonsiliasi 20 Des 2026: implementasi overflow poin 13
sudah masuk main lewat PR #54; irisan ini didedupe di atasnya
(semantik ratifikasi PR #54 dipertahankan, pesan fatal tutor dari
irisan scalar menjadi kanonik, guard cast Char dan kesetaraan
Unit ditambahkan ke kedua backend).
