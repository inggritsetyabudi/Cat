# Suffix executable mengikuti target OS — 24 Des 2026

Di atas `941f1e1` (main, PR #121). review menyoroti hasil
pengetesan Linux masih bernama `.exe` padahal nama binary harus
menyesuaikan target OS-nya.

## Masalah

Isi binary sudah ELF Linux dan jalan, tetapi namanya warisan era
Windows: dua tempat driver menghardcode `.exe` tanpa cek OS —
`defaultNativeOutputPath` single-file selalu `build/<nama>.exe`,
dan output eksplisit tanpa ekstensi selalu ditambah `.exe`.
Project terstruktur `target/debug/<nama>` sudah benar tanpa
ekstensi, jadi dua jalur default tidak konsisten. Probe sebelum
di Linux: `claw build hello.cat` menghasilkan ELF
`build/hello.exe`; `claw build hello.cat explicit-out`
menghasilkan `explicit-out.exe`.

## Yang berubah

- Satu sumber kebenaran `nativeExecutableSuffix()` di
  `compiler/claw_driver/native_build.h`: `.exe` hanya Windows,
  kosong di Linux/macOS. Claw membangun untuk host target hari
  ini, jadi suffix mengikuti platform host; bila
  cross-compilation datang, suffix wajib berasal dari target
  triple, bukan host — dicatat di komentar fungsi itu.
- Nama default single-file (`build/<nama>`) dan terstruktur
  (`target/debug|release/<nama>`) sama-sama memakai suffix itu,
  jadi Windows terstruktur kini juga `.exe` dan Linux/macOS
  tanpa ekstensi di kedua jalur. Path `Running`/`Output`
  mengikuti nama yang sama karena berasal dari path hasil build.
- Output eksplisit pengguna dipakai persis apa adanya, tidak
  pernah ditambah suffix. Nama eksplisit `.exe` pilihan pengguna
  tetap `.exe` di platform mana pun.
- Tes: asersi output default di `run_build_ux_tests.py` dan
  `run_native_path_tests.py` mengikuti suffix target; kasus baru
  eksplisit tanpa ekstensi (tidak boleh muncul saudara `.exe` di
  Linux) dan eksplisit `chosen.exe`. Nama `.exe` lain di harness
  tes adalah path eksplisit pilihan harness, bukan default.
- Dokumen aktif disamakan: `docs/ARCHITECTURE.md`,
  `docs/getting_started/CLI.md`, `docs/getting_started/BUILDING.md`,
  README contoh `src/examples/*`. Changelog historis tidak
  ditulis ulang.

## Probe sesudah (Linux)

`claw build hello.cat` menghasilkan ELF `build/hello` (Output
menunjuk path itu) dan `./build/hello` mencetak `probe-ok`;
`claw build hello.cat explicit-out` menghasilkan `explicit-out`
tanpa saudara `.exe`; `claw build hello.cat chosen.exe` tetap
`chosen.exe`; `claw run hello.cat` baris `Running build/hello`
lalu `probe-ok`.

## Batas jujur

Hanya GNU/Linux x86_64 yang terbukti jalan. Cabang Windows
(`_WIN32` → `.exe`) dan macOS (tanpa ekstensi) adalah keputusan
penamaan di satu fungsi, belum terbukti di platform itu; Windows
CI tetap nonaktif atas keputusan desain teratifikasi.

## Gate lokal

Toolchain drift lagi (clang sistem hilang sesudah reset VM):
gate memakai clang SDK LLVM 23.1.3 + ninja portabel; CI runner
bersih bukti clang 18.

- Build produk 0 warning; `ctest` produk 14/15 dengan
  `native-direct-integration` timeout 240 dtk di bawah beban
  parallel work, diulang sendirian lolos 183 dtk — efektif 15/15.
- Build no-LLVM 0 warning; `ctest` no-LLVM 6/6.
- Frontend `[frontend/pass] 1032 counted cases`.
- `run_build_ux_tests.py` dan `run_native_path_tests.py`
  langsung: keduanya pass, termasuk kasus eksplisit baru.
