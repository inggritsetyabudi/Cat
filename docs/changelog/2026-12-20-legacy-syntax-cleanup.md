# Pembersihan sintaks legacy (keputusan desain teratifikasi 20 Des 2026)

Tanggal: 2026-12-20. Acuan: keputusan desain teratifikasi memindai dan membereskan
semua sintaks legacy, koreksi pengecualian `of`, PRD §22 butir 12,
slogan Fast/Safe/Simple.

## Yang dibersihkan

- Method posisi byte pada teks bukan bagian Cat: `Str.byte_at`,
  `Str.first_byte`, `Str.last_byte`, `Str.find_byte`,
  `Str.count_byte`, `Str.contains_byte` ditolak sema bernama
  (`error[CAT0006]`, hint `scan byte over text`, view range byte,
  `starts_with`/`ends_with`/`contains`). Alasan desain: method itu
  memaksa pemakai berpikir dalam byte, bertentangan Simple dan
  butir 12 (posisi byte bukan posisi karakter). Cabang lowering
  dibuang dari admission/builder direct, klasifikasi bounds LIR,
  dan emitter teks, termasuk cabang `Str.slice` teks yang sudah
  tidak terjangkau sema. Fixture positif ditulis ulang memakai
  `scan byte` dengan stdout exact yang sama di kedua backend;
  fixture defect `byte_at` menjadi fixture penolakan terpin.
- Nama internal legacy `look`/`edit` diganti kosakata desain
  `ref`/`ref mut`: string viewKind di frontend/semantic/ownership/
  IR/driver/backend, nama helper `addSizedRefMethods` dan sejenisnya,
  `canBorrowExprAsRefMut`, dan prefix teks tipe `look `/`edit ` tidak
  lagi diparse. Diagnostik pengguna tidak berubah (sudah `ref`/
  `ref mut` sebelumnya).
- Generic `of` dikecualikan oleh keputusan desain teratifikasi (20 Des 2026 10:16 WIB): masih
  boleh dipakai dengan pemakaian disesuaikan ke desain saat ini.
  Audit: tidak ada token/sintaks `of` di compiler dan fixture
  sumber; pemakaian nyata hanya render MIR golden
  (`Result of T, E`, representasi internal, dipertahankan) dan
  dokumen arsip historis. Suite tidak lagi memin `of` ditolak;
  heredoc disesuaikan ke bentuk generik berjalan `Box[T]`. Bentuk
  permukaan penyesuaian `of` adalah keputusan desain yang masih terbuka, tidak
  dikarang di irisan ini.
- Penamaan IR legacy `AIR`/`OIR` di dokumen aktif diganti
  `HIR`/`MIR` (ARCHITECTURE.md termasuk diagram dan path
  `hir.h`/`mir.h` yang benar, FEATURE-STATUS, PRD); nama field
  layout `slot`/`slots` menjadi `index`/`elements` dan diagnostik
  "slot count" menjadi "capacity"; registrasi ganda
  `span`/`try_span` di LIR dibuang.
- Kebocoran lama yang terbuka oleh penulisan ulang fixture:
  `scan` atas view temporary (`String.from("abc").as_str()`) dan
  atas iterable owned temporary (`vec[...]`) tidak men-drop
  pemilik temporary-nya (ASan/LSan leak 3 byte). MIR kini
  men-drop temporary scan di blok exit, pada `return` dari badan
  scan, dan pada jalur fail try; fixture
  `revise_scan_temporary_owner` mengunci stdout exact kedua
  backend.
- Istilah legacy lain (`realm`, `hold`, `slot`, `give`, `when`,
  `otherwise`, `Rune`, `air`, `oir`, `Bits`, `lift`) terkonfirmasi
  scan mekanis tidak hidup sebagai sintaks: nol keyword lexer,
  nol pemakaian positif fixture; penolakan heredoc yang sudah ada
  tetap terpin. Nama-nama itu tetap Identifier biasa (mis. `edit`
  dan `give` sebagai identifier fixture positif), bukan kata
  terlarang lexer.

## Bukti gate

Build produk rc=0 0 warning; build no-LLVM rc=0 0 warning,
ctest no-LLVM 3/3; ctest produk 12/12 satu invokasi (287 dtk,
termasuk sweep/matrix/PATH-spy di dalam suite-nya); run_all
produk rc=0, 18 suite, frontend 713 counted cases, 20 baris
asan/ubsan/lsan pass termasuk fixture temporary; validator G2
FEATURE-STATUS PASS. Catatan jujur: gate lokal dijalankan dengan
clang 23 SDK LLVM karena reset VM menghapus clang 18 apt dan
replay apt belum selesai; gate resmi clang 18 adalah CI Linux.

## Batas jujur

- Permukaan byte eksplisit yang tersisa: `scan byte over text`
  (menghasilkan `UInt8`) dan view range byte `Str[a..b]`/
  `get(range)`. Keduanya dinyatakan terang-terangan di PRD butir
  12; menghapusnya adalah keputusan desain terpisah, tidak
  dilakukan diam-diam di irisan ini. View bytes khusus untuk kerja
  biner/protokol tidak dikarang.
- Iterasi scalar yang menghasilkan `Char` belum diputuskan dan
  belum ada; hint penolakan byte menunjuk `scan byte` yang ada.
- Dokumen arsip (`docs/archive/`, `docs/design/archive/`, changelog
  lama, rencana bertanggal) tetap historis dan tidak ditulis ulang.
- Vonis kesiapan lowering produksi tidak berubah: belum siap
  sempurna.
