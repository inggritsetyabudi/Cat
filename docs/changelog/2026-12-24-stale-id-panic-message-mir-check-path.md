# Pesan panic id basi disamakan debug/release + path di laporan `claw mir-check` — 24 Des 2026

Dua residual diagnostik di atas main `3658d9a` (PR #125), tanpa
mengubah semantik panic/exit maupun terima/tolak program.

## (a) Pesan panic id basi Pool/Arena

Kontrak tetap: `get`/`get_mut` id basi panic di debug (cek
generasi+tag), release hanya bounds check, `try_get`/`try_get_mut`
tidak pernah panic dan mendiskriminasi `StaleId`/`ForeignId`/
`OutOfBounds` di semua mode. Yang berubah hanya teks panic jalur
basi/bounds, yang sebelumnya berbeda per mode untuk program yang
sama persis.

Probe sebelum (program sama: alloc, `get`, `reset()`, `get` id
lama; stdout `1`, rc 134/SIGABRT di kedua mode):

- Pool debug: `panic: pool id is stale: it was issued before the
  last \`reset()\``
- Pool release: `panic: pool id is out of bounds for this pool`
- Arena debug/release: pasangan yang sama dengan kata `arena`.

Satu pesan lama tidak bisa dipakai untuk kedua mode secara jujur:
debug membuktikan generasi basi tetapi indeksnya bisa tetap dalam
batas (sesudah `reset()` + alokasi ulang mengisi slot itu, probe
in-bounds debug panic sedangkan release membaca payload baru dan
rc 0 — semantik itu tidak diubah), sedangkan release hanya
membuktikan indeks di luar batas, yang sebabnya bisa id basi atau
id milik pool/arena lain. Jadi kedua jalur kini mencetak satu
pesan gabungan yang menyatakan disjungsi dan tidak mengklaim sebab
yang tidak dibuktikan runtime:

- `panic: pool id is invalid for this pool: it is stale (issued
  before the last \`reset()\`), belongs to a different pool, or is
  out of bounds; use \`try_get\` or \`try_get_mut\` to handle an
  invalid id`
- Pasangan Arena dengan kata `arena`.

Implementasi: defect Pool `panic_stale` + `panic_out_of_bounds`
digabung menjadi satu `claw.runtime.pool.panic_invalid_id` yang
dipakai cabang generasi (debug) dan cabang bounds (semua mode) di
`builder_builtin.cpp`; dua `emitFatal` di `arena.check`
(`runtime_memory.cpp`) memakai satu konstanta
`kArenaInvalidIdPanic` agar tidak drift lagi. Panic id asing di
debug tetap pesan presisinya sendiri (`... id belongs to a
different pool/arena`), karena di sana sebabnya terbukti.

Probe sesudah, perintah yang sama persis: stderr Pool debug =
release byte-identik, Arena debug = release byte-identik, rc dan
stdout tidak berubah di semua kasus; in-bounds basi tetap debug
panic / release membaca slot baru rc 0; `try_get` id basi tetap
`StaleId` rc 0 di kedua mode untuk Pool dan Arena.

Pin diperbarui: `PANICS` di `run_llvm_direct_tests.py` (needle
pesan gabungan; entri baru `pool-stale-get-panic-release`,
`arena-stale-get-panic`, `arena-stale-get-panic-release` dengan
fixture baru `revise_arena_stale_get_panic.cat`, jadi kesamaan
debug/release terpaku, bukan hanya terprobe), ekspektasi
trap-release family 9/10 di property-fuzz gate, komentar fixture
`revise_pool_stale_get_panic.cat`/`revise_pool_oob_get_panic.cat`/
`revise_arena_final_stale_debug_panic.cat` + tabel README
arena_final. Changelog lama 21 Des yang mengutip teks lama adalah
catatan historis dan tidak ditulis ulang.

## (b) Path file di laporan `claw mir-check`

Temuan MIR sudah membawa `sourcePath` modul asalnya (batch integrasi 19),
dan `check`/`build` mencetaknya sebagai `path:line:col`, tetapi
laporan internal `claw mir-check` hanya mencetak `line=17 col=5`
tanpa nama file — untuk temuan modul impor itu tidak menunjuk
file mana pun. Probe sebelum atas
`mir-check-imported-escape/main.cat`:

```
finding definite code=temporary-borrow-escape module=src.lib fn=leak_len block=entry line=17 col=5 binding=...
```

`formatFinding` kini mencetak `at=<path>:<line>:<col>`, bentuk
yang sama dengan formatter diagnostik command lain, termasuk
modul impor; temuan tanpa path (MIR rakitan tangan di unit test)
tetap `line=`/`col=` apa adanya, tanpa path karangan. Probe
sesudah: temuan impor `at=.../mir-check-imported-escape/src/lib.cat:17:5`,
temuan escape di file entry
`at=.../fixtures/mir-temporary-borrow-maybe-escape.cat:25:5`,
kode/pesan/rc 1 tidak berubah.

Pin: seksi `[mir-check/path]` baru di `run_mir_check_tests.sh`
(impor menunjuk `src/lib.cat:17:5`, tidak ada path `main.cat`,
tidak ada `line=`; entry menunjuk file-nya `:25:5`) dan pin unit
format di `mir_analysis_tests.cpp` (`at=src/lib.cat:17:5` untuk
temuan berpath, `line=17 col=5` untuk yang tanpa path).

## Gate

Build produk (clang SDK LLVM 23.1.3, Release, Make): build penuh
basis dan build inkremental sesudah perubahan rc 0, 0 warning.
Probe debug/release exact sebelum/sesudah seperti di atas.
`claw-mir-analysis-tests` lulus; `run_mir_check_tests.sh` lulus
(termasuk seksi path baru); `run_llvm_direct_tests.py` penuh rc 0
(termasuk `PANICS` debug+release Pool/Arena); ctest
`mir-analysis` + `property-fuzz-gate` 2/2 lulus; suite docs
(`run_doc_tests.sh`) rc 0. Suite penuh
`run_all_tests.sh`/ctest produk utuh tidak dijalankan di irisan ini.
