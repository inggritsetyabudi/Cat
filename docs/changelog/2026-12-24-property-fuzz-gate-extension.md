# Perluasan property/fuzz gate: release, multi-modul, Arena/Pool, closure — 24 Des 2026

Di atas `941f1e1` (main, PR #121). Lokal di branch
branch kerja; saat catatan ditulis belum di-push/PR/merge
(integrasi oleh maintainer). Menutup celah tercatat gate deterministik
`compiler/claw_tests/fuzz/run_property_fuzz_gate.py`: release mode
belum, multi-modul belum, Arena/Pool/closure belum jadi target
generator. Tetap bukan coverage-guided; seed tetap `20261223`,
mutan yang diterima hanya di-build, tidak pernah dieksekusi.

## Yang berubah

- 427 → 628 kasus (scale 1). Stream 427 kasus lama byte-identik
  untuk seed yang sama (diverifikasi terhadap versi basis);
  201 kasus baru dari stream berseed sendiri yang ditambahkan
  sesudahnya, deterministik (dua kali `build_cases` identik).
- Release: `valid-release` 16 (stdout exact di `--release`;
  keluarga definite-assignment menyalin binding pick tak terpakai
  sebagai `_` karena warning debug jadi error release) dan
  `trap-release` 22 (overflow, OOB array/Span, div-nol, shift,
  stack guard rekursi cabang, Pool penuh, `take()` kedua, id Pool
  OOB dan id Arena basi sesudah reset — semua terpaku teks trap
  bernama `fatal:`/`panic:`-nya, bukan sekadar rc bukan nol).
  Sampel keluarga valid baru juga build `--release`
  (4 module + 4 arena-pool + 4 closure).
- Multi-modul: `module-valid` 18 / `module-reject` 24. Workspace
  `main.cat` + `src/lib.cat` (kadang modul ketiga + `claw.toml`),
  import alias dan grup, borrow `Span`/`ref` hasil method `share`
  dipakai sah lalu owner dimutasi sesudah pemakaian terakhir;
  kembaran berbahaya: borrow hidup melintasi push/assignment/move
  owner (termasuk borrow argumen `view_of`), use-after-move ke
  fungsi `share`, import nama privat, baca field privat, dan
  closure tangkap-pinjam escape lewat fungsi `share` penyimpan —
  semua wajib ditolak `claw check` berkode CAT.
- Arena/Pool: `arena-pool-valid` 18 / `arena-pool-reject` 15.
  alloc/get/get_mut/try_alloc/try_get/try_get_mut/reset/len,
  rantai self-reference `Id[Node]`, id basi/asing dibedakan lewat
  `ArenaError`, Pool penuh sebagai `try_alloc` None, payload owned
  di-drop reset, static Pool `take()`; kembaran berbahaya: borrow
  `get`/`get_mut` hidup melintasi reset/alloc dan borrow
  dikembalikan keluar arena-nya — ditolak berkode.
- Closure: `closure-valid` 18 / `closure-reject` 16 /
  `closure-reject-build` 6. Tangkap pinjam lokal dan lewat
  parameter, tangkap `move` owned, mutasi tangkapan move persisten,
  closure move dikembalikan/disimpan di Vec/field, owner per
  iterasi; kembaran berbahaya: escape tangkap-pinjam
  (dikembalikan, disimpan, di-push, di-assign keluar scope owner,
  ditangkap closure move yang dikembalikan, lewat identitas
  generik dan fungsi `share` penyimpan), owner dipakai lagi
  sesudah tangkap `move`, mutasi tangkapan pinjam — ditolak
  berkode CAT di `check`, kecuali tiga keluarga escape yang hanya
  tertolak di admission native (simpan di Vec satu scope, simpan
  lewat parameter, simpan di Arena): gate memaku teks diagnostik
  bernama `borrow-capture closure escapes its owner` di build
  produk; penolakan admission itu bernama tetapi belum berkode
  CAT (residual, bukan disembunyikan), dan jalur `--check-only`
  no-LLVM hanya menegaskan properti check untuk keluarga itu.
- `mutate-structured` 48: mutasi berseed atas sumber
  module/arena-pool/closure valid (satu file `.cat` workspace
  dimutasi, entry di-check sebagai kesatuan; mutan diterima sampel
  terkap 8 di-build saja). Artefak kegagalan multi-file disimpan
  sebagai direktori workspace utuh.
- README gate dan `docs/design/memory-safety-invariants.md` §6
  diperbarui ke hitungan dan cakupan baru.

## Bukti

- Gate produk (claw basis ini, jobs=4): 628/628 lolos 37,1 dtk;
  gate lama 427/427 12,9 dtk pada kondisi sama — naik ~2,9x,
  jauh di bawah budget gate 540 dtk dan timeout ctest 600 dtk.
  Check-only (claw no-LLVM): 628/628, 12,4 dtk langsung dan
  7,41 dtk di dalam ctest.
- Build produk + no-LLVM 0 warning (clang++ SDK LLVM 23.1.3,
  ninja 1.12.1, flag meniru cache integration batch 17).
- ctest no-LLVM 6/6; ctest produk 14/15 pada run penuh dengan
  `native-direct-integration` timeout 240 dtk di bawah load
  parallel work (load average 8–13; suite lain ikut melambat,
  mis. composition 145,86 dtk), lalu suite itu lolos standalone
  178,9 dtk dan `ctest --rerun-failed` lolos 183,79 dtk —
  efektif 15/15, timeout-nya kontensi CPU VM bersama, bukan
  perubahan ini (compiler tidak disentuh). Gate fuzz di dalam
  ctest: produk 41,30 dtk, no-LLVM 7,41 dtk, hijau keduanya.
  Frontend 1032 counted cases, tidak turun.
- Bug compiler nyata ditemukan generator/probe: nol. Probe
  adversarial tambahan di luar keluarga gate (escape closure via
  `Maybe`/Array/Arena/Pool-field, `get` id asing, siklus
  alloc/reset Arena 50x20 exact) semua ditolak berkode/bernama
  atau exact; tidak ada fixture korpus baru yang perlu ditambah.

## Residual coverage

- Bukan coverage-guided; mutan diterima tetap hanya di-build
  (eksekusi mutan tak terkendali sengaja tidak dilakukan).
- Penolakan admission native (termasuk escape closure tiga
  keluarga di atas) bernama tetapi belum berkode CAT.
- `get_mut(...) = nilai` untuk payload skalar masih
  `CAT0112 Unsupported assignment target` (residual dikenal);
  generator menulis lewat field shape.
- Keluarga valid baru build debug dengan sampel release, bukan
  keduanya untuk semua kasus; trap debug Arena/Pool basi/asing
  `get` tetap di fixture native, gate memaku varian release-nya.
- Multi-modul: dua-tiga modul satu workspace; siklus import,
  re-export, dan `share contract` lintas modul belum jadi target
  generator.
