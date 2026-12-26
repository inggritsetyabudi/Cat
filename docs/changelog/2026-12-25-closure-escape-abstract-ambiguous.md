# Ringkasan escape closure: dispatch bound abstrak/ambigu/tanpa kandidat ditutup bila semua impl menyimpan — 25 Des 2026

Di atas `d1d8089` (tree main `49d353d`, PR #128). Residual
tercatat slice alias kontrak: dispatch bound yang receiver-nya
masih abstrak, tanpa kandidat, ambigu lintas modul, atau
receiver bukan instansiasi pola `self` tetap optimistis di
ringkasan escape closure dan baru ditolak bernama di
monomorphization/admission build. Slice ini menutup yang bisa
dibuktikan di `check` sebagai `CAT0202`, tanpa keputusan
semantik baru dan tanpa false-reject: forwarding ke dispatch
yang tidak menamai satu implementasi kini dinilai terhadap
semua implementasi yang mungkin terpilih, dan escape terbukti
tepat bila semuanya menyimpan.

## Probe basis (`d1d8089`, binary dibangun dari worktree bersih)

Klasifikasi bentuk sumbernya ternyata lebih sempit dari bunyi
residualnya. Hampir semua bentuk konkret sudah paritas di
basis, karena receiver terbawa qualified modulnya
(`src.left::Stash`) sehingga resolusi simbol exact memilih
implementasinya, atau sema menolaknya lebih dulu di `check`:

- `Stash` same-tail di dua modul di bawah satu kontrak:
  kedua impl menyimpan `check=1 build=1 build --release=1`
  `CAT0202`; kiri menyimpan/kanan call, kiri call/kanan
  menyimpan, dan kedua call semuanya mengikuti impl kiri
  yang terpilih qualified (`check=0 build=0` untuk yang
  call-only, release hanya gagal dead-code variabel tak
  terpakai di probe). Sama untuk lokal vs impor, impl
  generik `Box[T]` same-tail dua modul, dan kreasi di dalam
  template: semua `CAT0202` di basis bila yang terpilih
  menyimpan. `move` ke kedua impl menyimpan: `check=0
  build=0`.
- Tanpa kandidat / bukan instansiasi pola `self`: instansiasi
  bound dengan tipe tanpa impl `CAT0109` di `check`;
  `Pair[T, Int32]` diinstansiasi `Pair[Int32, Bool]`
  `CAT0109`; panggilan method langsungnya `CAT0101`; impl
  yatim di modul tak diimpor `CAT0109`; kontrak generik arg
  tak cocok `CAT0109`; impl duplikat dan spesialisasi
  generik+konkret `CAT0105`; overlap impl dua modul untuk
  tipe yang sama siklik `CAT0003`.
- Receiver abstrak di template hidup: rantai generik bersarang
  yang diinstansiasi call-only, forwarding generic-impl
  `Holder[T]` ke field-nya, type param dari konteks return,
  explicit type arguments, dan rekursi polimorfik semuanya
  teresolusi per instansiasi konkret di basis (call-only
  `check=0 build=0 build --release=0`, menyimpan `CAT0202`).
  Menolak dispatch abstrak hanya karena ada impl menyimpan
  akan false-reject bentuk-bentuk sah itu.
- Template mati: kreasi + dispatch bound di template `share`
  yang tak pernah diinstansiasi, dengan impl menyimpan ada di
  program: `check=0 build=0 build --release=0` di basis dan
  harus tetap begitu (monomorphization membuangnya).
- Cakupan himpunan impl terbukti tertutup: blanket impl
  `implements[T] T with Runner` ditolak parser `CAT0002`,
  method default kontrak ditolak `CAT0002`, dan nama kontrak
  builtin (`Show`/`Default`/`Hash`/`Equal`/`Send`/`Sync`)
  tidak bisa dideklarasikan ulang `CAT0105`. Jadi impl
  kontrak user semuanya blok `implements` manual yang turun
  jadi fungsi bernama `<kepala tipe>.<member>` beridentitas
  kontrak; tidak ada impl turunan/builtin yang bersembunyi
  di luar himpunan itu.

Yang tersisa optimistis di basis adalah jalur MIR-nya sendiri:
receiver abstrak dari fallback substitusi identitas (type
arguments tak ter-stamp), kandidat ambigu tak terqualifikasi,
tanpa kandidat, dan unify pola `self` gagal — bentuk yang
di sumber kebanyakan sudah ditolak sema atau teresolusi,
tetapi ringkasannya sendiri belum membuktikan apa-apa.

## Yang berubah

- Resolusi dispatch bound di ringkasan escape MIR
  (`mir_closure_escape.cpp`) kini multi-kandidat. Resolusi
  exact/unik monomorphization tetap didahulukan dan dinilai
  sendirian. Bila tidak menamai satu impl: ambigu dinilai
  terhadap kandidat same-tail yang pola `self`-nya
  diinstansiasi receiver (kandidat generik yang tidak unify
  menamai tipe lain, dikeluarkan; pola bare-type-parameter
  ikut dinilai walau tak ada bentuk sumbernya hari ini),
  sedangkan receiver abstrak, tanpa kandidat, dan unify
  gagal dinilai terhadap semua impl kontrak+member+arity di
  program. Escape terbukti tepat bila semua kandidat
  menyimpan parameter itu; satu impl call-only membuat
  ringkasan tetap optimistis, karena instansiasi mungkin
  memilih yang itu.
- Instans kandidat multi bersifat summary-only: ringkasan
  parameternya menentukan AND antar kandidat, tetapi kreasi
  borrow di dalam impl yang hanya mungkin terpilih tidak
  dilaporkan (impl itu mungkin bukan yang terpilih).
  Instans naik jadi creation-reachable bila panggilan nyata
  kemudian memilihnya; template mati tetap tak ditemukan
  sama sekali.
- Tetap optimistis, disengaja: himpunan impl kosong (tak ada
  yang bisa menyimpan; bound tak terpenuhi urusan sema),
  kontrak builtin (`builtin::Show` dan kawan-kawan, impl-nya
  sebagian turunan/builtin dan tidak semua fungsi di sini),
  dispatch tanpa receiver atau tanpa identitas/nama kontrak,
  dan instans melewati cap penemuan (AND atas subset tidak
  sound; rekursi polimorfik mempertahankan penolakan bernama
  build-nya). Fixpoint tetap least: siklus forwarding
  rekursif tanpa basis menyimpan tidak pernah terbukti
  escape.

Sesudah irisan ini probe sumber di atas tidak berubah satu
pun (yang sah tetap jalan exact, yang menyimpan tetap
`CAT0202`, yang ditolak sema tetap kode sema-nya) — yang
berubah adalah bukti di ringkasannya: bentuk MIR
ambigu/abstrak/tanpa-kandidat dengan semua impl menyimpan
kini `CAT0202`, dan dengan satu impl call-only tetap
optimistis, dipin di unit test analisis MIR.

## Fixture dan bukti

- Unit test MIR baru `testClosureEscapeBoundAbstractAmbiguous`:
  ambigu kedua kandidat menyimpan (impl call-only tipe lain
  tidak menyelamatkan) terbukti, ambigu satu call-only
  optimistis; receiver abstrak semua impl menyimpan terbukti,
  satu call-only optimistis; tanpa kandidat sama; tanpa impl
  optimistis; kreasi di dalam kandidat summary-only tidak
  dilaporkan; template mati tidak dilaporkan.
- Fixture frontend baru: same-tail kedua impl menyimpan
  `CAT0202` di check, pasangan sah same-tail (kiri call-only
  borrow + `move` ke kanan menyimpan) check-pass, dan
  pasangan sah abstrak (template `share` mati, instansiasi
  call-only langsung/bersarang/forwarding generic-impl,
  `move` menyimpan) check-pass.
- Fixture native baru: `closure-bound-same-tail-native` dan
  `closure-bound-abstract-native` exact debug+release
  (`16/0/12/1` dan `16/16/16/0/11/1`),
  `closure-bound-same-tail-escape` `CAT0202` di build.
- Build produk 0 warning compiler dari log build yang
  dijalankan (clang++ SDK LLVM 23.1.3 di
  `~/workspace/tools/LLVM-23.1.3-Linux-X64`, ninja portabel;
  satu-satunya baris `warning:` adalah pemulihan log ninja
  dari build konkuren sebelumnya, bukan diagnostik compiler).
- Frontend suite: 1159 counted cases hijau (3 kasus baru di
  atas).
- ctest subset relevan 8/8 hijau: mir-analysis (termasuk
  varian ambigu/abstrak/tanpa-kandidat/summary-only/template
  mati), syntax-form-inventory, frontend-inventory-audit,
  diagnostic-quality, native-direct-integration (termasuk
  kedua fixture native exact dan penolakan same-tail),
  property-fuzz-gate, native-direct-lld-integration,
  native-direct-sweep.

## Residual

- Batas jujur yang tersisa: dispatch bound dengan satu impl
  call-only di himpunan kandidatnya tetap optimistis sampai
  instansiasi konkret memilih (itu memang harus, menolaknya
  false-reject terbukti di probe rantai bersarang dan
  same-tail kiri call-only); himpunan impl kosong, kontrak
  builtin, tanpa receiver/kontrak, dan melewati cap penemuan
  tetap optimistis dan ditolak bernama di
  monomorphization/admission build bila memang tidak valid.
- Bukti tidak-dipanggil-sesudah-owner-drop tetap di
  admission; tipe `fn` tetap tidak membedakan tangkapan
  pinjam/milik di tipenya sendiri.
- Status sintaks lampiran tidak berubah (baris escape tetap
  R `CAT0202`; yang berubah cakupan buktinya di ringkasan).
