# Span range views span(a, b) / try_span(a, b) (keputusan final poin 4)

Tanggal: 2026-12-20. Acuan: PRD §22 butir 4 (keputusan desain final teratifikasi
19 Des 2026). Indexing range koleksi untuk Span tetap superseded;
view range byte `Str` tidak berubah.

## Yang berubah

- `x.span(a, b)` membuat `Span[T]` half-open `[a, b)` atas `Array`
  dan `Vec`, berdampingan dengan `x.span()` seluruh pemilik yang
  sudah ada. Pemilihan bentuk lewat arity: lookup signature method
  kini arity-aware. `span` dengan arity lain tetap error arity.
- `x.try_span(a, b)` mengembalikan `Maybe[Span[T]]`: `Some` bila
  `a <= b <= len`, `None` bila terbalik atau di luar rentang, tidak
  pernah trap. Range kosong `span(len, len)`/`try_span(0, 0)` sah.
- `span(a, b)` di luar rentang trap di semua mode termasuk
  `--release`, lewat instruksi bounds-check LIR yang sama dengan
  cek batas indeks (`llvm.trap` diam, tanpa pesan). Ini pilihan
  maintainer demi konsistensi dan paritas legacy, belum
  diratifikasi terpisah.
- `Maybe[Span[T]]` adalah borrow carrier: pemilik tidak boleh
  berubah ukuran selama Maybe hidup (`push`/`pop`/`try_push`
  ditolak `CAT0202`), tidak boleh lolos dari scope pemilik, dan
  bisa ditulis sebagai tipe deklarasi/return dari parameter `ref`.
  `pick` langsung atas hasil `try_span` sah seperti `try_alloc`.
- Span dari pinjaman bersama hanya-baca; dari pinjaman eksklusif
  (`ref mut`) boleh menulis dan tulisannya sampai ke pemilik.
  `Span.span` sub-span tidak diratifikasi dan tetap ditolak
  bernama sebagai method tidak dikenal.
- Kedua backend identik: default `llvm-direct-lld` (admission +
  builder) dan legacy `--native-backend=clang` (text emitter).
  LIR safety arity-aware: `span(a, b)` `[bounds-check]`,
  `span()`/`try_span` proven-safe.

## Batas jujur

- Elemen masih plain scalar dan `Id[T]`; elemen bebas menunggu
  butir 5. Borrow dataflow penuh belum ada (leksikal + MIR parsial
  adalah implementasi hari ini). Copy Span saat masih hidup tetap
  ditolak semantik lama, jadi Span writable dari `try_span` tidak
  bisa di-copy ke binding `var`; jalur writable teruji lewat
  `span(a, b)` dari `ref mut`. Elisi cek batas terbukti-aman hanya
  dari optimizer LLVM.

## Bukti

- Fixture native `revise_span_range.cat` (stdout exact 12 baris),
  `revise_span_range_mutable.cat`, trap `revise_span_range_oob.cat`
  debug dan release; terdaftar di direct suite, matrix default,
  dan legacy native runner.
- Fixture negatif frontend: push saat Maybe hidup, push di cabang
  pick, escape return, mutasi span bersama, arity, sub-span.
- Sesudah digabung ke branch rekonsiliasi keputusan final
  (2026-12-20): build produk LLVM 23.1.3 dan no-LLVM 0 warning,
  frontend 710 counted cases, ctest produk 12/12, ctest no-LLVM
  3/3, matrix default 26 baris/75 run exact/13 trap/30 penolakan
  terpin/8 sanitizer dengan PATH-spy clang kosong, direct sweep
  MATCH=119 REJECTED=0 MISMATCH=0, doc tests FEATURE-STATUS
  PASS. Fixture penolakan lama `revise_span_range_rejected.cat`
  diganti `revise_replace_rejected.cat` karena span terbatas
  kini jalan native dan `replace` yang masih staged.
- `G2-PRD-22-SPAN` tetap `[diterima compiler]` dengan cakupan
  naik dari pelacakan frontend ke lowering native; ledger
  rekonsiliasi 74/297/124 dari 495 ID tidak berubah hitungan.
