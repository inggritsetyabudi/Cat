# Ringkasan closure sensitif-instansiasi: escape lewat dispatch bound-contract ditolak `check` — 24 Des 2026

Di atas `6faad5f` (main, PR #126). Residual tercatat slice
ringkasan param-escape: implementasi menyimpan yang hanya
terjangkau dispatch bound-contract generik
(`fn run_bound[T](v: ref mut T, f: ...) with T: Runner
{ return v.run(f) }`) tetap hanya tertolak di build, karena di
call site template tidak ada implementasi yang bernama dan
menolaknya di `check` akan false-reject program sah yang
implementasi terinstansiasinya hanya memanggil. Slice ini
menutup residual itu dengan ringkasan sensitif-instansiasi,
tanpa keputusan semantik baru.

## Probe basis (`6faad5f`, binary dibangun dari worktree bersih)

Semua keluarga berbahaya berikut `check=0 build=1`
`error[CAT0202]` di basis, dan `check=1 build=1` `CAT0202`
dengan span kreasi yang sama sesudah irisan ini: dispatch bound
ke implementasi menyimpan (implementasi call-only juga ada di
program), generik bersarang yang meneruskan bound yang sama,
implementasi generic-impl `Box[T]` yang menyimpan diinstansiasi
`Box[Int32]`, kreasi closure di dalam template yang diteruskan
ke bound, dua instansiasi template yang sama (call-only lalu
menyimpan), implementasi yang meneruskan ke fungsi penyimpan,
implementasi yang menangkap closure ke closure lain,
implementasi yang meneruskan ke bound penyimpan lain, receiver
field `Box[T].inner`, bound kedua dari dua bound, kontrak
generik `Handler[U]`, `share` template+kontrak dengan
implementasi lokal menyimpan, `share` kontrak+implementasi+
template diinstansiasi lokal, dan nama shape sama di dua modul
yang instansiasinya memilih modul penyimpan. Pasangan sah tetap
`check=0 build=0` jalan exact sebelum dan sesudah: instansiasi
call-only (termasuk bersarang, kreasi di template, field
`Box[T]`, bound kedua, lintas modul, nama shape sama memilih
modul call-only) dengan implementasi menyimpan hadir di
program, `move` lewat bound ke implementasi menyimpan, dan
template tak terinstansiasi. Bentuk yang sudah ditolak sema di
basis tetap sama (parameter generik `U` diteruskan ke parameter
`fn(...)` `CAT0101`; `move` menangkap `ref mut T` `CAT0114`).
Kontrak diimpor dengan alias (`Runner as Handler`) tetap
`check=0` dan ditolak bernama staged di build oleh
monomorphization (ejaan kontrak impl `Handler` tidak sama
dengan ejaan bound `Runner` di MIR; tidak ada identitas kontrak
di MIR untuk membedakannya di ringkasan ini) — bukan lubang
escape, build tetap menolak, dan memperbaikinya bukan slice
ini. Rekursi polimorfik `poly[T]` memanggil `poly[Vec[T]]`
tetap `check=0` dan ditolak bernama staged di build melewati
batas instansiasi monomorphization.

## Yang berubah

- Analisis `compiler/claw_ir/mir/analysis/closure_escape/`
  kini per instansiasi: ringkasan parameter dihitung sebagai
  fixpoint atas instansiasi terjangkau — fungsi biasa root,
  template generik pada argumen tipe ter-stamp call site
  terjangkau (disubstitusi substitusi pemanggil), method
  generic-impl pada substitusi yang di-unify receiver-nya,
  badan closure ter-outline di bawah substitusi pembuatnya,
  `share` lintas modul lewat simbol berkualifikasi modul.
  Dispatch bound yang belum teresolusi (`Generic.method` tanpa
  callee) diresolusi per instansiasi dengan resolusi receiver
  monomorphization sendiri: kandidat dari base tail receiver +
  member + kontrak + arity, simbol berkualifikasi modul persis
  lebih dulu, kandidat tunggal selain itu, substitusi
  generic-impl di-unify dari pola `self`. Jadi
  `run_bound[Stash]` meracuni parameternya dan
  `run_bound[Caller]` tidak, dalam program yang sama; kreasi
  dilaporkan sekali per situs kreasi dengan diagnostik
  `CAT0202`, span, path modul pendefinisi, dan help tutor
  `move` yang sama persis dengan admission.
- Batas jujur yang dipertahankan: dispatch bound yang
  receiver-nya masih abstrak (call site generik tanpa argumen
  tipe ter-stamp), tanpa kandidat, ambigu lintas modul, atau
  receiver bukan instansiasi pola `self` tetap optimistis —
  monomorphization/admission menolak bentuk itu bernama di
  build, jadi tidak ada `CAT0202` yang tidak terbukti dan
  tidak ada false-reject instansiasi sah. Penemuan instansiasi
  generik dibatasi 256 (monomorphization membatasi 128 dan
  menolak bernama); melewatinya forwarding optimistis dengan
  alasan yang sama. Klasifikasi pemakaian dan bukti
  tidak-dipanggil-sesudah-owner-drop admission tidak berubah;
  admission tetap backstop.
- Fixture frontend baru: bound store, nested bound, generic
  impl lewat bound, kreasi di template, dan workspace `share`
  dua arah (semua `CAT0202` di check); pasangan sah diperluas
  (implementasi menyimpan hadir, instansiasi call-only
  langsung+bersarang, `move` lewat bound). Fixture native
  baru: `closure-bound-native` exact debug+release dan
  `closure-bound-escape-staged` `CAT0202`. Unit test analisis
  MIR untuk sensitivitas instansiasi bound (dua instansiasi
  satu program; call-only saja bersih). Gate fuzz: keluarga
  valid bound call-only dan reject bound store baru, total
  kasus tidak berubah.

## Bukti

- Probe sebelum/sesudah exact seperti di atas (binary basis
  `6faad5f` vs sesudah; span `CAT0202` sama, pasangan sah
  stdout exact debug+release).
- Build produk 0 warning dari log build yang dijalankan
  (clang++ SDK LLVM 23.1.3 di
  `~/workspace/tools/LLVM-23.1.3-Linux-X64`, ninja 1.12.1;
  sesudah restart VM di tengah gate, `libzstd.a`/`libxml2.a`
  dipulihkan dari `~/workspace/tools/{zstd,xml2}-dev`).
- Frontend suite: 1125 counted cases hijau (6 fixture baru).
- ctest penuh 15/15 hijau lintas run subset: mir-analysis,
  syntax-form-inventory, frontend-inventory-audit,
  diagnostic-quality, property-fuzz-gate, native-object-api,
  native-direct-integration, native-direct-lld-integration,
  public-examples-default, composition-default,
  native-default-matrix, native-direct-sweep (fixture
  rejected bound baru dipin di `EXPECTED_BUILD_FAIL`),
  native-alloc-fault, native-overflow, native-stack-guard.
- Property/fuzz gate produk dan `--check-only`: 628/628 hijau
  keduanya (`closure-reject=22`, `closure-valid` termasuk
  keluarga bound baru, total tidak berubah).
- `run_mir_check_tests.sh` hijau; unit test
  `claw-mir-analysis-tests` hijau termasuk sensitivitas
  instansiasi bound.
- Doc tests: 83 unittest feature-status OK, syntax appendix
  191 entri (N=121 C=6 R=62 ?=2, hitungan tak berubah —
  status R baris escape sama, yang berubah rute
  penolakannya), diagnostic-codes guard cocok, PRD doc-test
  COMPLETE.
- Label ledger tidak berubah (`G2-CLOSURE-NATIVE` tetap
  `[diterima compiler]`, `G2-PRD-22-CLOSURE` tetap
  `[diputuskan]`); residual ledger/STATUS/lampiran/
  inventaris/spec/invariant diperbarui menyebut ringkasan
  sensitif-instansiasi dan residual alias di bawah.

## Residual

- Alias kontrak lintas modul (`Runner as Handler`) tetap
  ditolak bernama staged di build oleh monomorphization,
  bukan `CAT0202` di check: MIR hanya membawa ejaan kontrak,
  bukan identitasnya, jadi ringkasan tidak bisa membuktikan
  implementasi mana yang dipilih tanpa mengarang resolusi
  yang berbeda dari monomorphization. Keamanan tidak hilang
  (build menolak); paritas check untuk bentuk alias yang
  menunggu identitas kontrak di MIR.
- Bukti tidak-dipanggil-sesudah-owner-drop tetap di
  admission; tipe `fn` tetap tidak membedakan tangkapan
  pinjam/milik di tipenya sendiri.
