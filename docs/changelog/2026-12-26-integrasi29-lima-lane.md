# Batch integrasi 29: lima irisan di atas main batch integrasi 28 — 26 Des 2026

Basis `ecb1fe60` (main PR #134). Lima slice cherry-pick berurutan
layout → cli → docs → parity → closure, konflik diselesaikan union
tanpa membuang perilaku irisan mana pun:

- **Layout**: instansiasi generik bersarang finite (`Wrap[Wrap]`
  sah), expanding generik ditolak bernama cap 128, lubang drop
  static `Pool[Wrap[Wrap[String]]]` ditutup, claim closure stamp
  root, diagnostik modul asal.
- **CLI**: satu aturan folder semua verb (folder tanpa `claw.toml`
  ditolak `CAT0004` bertutor init, subfolder project ditolak,
  standalone `main.cat` → `build/main`, standalone import lokal
  `CAT0003`), parser `claw.yaml` dihapus total ditolak bernama,
  clean/init fd-pinned `openat`/`O_NOFOLLOW`/`O_EXCL` anti
  symlink-swap TOCTOU + unit test driver-fs, Hint tutor diagnostik
  tanpa span diperbaiki. Docs irisan yang masih menyebut standalone
  `main.cat` menulis `target/debug/main` kalah oleh perilaku CLI
  ini di README/BUILDING/CLI; perubahan clean docs (intermediate
  non-folder menolak semua mode) sudah tercakup implementasi
  fd-pinned CLI dan test-nya lolos di union.
- **Docs**: PRD/FFI/SFI/STATUS/SPEC stale direkonsiliasi bukti,
  Float32 foreign lower tetapi `fabsf` gagal link libm dinyatakan
  eksplisit, relink sanitizer 26 situs + composition + float +
  division ke modul gabungan `--sanitizer-library`, temuan audit
  P3 (clean intermediate non-folder, help perintah hanya
  sendirian, toml non-UTF8 snippet `?`, BOM/identifier unicode
  bertutor).
- **Parity + closure (overlap signature owned + static closure
  take + appendix)**: admission signature/tangkapan closure
  native tepat tipe yang teresolusi — owned/agregat/borrowed/fn
  bersarang/Unit/Span/Str, ABI thunk = fn bernama, tangkapan
  borrowed-storage dan zero-size, `Vec[fn].default()`, helper
  param-escape berbahaya `CAT0202`, return `a + b` Str satu
  `CAT0101` bertutor f-string, pick temporary `CAT0201`,
  `llvm --release` library `CAT0004` — digabung dengan carrier
  closure transient sah exact/berbahaya `CAT0202`/`0201`, lubang
  `Maybe[fn]` payload ditutup, carrier temporer
  `Result[ref]`/`Maybe[ref]` exact, tangkapan pinjam
  Str/ref/`Maybe[Span]` native, writable `Span[fn]` exact (push
  tetap `CAT0202`), static closure take exact, setter field
  lewat index exact. Fixture staged closure (move capture Span,
  signature Span, signature fn bersarang) menjadi fixture native
  exact karena admission parity membuktikannya; escape move
  capture Span tetap `CAT0202` di check (probe integrasi).
  Helper ABI closure duplikat slice closure dihapus, satu
  klasifikasi `fn_param_is_address`/`fn_return_is_indirect`
  parity yang dipakai; backstop admission tangkapan pinjam
  `ref mut` carrier baca-saja slice closure dipertahankan.
- **Fix integrasi**: klasifikasi alamat `ref mut` parity
  mengecualikan pointee view `Span`/`Str` — parameter
  `ref mut Span[T]`/`ref mut Str` mempertahankan ABI slice
  direct SysV (harness operator-index-compound), karena reseat
  view dan assignment tangkapan mutasi Span/Str ditolak
  frontend sehingga tidak ada store yang butuh alamat slot
  owner; pointee lain (owned, Tuple, Id, fn, handle) tetap
  alamat agar assignment ident/tangkapan mutasi persisten.

Appendix: 194 entri 122N/6C/64R/2? (naik tiga dari 191 basis
integration batch 28: gabung teks R kelompok 4, pick temporary R kelompok
5, residual closure R kelompok 8 sesudah baris signature naik
R→N), basis header tree integrasi pra-commit-final. Ledger G2
tetap 101/509.

Gate mentah tree integrasi (SDK clang++ 23.1.3, Unix Makefiles,
`-j3`): build produk LLVM 23.1.3 0 warning, build no-LLVM
0 warning, `run_all_tests.sh` semua suite lolos (frontend 1386
counted, property fuzz 922/922, coverage fuzz 6000 input tanpa
temuan), ctest produk 17/17 (termasuk driver-fs +
whole-program-sanitizer), ctest no-LLVM 7/7, appendix/diagnostic
guard hijau. Audit adversarial ulang: P2-1 writable Span[fn]
exact `101/1` debug+release, P2-2 setter index exact (probe
audit ditolak `CAT0201` hanya di baris self-assign elemen
owned-nya), P2-3 static closure take exact lalu claim kedua
panic bernama rc 134, P2-4 pick temporary `CAT0201`, Span[fn]
push `CAT0202`, claim closure dua klaim hidup `CAT0202`, run
folder metachar exact tanpa file PWNED, clean symlink hanya
link hilang + intermediate non-folder menolak semua mode,
matriks folder spot-check `CAT0004` bertutor, expanding generik
`CAT0111` tanpa hang.

Residual jujur: field-disjoint kontrak konservatif, tangkapan
mutasi bersarang staged admission, closure tangkapan `move` di
field tuple `CAT0111` (aturan field tuple owned umum;
non-capturing native), signature/tangkapan borrowed-storage
di luar bukti frontend stamp tetap ditolak di check. Keputusan
keputusan desain yang belum diputuskan tidak diambil di integrasi ini:
CStr/link/libm, Char, `claw test`, generic `of`, field view,
`get_mut`, tabel hash, Show Set/Map/Queue, JIT/PGO/target-CPU,
argumen program `claw run`, signature `claw doc`, ekstensi file
eksplisit khusus `.cat`, zero-size count-only menyusul tercatat.
