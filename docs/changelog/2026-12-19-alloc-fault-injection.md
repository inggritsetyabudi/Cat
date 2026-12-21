# Fault injection alokasi Vec/Arena — 19 Desember 2026

Menutup celah kejujuran yang dinyatakan di
[`2026-12-19-vec-push-pop.md`](./2026-12-19-vec-push-pop.md): jalur
kegagalan alokasi `Vec.try_push` dan `Arena.try_alloc` sebelumnya
code-reviewed, tidak dieksekusi. Sekarang keduanya dieksekusi.

## Mekanisme

- Harness test-only `compiler/claw_tests/codegen/native/run_alloc_fault_tests.py`
  membangun program Cat biasa, lalu menjalankannya di bawah
  interposer `LD_PRELOAD`
  (`compiler/claw_tests/codegen/native/fault_injection/fail_alloc.c`) yang
  menggagalkan satu request `malloc`/`realloc` persis. Interposer
  tidak ter-link ke compiler dan tidak masuk program hasil build;
  tidak ada permukaan bahasa/API baru dan tidak ada perilaku env
  tersembunyi di program normal.
- Ukuran request diturunkan dari runtime dan ditulis di fixture:
  `Vec[Int32]` cap 4 → 8 adalah realloc 32 byte; payload Arena
  `Label` stride 32 memberi blok 2048 slot, request blok
  65536 + alignment 8 + stash pointer 8 = 65552 byte, dan direktori
  blok pertama adalah realloc 8 byte. Bila runtime berubah, gate
  gagal keras dan ukuran harus diturunkan ulang.
- Terdaftar sebagai ctest `native-alloc-fault` di kedua varian dan
  sebagai suite di `compiler/claw_tests/run_all_tests.sh`. Compiler produk
  menjalankan backend default tanpa flag dan legacy
  `--native-backend=clang`; varian no-LLVM menjalankan legacy saja
  dan menyebut scope itu di ringkasannya. Linux/glibc saja karena
  mekanismenya interposisi allocator `LD_PRELOAD`.

## Yang dibuktikan

- `try_push`: realloc pertumbuhan gagal → `Some(value)` kembali,
  len dan isi Vec tidak berubah, retry tersimpan (`None`).
- `try_alloc`: realloc direktori blok dan malloc blok payload
  digagalkan terpisah → keduanya `None`, arena tetap kosong, retry
  tersimpan. Payload owned `Label { text: String, .. }` yang gagal
  di-drop tepat sekali: harness menghitung alokasi/free buffer
  String 3 byte (2 alokasi, 2 free, tanpa overflow tracking).
- `push` dan `alloc` infallible: kegagalan yang sama meng-abort
  dengan diagnostik fatal persis (`fatal: Vec allocation failed.` /
  `fatal: Arena memory allocation failed.`), tanpa stdout.
- Kontrol tanpa injeksi untuk kedua fixture exact, jadi hasil OOM
  tidak bisa lolos karena fixture yang memang selalu gagal.

## Label G2

Tidak ada label baru dan tidak ada label yang naik: bukti ini masuk
`G2-PRD-2-VEC-GROWTH` dan `G2-ARENA-FINAL` yang sudah
`[diterima compiler]`; ledger tetap 476 ID. Residual OOM di baris
Vec-growth dihapus; residual elemen staged dan
truncate/clear/reserve/shrink_to_fit tetap. Pool/bump Arena tetap
residual v1.x.

## Gate

- Build produk dan no-LLVM Release: rc 0, 0 warning; build
  sanitizer kedua varian juga 0 warning.
- Frontend 569 counted cases; ctest produk 10/10 (termasuk
  `native-alloc-fault`, `native-default-matrix`,
  `native-direct-sweep`), ctest no-LLVM 3/3.
- `run_all` lolos di compiler produk (14 eksekusi fault-injection
  exact: default + legacy) dan no-LLVM (7 eksekusi: legacy saja).
- Sanitizer bersih: `run_all` no-LLVM ASan/UBSan dan ctest produk
  sanitizer 9/9 (tanpa `native-direct-sweep`, pola CI), 0 laporan.
- PATH-spy: build default fixture Vec dengan PATH berisi hanya
  wrapper spy clang/gcc/ld/lld, log invokasi 0 byte, program
  berjalan exact.
- Catatan lingkungan lokal: clang sistem 18.1.3 hilang (drift VM,
  apt terkunci); gate lokal memakai clang SDK LLVM 23.1.3 di depan
  PATH. CI Linux adalah gate merge.
