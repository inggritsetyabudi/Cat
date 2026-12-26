# 2026-12-26 — Integration batch 32 TOCTOU: publish/removal terikat identity, LLD tak lagi menamai staging

Kontrak desain teratifikasi tetap: output eksplisit boleh menimpa file
biasa yang ditunjuk user, tidak pernah source/input;
symlink root eksplisit init/fmt sah ke target asli dan
dinyatakan di help; guard implisit anti-clobber, bukan
tanda tangan. Guard publish batch integrasi 30/31 menahan 30 race
symlink dari audit eksternal, tetapi residual bentuk lain terbukti di basis
0663d229 dengan probe watcher hidup dan probe unit
deterministik (swap dilakukan di titik race persisnya):
validator hanya menilai bentuk isi, jadi file biasa lain
yang ditukar ke nama yang sudah divalidasi ikut tertimpa
atau terhapus.

Terbukti RED di basis (sentinel hilang, rc 0 kecuali
disebut lain): output eksplisit ditukar sentinel biasa,
file ditanam di output eksplisit yang tadinya absen,
output implisit/`.cat.o`/`build.json` ditukar salinan
artefak bermarker ber-inode lain, staging object/runtime/
LLD ditukar sentinel biasa (LLD dan emitter object
mempublish dengan rename menimpa nama staging; symlink di
nama staging LLD hanya kehilangan link-nya, target
sentinel utuh), source asli ditukar ke nama output
eksplisit, file fmt ditukar sentinel sesudah dibaca,
scope symlink `clean` ditukar sentinel biasa sesudah
preflight, dan parent implisit `build/` ditukar symlink
sesudah pin (staging mendarat di luar, rc 1). Unit
deterministik: swap sesudah validasi, sesudah
re-validasi sebelum unlink, saat swap-back, dan ke nama
staging — keempatnya menghilangkan sentinel di basis.

Perbaikan di akarnya:

- **Identity di mana-mana.** Identity (device+inode, atau
  absen yang sudah dinilai) ditangkap saat destinasi
  dinilai — preflight build, guard build-info, baca fmt,
  preflight clean — dan publish/removal hanya boleh
  mengganti/menghapus file persis itu. Validator
  melaporkan identity yang divalidasi; publish
  memverifikasi ulang kedua nama sebelum
  `renameat2(RENAME_EXCHANGE)`, sesudah exchange, dan
  sebelum unlink file lama; swap-back hanya menukar
  pasangan persis yang di-exchange, kalau identity sudah
  berubah tidak ada yang dipindah/dihapus dan publish
  gagal jujur. Nama staging yang ditukar ditolak sebelum
  apa pun bergerak, dan cleanup staging hanya meng-unlink
  inode staging sendiri.
- **Penulis staging lewat fd.** Emisi object (debug dan
  whole-program release) dan runtime menulis ke fd staging
  yang dipegang, bukan path; build-info sama. LLD tidak
  bisa menerima fd output (publish-nya rename menimpa
  path `-o`, terukur), jadi LLD link di direktori privat
  0700 `mkdtemp` di temp sistem lalu byte-nya disalin
  fd-ke-fd ke staging ter-pin; input `.cat.o`/runtime
  dibaca LLD lewat `/proc/self/fd` dari fd yang dipegang
  dan diverifikasi identity-nya, jadi nama yang ditukar
  tidak bisa mengganti object yang di-link.
- **Folder implisit fd-relative.** Parent output implisit
  (`build/`, `target/debug|release/`) dan folder auxiliary
  structured dibuat/di-pin komponen demi komponen
  `ensureDirAt` O_NOFOLLOW di dalam root ter-pin; symlink
  yang ditukar sesudah guard ditolak, bukan diikuti.
  Traversal fmt fd-relative dengan parent ter-pin per
  file; file traversal dibaca O_NOFOLLOW, file eksplisit
  tetap diikuti symlink-nya dan identity targetnya yang
  diikat. `clean` mengikat identity scope dan tiap anak
  pohon; rollback folder `init` hanya me-rmdir folder
  persis yang dibuatnya. Identity source/input/manifest
  ditangkap sekali di preflight, bukan di-stat ulang saat
  publish.

Sesudah perbaikan probe yang sama: semua swap di atas
rc 1 bertutor dengan sentinel utuh di tempat swap
meletakkannya (runtime-staging dan parent-swap rc 0
dengan sentinel/outside utuh karena tulisan tidak lagi
lewat nama), build debug/release/implisit/structured,
rebuild di atas artefak sendiri, output symlink eksplisit,
fmt/init symlink root, dan clean normal tetap exact.

Slice gate (LLVM SDK 23.1.3, 0 warning): build product,
ctest driver-fs (probe deterministik baru 9a–9d/10/11)
+ native-object-api + syntax-form-inventory +
frontend-inventory-audit, CLI status, build UX,
diagnostic format, semua hijau.

Residual jujur: guard ini anti-clobber/anti-swap, bukan
tanda tangan — proses se-uid bisa menulis sentinel
langsung dan bisa masuk direktori privat LLD; cek
identity terakhir dan unlink/rename adalah panggilan
berdampingan, bukan satu syscall atomik (tidak ada
unlink-by-inode), jadi swap yang mendarat persis di
antara keduanya adalah jendela sisa yang dinyatakan,
bukan diklaim tertutup. Ancestor path yang ditunjuk user
(init/clean root, parent output eksplisit) tetap diikuti
seperti kernel mengikutinya — symlink root eksplisit
memang sah menurut kontrak. Perilaku non-POSIX tidak
live-proven seperti sebelumnya; build bersamaan ke output
yang sama kini bisa ditolak jujur "changed during the
build" alih-alih saling menimpa.
