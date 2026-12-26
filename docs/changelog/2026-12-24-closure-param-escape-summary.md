# Ringkasan param-escape closure frontend: escape lewat parameter/method/generik/`share` ditolak `check` — 24 Des 2026

Di atas `3658d9a` (main, PR #125). Residual tercatat slice
escape berkode CAT sebelumnya: store langsung closure
tangkap-pinjam ditolak `check` `CAT0114`, tetapi escape lewat
parameter hanya tertangkap admission native di build sebagai
`CAT0202` ber-span/path/help, karena tipe `fn(A) -> R` tidak
membedakan tangkapan pinjam/milik dan ringkasan param-escape
frontend (termasuk lintas modul `share`) belum ada. Slice ini
menutup gap paritas check itu.

## Probe basis (`3658d9a`, binary dibangun dari worktree bersih)

Semua keluarga berikut `check=0 build=1` `error[CAT0202]` di
basis, dan `check=1 build=1` `CAT0202` dengan span kreasi yang
sama sesudah irisan ini: simpan lewat parameter bebas, binding
closure diteruskan ke parameter penyimpan, rantai forwarding
ke parameter penyimpan, capture oleh closure lain lewat
parameter, fungsi mati (tak dipanggil) berisi escape,
template generik terinstansiasi berisi escape, `share fn`
penyimpan lintas modul, method penyimpan, parameter generik
`T` yang disimpan (`Vec[T]` dan holder generik), dan
generic-impl method penyimpan. Pasangan sah tetap
`check=0 build=0` sebelum dan sesudah: parameter call-only,
forwarding call-only, rekursi call-only, lend `ref` ke
parameter call-only, `move`/non-capturing ke parameter
penyimpan, template generik tak terinstansiasi berisi escape
(dibuang monomorphization sebelum admission), dan dispatch
bound-contract generik yang implementasi terinstansiasinya
hanya memanggil (termasuk bila implementasi penyimpan lain
ada di program). Slot yang di-assign ulang dari closure pinjam
ke `move` lalu disimpan tetap tertolak di kedua sisi
(konservatif identitas slot, sama seperti admission).

## Yang berubah

- Analisis baru
  `compiler/claw_ir/mir/analysis/closure_escape/`
  (`mir_closure_escape.{h,cpp}` + README): ringkasan
  param-escape whole-program di atas MIR. Setiap parameter
  setiap fungsi diringkas sebagai fixpoint — parameter lolos
  bila nilai turunannya disimpan/di-return/di-capture/
  diteruskan ke parameter yang lolos di badan callee;
  forwarding dan rekursi call-only tetap diterima. Semua
  parameter diringkas, bukan hanya bertipe `fn`, karena
  parameter tipe generik bisa terinstansiasi tipe closure;
  ringkasan hanya dikonsultasikan untuk argumen closure
  tangkap-pinjam, yang type checking hanya terima di posisi
  yang muat nilai closure. Method teresolusi dengan receiver
  sebagai parameter 0, generic-impl method dengan argumen
  eksplisit mulai parameter 1, dan `share fn` lintas modul
  lewat simbol callee berkualifikasi modul. Klasifikasi
  pemakaian nilai turunan meniru bukti escape admission
  instruksi demi instruksi (dipanggil/drop/discard/simpan
  slot lokal/forward ke parameter non-lolos = sah; selain itu
  escape), jadi program yang diterima admission tidak
  ditolak di sini. Kreasi `Closure.create` bertangkapan yang
  nilai turunannya lolos menjadi temuan definite
  `borrow-closure-escape` di gerbang MIR yang sama untuk
  `claw check` dan build, dibingkai `error[CAT0202]` dengan
  teks, span kreasi, path modul pendefinisi, dan help tutor
  `move` yang sama persis dengan admission. Program tanpa
  kreasi closure pinjam terjangkau tidak membayar fixpoint.
- Kreasi di dalam template generik hanya dilaporkan bila
  template terinstansiasi dari kode terjangkau dan badan
  closure ter-outline hanya terjangkau lewat pembuatnya,
  meniru monomorphization membuang template tak
  terinstansiasi dan badan tak terujuk sebelum admission;
  fungsi biasa adalah root dipanggil atau tidak, seperti
  admission memvalidasi setiap fungsi yang diterima.
- Lowering MIR kini men-stamp simbol callee teresolusi pada
  panggilan `Generic.call`/`Generic.method` (deklarasi
  teresolusi, bukan builtin): ringkasan meresolusi template/
  generic-impl method darinya, dan monomorphization yang
  sudah meresolusi template per simbol lebih dulu kini
  mendapat simbol itu juga untuk nama generik yang sama di
  modul berbeda.
- Admission tidak berubah dan tetap backstop, termasuk bukti
  closure tidak dipanggil sesudah owner tangkapan drop —
  reachability yang tidak direstatement ringkasan ini.
- Fixture frontend baru: escape parameter bebas, method,
  generik, generic-impl method, rantai forwarding, dan
  workspace `share` (semua `CAT0202` di check), plus pasangan
  sah call-only/forward/rekursi/`ref`/bound-contract/
  `move`/non-capturing. Fixture lama
  `revise_closure_capture_returned_check` yang memaku sisi
  check-pass gap ini (closure pinjam di-return lewat
  parameter) kini memaku penolakan `CAT0202` di check.
- Gate fuzz: keluarga 9 (simpan lewat parameter) pindah dari
  `closure-reject-build` ke `closure-reject`; hitungan
  `closure-reject` 20 → 22, `closure-reject-build` 2 → 0,
  total tetap 628 kasus. Runner mempertahankan kind generik
  `-reject-build` untuk keluarga admission-saja di masa
  depan.
- Unit test analisis MIR untuk ringkasan (simpan/forward
  lolos; call-only/`move`/template mati tidak; span dan path
  modul temuan).

## Bukti

- Probe sebelum/sesudah exact seperti di atas (binary basis
  `3658d9a` vs sesudah; span `CAT0202` sama, pasangan sah
  tetap jalan dengan stdout exact).
- Build produk 0 warning dari log build yang dijalankan
  (clang++ SDK LLVM 23.1.3 di
  `~/workspace/tools/LLVM-23.1.3-Linux-X64`, ninja 1.12.1 dari
  `~/workspace/tools/ninja-1.12.1`; `clang++` apt tidak ada di
  PATH VM — drift toolchain yang dinyatakan, bukan dipakai).
- Frontend suite: 1110 counted cases hijau (7 fixture baru).
- Property/fuzz gate produk dan `--check-only`: 628/628
  hijau keduanya (`closure-reject=22`, tanpa
  `closure-reject-build`).
- Direct suite native (`run_llvm_direct_tests.py`) hijau
  penuh, termasuk pin `CAT0202` fixture parameter-store yang
  kini tertolak di gerbang MIR sebelum admission.
- `run_mir_check_tests.sh` hijau; unit test
  `claw-mir-analysis-tests` hijau; ctest subset
  mir-analysis/syntax-form-inventory/frontend-inventory-audit/
  diagnostic-quality 4/4.
- Doc tests hijau: syntax appendix 191 entri
  (N=121 C=6 R=62 ?=2, hitungan tak berubah — status R baris
  escape sama, yang berubah rute penolakannya),
  diagnostic-codes guard cocok, PRD doc-test COMPLETE.
- Label ledger tidak berubah (`G2-CLOSURE-NATIVE` tetap
  `[diterima compiler]`, `G2-PRD-22-CLOSURE` tetap
  `[diputuskan]`); residual ledger/STATUS/lampiran/inventaris
  diperbarui menyebut ringkasan dan residual di bawah.

## Residual

- Implementasi menyimpan yang hanya terjangkau dispatch
  bound-contract generik (`fn run[T](v: ref mut T, f: ...)
  with T: Stash { return v.stash(f) }`) tetap hanya tertolak
  di build: di call site template tidak ada implementasi yang
  bernama, dan menolaknya di check akan false-reject program
  sah yang implementasi terinstansiasinya hanya memanggil
  (terbukti probe dua implementasi). Admission sesudah
  monomorphization menolaknya `CAT0202` ber-span; keamanan
  tidak hilang, paritas check untuk bentuk ini yang belum.
  Menutupnya perlu ringkasan sensitif-instansiasi, bukan
  ditebak di irisan ini.
- Bukti tidak-dipanggil-sesudah-owner-drop tetap di
  admission; bentuk yang dikenal sudah ditolak ownership/
  gerbang borrow MIR di check, dan ringkasan ini tidak
  mengklaim reachability itu.
- Tipe `fn` tetap tidak membedakan tangkapan pinjam/milik di
  tipenya sendiri; yang menutup gap adalah ringkasan
  frontend, bukan perubahan tipe.
