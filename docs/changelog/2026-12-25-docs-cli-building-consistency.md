# Konsistensi README/CLI/BUILDING: contoh, output workspace, tabel command, clean, sibling — 25 Des 2026

Lima temuan audit eksternal (independent external audit, lingkup terbatas materi publik)
divalidasi mandiri terhadap README, `docs/getting_started/CLI.md`,
dan `docs/getting_started/BUILDING.md` pada main `6efc857`, lalu
diperbaiki atas persetujuan desain teratifikasi. Dokumentasi saja.

1. Contoh Build and run README dipisah dua direktori yang benar:
   build compiler dari root repo, lalu check/build/run dari
   direktori berisi `hello.cat` di luar repo.
2. Aturan output umum CLI (dan kalimat sejajar di BUILDING) kini
   menyebut pengecualian workspace terstruktur:
   `target/debug/<name>` / `target/release/<name>`, di samping
   default standalone `build/<name>`, suffix `.exe` Windows saja.
3. Tabel command disinkronkan: README menambah `validate`, `llvm`,
   `init`; tabel CLI menambah `mir-check`.
4. Baris `claw clean` README kini menyebut cakupan persisnya:
   default `target/debug/` + `target/release/` + legacy `build/`,
   `--cache` hanya `target/build/cache/`, `--all` seluruh
   `target/` plus legacy `build/`.
5. BUILDING kini menyebut sibling `.ll` dan `.cat.o` yang
   dipertahankan, sejajar CLI.
