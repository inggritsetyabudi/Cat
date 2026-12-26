# MIR move/borrow gate — 19 Desember 2026 (lokal)

Slice MIR kedua sesudah CFG + validasi struktural + dataflow drop
(18 Des): move-state dan borrow-conflict kini dicek di MIR sebagai
gate pipeline di batas MIR -> LIR, sesuai kontrak pembagian
pemeriksaan ownership (diagnostik sederhana di semantic/HIR,
pemeriksaan CFG/dataflow utama di MIR, tanpa istilah lifetime di
pesan pemakai).

## Yang sekarang dicek di MIR

- Operand MIR membawa penanda kategori tempat (`MirPlaceKind`:
  plain/owned/`ref`/`ref mut`/carrier) dan pemakaian eksplisit
  (`MirUseKind` untuk `ref`/`ref mut`), di-stamp saat lowering dari
  tipe teresolusi. Carrier (`Span`, `Maybe[ref Str]`, view shape
  scoped) menyalin tanpa mem-move pemilik. Hasil call yang
  mengembalikan borrow di-stamp sumber argumen/receiver-nya.
- Klasifikasi operand per instruksi (`analysis/mir_uses`): posisi
  konsumtif (init binding, nilai store, return, payload choice)
  mem-move tempat owned; argumen call mengikuti kategori parameter
  callee bila callee teresolusi di dalam program; discard, kondisi
  branch, operand unary/binary, objek field/index, dan scrutinee
  pick/try/scan adalah baca.
- Dataflow keadaan move (`analysis/move_analysis`): keadaan may
  {Uninitialized, Live, Moved, Dropped} per binding di atas CFG
  (cabang, back-edge loop, edge pick/scan/try). Temuan definite:
  use-after-move, drop-after-move. Temuan "maybe" hanya catatan.
- Borrow check berbasis liveness (`analysis/borrow_check`): binding
  borrow mencatat pemilik root + borrow induk; konflik definite
  bila pemilik diubah/di-move/di-drop/didefinisi ulang selagi
  borrow masih akan dipakai, borrow `ref mut` kedua atau borrow
  bersama selagi `ref mut` hidup, dan dua hal itu dalam satu call.
  Mutasi lewat borrow itu sendiri/reborrow di bawahnya dikecualikan;
  baca biasa pemilik selagi borrow hidup bukan konflik.
- Laporan `claw mir-check` menambah `moves`, `untracked-call-args`,
  `tracked-borrows`, `untracked-borrow-bindings` supaya cakupan yang
  tidak terlacak tidak pernah diklaim diam-diam.

## Batas jujur (bukan ownership MIR penuh)

- Checker utama yang lexical dengan diagnostik tutor tetap di
  `compiler/ownership` (AST/sema) dan lebih ketat: ia menolak borrow
  kedua selagi yang pertama masih dalam scope walau tidak dipakai
  lagi. Gate MIR membuktikan properti level-liveness; temuan
  definite di MIR adalah bug compiler, bukan error pemakai baru.
- Argumen call ke callee builtin/foreign/tidak teresolusi tidak
  diinfer move-nya (dihitung untracked). Konsumsi scrutinee
  pick/try/scan tidak diinfer. Provenance borrow yang tidak bisa
  diikuti (call pengembali borrow tanpa stamp sumber, cabang yang
  menggabung pemilik berbeda, borrow Arena/Str dari builtin)
  dihitung untracked. Presisi path field tidak dilacak di MIR:
  borrow field berbeda dari pemilik sama berbagi root, sedangkan
  checker AST melacak access path. Lifetime analysis tetap staged.
- Move kondisional short-circuit (`true or consume(x)`) menghasilkan
  catatan maybe-* di join; itu latar yang diharapkan.

## Bukti

- Unit test hand-built MIR (`ctest mir-analysis`, kedua varian):
  use/drop-after-move, join cabang (maybe vs definite), move
  terbawa loop, argumen call owned vs callee tak teresolusi,
  mutasi/move pemilik selagi borrow hidup, dua `ref mut`, borrow
  bersama vs `ref mut`, borrow lintas cabang (konflik vs disjoint),
  reborrow (mutasi lewat anak lolos, lewat induk konflik).
- Sweep korpus `claw mir-check` atas 672 file `.cat` di
  `compiler/claw_tests/`+`src/examples/`: 229 mencapai MIR, definite = 0
  (702 fungsi, 55 move terinfer, 30 argumen call untracked,
  76 borrow terlacak, 64 binding borrow untracked; catatan
  maybe-move hanya dari fixture short-circuit).
- Gate: build produk (LLVM 23.1.3, clang 18.1.3) dan no-LLVM nol
  warning; ctest produk 9/9, ctest no-LLVM 2/2; frontend 522 kasus;
  `run_all` produk hijau (termasuk perbaikan dua ekspektasi basi
  strict-CLI yang sudah gagal di HEAD sebelum irisan ini: suite
  doc-cli mengharap string usage lama `claw doc`, dan suite
  build-UX masih mengasumsikan argumen posisional ekstra `check`
  diabaikan; keduanya diselaraskan ke perilaku strict-CLI).
- Tidak ada label G2 yang naik dari irisan ini.
