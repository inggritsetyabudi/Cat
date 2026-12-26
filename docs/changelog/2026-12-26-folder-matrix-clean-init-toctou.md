# 2026-12-26 — Matriks folder satu aturan per verb, clean/init fd-pinned anti symlink-swap

- Aturan folder diselaraskan ke kontrak terkunci untuk semua verb
  project (`check`/`validate`/`build`/`run`/`llvm`/`hir`/`mir`/
  `lir`/`mir-check`), sebelumnya beda-beda per verb: folder tanpa
  `claw.toml` yang berisi `main.cat`+modul diterima `check`/`build`
  sebagai project tanpa manifest tetapi ditolak `run`; folder berisi
  tepat satu `.cat` diterima `run` (dicari rekursif) tetapi ditolak
  verb lain; subfolder project (`proj/src`) menjadi package root
  sendiri dan menulis output ke `src/target/...`; file modul di
  subfolder menjadi entry-nya sendiri (tutor "tambah `fn main` ke
  file ini" yang menyesatkan); `hello.cat` dengan sibling `main.cat`
  atau ancestor `main.cat` mana pun menjadi structured dan menulis
  `target/...` bukan `build/hello`; ejaan manifest arsip
  (`claw.yaml`/`claw.yml`/`project.toml`/`project.yaml`/`project.yml`)
  diterima sebagai bentuk kedua. Sekarang satu aturan, ditegakkan
  `ProjectLoader::load`:
  project adalah persis folder berisi `claw.toml` (entry root
  `main.cat`, output `target/debug|release/<name>` di root project;
  input folder/`claw.toml`/root `main.cat` sama), tanpa `claw.toml`
  hanya satu file standalone (output `build/<stem>` di
  samping file, `main.cat` tunggal termasuk; import lokal ditolak
  bertutor `claw init`), folder tanpa `claw.toml` — kosong, satu
  `.cat`, `main.cat`+modul, maupun subfolder project — ditolak semua
  verb project bertutor bentuk yang benar (init/file tunggal/root
  project), dan ejaan manifest lama ditolak bernama (manifest
  hanya `claw.toml`; parser YAML dihapus, bukan soft-delete).
  File yang dinamai eksplisit tetap dimuat apa adanya apa pun
  ekstensinya — perilaku integration batch 28 (`claw build
  collide/foo.ll collide/foo` sukses, source utuh) tidak
  dibalik sepihak; mengetatkannya jadi khusus `.cat` adalah
  keputusan permukaan yang masih terbuka. `doc` tetap khusus `.cat` seperti
  terdokumentasi. File modul di dalam project (ancestor
  `claw.toml` terdekat menang, project bersarang root sendiri)
  dicek/diinspeksi dalam konteks project oleh
  `check`/`llvm`/`hir`/`mir`/`lir`/`mir-check`, tetapi
  `build`/`run`/`validate`/`llvm --release` menolaknya bertutor
  root project karena `fn main` hanya di root `main.cat`; `fn main`
  di modul subfolder (termasuk `src/main.cat`) tetap ditolak
  `check`. `claw run` tanpa input berarti folder saat ini harus
  root project. `fmt`/`doc`/`clean`/`init` tetap alat file/project
  dengan bentuknya sendiri: `fmt` file eksplisit apa adanya
  atau folder rekursif khusus `.cat`,
  `doc` satu file `.cat` (folder ditolak bertutor; dokumentasi
  workspace-wide belum dibuat), `clean` hanya root project
  (subfolder ditolak bertutor root). Fixture workspace test
  (106 folder `main.cat`+modul) kini membawa `claw.toml` seperti
  project pemakai; generator workspace fuzz/diagnostic/build-UX
  menulis manifest yang sama. Tabel bentuk input kanonis di
  `docs/getting_started/CLI.md` (Input forms); README/BUILDING/SPEC
  diselaraskan. Perubahan perilaku yang disengaja: `claw run
  <folder-satu-file>` dan `claw run` di folder satu file kini
  ditolak bertutor file-nya langsung/`claw init`; `main.cat`+modul
  tanpa `claw.toml` ditolak bertutor init; output `main.cat`
  tunggal pindah `target/debug/main` → `build/main`.
- TOCTOU `claw clean`/`claw init` dikeraskan fd-relative di POSIX
  (`compiler/claw_driver/driver_fs.h`): sebelumnya preflight
  `symlink_status` lalu `remove_all`/`ofstream` by path, sehingga
  symlink yang ditukar di antara cek dan hapus/tulis mengalihkan
  operasi ke luar project. Sekarang root project dan tiap folder
  intermediate di-pin sebagai fd direktori terbuka
  (`openat(O_NOFOLLOW)` per komponen dari path kanonis), artefak
  dihapus relatif terhadap parent ter-pin dengan stat
  `AT_SYMLINK_NOFOLLOW` rekursif (symlink di level mana pun hanya
  kehilangan link-nya, tidak pernah diikuti; artefak yang ditukar
  jadi symlink sesudah preflight kehilangan link saja; intermediate
  yang ditukar tidak bisa mengalihkan penghapusan), dan `init`
  mem-pin ancestor yang ada, membuat folder yang hilang dengan
  `mkdirat`+pin `O_NOFOLLOW`, lalu membuat `main.cat`/`claw.toml`
  `O_CREAT|O_EXCL|O_NOFOLLOW` di dalam folder ter-pin (symlink yang
  ditanam sesudah preflight tidak pernah ditulis tembus, file yang
  ada tidak pernah ditruncate; `main.cat` reguler yang ada tetap
  dipertahankan, manifest tetap penanda commit, folder buatan init
  di-rollback saat gagal). Batas jujur: penggantian direktori
  artefak dengan direktori nyata lain di dalam namespace ter-pin
  tetap terhapus isinya (penghapusan terkurung namespace ter-pin),
  bind mount di dalam tree dilewati seperti direktori biasa, dan
  jalur non-POSIX mempertahankan implementasi path-based dengan
  penolakan preflight yang sama — belum terbukti live, Windows
  tetap tanpa backend native. Probe swap deterministik (tukar
  intermediate/artefak/symlink tanam sesudah preflight, target luar
  utuh byte-per-byte, hitungan exact) di unit test baru
  `claw-driver-fs-tests` (ctest `driver-fs`); matriks folder exact
  dan kasus symlink clean/init tambahan di
  `run_cli_status_tests.sh`.
- Diagnostik tanpa span tidak lagi kehilangan tutornya:
  `formatDiagnostic` mengekstrak `Hint:` menjadi help tetapi
  membuangnya pada jalur tanpa span, sehingga semua penolakan
  aturan folder kehilangan petunjuk `claw init`/root-nya;
  sekarang `= help:` selalu dicetak.
- Belum diputuskan, tidak diimplementasikan sepihak: argumen
  program `claw run ... -- args` (saat ini `--` unknown option,
  positional kedua adalah output path, dan belum ada API args/env
  di bahasa — bentuk pemisah, isi argv, dan tipe API keputusan
  permukaan) dan signature di output `claw doc` (saat ini judul
  nama + teks doc saja, terpin golden; bentuk render signature
  fn/shape/choice/contract keputusan format).
- Gate (GNU/Linux x86_64, SDK LLVM 23.1.3 clang++, Unix
  Makefiles Release, `-j2`): build `claw`+`claw-driver-fs-tests`
  0 warning; probe matriks empiris 7 verb x 18 bentuk input +
  6 `run` tanpa input sebelum/sesudah; CLI status tests lolos
  (termasuk matriks folder exact); build-UX lolos; doc command
  lolos; frontend 1356 kasus terhitung lolos; ctest
  `driver-fs`/`mir-analysis`/`syntax-form-inventory`/
  `frontend-inventory-audit`/`diagnostic-quality` 5/5 dan
  `native-direct-lld-integration`/`public-examples-default`
  2/2; property-fuzz `--check-only` 922/922 (mode native penuh
  dan ctest 17/17 tidak dijalankan di irisan ini).
