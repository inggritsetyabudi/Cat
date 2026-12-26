# Warning semantik per-unit ikut terpromosi di release — 25 Des 2026

Residual dari
[`2026-12-24-dead-code-release-error-order.md`](./2026-12-24-dead-code-release-error-order.md):
warning semantik per-unit dicetak saat analisis unit berjalan dan
tidak ikut terpromosi di `build --release`, padahal kebijakan
teratifikasi umum adalah source warnings are errors di release
(help `--release`, `docs/getting_started/CLI.md`, ringkasan
`CAT0008`). Di atas basis `d1d8089` (tree main `49d353d`, PR #128).

## Inventaris warning (grep emisi `DiagnosticSeverity::Warning` / `reportWarning` di `compiler/`)

Warning proyek — sudah terpromosi sebelum irisan ini, lewat
`collectProjectWarnings`:

- `CAT0301` dead code (lokal tak terbaca/tak pernah di-assign,
  cabang tak terjangkau, deklarasi privat tak terpakai, impor tak
  terpakai) — `driver_dead_code*.cpp`.
- `CAT0007` dokumentasi: doc comment di deklarasi non-`share` dan
  doc comment menggantung — parser, `module->warnings`.
- `CAT0003` `share` di root `main.cat` tidak berpengaruh —
  `driver_entry.cpp`.

Warning semantik per-unit — belum terpromosi, dicetak
`emitSemanticWarnings` di tengah loop analisis `main.cpp`:

- `CAT0106` non-final expression value ignored
  (`warnNonTailValueExpression`, `sema_core.cpp`; kode yang sama
  juga dipakai error discard owned/must-use, yang tetap error di
  semua mode).
- `CAT0118` panggilan `@deprecated` (`sema_calls.cpp`).

Tidak ada emisi warning lain: cabang warning di
`workspace/config.cpp` mati (tidak ada diagnostik config yang
dibuat ber-severity warning), dan temuan MIR semuanya
definite/error, bukan warning.

Klasifikasi: tidak ada yang informasional-pengecualian. `CAT0106`
sekelas dead code (nilai dibuang percuma, perbaikan trivial).
`CAT0118` hint-nya "keep it only while migrating" — toleransi
selama iterasi, persis pola warning-debug/error-release; dan
presedennya sudah ada: warning dokumentasi `CAT0007` yang lebih
informasional pun sudah memblokir release. Jadi keduanya
disamakan dengan kebijakan release yang ada, tanpa mengubah teks,
kode, atau semantik teratifikasi.

## Probe sebelum perubahan (basis `d1d8089`)

Matriks `check` / `build` / `build --release`:

- Non-final saja dan deprecated saja: check rc 0 + warning; build
  debug rc 0 + warning + Completed; **release rc 0 + warning +
  Completed + artefak** — lolos release.
- Keduanya + dead code: release rc 1, tetapi `CAT0106`/`CAT0118`
  tetap `warning[...]` di depan `error[CAT0301]` + `CAT0008`.
- Warning + error tipe (`CAT0101`) dan warning + konflik borrow
  (`CAT0202`): warning dicetak **sebelum** error di semua mode;
  release tanpa promosi dan tanpa `CAT0008`.
- Doc `CAT0007` dan `share`-di-root `CAT0003`: sudah terpromosi
  benar (release rc 1, tanpa artefak) — bukti klasifikasinya.
- Impor: non-final di dalam `share fn` modul impor (`lib.cat:3:5`)
  warning di release rc 0 + artefak; dan panggilan `share fn`
  `@deprecated` dari modul lain **tidak warning sama sekali** di
  mode mana pun — ekspor `share fn` di `workspace_exports.cpp`
  tidak menyalin `isDeprecated` (ekspor method menyalinnya).

## Perubahan

- `compiler/claw_driver/main.cpp`: warning semantik per-unit
  dikumpulkan (`semanticWarnings`, urutan analisis unit, path unit
  terpasang; unit yang analisisnya gagal tetap menyumbang warning
  yang sempat dihasilkan, unit yang tak terjangkau tidak) dan
  diemisikan oleh emitter sekali-jalan yang sama dengan warning
  proyek: error tahap dulu, lalu warning semantik, lalu warning
  proyek — di release semuanya terpromosi `error[...]` dengan
  satu ringkasan `error[CAT0008]` paling akhir (varian dead code
  bila ada `CAT0301`), di check/debug tetap `warning[...]`.
  Gerbang release kini juga terpicu warning semantik saja, tetap
  sesudah lowering LIR (gerbang MIR) + admission, jadi error
  tahap tidak pernah tertutup promosi dan penolakan karena
  warning saja tidak menghasilkan artefak.
- `compiler/claw_driver/workspace/workspace_exports.cpp`: ekspor
  `share fn` menyalin `isDeprecated` seperti ekspor method,
  sehingga `CAT0118` berbunyi juga untuk panggilan impor.
- `docs/getting_started/CLI.md`: kalimat promosi release menyebut
  eksplisit `CAT0106`/`CAT0118`/`CAT0007`/`CAT0003`.

## Bukti

Matriks yang sama sesudah perubahan: non-final/deprecated saja
check/debug identik dengan sebelum; release rc 1 +
`error[CAT0106]`/`error[CAT0118]` tepat sekali + `CAT0008`
generik, tanpa artefak, tanpa Completed. Keduanya + dead code di
release: `error[CAT0106]`, `error[CAT0118]`, `error[CAT0301]`,
`CAT0008` varian dead code, rc 1, tanpa artefak; debug urutan
sama sebagai warning + Completed. Warning + error tipe/borrow:
error tahap dulu di semua mode, lalu warning (terpromosi +
`CAT0008` di release), rc 1. Warning + escape borrow gerbang MIR
di release: `error[CAT0202]` dulu, lalu `error[CAT0106]`, lalu
`CAT0008`, tanpa artefak. Impor: `error[CAT0118]` di call site
`main.cat` lalu `error[CAT0106]` di `lib.cat:3:5` (urutan
analisis unit: entry dulu), release rc 1 tanpa artefak; check
keduanya warning rc 0. `claw run` dengan warning tetap jalan
rc 0. Doc `CAT0007` dan `share`-di-root `CAT0003` tidak berubah.

Regresi terpaku di `run_build_ux_tests.py`
(`run_semantic_warning_release_tests`): matriks check/build/
release untuk `CAT0106` dan `CAT0118` sendiri-sendiri, keduanya
+ dead code di debug/release, warning + error tipe di tiga mode,
warning + borrow di release, dan impor (non-final di lib +
deprecated call di main) di check/release — semuanya menegaskan
teks persis, tepat sekali, urutan, exit code, dan ketiadaan
artefak.

Gate (clang SDK LLVM 23.1.3 + ninja portabel, Release; drift VM:
`libxml2`/`libzstd` dari ekstrak lokal `~/workspace/tools` lewat
`LIBRARY_PATH`): build produk rc 0, 0 warning compiler (satu
`ninja: warning: premature end of file` di log rebuild bukan
warning compiler; rebuild no-op bersih); `run_build_ux_tests.py`,
`run_cli_status_tests.sh`, dan `run_diagnostic_format_tests.sh`
lulus; ctest `diagnostic-quality` + `syntax-form-inventory` +
`frontend-inventory-audit` 3/3; frontend suite 1156 counted cases
lulus; `main.cpp` lolos `-fsyntax-only -Wall -Wextra` tanpa
`CLAW_ENABLE_LLVM_OBJECT` (jalur varian frontend-only).

Residual: tidak ada warning sumber yang tersisa di luar promosi
release. Cabang warning mati di `workspace/config.cpp` dibiarkan
(bukan emisi; menghapusnya di luar cakupan irisan ini).
