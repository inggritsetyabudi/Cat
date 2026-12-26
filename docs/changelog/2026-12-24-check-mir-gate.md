# `claw check` menjalankan gerbang MIR yang sama dengan build — 24 Des 2026

Menutup residual MS-06 / check-vs-build di atas main `941f1e1`
(PR #121): gerbang MIR (CFG/move/drop/borrow-conflict/
provenance) sebelumnya hanya jalan pada jalur build di batas
MIR→LIR, jadi ada kelas program yang lolos `claw check` tetapi
ditolak build.

## Probe sebelum perubahan (basis `941f1e1`)

Bentuk yang terbukti `check` lolos (rc 0), `mir-check`
definite=1 `temporary-borrow-escape`, build ditolak
`error[CAT0202]`:

- borrow temporary disimpan ke carrier: `part = Some(make().view())`
  untuk `Maybe[Str]` dan `Maybe[Span[Int32]]`, termasuk di
  cabang `if`, di loop, di fungsi tak terpakai, dan di modul
  impor (`src/lib.cat` diimpor `main.cat`);
- closure mengembalikan borrow temporary:
  `val leak = || make().view()` lalu `val part = leak()`.

Bentuk binding/rebind/return/array/tuple temporary dan
mutate/move-while-borrowed lewat metode/helper/closure sudah
ditolak frontend di `check` pada basis ini, jadi tidak berubah.
Pasangan sah owner bernama disimpan ke `Maybe` dan view
dipakai lalu owner dimutasi sesudah last-use lolos `check`
dan jalan exact; closure atas owner bernama lolos `check`
tetapi build menolaknya di admission sebagai subset native
staged (contoh residual di bawah).

## Perubahan

- `claw check` menurunkan MIR semua unit persis jalur build
  (`buildMirProgram`) dan menjalankan `enforceMirCheck` yang
  sama, tanpa LIR lowering/codegen. Diagnostiknya kode, span,
  dan tutor yang sama seperti build; untuk temuan di modul
  impor span kini menunjuk file modul pendefinisi (peta
  nama-modul unik → path dari driver), bukan file entry.
  Build masih menunjuk file entry untuk temuan modul impor
  karena batas MIR→LIR tidak membawa path — residual jujur,
  bukan diubah di irisan ini.
- Kode diagnostik gerbang MIR kini eksplisit di
  `enforceMirCheck`: `move-while-borrowed` = `CAT0201`,
  konflik borrow lain = `CAT0202` (sama seperti yang dulu
  diturunkan heuristik teks pesan di `diagnostics.cpp`).
- Perilaku dead-code tidak berubah: `CAT0301` tetap warning di
  `check` (program sah dengan dead code tetap lolos rc 0);
  promosi warning hanya di build release.
- Perbedaan check/build yang tersisa disengaja: admission
  subset native staged dan promosi warning release hanya ada
  di build. `check` hijau berarti tidak ada temuan definite
  MIR, bukan janji build sukses.

## Bukti

Fixture baru di `compiler/claw_tests/ir/fixtures/`:
`mir-temporary-borrow-maybe-escape.cat` dan
`mir-temporary-borrow-closure-escape.cat` ditolak `check`+lir
`CAT0202` dan `mir-check` definite=1;
`mir-temporary-borrow-maybe-named.cat` (pasangan sah) lolos
`check` dan gate; `mir-check-imported-escape/` ditolak
`check` dengan span di `src/lib.cat`. Semuanya terpaku di
`run_mir_check_tests.sh`.

Gate (clang SDK LLVM 23.1.3, Release): build produk dan
no-LLVM 0 warning compiler; frontend 1032 counted cases;
ctest produk 15/15, no-LLVM 6/6; `run_mir_check_tests.sh`
lulus di binary produk dan frontend-only. Waktu `claw check`
atas fixture terbesar repo (9,4 KB) user 0,025 dtk.
