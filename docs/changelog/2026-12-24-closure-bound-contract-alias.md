# Identitas kontrak di MIR/LIR: dispatch bound lewat alias impor paritas `check`/build — 24 Des 2026

Di atas `d7e21e1` (main, PR #127). Residual tercatat slice
dispatch bound-contract: kontrak yang diimpor dengan alias
(`Runner as Handler`) tetap `check=0` dan ditolak bernama
staged di build oleh monomorphization, karena MIR hanya
membawa ejaan kontrak — ejaan implementasi `Handler` tidak
sama dengan ejaan bound `Runner`, jadi ringkasan escape tidak
bisa membuktikan implementasi mana yang dipilih dan
monomorphization tidak menemukan kandidatnya. Slice ini
menutup residual itu dengan identitas kontrak kanonis,
tanpa keputusan semantik baru: sema sudah mengunci identitas
kontrak ke modul pendefinisi sejak `share contract`
(`src.lib::Runner`, `builtin::Show`), alias hanya ejaan lokal.

## Probe basis (`d7e21e1`, binary dibangun dari worktree bersih)

Semua bentuk dispatch bound beralias berikut `check=0
build=1 build --release=1` dengan penolakan staged
monomorphization yang sama ("no concrete or generic-impl
implementation resolves natively") di basis: template `share`
bound `Runner` dengan implementasi lokal menyimpan yang
ditulis lewat alias `Handler`; arah sebaliknya (template
lokal bound `Handler`, implementasi `share` menyimpan
berejaan `Runner`); kontrak generik `Handler[U]` diimpor
sebagai `Runner`; implementasi generic-impl `Box[T]` yang
menyimpan lewat alias; dan kontrak berejaan sama `Runner` di dua
modul diimpor sebagai `LeftRunner`/`RightRunner` dengan
shape berejaan sama `Stash` (kiri menyimpan, kanan hanya
memanggil). Pasangan sah ikut tertolak staged yang sama di
basis: instansiasi call-only kedua arah dan closure `move`
ke implementasi menyimpan. Dispatch konkret langsung lewat
alias (`stash.run(...)` tanpa bound) sudah paritas di basis:
`check=1 build=1` `error[CAT0202]` ber-span kreasi + help
`move`. Jadi celahnya bukan lubang escape (build menolak),
melainkan paritas: yang berbahaya tidak ditolak `CAT0202`
di `check`, dan yang sah tidak jalan native.

Sesudah irisan ini: kelima bentuk berbahaya di atas
`check=1 build=1 build --release=1` `error[CAT0202]` yang
sama dengan dispatch tanpa alias (span kreasi + help
`move`); pasangan sah call-only kedua arah dan `move` ke
implementasi menyimpan `check=0 build=0` jalan exact debug
dan release; dispatch konkret tidak berubah.

## Yang berubah

- `MirCallInst`/`MirFunction` dan `LirCallInst`/`LirFunction`
  kini membawa `contractIdentity` di samping ejaan
  `contractName`: identitas modul pendefinisi yang sema sudah
  stamp di `MethodSignature`/`FunctionSignature`
  (`src.lib::Runner`, `builtin::Show`). Ejaan tetap untuk
  diagnostik/format; identitas yang jadi kunci resolusi.
- Resolusi kandidat dispatch bound di ringkasan escape MIR
  (`mir_closure_escape.cpp`) dan di monomorphization
  (`monomorphize.cpp`) memakai aturan `sameContract` sema:
  identitas menentukan bila kedua sisi membawanya, ejaan
  hanya fallback bila satu sisi tanpa identitas. Jadi alias
  di sisi bound maupun implementasi adalah kontrak yang
  sama, dan kontrak berejaan sama dari modul lain adalah
  kontrak berbeda — ringkasan dan monomorphization memilih
  implementasi yang sama persis, seperti sebelumnya untuk
  ejaan yang sama.
- Fixture frontend baru: alias store, alias bound ke impl
  `share`, alias kontrak generik, alias ke generic-impl, dan
  alias nama-sama dua modul (semua `CAT0202` di check), plus
  pasangan sah
  workspace native sebagai check-pass. Fixture native baru:
  `closure-bound-alias-native` exact debug+release (call-only
  pinjam + `move` menyimpan, kedua arah alias) dan
  `closure-bound-alias-escape` `CAT0202` di build. Unit test
  analisis MIR: dispatch beralias memilih instansiasi
  menyimpan saja, dan identitas modul lain tidak teresolusi
  lewat ejaan.

## Bukti

- Probe sebelum/sesudah exact seperti di atas (binary basis
  `d7e21e1` vs sesudah; span `CAT0202` kreasi sama, pasangan
  sah stdout exact debug+release).
- Build produk 0 warning dari log build yang dijalankan
  (clang++ SDK LLVM 23.1.3 di
  `~/workspace/tools/LLVM-23.1.3-Linux-X64`, ninja 1.12.1).
- Frontend suite: 1148 counted cases hijau (6 kasus alias
  baru: 5 check-fail `CAT0202` + 1 check-pass pasangan sah).
- ctest subset relevan 8/8 hijau: mir-analysis (termasuk
  varian alias + nama-sama), syntax-form-inventory,
  frontend-inventory-audit, diagnostic-quality,
  native-direct-integration (termasuk
  `closure-bound-alias-native` exact debug+release dan
  `closure-bound-alias-escape` `CAT0202`),
  property-fuzz-gate, native-direct-lld-integration,
  native-direct-sweep.

## Residual

- Batas jujur ringkasan escape tidak berubah: dispatch bound
  yang receiver-nya masih abstrak, tanpa kandidat, ambigu
  lintas modul, atau receiver bukan instansiasi pola `self`
  tetap optimistis di ringkasan dan ditolak bernama di
  monomorphization/admission build.
- Bukti tidak-dipanggil-sesudah-owner-drop tetap di
  admission; tipe `fn` tetap tidak membedakan tangkapan
  pinjam/milik di tipenya sendiri.
- Status sintaks lampiran tidak berubah (baris escape tetap
  R `CAT0202`, alias impor dan dispatch bound sudah diterima
  sebelumnya; yang berubah rute resolusinya).
