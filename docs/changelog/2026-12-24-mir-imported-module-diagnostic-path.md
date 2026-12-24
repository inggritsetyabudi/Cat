# Path diagnostik temuan MIR modul impor benar di build — 24 Des 2026

Menutup residual yang dicatat jujur di
[gerbang MIR `claw check`](2026-12-24-check-mir-gate.md) di atas
main `81ed9e9` (PR #123): temuan gerbang MIR dari modul impor
menunjuk file entry saat `build` (dan `lir`/`llvm`), karena batas
MIR→LIR tidak membawa path sumber; hanya `check` yang benar,
lewat peta nama-modul→path yang dibangun driver khusus untuk
cabang itu.

## Probe sebelum perubahan (basis `81ed9e9`)

Fixture `mir-check-imported-escape/` yang sudah ada: escape
borrow temporary `part = Some(make().view())` di
`src/lib.cat:17:5` (`share fn leak_len`, `share shape Box`),
diimpor `main.cat` (10 baris). Hasil persis:

- `claw check`: `error[CAT0202]` menunjuk
  `.../mir-check-imported-escape/src/lib.cat:17:5` dengan snippet
  baris 17 dan tutor yang benar.
- `claw lir`, `claw llvm`, `claw build`: kode, pesan, dan tutor
  sama, tetapi path menunjuk
  `compiler/claw_tests/ir/fixtures/mir-check-imported-escape/main.cat:17:5`
  — file entry yang tidak punya baris 17, jadi snippet hilang.
- Escape yang sama di file entry tunggal: `check` dan `build`
  sama-sama benar menunjuk file itu. Jadi yang rusak hanya
  path temuan dari modul bukan-entry di jalur build.

Akar masalah: `enforceMirCheck` menerima peta
nama-modul→path opsional; hanya cabang `check` di driver yang
mengisinya. Jalur build (`buildNativeExecutable` →
`buildLirProgram` → batas MIR→LIR) memanggilnya tanpa peta,
jadi `Diagnostic.path` kosong dan formatter jatuh ke file
entry dengan line/column milik modul impor. Peta berbasis nama
juga memaksa fallback entry untuk nama modul duplikat.

## Perubahan

Path sumber sekarang ikut unit-nya, satu cara untuk semua
command, tanpa mengubah semantik terima/tolak:

- `MirUnitView::sourcePath` diisi driver dari `unit.path` tiap
  unit; `buildMirProgram` membawanya ke
  `MirModule::sourcePath`. Jalur entry-only `lir`/`mir-check`
  menstempel path unit entry dengan cara yang sama.
- `checkMirProgram` menstempel `MirFinding::sourcePath` dari
  modul asal tiap temuan (placeholder, struktural, drop, move,
  borrow), jadi dua modul bernama sama pun menunjuk file
  masing-masing — tidak ada lagi fallback nama duplikat.
- `enforceMirCheck` memakai `finding.sourcePath` dan parameter
  peta `modulePaths` dihapus; peta nama→path di cabang `check`
  driver ikut dihapus. MIR rakitan tangan (test unit) yang
  path-nya kosong tetap jatuh ke file entry seperti sebelumnya.

Efek samping yang disengaja: diagnostik gerbang MIR untuk file
entry tunggal kini menunjuk path unit yang sama seperti
diagnostik sema/ownership (sebelumnya `build` memakai path
persis seperti diketik di command line, `check` path unit);
kode, span, snippet, dan tutor tidak berubah.

## Bukti

Probe sesudah perubahan, perintah yang sama persis:
`check`, `lir`, `llvm`, dan `build` atas
`mir-check-imported-escape/main.cat` semuanya menolak rc 1
dengan diagnostik identik — `error[CAT0202]` di
`src/lib.cat:17:5`, snippet `part = Some(make().view())`,
tutor "Keep the owner in its own variable first, then borrow
from that variable", tanpa kata lifetime; `build` tidak
menghasilkan executable. Escape di entry tunggal tetap benar
di `check` dan `build`.

Regresi terpaku di `run_mir_check_tests.sh`: seksi
imported-escape kini menjalankan `check`+`lir` selalu dan
`llvm`+`build` pada binary produk (varian frontend-only
menolak keduanya by name sebelum gerbang; `lir` memaku batas
yang sama di sana), menegaskan `src/lib.cat:17:5`, snippet,
tutor, tidak ada path `main.cat`, dan build tidak menghasilkan
executable.

Gate (clang SDK LLVM 23.1.3, Release): build produk dan
no-LLVM (`-DCLAW_WITHOUT_LLVM=ON`) rc 0;
`run_mir_check_tests.sh` lulus di binary produk (termasuk
`llvm`+`build` imported-escape) dan frontend-only
(`check`+`lir`); ctest produk 15/15, no-LLVM 6/6;
`run_all_tests.sh` rc 0, semua suite lulus (frontend 1057
counted cases, property-fuzz 628 cases) dengan `CXX`/PATH
menunjuk clang SDK, karena suite windows-argv memanggil
`clang++` dari PATH dan apt clang tidak ada di VM ini.
