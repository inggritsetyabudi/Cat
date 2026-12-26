# Escape closure pinjam berkode CAT: store langsung ditolak `check`, lewat parameter `CAT0202` di admission — 24 Des 2026

Di atas `81ed9e9` (main, PR #123). Residual tercatat laporan
integration batch 18 / perluasan fuzz gate: tiga keluarga escape closure
tangkap-pinjam hanya tertolak di admission native dengan
diagnostik bernama tanpa kode CAT — simpan di `Vec` satu scope,
simpan lewat parameter, simpan di `Arena`. Probe basis
memperluas daftarnya: binding closure yang di-`push`, `Pool`
`alloc`, `replace`, payload choice/`Some`, dan elemen literal
`Vec`/`Array` beranotasi semuanya lolos `claw check` (rc 0) dan
baru tertolak di build sebagai `error: unsupported for native
compilation: ... borrow-capture closure escapes its owner, which
is not supported by the native backend yet: ...` plus kalimat
subset backend — padahal escape closure pinjam adalah aturan
semantik teratifikasi (wajib `move`), bukan lowering staged.

## Yang berubah

- Store langsung kini ditolak sema di `check`, di scope mana pun,
  dengan `error[CAT0114]: This closure captures by borrow, so it
  cannot be stored ...` ber-span pada nilai closure dan help
  tutor `move`/tetap lokal — keluarga yang sama dengan store
  field shape yang sudah ada (`CAT0114` view/scope di peta
  kanonik `docs/compiler/diagnostic-codes.md`). Posisi store
  yang dicakup helper bersama `reportBorrowClosureStore`:
  argumen builtin penyimpan (`push`/`try_push`/`replace` ke
  `Vec`/`Array`, `alloc`/`try_alloc` ke `Arena`/`Pool`),
  payload konstruktor choice (termasuk `Some`), dan elemen
  literal `Vec`/`Array` beranotasi (tanpa anotasi sudah tertolak
  `CAT0114` elemen borrowed). Nilai yang terdeteksi adalah tipe
  `Fn` berkategori View — literal tangkap-pinjam maupun binding
  yang menyimpannya; closure `move`/non-capturing dan parameter
  yang hanya memanggil tidak berubah. Ini tidak melonggarkan
  apa pun: admission sudah menolak semua bentuk ini di build,
  jadi tidak ada program yang tadinya ter-build kini tertolak;
  yang berubah hanya `check` kini sepakat dengan build.
  Pin lama yang tertolak lebih awal oleh aturan ini diperbarui
  ke `CAT0114` (escape lewat Maybe/Array/choice/push/container
  return/branch-local, self-capture push, capture-escape
  payload); rute assign ke variabel luar dan identitas generik
  tetap `CAT0202` ownership.
- Escape yang hanya terlihat admission — closure pinjam
  diteruskan ke parameter/method yang menyimpannya, atau lewat
  identitas generik ke posisi store — kini melempar
  `DiagnosticError` berkode `error[CAT0202]: This
  borrow-capture closure escapes its owner: ...` dengan span
  instruksi pembuatan closure, path file modul pendefinisi
  (peta modul→path diteruskan driver ke admission; helper
  `moduleSourcePaths` dipakai bersama gerbang MIR `check`,
  `claw llvm`, dan build), snippet sumber, dan `= help:` tutor
  `move`/tetap lokal. Driver tidak lagi menempelkan kalimat
  subset backend pada penolakan ini, dan teks "not supported
  yet" hilang. Bukti param-escape admission tidak berubah;
  hanya bingkai diagnostiknya. `CAT0202` adalah kode yang sama
  dengan escape yang sama dari pass ownership frontend.
- Gate fuzz: keluarga 8/10 (simpan `Vec`/`Arena` satu scope)
  pindah dari `closure-reject-build` ke `closure-reject`
  (wajib tertolak `check` berkode); keluarga 9 (lewat parameter)
  tetap `closure-reject-build` dan kini memaku teks
  `error[CAT0202]: ...`, dan runner menegaskan setiap penolakan
  build `-reject-build` membawa `error[CAT...]` walaupun ada
  teks terpaku. Hitungan: `closure-reject` 16 → 20,
  `closure-reject-build` 6 → 2, total tetap 628 kasus.
- Fixture frontend baru: simpan `Vec` satu scope, `Arena` satu
  scope, binding di-`push`, payload choice, literal `Vec`,
  literal `Array` (semua `CAT0114`), plus pasangan sah `move`
  di-`push`/`alloc` dan parameter call-only. Pin direct suite
  dan default matrix untuk empat fixture escape native kini
  mengunci kode persisnya (`CAT0114` koleksi, `CAT0202`
  parameter/return/stash).

## Bukti

- Probe sebelum/sesudah (binary basis `81ed9e9` vs sesudah):
  tiga keluarga residual + binding-push/`Pool`/`replace`/
  payload/literal `check=0 build=1` tak berkode → store langsung
  `check=1` `CAT0114`, lewat parameter/method/generik
  `check=0 build=1` `CAT0202` ber-span+help (multi-modul: span
  menunjuk `src/lib.cat` baris pembuatan closure, sama di
  `build` dan `claw llvm`); pasangan sah (parameter call-only,
  `move` di-`push`) tetap `check=0 build=0`.
- Frontend suite: 1064 counted cases hijau (7 fixture baru).
- Property/fuzz gate produk: 628/628 hijau
  (`closure-reject=20`, `closure-reject-build=2`).
- ctest produk 14/15 pada run paralel `-j2` dengan
  `native-direct-integration` timeout 240 dtk di bawah kontensi
  CPU pekerjaan paralel; suite itu lolos standalone sesudahnya
  (191 dtk, rc 0) — efektif 15/15, timeout-nya kontensi, bukan
  perubahan ini. Di dalamnya `native-default-matrix` hijau
  dengan pin `CAT0202` baru.
- ctest no-LLVM 6/6 (termasuk fuzz gate check-only 628 kasus:
  keluarga store langsung kini tertolak `check` di varian
  frontend-only juga; keluarga parameter tetap lolos `check`
  di sana, jujur sebagai batas admission).
- Doc tests hijau: syntax appendix 191 entri (118N/7C/64R/2?),
  diagnostic-codes guard cocok, PRD doc-test COMPLETE.
- Build produk + no-LLVM 0 warning dari log build yang
  dijalankan (clang++ SDK LLVM 23.1.3, ninja 1.12.1;
  `libzstd.a` drift VM direstorasi dari ekstrak
  `~/workspace/tools/zstd-dev` sebelum build basis).
- `run_all_tests.sh` produk hijau penuh (semua suite, termasuk
  frontend 1064, fuzz 628/628, native, composition, CLI);
  percobaan pertama berhenti di suite windows-argv karena
  `clang++` apt hilang dari PATH (drift toolchain), hijau
  sesudah PATH diarahkan ke clang++ SDK LLVM 23.1.3.

## Residual

- Escape lewat parameter tetap hanya tertolak di build, bukan
  `check`: tipe `fn(A) -> R` tidak membedakan tangkapan
  pinjam/milik dan ringkasan param-escape frontend (termasuk
  lintas modul `share`) belum ada. Penolakannya kini berkode
  `CAT0202` ber-span; memindahkannya ke `check` adalah slice
  ringkasan tersendiri, bukan disembunyikan di sini.
- Penolakan admission lain (signature staged, Set/Map, dan
  sebagainya) tetap bernama tanpa kode CAT; yang berkode di
  irisan ini hanya escape closure pinjam, karena itu aturan
  semantik, bukan batas subset backend.
- Label ledger tidak berubah (`G2-CLOSURE-NATIVE` tetap
  `[diterima compiler]`); residual ledger/STATUS/lampiran
  diperbarui menyebut kode dan batas check-vs-admission di atas.
