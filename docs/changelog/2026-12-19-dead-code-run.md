# Dead code CAT0301 + `claw run` Running — 19 Desember 2026 (lokal)

Keputusan desain teratifikasi: analisis dead code dengan kode diagnostik stabil
`CAT0301`; debug berupa warning oranye kekuningan (amber), release
ditolak dan disuruh perbaiki dulu. `claw run` menampilkan baris
`Running` hijau sesudah `Completed`.

## Dead code (`CAT0301`)

- Implementasi baru `compiler/claw_driver/driver_dead_code.cpp`, dipanggil
  dari `collectProjectWarnings` sehingga `check`/`build`/`run`/
  `validate` dan mode inspeksi semua melaporkannya (`claw doc` tetap
  parse-only). Teks English tutor dengan `= help:`; header warning
  amber `\033[1;38;5;214m` di terminal warna, tanpa ANSI saat
  non-interaktif/`NO_COLOR`/`TERM=dumb`.
- Cakupan konservatif, semua terbukti dari AST saja:
  - statement sesudah `return`/`stop`/`skip` tanpa syarat, sesudah
    `if`/`else` atau `pick` yang semua cabangnya meninggalkan blok
    (`pick` wajib punya catch-all `_` sebagai bukti cakupan), atau
    sesudah `loop`/`loop true` tanpa `stop` yang menargetkannya;
  - cabang mati `if true`/`if false` (termasuk `not` literal) dan
    badan `loop false`;
  - binding lokal `val`/`var` yang nilainya tidak pernah dibaca
    (assign `=` biasa adalah tulis, bukan baca; compound assignment
    dan assign lewat binding borrow adalah baca);
  - fungsi privat top-level yang tidak terjangkau dari `main`,
    fungsi `share`, method, contract method, atau initializer
    `static` — termasuk helper yang hanya dipanggil kode mati lain.
- Pengecualian: `share`, `main`, deklarasi tanpa badan
  (foreign/contract), dan binding `_`. Tidak dilaporkan (sengaja):
  parameter tak terpakai, binding pattern/scan/try, shape/choice/
  static tak terpakai, kondisi konstan selain literal Bool, dan isi
  blok `raw` selain penghitungan pemakaian nama. Cabang `pick`
  duplikat/sudah tercakup tetap error semantik di semua profil,
  tidak diduplikasi sebagai CAT0301.
- Release: warning ditampilkan sebagai `error[CAT0301]` plus ringkasan
  `error[CAT0008]: warnings are treated as errors in a release build,
  and dead code (CAT0301) must be fixed before release. ...`, exit 1,
  tanpa executable. Berlaku juga `claw run --release`.
- Fixture yang dibangun `--release` oleh suite direct/object/lld/
  composition dibersihkan dari dead code-nya (kondisi literal menjadi
  variabel Bool, binding tak terbaca menjadi `val _`/dibaca eksplisit,
  fungsi privat tak terpakai dipanggil, statement tak terjangkau
  sesudah Never dihapus) tanpa mengubah stdout; golden MIR terkait
  diregenerasi dan diff-nya persis edit fixture. Bukti
  unreachable-sesudah-Never kini di fixture dead-code debug.
- Residual yang ditemukan saat pembersihan fixture (bug lama, bukan
  dari irisan ini): `println(if flag { return } else { return })`
  dengan kondisi non-literal gagal `error[CAT0000]` MIR
  inst-after-terminator di backend default; bentuk literalnya lolos
  karena terlipat. Belum diperbaiki di irisan ini.
- Residual lain: warning semantik (mis. ekspresi non-final CAT0006)
  yang muncul sesudah tahap collect-warnings belum ikut ditolak
  release; yang ditolak eksplisit adalah warning tahap
  parse/doc/module/dead-code.

## `claw run` Running

- `run` kini memakai progress build yang sama dengan `build`:
  animasi satu baris hanya di TTY, non-interaktif bersih tanpa ANSI.
- Sesudah ringkasan `Completed ... build in ...s` (stderr) tercetak
  `     Running <path>` dengan label hijau tebal di terminal warna,
  lalu output program di stdout. Path relatif terhadap working
  directory bila binary di bawahnya (`target/debug/<name>` untuk
  project, `build/<name>.exe` untuk single file), absolut bila tidak.
  Berlaku project folder, single file, dan output eksplisit.

## Bukti

- Fixture frontend `revise_dead_code.cat` (9 diagnostik CAT0301 persis
  + pengecualian `share`/`_`) dan `revise_dead_code_clean.cat`
  (tanpa false positive) di suite frontend: 543 kasus terhitung hijau.
- CLI build-UX: debug warning, release error CAT0301+CAT0008 tanpa
  executable, `claw run` single-file dan project
  (`Running target/debug/my_project`), urutan Completed→Running,
  stdout program bersih, non-interaktif tanpa ANSI/`\r`.
- CLI status PTY: token amber `warning[CAT0301]` dan hijau
  `     Running` persis, `NO_COLOR`/`TERM=dumb` tetap polos
  (16 kasus cli-status hijau).
- Gate: build product LLVM 23.1.3 dan no-LLVM hijau; ctest product
  9/9, ctest no-LLVM 2/2; `run_all_tests.sh` varian no-LLVM 17/17
  suite hijau. Korpus fixture: 383 CAT0301 di 245/702 file `.cat`
  (fixture memang sengaja memuat binding/cabang mati untuk bukti
  lowering/drop; hanya yang dibangun release yang dibersihkan),
  contoh publik bersih.
