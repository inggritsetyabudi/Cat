# Penghapusan signature `claw.toml` — breaking (24 Des 2026)

Keputusan desain teratifikasi 24 Des 2026, mengeksekusi PRD §22 butir 6
(19 Des 2026): signature foreign hanya di kode, dalam blok
`foreign c { ... }`; `claw.toml` hanya konfigurasi
proyek/dependensi dan penautan.

## Breaking

- Entri signature dependensi di `claw.toml` (bentuk lama
  `libc = { version = "...", abi = "c", abs = "safe fn abs(value: Int32) -> Int32" }`)
  **tidak lagi diterima**. Tidak ada masa deprekasi tersisa dan
  tidak ada penolakan bernama khusus bentuk lama: kunci apa pun
  selain `version` di tabel inline dependensi adalah error
  generik kunci config tak dikenal yang menutor bentuk sahnya:

  ```text
  error[CAT0000]: Unknown dependency config key: 'abs'. Hint: a
  dependency entry in claw.toml holds configuration only (for
  example `version`); foreign signatures belong in code, in a
  `foreign c { fn name(...) -> Type }` block, called inside
  `raw { }` behind a safe wrapper.
  ```

- Kode diagnostik deprekasi lama untuk bentuk ini pensiun dan
  tidak dialokasikan ulang; tidak ada sebutannya lagi di
  `compiler/` maupun dokumen aktif. Changelog historis yang
  menyebutnya tidak ditulis ulang.
- Kunci `abi` di tabel dependensi ikut hilang bersama jalur
  signature (ia hanya memberi arti pada kontrak lama), jadi ia
  juga error generik kunci tak dikenal yang sama.
- Migrasi: pindahkan tiap signature ke blok `foreign c` di
  kode dan panggil di dalam `raw { }` di balik wrapper safe;
  `claw.toml` menyisakan `[project]` dan `[dependencies]`
  (versi saja). Kunci penautan tetap belum dipin: hanya libc
  default yang teratasi, library non-libc belum bisa ditautkan.

## Yang dihapus dari compiler

- Parsing signature/kontrak dependensi di config
  (`DependencyFunctionContract`/`DependencySpec`, parsing
  deklarasi dari string config, validasi FFI-stable kontrak
  aman lama) dan registrasi signature impor dependensi.
- Cabang legacy di sema/IR/admission: `rawOnly`/
  `fromForeignBlock` hilang dari metadata external; satu-satunya
  external contract bertipe adalah `foreign c` (raw-only),
  panggilan dependensi tak bertipe tetap opaque, terkurung
  `raw { }`, dan ditolak bernama di admission. Pengecualian
  arity satu-parameter untuk kontrak opaque lama ikut hilang:
  setiap signature ter-resolve kini exact.
- Fixture: `revise_foreign_safe_contract` dimigrasikan menjadi
  `revise_foreign_c_wrappers` (`foreign c` + wrapper safe,
  `claw.toml` normal, output exact sama);
  `revise_foreign_raw_rejected` menjadi dependensi versi-saja
  (panggilan tak bertipe ditolak admission);
  `revise_foreign_aggregate_rejected` menjadi parameter
  `String` pada `foreign c` (ditolak bernama di frontend);
  kasus link-failure runner LLD memakai `foreign c` dengan
  simbol hilang. Kasus frontend baru
  `foreign_c/toml_signature_unknown_key` +
  `foreign_c/toml_signature_tutor` memin error generik di atas,
  dan `foreign_c/workspace_wrappers` memin `claw.toml` normal
  tetap diterima.

## Gate

Toolchain: clang++ SDK LLVM 23.1.3
(`~/workspace/tools/LLVM-23.1.3-Linux-X64`) + ninja portabel
1.12.1 untuk kedua varian (clang sistem tidak ada di PATH VM).
Build produk dan no-LLVM (`-DCLAW_WITHOUT_LLVM=ON`) selesai
rc=0 dengan 0 warning compiler. Frontend runner:
`[frontend/pass] 1032 counted cases`. ctest produk 14/14,
ctest no-LLVM 6/6. Probe: config signature lama ditolak error
generik di atas (rc=1); `revise_foreign_c_scalar.cat` dan
`revise_foreign_c_wrappers/` (claw.toml normal) exact
debug+release. Grep kode diagnostik lama: nol di `compiler/`
dan dokumen aktif (hanya changelog historis yang menyebutnya).
