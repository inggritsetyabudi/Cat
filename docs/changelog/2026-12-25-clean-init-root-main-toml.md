# 2026-12-25 — `claw clean` root aman, `claw init` root `main.cat`, TOML invalid ditolak `CAT0005`

- `claw clean`: root wajib folder project (ada `claw.toml`). File reguler
  tidak lagi dipromosikan ke folder induknya (sebelumnya
  `claw clean main.cat` menghapus artefak folder induk); root symlink
  di-resolve dan dinilai dari target aslinya; filesystem root, folder
  home, folder yang memuat home, dan folder tanpa `claw.toml` ditolak
  tanpa menghapus apa pun. Scope persis dokumentasi: default
  `target/debug/` + `target/release/` + legacy `build/`, `--cache`
  hanya `target/build/cache/`, `--all` seluruh `target/` + `build/`.
  Semua path in-scope di-preflight sebelum penghapusan pertama: path
  artefak berupa symlink hanya kehilangan link-nya, intermediate
  symlink (`target/`, `target/build/`) atau bukan-folder di path
  artefak menolak seluruh clean. Pesan menyebut tiap path yang
  dihapus dengan jumlah entri nyata plus ringkasan exact (sebelumnya
  pesan menyebut `target/build` yang tidak dihapus mode default).
- `claw init`: template selaras kontrak root — `main.cat` di root
  folder dan `entry = "main.cat"` (sebelumnya `src/main.cat`, melawan
  SPEC/README/CLI). Nama folder menjadi nama project dengan escape
  TOML yang benar: `bad"name`, `bad\name`, spasi, dan unicode
  round-trip persis; nama bukan UTF-8 ditolak bertutor sebelum apa
  pun dibuat. Semua penolakan dicek sebelum menulis (semua-atau-
  tidak): `claw.toml` yang sudah ada, `main.cat` symlink/folder
  (tidak pernah ditulis tembus), dan folder tujuan bukan folder
  meninggalkan keadaan persis semula; `main.cat` reguler yang sudah
  ada dipertahankan dan dilaporkan. `main.cat` ditulis sebelum
  `claw.toml` (manifest = penanda commit, init terputus bisa diulang).
  Layout entry `src/main.cat` dihapus dari loader, validasi entry,
  dan validasi `claw.toml`/`claw.yaml`: workspace tanpa root
  `main.cat` adalah `error[CAT0004]` bertutor memindahkan file ke
  root.
- Parser `claw.toml`: string satu baris TOML yang sebenarnya — basic
  `"..."` dengan escape divalidasi dan di-decode (`\"`, `\\`, `\n`,
  `\uXXXX`, `\UXXXXXXXX`, tolak escape invalid/surrogate/kontrol
  mentah), literal `'...'` tanpa escape, kutip penutup wajib akhir
  nilai (sebelumnya `"bad"name"` dan `"bad\qname"` lolos sebagai
  nilai rusak), teks sesudah kutip, string tak tertutup, kunci
  duplikat, dan file bukan UTF-8 ditolak. String multiline valid
  TOML tetapi di luar subset `claw.toml`, ditolak bernama dengan
  bentuk satu baris. Semua error config kini `error[CAT0005]`
  (sebelumnya bucket generik `CAT0000`) dengan alasan + hint tutor,
  dan berlaku sama di `check`, `validate`, dan `build`.
- Lisensi template: `claw init` tidak lagi menulis field
  `license` (sebelumnya `license = "MIT"`, sedangkan repo
  C@/Claw berlisensi Apache-2.0). Keputusan desain teratifikasi 25 Des 2026:
  compiler tidak memilihkan lisensi project pemakai; field
  `license` yang ditulis pemakai sendiri di `claw.toml` tetap
  diterima parser.
- Test: blok clean/init/TOML di `run_cli_status_tests.sh` (file
  reguler, project sah exact per mode, path tidak ada, tanpa marker,
  home/ancestor/root, symlink root/artefak/intermediate, file di
  path artefak, init root + nama quote/backslash/spasi/unicode,
  non-UTF-8, symlink `main.cat`, `main.cat` dipertahankan, 11 varian
  TOML invalid `CAT0005` di check+validate, satu di build tanpa
  artefak, literal/escape valid decode exact, src-only `CAT0004`);
  fixture project `run_build_ux_tests.py` pindah ke root `main.cat`.
