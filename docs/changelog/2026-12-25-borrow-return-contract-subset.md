# Subset sumber carrier dispatch kontrak bound per instansiasi — 25 Des 2026

Menutup residual `2026-12-25-borrow-return-merge-mayset.md`
di atas basis `d291d89` (batch integrasi 26, PR #132): return
carrier (`Maybe[Span]`/`Str`/sejenisnya) dari dispatch
kontrak bound tidak lagi mengikat semua input bertipe
borrow di call site konkret. Ringkasan definisi generik
tetap konservatif semua input — ia harus berlaku untuk
semua implementasi — tetapi subset sumber eksaknya kini
dibuktikan per instansiasi dari persamaan badan
implementasi tunggal yang dipilih overlap rule. Mutasi
input yang implementasi terpilih tidak pernah kembalikan
sah selagi carrier hidup; mutasi/move sumber terpilih
tetap ditolak `CAT0202`/`CAT0201` di `check`.

Contoh inti: `grab[T](h: ref T, other, third, flag) with
T: Viewer` mengembalikan `h.maybe_view(other)` atau
`Some(third.span())`. Instansiasi `Holder` (impl
mengembalikan `other`) subsetnya `{other, third}` sehingga
`h.values.push(...)` sah; instansiasi `Selfish` (impl
mengembalikan `self.values`) subsetnya `{h, third}`
sehingga mutasi `other` sah; impl yang mengembalikan
`None` subsetnya `{third}` saja. Tidak ada satu subset
global yang benar untuk ketiganya — spesialisasi memang
per instansiasi/impl.

## Probe di basis `d291d89`

Binary basis dibangun Debug dari worktree `d291d89` dan
dijalankan atas fixture irisan ini persis (file yang sama,
sebelum/sesudah):

- Fixture sah `revise_borrow_return_contract_subset.cat`
  (23 mutasi non-sumber: Holder/Selfish/Staticish,
  `Box[Holder]`/`Box[Selfish]` impl generik forward,
  forwarding generik bersarang, rekursi swap sumber,
  instansiasi parsial `Pair[T]` di badan generik, kontrak
  berargumen `ViewerOf[Int32]`, `Str` Holder/Selfish,
  operator bound return + lokal, forwarding konkret,
  non-sumber lokal, temporary receiver non-sumber,
  by-value + `ref mut` alias non-sumber, scrutinee
  `pick`, merge `None`, copy, rebind release, alias field,
  static associated `Holder.make_view`): ditolak 3
  `CAT0114` di definisi — return operator bound
  `return x + other`, temporary receiver non-sumber
  `make_box().maybe_view(ref b)`, dan forwarding
  non-sumber lokal `return grab(ref local, ...)` —
  sehingga fase ownership tidak jalan dan mutasi
  non-sumber di `main` tidak terhitung di file ini.
  Probe legal terisolasi tanpa tiga bentuk itu
  (grab Holder mutasi `h` + peek Selfish mutasi `b`;
  receiver `ref mut`; generik lokal + impl share)
  ditolak baseline 2 + 1 + 2 `CAT0202` false-reject.
- Workspace sah share (generic share + sibling privat,
  impl lokal untuk kontrak impor, impl generik share
  `Box[Holder]`, forwarding konkret share): ditolak
  5 `CAT0202`, tepat kelima mutasi non-sumbernya.
- 13 fixture berbahaya: semua ditolak, tetapi 12
  berkas tunggal ditolak `CAT0114` di definisi
  `return x + other` pada prelude bersama (escape
  lokal dan sumber temporary masing-masing 2
  `CAT0114`), bukan `CAT0202`/`CAT0201` di titik
  mutasi/move — penolakan benar untuk alasan salah,
  dan bentuk sahnya ikut tertolak. Workspace
  berbahaya sudah `CAT0202` di basis.
- Operator bound lokal di definisi generik
  (`val m = x + other; other.push(99)` dengan
  `T: Adder`), terisolasi tanpa fungsi return operator
  di berkas yang sama: **lolos `check` rc=0 di basis**
  — false-accept terbukti, bukan hanya dugaan inspeksi
  kode. Candidate set binary operator bound tidak
  mengikat owner mana pun di ownership dan stamp
  provenance MIR-nya kosong, jadi mutasi operand yang
  impl kembalikan tidak terdeteksi. Sesudah slice:
  ditolak 1 `CAT0202` di definisi generik.

Sesudah slice: fixture sah + workspace lolos `check` dan
exact debug+release (output 23 baris dan 5 baris persis
terdaftar di runner native); 13 berbahaya ditolak satu
diagnostik berkode persis di titik yang benar — 9
`CAT0202` mutasi sumber (other/third/selfish-self/
Box/nested/rekursi/by-value alias/operator/share), 1
`CAT0201` move sumber, 1 `CAT0202` operator lokal di
definisi generik, 2 `CAT0114` escape sumber lokal dan
sumber temporary. Probe tambahan di luar fixture: dua
kontrak berbeda bermetode sama nama `maybe_view` subset
berlawanan (identitas kontrak yang memilih, bukan ejaan
metode) sah + exact dan mutasi sumbernya `CAT0202`;
mutasi di badan definisi generik tetap `CAT0202`
(konservatif definisi tidak dilonggarkan); receiver
`ref mut` kontrak sah exact release; arah workspace
ketiga (generik lokal + impl `share` di lib) exact
debug+release dan varian berbahayanya `CAT0202`;
temporary operator non-sumber sah exact, sumber
temporary `CAT0114`; static contract `T.make(...)`
bukan permukaan bahasa (`CAT0102` undefined variable
`T`, sama seperti basis — hanya `T.default()` associated
generik yang ada), tidak diinventarisasi sintaks baru.

## Argumen keamanan

Persempitan hanya dari bukti badan implementasi, tidak
pernah dari tebakan signature:

- Setiap signature carrier membawa **persamaan sumber**
  (`viewReturnSourceExpr`): union cabang/return, term call
  per callee (identitas + pola argumen tipe + `fixedSources`
  konservatif lengkap sebagai fallback), dan term dispatch
  kontrak (identitas kontrak persis dari resolusi sema,
  nama metode, pola receiver, argumen kontrak, fallback
  semua input bertipe borrow). Persamaan ekspor `share`
  menyeberang di signature beserta registry persamaan
  sibling privat/impor yang dirujuknya; walk ekspor
  membuktikan persamaan yang sama lintas modul, termasuk
  impl generik dan kontrak berargumen.
- Evaluasi persamaan per instansiasi adalah least
  fixpoint dari himpunan kosong: rekursi hanya menyumbang
  sumber yang dicapai return basis. Term dispatch
  menyelesaikan receiver konkret/parsial (`Holder`,
  `Box[U]`, `Pair[T]`) ke **tepat satu** impl — overlap
  rule menjamin ketunggalan, dan evaluator memeriksa
  identitas kontrak, identitas nominal target, pola
  target/argumen kontrak, serta bound impl dibuktikan
  dari bound yang diasumsikan (bound deklarasi
  tersubstitusi + bound enclosing call site). Nol atau
  lebih dari satu impl cocok, impl yang persamaannya
  tidak terbukti, closure, dan foreign semuanya jatuh ke
  `fixedSources` konservatif lengkap. Input tak dikenal
  yang terpilih persamaan meracuni hasil (poison):
  di definisi berarti escape `CAT0114`, di spesialisasi
  call site berarti fallback konservatif, bukan error
  baru dan bukan subset. Cap state/pass yang terlampaui
  juga fallback konservatif; hasil tak stabil tidak
  pernah diklaim eksak.
- Spesialisasi disimpan per call site (signature salinan
  di `callFunctionSignatures`/`callMethodSignatures`/
  `callOperatorSignatures`), jadi dua instansiasi fungsi
  generik yang sama di program yang sama mengikat subset
  berbeda, dan ringkasan deklarasi generik tidak berubah.
  Ownership dan stamp provenance MIR membaca signature
  per-call yang sama: kandidat token dan
  `borrowSourceArgs`/`borrowFromReceiver`/
  `borrowStaticResult` menamai tepat subset terbukti;
  operator bound/generik dilowering sebagai dispatch
  generik (`Generic.method` + receiver) agar monomorphizer
  dan stamp-nya satu jalur dengan method call eksplisit.
- Cek borrow-dari-temporary ditunda sampai sesudah
  spesialisasi lalu dievaluasi ulang dengan signature
  per-call: temporary yang may-set konservatif namai
  tetapi subset terbukti kecualikan sah; temporary yang
  subset terbukti pilih tetap `CAT0114` satu diagnostik.
  Return/tail yang temporary-nya ditunda tetap mencatat
  persamaannya, jadi tidak ada ringkasan statis palsu.
- `grab3[T](h: T, ...)` (receiver owned parameter yang
  impl lain boleh kembalikan borrow-nya) tetap ditolak
  di definisi generik: persamaan dispatch di definisi
  konservatif memilih input owned itu dan poison —
  bentuk itu memang tidak sah untuk semua impl dan tidak
  dibuka irisan ini.

## Fixture dan gate

- Baru: `revise_borrow_return_contract_subset.cat` +
  workspace share-nya (exact debug+release terdaftar di
  `run_llvm_direct_tests.py` dan `run_native_tests.sh`),
  12 fixture berbahaya + 1 workspace berbahaya terdaftar
  di `run_frontend_tests.sh` berkode persis.
- Frontend gate: 1252 counted cases lolos (1237 basis
  batch integrasi 26 + 15 kasus irisan ini), binary Debug
  `build-fast/claw` (clang sistem, LLVM SDK 23.1.3).
- ctest relevan: `mir-analysis`, `syntax-form-inventory`,
  `frontend-inventory-audit`, `diagnostic-quality` 4/4.
- Property fuzz gate: 849/850; satu kegagalan
  `mutate-117` adalah segfault compiler pada rantai
  unary minus ~130 tingkat di literal `vec[...]`,
  yang **juga segfault rc=139 di binary basis Debug**
  yang sama (rekursi parser/analisis melebihi stack
  8 MiB build Debug; lolos dengan stack lebih besar).
  Bukan regresi irisan ini dan bukan di jalur
  carrier/borrow — dicatat sebagai residual compiler
  terpisah, tidak diklaim hijau penuh.
- Lampiran sintaks: tidak ada entri/status baru (tetap
  121/6/62/2 dari 191), basis header naik ke `d291d89`,
  delta subset kontrak dicatat; ledger G2 tidak berubah
  (101/509, tidak ada label naik — presisi borrow bukan
  label fitur baru). Invariant memory-safety diperbarui:
  dispatch bound konservatif di definisi generik, subset
  eksak per instansiasi dari persamaan impl tunggal,
  dispatch tak teresolusi/impl tak terbukti/closure/
  foreign tetap konservatif.

## Residual jujur

- Static contract method `T.make(...)` bukan permukaan
  bahasa (hanya `T.default()`); carrier dari associated
  function kontrak generik menunggu keputusan permukaan
  penulis bila diinginkan. Associated konkret
  (`Holder.make_view(...)`) sudah eksak.
- Scoped-view source validation masih konservatif
  (kelas presisi terpisah, tidak disentuh irisan ini).
- Mutasi field disjoint dari sumber receiver generik
  (`Pair[Selfish]` carrier dari `pair.inner`, mutasi
  `pair.values`) masih ditolak token root: subset sumber
  eksak, granularitas token field belum.
- Tabrakan identitas metode inherent vs kontrak
  `Type.method` yang sama: entry registry ekspor yang
  ambigu dibuang dan evaluator fallback konservatif —
  sound, false-reject mungkin. (Satu tipe mengimplementasi
  dua kontrak bermetode sama nama sudah ditolak
  `CAT0105` duplicate method di deklarasi.)
- Impl transitif yang tidak terlihat importer (modul
  pendefinisi mengimpor impl, importer hanya mengimpor
  fungsi generiknya) fallback konservatif — sound,
  false-reject mungkin.
- Persamaan ekspor di-attach walau collapsed may-set-nya
  tak terbukti; keamanan bergantung `fixedSources`
  lengkap per term dan placeholder input tak dikenal,
  yang dipin fixture workspace berbahaya.
