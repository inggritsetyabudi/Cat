# Pematangan Cat — 15 Desember 2026 (lokal)

Arahan desain: matangkan semuanya yang sudah ada, native compiled tanpa
clang, semantik berperilaku sesuai spec. Tanpa fitur baru, tanpa
push/PR/merge. Audit dokumen + kode (19 temuan K1–K19) dibuktikan dulu
dengan fixture probe RED di kedua backend sebelum diperbaiki.

## Probe RED yang terbukti

- **K14 (silent-wrong, kedua backend):** mutasi lewat binding lokal
  `ref mut Meter` hilang ke salinan; pemilik tetap `1`, bukan `9`.
  Parameter `ref mut` shape benar; tuple/array/scalar `ref mut` sudah
  ditolak sema.
- **K15 (silent-wrong, jalur teks):** `static limit: Int64 = 42`
  mencetak `0` di `--native-backend=clang`; default menolak admission.
  `static Char` ternyata benar di kedua backend.
- **K12:** `Span[Int32] == Span[Int32]` lolos check, ditolak admission,
  dan di jalur teks membandingkan byte dengan panjang elemen.
- **K11/K8:** `false < true` jalan di kedua backend; `String == String`
  dan `shape == shape` lolos check lalu gagal backend/IR invalid.
- **K10:** `scan` atas `Maybe[Int32]` dan `Int32` lolos check, gagal
  kedua backend.
- **K13:** aritmetika Char jalan di kedua backend (`'A' + 1` → 66),
  termasuk hasil yang bisa bukan scalar Unicode valid.
- **K4:** binding `Unit` lolos check, ditolak admission, IR invalid di
  jalur teks (`alloca void`).
- **K16 bersih pada probe:** field assign `Box[String]` generik benar
  di kedua backend. Intern string bersih dari kode.

## Perbaikan

- **K14:** object borrow lokal menyimpan alamat pemilik (slot `ptr`) di
  builder direct dan emitter teks, bukan salinan nilai; mutasi
  `ref mut` lokal mencapai pemilik (fixture
  `revise_maturity_ref_mut_local.cat`, stdout exact kedua backend).
  Field store lewat parameter `ref mut` non-shape/choice ditolak
  admission karena akan menulis salinan spill.
- **K15/K9:** `static` semua lebar integer + USize materialisasi exact
  di kedua backend, initializer literal negatif diterima, fallback
  konstanta `0` di emitter teks dihapus (throw bernama), tipe static
  di luar whitelist skalar ditolak sema ber-span
  (`revise_maturity_static_widths.cat`).
- **K10:** whitelist `scan` di sema: Range, `Array[Int32/UInt8, N]`,
  `Span[Int32/UInt8]`, `Str`. Lainnya ditolak ber-span.
- **K11/K12:** whitelist perbandingan di sema: skalar numerik + Char
  semua operator; Bool/Str hanya `==`/`!=`; agregat/String/Span/Unit/
  koleksi ditolak ber-span. Method operator `equal`/`compare` wajib
  mengembalikan Bool.
- **K13:** aritmetika Char (biner, unary `-` non-literal, compound)
  ditolak sema ber-span. **Eskalasi keputusan desain:** apakah aritmetika Char
  memang diinginkan; bila ya, perlu desain cek scalar hasil, bukan
  wrap diam-diam.
- **K4:** Unit tersimpan (binding, parameter, field shape, payload
  choice, elemen tuple/generic, borrow) ditolak sema ber-span; Unit
  hanya tipe return. **Eskalasi keputusan desain:** Unit sebagai nilai penuh
  (materialisasi `[0 x i8]`) adalah keputusan semantik, bukan
  pematangan diam-diam.
- **K2/K6:** syarat params `Array.span()` diperbaiki (Array punya 2
  argumen tipe) dan lowering `Array.span()` diimplementasikan di
  kedua backend + admission: Span dari Array tetap yang dipinjam,
  dieksekusi lewat `main` (`revise_maturity_array_span.cat`).
  Mengembalikan Span dari Array lokal ditolak (Span adalah borrowed
  view; sumber harus parameter), koersi implisit Array→Span tetap
  tidak ada, slicing range ke Span tetap belum ada. `Vec.span()` dan
  method koleksi lain tetap ditolak bernama di admission.
- **K1:** diagnostik admission tidak lagi menyarankan rerun clang
  sebagai jalan keluar; teksnya menyatakan jalur legacy bukan fallback
  batas admission dan bisa menolak program yang sama. Penolakan
  kategori utama kini terjadi di sema ber-span sumber. Admission
  sendiri belum membawa span sumber (LIR tidak menyimpan span) —
  dinyatakan jujur, bukan diklaim selesai.
- **K2/K3/K5/K6/K7:** penolakan admission menyebut batas staged-nya:
  Float128 v0.4, koleksi tanpa lowering native, batas elemen Span,
  handle raw/foreign. Koleksi/Float128/foreign penuh tidak
  diimplementasikan (fitur baru, keputusan desain teratifikasi).
- **K8:** emitter teks menolak tipe argumen/return external di luar
  skalar aman yang sama dengan admission (Bool `i1` vs `_Bool` `i8`
  tidak lagi diemit). Konflik `foreign c` PRD vs kontrak `claw.toml`
  legacy tetap eskalasi lama, tidak dikarang.
- **K19:** runtime C legacy arena disamakan dengan runtime IR: cek
  overflow header+request, fit `padding+size`, dan grow
  `size+alignment`, semuanya fatal dengan pesan yang sama.
- **K18:** divergensi direct vs teks dinyatakan di `docs/STATUS.md`
  (teks masih me-lowering beberapa bentuk yang admission default
  tolak, mis. indeks `Span[Float64]`, `Vec.len` parameter; default
  adalah batas terbukti).
- Fixture mati `test_implements.cat` (tidak dijalankan runner mana
  pun, invalid oleh aturan borrowed-field) dihapus.

## REF-FAIL sweep

Sweep direct sesudah pematangan: **MATCH=96 REJECTED=0 REF-FAIL=9
MISMATCH=0 total=105** (sebelumnya 93/0/10/0 dari 103; tiga fixture
pematangan baru MATCH, fixture mati dihapus). Sembilan REF-FAIL:
tiga builtin terdaftar sema tanpa lowering yang ditolak bernama di
admission (`Str.find_byte`, `String.has_capacity`, `Span.slice`),
tiga penolakan semantik/parser sesuai spec (overflow literal float,
borrowed field shape normal, `ref mut[s]`), satu batas koersi
Array→Span yang dipin fixture, dan dua fixture tanpa `main` milik
harness lain (division paths, operator index compound). Nol bug
semantik diam-diam di daftar itu.

## Gate

Teramati lokal 15 Des 2026 (log berurutan di direktori kerja
pematangan, bukan di repo): build produk segar nol warning
(`claw` 66.260.880 B), build tanpa-LLVM nol warning, frontend 409
kasus, `run_all` 16/16 suite, ctest produk 5/5 termasuk sweep
MATCH=96 REJECTED=0 REF-FAIL=9 MISMATCH=0 total=105, sanitizer produk
(ASan/UBSan/LSan pada kode Cat sendiri; arsip statis LLVM/LLD
prabuilt tidak terinstrumentasi; simbol `__asan`/`__ubsan` terverifikasi
ada di binary) ctest 4/4 di luar sweep, default tanpa flag dengan
PATH-spy clang/clang++ kosong. File `claw/src` terbesar 893 baris
(<900). Belum teramati: CI runner GitHub untuk head ini, Windows/
macOS/AArch64 produk.
