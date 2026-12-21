# CLI strict arguments + cast literal — 19 Desember 2026 (lokal)

Dua temuan audit paralel (probe terverifikasi, bukan tebakan):

## CLI: typo tidak lagi jatuh ke default destruktif

- `claw clean --al` (typo `--all`) sebelumnya menjalankan clean default
  dan menghapus `build/` + `target/{debug,release}` dengan exit 0.
  Sekarang opsi asing, argumen ekstra, dan path yang tidak ada ditolak
  exit 1 dengan usage; `--cache`/`--all` hanya boleh satu.
- `claw fmt --chek` sebelumnya menulis file (mode check berubah jadi
  mode tulis); `claw fmt --check file.cat` sebelumnya tidak mengecek
  apa pun dan exit 0 (false-green untuk CI). Sekarang `--check` boleh
  di posisi mana pun, opsi asing/argumen ekstra/path hilang ditolak,
  dan kegagalan baca/tulis file dilaporkan exit 1.
- `claw init afile` (file biasa) sebelumnya mencetak "Created project"
  exit 0 tanpa membuat apa pun; `claw init --bogus` membuat folder
  bernama `--bogus`. Sekarang kegagalan `create_directories`/tulis
  file dilaporkan, flag sebagai nama folder dan argumen ekstra ditolak.
- Positional kedua kini hanya untuk `build`/`run` (output);
  `check`/`validate`/`hir`/`mir`/`lir`/`llvm` menolaknya. Usage
  mendokumentasikan `claw run [--release] [input] [output]`.
- Regresi di `compiler/claw_tests/cli/run_cli_status_tests.sh` (blok strict-args).

## Cast literal tanpa konteks di backend default

`println(2 as Int64)` lolos `check` dan jalan di legacy, tetapi backend
default menolak: operand bertipe `integer literal` tidak dikenal
admission. Operand literal tanpa konteks kini memakai tipe defaultnya
(integer → `Int32`, float → `Float64`) di admission dan builder,
persis semantik legacy termasuk wrap sebelum cast
(`300 as UInt8` → 44, `5000000000 as Int64` → 705032704 di kedua
backend). Fixture `revise_cast_literal.cat` masuk direct suite dengan
stdout eksak; audit 64 program lain (pick nested, Vec, Span reborrow,
same-name cross-module, operator/cast) bersih tanpa silent miscompile.
