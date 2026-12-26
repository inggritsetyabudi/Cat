# 2026-12-26 — Batch integrasi 31 CLI/robustness: bukti build-info persis, sanitizer tanpa definisi tempaan, rantai symlink dangling, sumber UTF-8

Ratified design decision tetap: output eksplisit boleh menimpa file
biasa yang ditunjuk user, tidak pernah source/input; symlink
root eksplisit init/fmt sah ke target asli dan dinyatakan di
help. Empat temuan audit integration batch 31 direpro RED dulu, lalu
ditutup di akarnya.

- **Build-info implisit.** Bentuk yang hanya mirip bukan lagi
  bukti artefak lama: `dependency-info` berisi `hello world`,
  `compiler-version` berisi `1.2.3`, dan `build.json`
  `{"name":"mine","profile":"debug","entry":"x"}` dulu
  ditimpa diam-diam (rc 0), sekarang ditolak bertutor dengan
  sentinel utuh byte-identik. Bukti adalah format byte persis
  yang ditulis Claw, kini bermarker `claw-artifact-v1` di
  ketiga file (`generator` di build.json, baris marker di
  compiler-version, baris `# claw-artifact-v1` di
  dependency-info); file pra-marker hanya diterima dalam
  bentuk legacy persisnya (entry selalu `main.cat`, baris
  versi persis compiler ini, baris dependency terurut
  identifier + token versi). Artefak asli tetap rebuild
  exact, termasuk legacy. Ini guard anti-clobber tak-sengaja,
  bukan tanda tangan: file yang sengaja ditempa ke format
  bermarker persis, seperti symtab legacy tempaan, di luar
  cakupan dan dinyatakan begitu di CLI reference.
- **Sanitizer helper test-only.** Definisi runtime yang
  disuplai modul program tidak pernah dipercaya lagi: IR
  tempaan `define @claw.runtime.fake()` + deklarasi runtime
  tak terdefinisi dulu lolos rc 0 dan relink undefined,
  definisi bernama runtime dengan body salah juga lolos.
  Sekarang himpunan definisi runtime yang persis diketahui
  dari modul runtime yang dibangun di sampingnya: nama
  runtime tak dikenal (terdefinisi maupun hanya deklarasi)
  dan ketidakcocokan signature/tipe ditolak bernama;
  definisi bernama runtime yang dikenal dilucuti kembali
  menjadi deklarasi dan runtime asli digabung menggantikannya,
  jadi output hanya memuat definisi runtime yang persis.
  Jalur sah tetap exact dan idempoten: `claw llvm` (deklarasi
  saja) dan `claw llvm --release` (definisi runtime yang
  selamat globaldce diganti yang asli, transform whole-program
  dijalankan ulang), termasuk output sanitizer yang dimasukkan
  kembali. Handler stack-guard yang private dieksternalkan
  hanya agar deklarasi hasil lucutan terikat saat merge, lalu
  dikembalikan private.
- **Rantai symlink dangling output eksplisit.**
  `out -> mid -> created` (belum ada) dulu rc 1 "mid is not
  a regular file"; sekarang rantai diikuti hop demi hop dan
  target akhir yang belum ada dibuat lewat publish
  `RENAME_NOREPLACE` di folder ter-pin yang sama, link utuh,
  anti-TOCTOU sama seperti tujuan baru lain. Loop ditolak
  bernama sebagai loop; rantai berakhir di folder/FIFO/device
  (termasuk `/dev/null` eksplisit) tetap ditolak utuh;
  rantai ke source tetap ditolak sebagai source. `claw init`
  pada symlink dangling/loop kini menyebut persis link dan
  targetnya yang tidak ada (dulu diratakan jadi "already
  exists and is not a folder", dan loop bahkan abort lewat
  `is_directory` tanpa error_code); symlink `claw.toml`/
  `main.cat` di dalam folder juga dinamai sebagai symlink.
- **Sumber UTF-8.** Byte non-UTF-8 di komentar (`\xff\xfe`)
  dulu lolos check/validate rc 0 dan dipertahankan fmt.
  Lexer kini memvalidasi UTF-8 di komentar baris, block, dan
  doc; byte invalid pertama menjadi Error token di posisi
  persisnya dan parser menolak berkode `error[CAT0002]`
  "Invalid UTF-8 in source file" bertutor simpan sebagai
  UTF-8 tanpa BOM — konsisten dengan diagnostik BOM dan
  string/char literal yang pesannya tidak berubah. `fmt`
  tidak mengubah file invalid. Komentar UTF-8 valid tetap
  diterima.

Slice gate (LLVM SDK 23.1.3, 0 warning): build product penuh,
CLI status, build UX, diagnostic format, frontend 1405 kasus,
ctest driver-fs + native-object-api +
native-whole-program-sanitizer + diagnostic-quality +
syntax-form-inventory + frontend-inventory-audit, semua
hijau. Residual jujur: guard marker/symtab legacy adalah
anti-clobber bukan tanda tangan (di atas); build-info legacy
dengan versi dependency berbentuk kata/spasi ditolak sekali
dengan tutor pindahkan/hapus; perilaku non-POSIX tidak
live-proven seperti sebelumnya.
