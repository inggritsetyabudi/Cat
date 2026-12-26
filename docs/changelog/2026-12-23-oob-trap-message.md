# Pesan trap OOB bernama — 23 Des 2026

Di atas `d2004ef` (main #110). Dikerjakan lokal; saat catatan ditulis belum di-push.

## Masalah

Audit false-accept 96 probe: 11 probe indeks di luar batas
(Array/Vec/Span) berakhir `SIGILL` (`llvm.trap`) dengan stderr
kosong di debug dan release, sementara overflow integer,
bagi/modulo nol, dan shift di luar lebar sudah trap bernama
(`fatal: …` ke stderr lalu `abort()`). Berhenti sebelum akses tak
sah itu aman, tapi tidak bernama dan melanggar semangat
diagnostik bertutor (`docs/design/memory-safety-invariants.md`
§6 butir 5). Reproduksi di basis ini: Array/Vec/Span baca,
`span(1, 9)`, `replace`, dan range teks `text[0..5]` semuanya
rc=132 (SIGILL), stderr kosong, debug dan release.

## Yang berubah

- Runtime IR (`runtime_memory.cpp`) menambah fungsi defect
  bernama sekeluarga overflow/div0/shift, semuanya
  `fprintf(stderr, …)`, `fflush(stderr)`, `abort()`:
  - `claw.runtime.defect.index_out_of_bounds(index, length)` —
    `fatal: index out of bounds: index %llu is not within length
    %llu; the index must be smaller than the length.`
  - `claw.runtime.defect.span_out_of_bounds(start, end, length)` —
    `fatal: span range out of bounds: span(%llu, %llu) is not
    within length %llu; keep start <= end <= length, or use
    try_span(...) for a checked span.`
  - `claw.runtime.defect.slice_out_of_bounds(start, count,
    length)` untuk bounds-check LIR `slice` (belum ada permukaan
    publik `slice`).
  - `claw.runtime.defect.str_range_out_of_bounds(start, end,
    length)` — range teks `text[a..b]`; end yang dilaporkan
    adalah end eksklusif (inklusif `a..=b` melaporkan `b + 1`),
    juga untuk range negatif/terbalik dan ujung di luar batas
    UTF-8, dengan tutor `get(range)`.
  - `claw.runtime.defect.bounds` generik sebagai fallback blok
    defect tanpa nilai tersimpan, dan
    `claw.runtime.defect.unreachable_choice` untuk `pick` yang
    mencapai tidak ada kasus (invariant internal, dulu juga
    `llvm.trap` senyap). Tidak ada `llvm.trap` tersisa di
    backend/native.
- Builder: `index_address` (Array/Vec/Span/Str, baca/tulis/
  compound) memanggil defect indeks dari blok fail dengan indeks
  dan panjang yang sudah termaterialisasi untuk compare batas;
  `build_bounds_check` (`replace`/`span`/`slice`) menyimpan
  nilai itu di bawah label fail-nya dan blok defect LIR
  memanggil fungsi defect-nya (CFG LIR tidak berubah, admission
  tidak berubah); range teks memanggil defect range dari blok
  invalid-nya. Indeks wajib `USize` di sema, jadi format
  unsigned selalu benar.
- Biaya jalur sukses: nol instruksi tambahan. IR program sukses
  (indeks Vec dalam loop scan + indeks konstan) identik byte
  per byte kecuali blok fail (`call llvm.trap` menjadi
  `call claw.runtime.defect.index_out_of_bounds`) dan
  deklarasinya; compare dan branch batas yang sama. Harga
  statisnya ukuran binary: definisi defect runtime selalu
  tertaut seperti overflow/div0/shift, binary probe release
  20.512 → 21.936 byte (+1.424), debug 24.144 → 25.832
  (+1.688). Exit berubah SIGILL (132) menjadi SIGABRT (134),
  sama dengan trap bernama lain.
- Tes: `DEFECTS` di suite direct kini memaku stderr eksak +
  SIGABRT + stdout kosong di debug **dan** release untuk 21
  fixture (18 lama + `revise_span_range_reversed_oob`,
  `revise_vec_store_oob`, `revise_span_store_oob` baru);
  matriks default memeriksa stderr eksak yang sama; assertion
  IR backend fixed-array menunjuk panggilan defect bernama,
  bukan `llvm.trap`. Hitungan defect di TESTING/STATUS 18 → 21,
  dan §1/B1/§6.5 dokumen invariants diperbarui.
- Guard stack rekursi **tidak** dikerjakan di irisan ini:
  rekursi tak hingga tetap SIGSEGV tanpa pesan (terbukti rc=139
  debug+release). Tidak ada batas kedalaman/perilaku yang
  teratifikasi di PRD/dokumen, dan tiap bentuk guard butuh
  keputusan desain teratifikasi (lihat laporan irisan): batas kedalaman
  panggilan (angka? debug saja atau release juga? memutus
  rekursi sah yang dalam, tidak menjamin frame besar), probe
  stack-pointer per panggilan (margin? basis stack thread
  asing?), atau handler SIGSEGV+sigaltstack (klasifikasi
  overflow vs segfault lain, exit/re-raise, koeksistensi
  handler ASan/foreign). Mengarang salah satunya berarti
  mengarang semantik.

## Bukti

- Probe sebelum/sesudah per koleksi debug+release: Array indeks
  5/3, Vec 7/3, Span 4/2, `span(1, 9)`/3, `replace` 6/2, range
  teks `0..5`/3 — sebelum rc=132 stderr kosong, sesudah rc=134
  dengan pesan fatal berisi indeks/range dan panjang persis.
- 21 fixture defect × debug+release = 42 run stderr eksak
  SIGABRT (suite direct), matriks default stderr eksak yang
  sama.
- Build produk rc=0, 0 warning; frontend
  `[frontend/pass] 1005 counted cases`; backend IR rc=0
  (assertion fixed-array menunjuk defect bernama).
- Trap lama tidak berubah: overflow 4 success + 50 defect trap
  eksak, division 1042 success + 532 zero trap eksak di
  O0/O2/O3 dan ASan/UBSan/LSan, shift 1 success + 6 defect.
- Ctest produk 12/12: direct-integration (termasuk 42 run
  defect stderr eksak), default-matrix (21 defect stderr eksak
  + subset sanitizer target), direct-sweep, alloc-fault,
  overflow, composition, public-examples, native-object-api.
- Native runner shell rc=0 (180 baris pass, termasuk defect
  range teks dan OOB Array/Vec; satu kegagalan probe sanitizer
  transien saat load tinggi, lulus pada ulang).
- Doc tests rc=0 (83 tes FEATURE-STATUS, syntax appendix 194
  entri; teks assertion atom span di atoms.json mengikuti format
  runner baru).
- Relink sanitizer manual jalur defect (program IR + runtime IR
  di bawah ASan/UBSan/LSan SDK clang): defect Array/`span`/range
  teks mencetak pesan fatal yang sama lalu abort tanpa laporan
  sanitizer; program sukses bersih termasuk leak check.
