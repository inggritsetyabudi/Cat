# Rencana perapian struktur/nama Cat — untuk Setya, 11 Des 2026

> **Banner (diperbarui 24 Des 2026):** dokumen rencana bertanggal ini historis. Runtime C dan jalur legacy `--native-backend=clang` sudah pensiun (flag ditolak sebagai opsi build tak dikenal generik, backend satu-satunya `llvm-direct-lld`); varian tanpa LLVM frontend-only; Fase 4 selesai 20 Des 2026: token `llvm-object`/`llvm-direct`, emitter teks, dan alias perintah IR lama pensiun (sejak 23 Des 2026 opsi/perintah tak dikenal generik), tanpa link `clang` eksternal. Sebutan legacy/runtime C di bawah dibaca sebagai keadaan saat rencana ditulis, bukan kontrak saat ini — lihat `docs/compiler/STATUS.md` dan `docs/getting_started/CLI.md`.


Standar libwk Setya: folder nyata per tanggung jawab, build logic
terdelegasi ke fragment CMake, satu sumber kebenaran daftar source,
snake_case deskriptif, tanpa singkatan alay, komentar pendek teknis,
cek unused code + includes setelah setiap slice, tree rapi bukan
sekadar lolos tes. Audit setelah baseline Fase A tercatat
(`~/workspace/cat-e2e-20261211/09-baseline-numbers.log`,
`10-structure-audit.log`).

## Fakta terverifikasi
- `compiler`: 46 file, 24.145 baris, folder
  analysis/ast/codegen/diagnostics/driver/ir/lexer/parser/workspace.
  Nama file sudah snake_case deskriptif hampir semuanya.
- File terbesar: analysis/sema.cpp 5.077, ownership.cpp 1.792,
  ir/oir.cpp 1.783, parser.cpp 1.282, types.cpp 1.253,
  driver/main.cpp 1.107, ir/lir.cpp 1.090, workspace.cpp 928,
  codegen/llvm_emit.cpp 914, llvm_values.cpp 862, llvm_types.cpp 753,
  llvm_control.cpp 706, llvm_internal.h 607, workspace/config.cpp 574,
  lexer.cpp 531, ir/air.cpp 492, driver/native_build.cpp 464.
- CMake: `CMakeLists.txt` 54 baris memuat daftar source
  `claw_frontend` langsung; `compiler/claw_cmake/NativeObject.cmake` 87 baris
  adalah satu-satunya fragment. Belum ada fragment per modul.
- Utang nama internal: `LirRealm`/`entryRealm`/`RealmDecl` (legacy
  "realm"), prefix `look`/`edit` di emitter, `sema` singkatan,
  `oir`/`air`/`lir` singkatan IR (diterima sebagai istilah domain,
  tapi dieja di dokumentasi), `makeTempLlPath` kode mati di driver.
- Artefak tes di tree adalah perilaku disengaja (AGENTS.md).

## Peta perapian (slice tersendiri, bukan dicampur diff native)
Urutan, masing-masing git mv + update semua referensi
(#include, CMake/source list, tes, docs, changelog path) +
build default + object + suite relevan vs baseline:

1. Fragment CMake per modul: `compiler/claw_cmake/FrontendSources.cmake`
   (satu sumber kebenaran daftar source frontend),
   `compiler/claw_cmake/NativeObject.cmake` tetap untuk SDK/object/direct.
   CMakeLists.txt hanya orkestrasi. Tanpa rename file.
2. Split `analysis/sema.cpp` 5.077 per tanggung jawab nyata
   (dari struktur fungsi yang ada): `sema_types.cpp` (helper tipe/
   scope/must-use), `sema_declarations.cpp` (register prelude/
   imports/casing/signatures), `sema_expressions.cpp`,
   `sema_statements.cpp`, `sema_calls.cpp`, `sema_shapes.cpp`
   — nama final mengikuti batas fungsi sebenarnya saat slice
   dikerjakan, header bersama `sema_internal.h` bila perlu.
   Ini slice terbesar dan paling berisiko: gate sendiri, tidak
   digabung irisan native, tidak dipotong asal per jumlah baris.
3. Split berikutnya per ukuran+risiko: ownership.cpp, oir.cpp,
   parser.cpp, types.cpp, main.cpp (CLI parsing vs perintah),
   lir.cpp, workspace.cpp, llvm_emit/values/types/control
   (emitter teks menyusut alami saat direct mengambil alih;
   jangan refactor besar emitter yang akan diganti).
4. Rename utang nama: realm -> module (LirModule/entryModule,
   RealmDecl -> ModuleDecl) dan hapus prefix look/edit, sebagai
   diff rename murni terpisah setelah split stabil; diagnostik
   pengguna tidak boleh mengekspos nama legacy.
5. Hapus kode mati terbukti (makeTempLlPath) + cek unused
   code/includes tiap slice, dengan bukti grep pemanggil = 0.

## Yang dikerjakan di irisan native pertama ini
Kode baru lahir rapi: `codegen/llvm_direct.h`,
`codegen/direct/admission.*`, `codegen/direct/types.*`,
`codegen/direct/builder.*`, `codegen/native_object_internal.h`;
berikutnya `native/link/`, `native/runtime/`. Tidak ada rename/
split file lama di diff fitur ini, agar diff bisa direview Setya.
Diff stat perapian dilaporkan terpisah dari diff fitur.
Sisa file besar di atas belum dirapikan pada irisan ini, alasannya:
urutan Setya — baseline, desain, irisan native terukur dulu;
perapian besar adalah slice tersendiri berikutnya, bukan ditunda
diam-diam dan bukan disederhanakan.
