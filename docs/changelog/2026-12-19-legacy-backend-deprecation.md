# Deprecation backend legacy `CAT0302` — 19 Desember 2026

Fase 2 rencana pensiun runtime C + jalur legacy clang, atas otorisasi
the author. Backend legacy `--native-backend=clang` (emitter teks + runtime
C `compiler/claw_runtime/legacy/native_runtime.c` + clang eksternal) kini
deprecated; belum dihapus.

## Perilaku

- Memilih `--native-backend=clang` secara eksplisit mencetak tepat
  satu peringatan berkode English gaya tutor di stderr, sebelum
  progress build, lalu build/run berjalan persis seperti sebelumnya
  (debug dan `--release` sama-sama tetap sukses; deprecation bukan
  warning sumber, jadi tidak menjadi error release):

  ```text
  warning[CAT0302]: the legacy '--native-backend=clang' backend is deprecated and will be removed in a future release
   = help: remove '--native-backend=clang' to use the default 'llvm-direct-lld' backend (no external clang); this build still uses the legacy backend
  ```

- Kode `CAT0302` dialokasikan di keluarga warning `03xx` sesudah
  `CAT0301` (dead code), terdaftar di
  `compiler/claw_frontend/diagnostics/diagnostics.cpp`; dicetak driver
  (`printLegacyBackendDeprecationWarning`) karena tidak punya span
  sumber. Header amber + `= help:` cyan di terminal warna, polos
  saat non-interaktif/`NO_COLOR`/`TERM=dumb`, sama seperti
  diagnostik build lain. Tanpa kata lifetime.
- Build default (tanpa flag) dan `--native-backend=llvm-direct-lld`
  eksplisit tidak mencetak peringatan apa pun. Command line yang
  ditolak (mis. flag backend dobel) juga tidak memperingatkan:
  backend belum terpilih untuk sebuah build.
- Varian no-LLVM: backend legacy adalah satu-satunya backend native
  yang disertakan build itu, jadi baris help-nya jujur berbeda —
  tidak menyuruh membuang flag di sana:

  ```text
   = help: the replacement is the product compiler's default 'llvm-direct-lld' backend (no external clang), which this no-LLVM build does not include; this build still uses the legacy backend
  ```

- Usage (`claw --help`) kini menyebut `clang (deprecated legacy
  path)`. Diagnostik yang menunjuk ke flag legacy (penolakan
  no-LLVM, batas admission default) kini menyebutnya
  `deprecated --native-backend=clang` / `deprecated legacy
  external-clang path`, bukan menyajikannya sebagai jalur biasa.

## Beku paritas + arah

- Paritas legacy dibekukan: fitur bahasa baru tidak wajib
  diimplementasikan di runtime C; bugfix keamanan di runtime C
  tetap wajib.
- Prioritas kelengkapan adalah frontend-first
  (sema/HIR/MIR/LIR) plus backend default. Pensiun runtime C dan
  penghapusan legacy yang sebenarnya tetap pekerjaan masa depan
  yang wajib dan menjadi bottleneck: tutup/putuskan divergensi
  teks-vs-default yang tersisa, deprecation berdiri satu milestone
  penuh, lalu backend + runtime C dihapus dan flag ditolak
  diagnostik berkode yang menyebut default sebagai pengganti.
  Deprecation adalah pemberitahuan, bukan penghapusan; sampai
  penghapusan itu mendarat, jalur legacy tetap ada, tetap build,
  dan tetap satu-satunya backend native varian no-LLVM.
- Docs diperbarui: `docs/compiler/STATUS.md` (baris Native tools +
  seksi deprecation bertanggal), `docs/getting_started/CLI.md`,
  `docs/getting_started/BUILDING.md`, `AGENTS.md` repo. Label G2
  tidak berubah.

## Bukti

- TDD RED dulu: tes CLI baru gagal di binary baseline
  (`legacy build must print the CAT0302 deprecation exactly once`,
  stderr hanya `Completed ...`), lalu GREEN sesudah implementasi.
- `compiler/claw_tests/cli/run_build_ux_tests.py` kini mem-pin: teks persis
  CAT0302 + help sesuai varian (produk/no-LLVM dideteksi dari
  `claw --version`), tepat sekali, legacy debug + `--release`
  tetap build dan executable-nya jalan exact, `claw run` legacy
  warning di stderr dengan stdout program bersih, build default
  tanpa CAT0302/deprecated (produk: build+run exact; no-LLVM:
  ditolak bernama tanpa CAT0302), `llvm-direct-lld` eksplisit tanpa
  peringatan, flag dobel gagal tanpa peringatan.
- Gate (PATH=/usr/bin, clang 18.1.3; SDK LLVM 23.1.3 lokal):
  build produk 0 warning, build no-LLVM 0 warning;
  `run_build_ux_tests.py` hijau di kedua varian;
  `run_cli_status_tests.sh` + `run_diagnostic_format_tests.sh`
  hijau (produk); frontend 569 counted cases hijau;
  ctest produk 10/10, ctest no-LLVM 3/3. Verifikasi manual teks
  persis kedua varian + default tanpa peringatan. Catatan jujur:
  di tengah gate VM restart dan toolchain drift (ninja/clang++
  hilang, lalu dipulihkan replay apt; libzstd.a menyusul) — build
  baseline produk selesai sebelum restart, sisanya sesudah
  toolchain pulih, semua 0 warning.
