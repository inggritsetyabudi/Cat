# Invariant keamanan memori Claw — teorema, asumsi, dan batas jaminan

**Status dokumen:** argumen formal tertulis, pertama 23 Desember 2026,
diperbarui 25 Desember 2026.
**Basis implementasi yang dinilai:** `main` `01a75566` (PR #133,
batch integrasi 27); basis awal dokumen ini `80c39a6` (PR #94) hanya disebut
sebagai riwayat audit. **Bukan bukti formal mekanis.** Tidak ada proof
assistant, model terverifikasi mesin, atau verifikasi compiler
terhadap semantik formal di repo ini; verifikasi formal borrow
checker adalah item roadmap v2.0
([ROADMAP-v1-plus.md](roadmap/ROADMAP-v1-plus.md) §9), belum
dikerjakan. Dokumen ini merumuskan persis jaminan yang *dituju*
desain Cat, invariant per lapisan yang harus menegakkannya, bukti
yang tersedia untuk tiap invariant, dan — sama pentingnya — celah
yang membuat jaminan itu **belum berlaku tanpa syarat hari ini**.

Dokumen ini tidak mengubah keputusan bahasa apa pun. Keputusan
normatif tetap [PRD.md](prd/PRD.md) dan [SPEC.md](../../spec/SPEC.md);
status implementasi tetap [STATUS.md](../compiler/STATUS.md) dan
ledger G2 [FEATURE-STATUS.md](FEATURE-STATUS.md). Bila dokumen ini
bertabrakan dengan kode, kode dan tes yang menang dan dokumen ini
yang harus diperbaiki.

## 1. Teorema keamanan yang diklaim

### 1.1 Definisi

- **Program aman**: program Cat yang tidak mengandung blok `raw`,
  deklarasi/panggilan `foreign c`, dan tidak menautkan pustaka
  asing apa pun (`claw.toml` tidak mendeklarasikan signature;
  entri berbentuk signature di sana error config generik). Seluruh
  kode yang jalan adalah kode Cat yang dikompilasi Claw plus runtime
  IR yang diemit compiler sendiri.
- **Lolos**: `claw check` *dan* `claw build` (debug atau
  `--release`) keduanya sukses menghasilkan executable. `check`
  saja **tidak cukup** untuk teorema ini, tetapi bukan lagi karena
  gerbang MIR: sejak batch integrasi 18 `claw check` menjalankan sema +
  ownership checker atas AST lalu menurunkan MIR semua unit persis
  jalur build dan menjalankan `enforceMirCheck` yang sama tanpa
  LIR/codegen (`compiler/claw_driver/main.cpp`), jadi temuan
  definite MIR ditolak `check` dengan kode/span/tutor yang sama
  seperti build. Yang tetap hanya di jalur build adalah admission
  backend (`compiler/claw_backend/codegen/direct/admission_*.cpp`,
  termasuk penolakan subset native staged) dan promosi warning
  pada build release. Audit 23 Des 2026 menemukan enam pola borrow
  yang saat itu lolos `check` dan baru ditolak di build; kelas itu
  ditutup penolakan frontend plus gerbang MIR di `check` ini
  (§6 butir 2), jadi riwayat itu bukan lagi perilaku kini.
- **Target**: GNU/Linux x86_64, satu-satunya target yang terbukti.
  Backend satu-satunya `llvm-direct-lld` (LLVM 23.1.3 tertaut di
  dalam Claw, LLD in-process, tanpa `clang` eksternal, tanpa
  fallback diam-diam).

### 1.2 Pernyataan teorema (kontrak desain)

> Untuk setiap program aman yang lolos pada target di atas, eksekusi
> executable-nya — pada input apa pun, debug maupun release — tidak
> pernah:
>
> 1. membaca atau menulis memori yang sudah dibebaskan
>    (use-after-free), membebaskan memori yang sama dua kali
>    (double-free), atau membebaskan memori yang bukan miliknya;
> 2. membaca atau menulis di luar batas alokasi/objek yang sah
>    (out-of-bounds) secara diam-diam;
> 3. membaca nilai yang belum diinisialisasi, sudah dipindah
>    (moved), atau sudah di-drop;
> 4. memegang dua borrow mutabel yang tumpang tindih, atau borrow
>    baca yang tumpang tindih dengan mutasi pemiliknya, pada saat
>    yang sama (aliasing eksklusivitas `ref mut`);
> 5. mengalami data race (program aman bersifat single-threaded;
>    tidak ada permukaan threading, lihat §5);
> 6. menafsirkan bit suatu nilai sebagai tipe lain (type confusion),
>    termasuk melanggar invariant UTF-8 `String`/`Str` dan
>    diskriminan `choice`/`Maybe`/`Result`;
> 7. mengakses elemen Arena/Pool di luar slot yang sah secara
>    memori (kontrak `Id` yang basi/asing di release dibahas di §5 —
>    itu bug logika yang diizinkan kontrak, bukan akses memori tak
>    sah).
>
> Setiap kegagalan runtime yang dapat diprediksi desain — overflow
> integer, bagi/modulo nol, shift di luar lebar, cast menyempit,
> indeks/span di luar batas, `Id` basi/asing pada `get`/`get_mut`
> debug, Pool penuh, OOM pada operasi infallible — berakhir sebagai
> **trap terkendali**: proses berhenti sebelum akses tak sah
> terjadi, bukan melanjutkan dengan memori rusak. Trap yang bernama
> mencetak pesan `fatal:`/`panic:` ke stderr lalu `abort()`,
> termasuk trap indeks/span/range yang menyebut indeks/range dan
> panjangnya (irisan pesan trap OOB, 23 Des 2026). Kehabisan stack
> thread utama berakhir `fatal: stack overflow; …` lalu
> `_exit(101)` lewat guard B7, dengan batas diskriminasi §5.

Yang **tidak** diklaim teorema ini: terminasi, kebenaran logika
program, ketiadaan leak pada semua jalur (abort/panic dan siklus
`Anchor` dapat meninggalkan alokasi tak terjangkau), batas waktu/
memori, keamanan terhadap serangan side-channel, dan perilaku
sesudah proses menerima sinyal eksternal.

### 1.3 Status teorema pada 25 Desember 2026: belum berlaku tanpa syarat

Teorema di atas adalah kontrak yang harus ditegakkan; dokumen ini
tidak boleh dibaca sebagai klaim bahwa implementasi sudah
memenuhinya tanpa syarat. Dua counterexample kelas-borrow yang
ditemukan audit sudah ditutup dan menjadi fixture regresi:

1. Audit borrow 23 Des 2026: `Span[T]` di payload `choice`
   buatan pengguna tidak didaftarkan sebagai borrow pemiliknya,
   sehingga program lolos `check`+`build` lalu membaca memori
   yang sudah dibebaskan. Ditutup PR #101 (payload borrowed
   ditolak CAT0114).
2. Audit borrow ulang adversarial 24 Des 2026 di main
   `cec4b64` (PR #115), 157 probe baru (123 berbahaya, 34 sah/konservatif): hasil borrow
   (`Span`/`Str`/`ref`) dari metode yang didefinisikan di modul
   lain tidak terikat ke owner-nya di sisi pemanggil, karena
   ringkasan ekspor signature tidak membawa sumber borrow yang
   dibuktikan analisis badan di modul pendefinisi. Pemanggil
   boleh `push` sampai realloc atau mengganti owner selagi view
   hidup; UAF-baca terbukti debug dan release (nilai sampah dan
   byte UTF-8 invalid), termasuk metode generik dan
   argument-sourced. Ditutup slice audit ulang ini, lalu
   dipresisikan slice residual 24 Des 2026: ringkasan ekspor
   membuktikan sumber borrow dari badan pendefinisi (walk
   provenance sintaktis; `view_of` bersumber argumen, `label`
   statis tidak mengikat owner mana pun) dan menandainya
   proven, dan ownership checker hanya percaya sumber proven
   itu. Sejak slice return-merge 25 Des 2026 sumber proven
   itu berupa may-set parameter lengkap: fungsi/metode/
   generik/share yang mengembalikan carrier dari beberapa
   parameter, cabang, explicit return, forwarding subset,
   rebind var (kondisional = union, tanpa syarat = ganti),
   atau rekursi (least fixpoint persamaan sumber, jadi
   parameter yang tidak pernah dicapai return basis tidak
   ikut) menamai semua sumbernya di ringkasan signature,
   dan pemanggil mengikat tepat owner-owner itu — mutasi
   input non-sumber selagi carrier hidup sah, mutasi sumber
   mana pun ditolak. Walk ekspor membuktikan may-set yang
   sama lintas modul. Sejak slice subset kontrak 25 Des
   2026 dispatch bound membawa persamaan sumbernya: di
   definisi generik ringkasannya tetap konservatif semua
   input bertipe borrow (harus berlaku untuk semua impl),
   tetapi di instansiasi konkret atau parsial subset
   eksaknya dibuktikan dari persamaan badan implementasi
   tunggal yang dipilih overlap rule — termasuk impl
   generik, forwarding generik bersarang, rekursi, operator
   bound, dan persamaan ekspor share lintas modul — jadi
   mutasi input yang implementasi terpilih tidak pernah
   kembalikan sah, sedangkan mutasi/move sumber terpilih
   tetap ditolak. Persempitan hanya dari bukti badan impl:
   dispatch yang tidak teresolusi ke tepat satu impl, impl
   yang persamaannya tidak terbukti, dan input tak dikenal
   yang terpilih persamaan semuanya jatuh ke himpunan
   konservatif lengkap, bukan subset tebakan. Sumber yang
   tidak terbukti — ekspor yang walk-nya gagal, closure,
   foreign — tetap konservatif: semua kandidat owner
   (receiver + argumen bertipe borrow) terikat sampai
   pemakaian terakhir view, himpunan yang sama yang
   di-stamp gerbang MIR.
   Return carrier `Maybe[Span]`/`Maybe[Str]`/
   `Result[ref T, ArenaError]` dari metode dan forwarding
   lewat generic bound sah dan terikat owner yang sama;
   merge cabang `if`/`pick` sah bila union may-set
   kandidat terbukti lengkap, berapa pun owner yang
   dinamainya — dua owner berbeda, call tak-terbukti yang
   input bertipe borrow-nya (himpunan yang sama dengan
   stamp MIR) menamai beberapa owner, dan sisi payload-less
   (`None`/`Fail(...)`/`Some("static")`, tanpa owner) —
   dan penerima merge (binding/assignment/argumen
   by-value/scrutinee `pick`/`try`) mengikat satu token per
   kandidat, jadi mutasi/move kandidat mana pun selagi
   carrier hidup ditolak `CAT0202`/`CAT0201` di `check`;
   hanya provenance tak terbukti (hasil foreign/closure,
   input tak dikenal) yang tetap ditolak konservatif agar
   guard multi-kandidat tidak terlewati, fixture
   `revise_borrow_carrier_merge_none` +
   `revise_borrow_carrier_merge_call_candidate` +
   `revise_borrow_carrier_merge_mayset` +
   `revise_bad_borrow_carrier_merge_*` dan pasangan return
   `revise_borrow_return_merge_mayset` +
   `revise_borrow_return_merge_workspace` +
   `revise_bad_borrow_return_merge_*`; payload
   `Ok(ref place)` menyimpan alamat place owner,
   bukan salinan. Walk provenance hanya membuktikan metode
   sibling bila tipe nominal receiver adalah tipe impl-nya
   dan metode builtin hanya pada receiver builtin; carrier
   bersarang di konstruktor tipe
   lain (`Vec[Maybe[Span]]`, termasuk substitusi generik)
   ditolak karena owner-nya tidak terlacak. Fixture:
   `revise_bad_cross_module_method_span_push`,
   `revise_bad_cross_module_method_ref_reassign`,
   `revise_bad_cross_module_method_arg_source`, pasangan sah
   `revise_cross_module_method_borrow`.
   Carrier yang hanya mengandung `fn` di payload-nya
   (`Span[fn]`, `Maybe[Span[fn]]`, `ref Vec[fn]`, `ref fn`,
   hasil `Map.get`/`Arena.get` berpayload `fn`) meminjam
   *place owner-nya* di samping owner capture yang ditandai
   padanya: provenance closure yang terbukti kosong
   (elemen closure non-capturing) tidak pernah membuktikan
   carrier tidak meminjam owner mana pun. Di frontend,
   himpunan kandidat carrier semacam itu menamai token
   lexical/place owner plus token capture; derivasi
   member/index/`ref` eksplisit dan sumber terbukti
   call/operator menambahkan token place storage-owner saat
   himpunan capture-nya kosong terbukti. Di gerbang MIR,
   event provenance dari place storage-owner atau `ref`
   eksplisit me-root hasil view ke place itu di samping root
   capture-nya, jadi push/insert/reset/rebind/move owner
   selagi view hidup konflik definite di kedua lapis
   (`CAT0202` di `check` untuk mutasi receiver). Fixture:
   `revise_bad_span_fn_*`, `revise_bad_try_span_fn_*`,
   `revise_bad_ref_vec_fn_push`,
   `revise_bad_ref_fn_rebind_while_live`,
   `revise_bad_map_fn_get_insert`,
   `revise_bad_arena_fn_get_reset`,
   `revise_bad_closure_capture_span_fn_push`, pasangan sah
   exact `revise_span_fn_borrow`, unit MIR
   `testCarrierProvenance` kasus `Span[fn]`.

Sesudah slice itu, audit ulang tidak menemukan counterexample
baru pada 157 probe-nya (88/89 probe berbahaya satu berkas
ditolak di `check`, satu-satunya yang jalan adalah `get` Id
basi yang berakhir panic terkendali sesuai kontrak; probe
multi-modul dan transfer pick/scan/closure/cabang semuanya
ditolak di `check`; program sah pasangan jalan exact debug dan
release kecuali permukaan staged yang ditolak bernama). Itu
bukti test pada korpus audit, bukan bukti formal mekanis:
pernyataan yang jujur tetap *teorema adalah target desain yang
counterexample diketahuinya sudah ditutup dan diaudit ulang
bersih pada korpus tersebut*, bukan jaminan tanpa syarat untuk
semua program. Celah pelemah argumen dirinci di §6.

## 2. Asumsi dan trusted base

Teorema bersyarat pada komponen berikut berperilaku sesuai
spesifikasinya. Bug di salah satunya menggugurkan jaminan tanpa
melanggar invariant lapisan mana pun di §3:

| Komponen | Yang dipercaya | Catatan |
|---|---|---|
| LLVM 23.1.3 (optimizer + codegen x86_64) | IR yang lolos `llvm::verifyModule` (`compiler/claw_backend/codegen/native_object.cpp`, `compiler/claw_native/src/runtime_object.cpp`) dikompilasi menjaga semantik IR, termasuk atomik `take()` dan trap | Verifier LLVM memeriksa bentuk IR, bukan kebenaran program Cat. Miscompile LLVM = di luar jaminan |
| LLD in-process + penautan CRT | Simbol, relokasi, dan startup (`_start`/CRT) benar; executable yang dihasilkan adalah program yang di-lower | Hanya libc default yang tertaut; kunci link `claw.toml` belum dipin |
| libc (glibc) | `malloc`/`free`/`realloc`, `abort`, `fputs`/`fflush`, dan fungsi yang dipanggil runtime IR berperilaku sesuai kontrak C | Allocator adalah bagian trusted base: runtime mengandalkan `malloc` mengembalikan memori tak tumpang tindih berukuran diminta atau NULL |
| ABI System V AMD64 | Klasifikasi argumen/return, alignment, dan layout yang diemit backend cocok dengan yang diasumsikan runtime IR dan libc | Layout kanonik dihitung compiler (`compiler/claw_semantic/type_checking/types/types_layout.cpp`); ABI Cat-internal belum stabil antar versi dan bukan jaminan publik |
| OS/kernel Linux + perangkat keras x86_64 | Proteksi memori proses, semantik sinyal (`SIGABRT`/`SIGILL`/`SIGSEGV`), stack yang tumbuh sampai batas rlimit | Stack overflow thread utama ditangkap guard B7 menjadi `fatal: stack overflow; …` + `_exit(101)`; batas diskriminasinya di §5 |
| Bootstrap C++ compiler | Claw sendiri (C++20) tidak mengalami UB saat mengompilasi; host compiler yang membangun Claw benar | Compiler diuji di bawah ASan/UBSan/LSan di CI, tetapi itu pengujian, bukan bukti ketiadaan UB. `compiler/claw_bootstrap/` dan `compiler/claw_runtime/` saat ini hanya README staged — tidak ada runtime C; runtime produk adalah IR yang diemit `compiler/claw_native/` |
| Sumber program | Byte sumber adalah yang dimaksud pemakai; tidak ada modifikasi musuh atas executable/`target/` di antara build dan run | Di luar model ancaman dokumen ini |

## 3. Invariant per lapisan

Pipeline nyata (`compiler/claw_driver/main.cpp`): lexer/parser →
sema → ownership checker (AST) → MIR → gerbang MIR pada batas
MIR→LIR → LIR → admission backend → builder LLVM langsung + runtime
IR → `verifyModule` → objek → LLD. `claw check` berhenti sesudah
gerbang MIR yang sama atas semua unit, tanpa LIR/codegen. HIR (`compiler/claw_ir/hir/`)
adalah emiter teks untuk inspeksi (`claw hir`), **bukan** lapisan
yang dilalui program menuju codegen; invariant keamanan tidak boleh
digantungkan padanya.

### 3.1 Lexer/parser (`compiler/claw_frontend/`)

- **P1 — Input musuh tidak meng-crash compiler.** Sumber malformed
  (UTF-8 invalid, NUL, literal tak tertutup, sampah biner) ditolak
  diagnostik berkode, bukan segfault/hang. Kedalaman nesting
  dibatasi 256 oleh `DepthGuard`
  (`compiler/claw_frontend/parser/parser.h`), sehingga rekursi
  parser atas input bersarang dalam berhenti dengan error CAT0002.
- **P2 — Literal sah menurut rentang dan encoding.** Literal integer/
  float di luar rentang tipe target, escape invalid, dan surrogate
  `Char` ditolak di frontend; literal string/char adalah UTF-8 /
  Unicode scalar yang valid sejak lahir
  (`compiler/claw_frontend/lexer/literal_escapes.cpp`). Ini fondasi
  invariant UTF-8 di §1.2 butir 6: tidak ada jalan aman membuat
  `String`/`Str`/`Char` invalid dari literal.
- **P3 — Hanya sintaks yang diratifikasi yang membentuk AST.**
  Bentuk di luar sintaks teratifikasi ditolak — generik untuk kata
  non-keyword di posisi yang salah, bertutor untuk bentuk terlarang
  desain seperti `*deref`; annotation tak dikenal adalah error. Parser
  tidak menerima bentuk yang semantik keamanannya belum diputuskan
  lalu menebak artinya.

### 3.2 Sema (`compiler/claw_semantic/`)

- **S1 — Setiap ekspresi punya tipe yang teresolusi atau program
  ditolak.** Tidak ada koersi diam-diam yang mengubah representasi:
  narrowing implisit (mis. `Int64` ke parameter `Int32`) ditolak,
  indeks harus `USize`, `String`/`Str` tidak bisa diindeks integer
  (UTF-8), aritmetika `Char` belum diputuskan sehingga tidak
  diterima diam-diam.
- **S2 — Layout owned berhingga dan diketahui.** Siklus layout
  owned tanpa indirection ditolak ("Owned type layout cycle
  requires indirection", `sema_top_level.cpp`); ukuran/alignment
  setiap tipe yang mencapai backend dapat dihitung
  (`types_layout.cpp`). Tanpa ini, alokasi dan drop rekursif tidak
  punya batas.
- **S3 — Borrow tidak disimpan di payload owned.** Tipe generik yang
  payload-nya memuat view (`Str`, `Span`, `ref`) ditolak CAT0114
  ("cannot store a borrowed view inside its payload",
  `types/types_catalog.cpp`), kecuali bentuk terlacak yang
  diratifikasi: `Maybe[Str]`, `Maybe[Span[T]]` (hasil `try_span`),
  `Result[ref T, ArenaError]` (hasil `try_get`), dan field
  `view shape[s]` berscope nama. Shape biasa tidak boleh menyimpan
  field borrowed. **Invariant inilah yang dulu bocor untuk payload
  `choice` pengguna (§1.3):** penjaga di `types_catalog.cpp`
  bekerja atas node tipe berparameter dan deklarasi payload
  `choice` tidak melewati penjaga yang sama untuk `Span[T]`;
  celah itu ditutup PR #101 (payload borrowed ditolak CAT0114,
  fixture regresi), jadi bunyi kini adalah invariant ditegakkan,
  bukan counterexample terbuka.
- **S4 — `pick` exhaustive, must-use ditegakkan.** `pick` atas
  `choice`/`Maybe`/`Result`/tuple harus mencakup semua varian
  (matriks pola, `sema_pick_patterns.cpp`); nilai `Result`/`Maybe`
  yang dibuang sebagai statement ditolak. Ini mencegah membaca
  payload varian yang tidak aktif dan membuang error/`Id` diam-diam.
- **S5 — Kontrak dan generik dicek di definisi.** Bound `with T: …`
  diperiksa terhadap badan generik, orphan rule dan overlap
  `implements` ditolak, `@derive` memeriksa setiap field/payload;
  `@derive(Default)` pada `choice` ditolak bernama by design
  (keputusan desain teratifikasi 23 Des 2026) di sema dengan `CAT0109`
  bertutor manual (`sema/sema_derive.cpp`), jadi sudah muncul di
  `check` tanpa pemakaian `default()` sekalipun; celah lama yang
  baru tertangkap admission sudah tertutup (§6 butir 4).
  `Send`/`Sync` diturunkan otomatis dari isi tipe dan tidak bisa
  diimplementasikan tangan (`sema_contracts.cpp`); fakta ini belum
  menegakkan apa pun karena threading belum ada (§5).
- **S6 — Batas `raw`/`foreign` tertutup di sema.** Panggilan foreign
  hanya di dalam `raw { }`; signature `foreign c` hanya skalar FFI
  yang diakui (Int32/Int64/UInt32/UInt64/USize/Float32/Float64,
  return skalar/`Unit`); `Bool`/`Char`/integer kecil/agregat/
  callback/variadic ditolak bernama; nilai raw-address di luar
  `raw` ditolak. Program aman menurut definisi §1.1 tidak menyentuh
  permukaan ini sama sekali.
- **S7 — Modul dan visibilitas.** Siklus import ditolak CAT0003,
  field non-`share` privat lintas modul untuk baca dan tulis,
  literal shape lintas modul ditolak, `fn main` hanya di root
  workspace. Ini invariant integritas program, prasyarat agar
  analisis per modul di lapisan berikut melihat program yang utuh.

### 3.3 Ownership + borrow checker AST (`compiler/claw_ownership/`)

Checker utama saat ini path-based/lexical plus last-use dan
rebind-kill; spesifikasi PRD §22 butir 5 adalah borrow dataflow
CFG penuh, dengan checker leksikal sebagai perancah. Argumen
keamanan hanya boleh mengklaim yang ditegakkan checker yang ada
plus gerbang MIR (§3.4), bukan spesifikasi akhirnya.

- **O1 — Move adalah transfer kepemilikan tunggal.** Nilai owned
  yang sudah dipindah tidak bisa dibaca/dipindah lagi sebelum
  diinisialisasi ulang di semua jalur (CAT0201, termasuk bentuk
  "possibly moved" pada join cabang/loop/scan/short-circuit).
  Partial move field owned ditolak bernama (belum kontrak), bukan
  diterima setengah.
- **O2 — Definite assignment.** `val`/`var` tanpa initializer hanya
  boleh dibaca sesudah terbukti terisi di semua jalur; `val` tepat
  sekali (CAT0200), termasuk join jalur skip operand kanan
  `and`/`or`: assign di operand kanan yang mungkin tidak dievaluasi
  tidak membuat baca sesudahnya definite
  (`ownership_expressions.cpp`, join sesudah operator). Celah audit
  dataflow 23 Des 2026 di titik ini (10/65 probe, satu akar masalah,
  lolos `check` dan baru ditolak admission) ditutup slice
  definite-assignment short-circuit 23 Des 2026; admission L2 tetap
  jaring kedua, bukan satu-satunya penolak.
- **O3 — Eksklusivitas borrow.** Selama borrow (`ref`, `ref mut`,
  `Str`, `Span`, capture closure borrow, hasil metode/`try_get`)
  masih hidup menurut last-use, pemiliknya tidak boleh dimutasi,
  dipindah, di-reassign, di-`push` (realloc), di-`reset`, atau
  di-drop; dua `ref mut` tumpang tindih dan pasangan `ref`+`ref mut`
  atas path yang sama ditolak CAT0202, termasuk aliasing argumen
  se-call dan field-vs-whole. Rebind carrier di semua jalur
  membunuh borrow lama; rebind di sebagian jalur tidak.
- **O4 — Borrow tidak escape.** Borrow tidak boleh di-return
  melewati scope pemilik, disimpan ke variabel luar/field/koleksi/
  `Arena`/`Maybe`/`Array`/payload, atau ditangkap closure yang
  escape (closure escape wajib `move`). Pengecualian terlacak
  §3.2-S3 adalah satu-satunya bentuk penyimpanan yang diizinkan,
  dan provenance-nya tetap diikat ke pemilik. Counterexample §1.3
  adalah pelanggaran O4 lewat payload `choice`.
- **O5 — Drop terjadwal tepat sekali di AST.** Cleanup untuk
  reassign, akhir blok, `return`, `stop`/`skip`, dan temporary
  owned yang dibuang dijadwalkan eksplisit; urutan drop payload
  Arena/Pool terbalik urutan alokasi saat `reset`/akhir scope.
  Jadwal ini *diperiksa ulang* di MIR dan admission — argumen tidak
  bergantung pada satu lapisan.
- **O6 — `static` eksklusif lewat `take()`.** Static bermethod
  pengubah (termasuk `Pool`) hanya diakses lewat `take()` sekali
  seumur program; panggilan kedua panic di semua mode (flag atomik
  di builder, §3.6). Static dengan kebutuhan drop ditolak bernama.

### 3.4 MIR + gerbang MIR (`compiler/claw_ir/mir/`)

- **M1 — MIR adalah CFG eksplisit.** Kontrol (cabang, loop, `pick`,
  `try`, short-circuit, scan) menjadi blok dan terminator; tidak
  ada lompatan implisit yang tidak terlihat analisis.
- **M2 — Gerbang definite.** `buildLirProgram`
  (`compiler/claw_ir/lir/lir_program.cpp`) menjalankan
  `enforceMirCheck` pada *setiap* program yang menuju lowering,
  dan `claw check` menjalankan gerbang yang sama atas semua unit
  tanpa LIR/codegen (sejak batch integrasi 18, M3):
  validasi struktural (`mir/validation/mir_validation.cpp` — label
  duplikat, target lompatan tak teresolusi, instruksi sesudah
  terminator, `pick` kosong, `try` tanpa target gagal) plus
  analisis dataflow move/drop/borrow
  (`mir/analysis/move_analysis/`, `drop_analysis/`,
  `borrow_check/`). Temuan **definite** menghentikan build:
  konflik borrow sebagai diagnostik pengguna CAT0202, sisanya
  sebagai internal error compiler. Temuan **note** ("maybe-…")
  tidak memblokir — ini batas yang disengaja sekaligus celah
  argumen (§6): gerbang MIR membuktikan ketiadaan pelanggaran
  pasti, bukan ketiadaan pelanggaran mungkin; yang mungkin harus
  sudah ditolak checker AST atau admission.
- **M3 — Provenance borrow terlacak di MIR (MS-06, enforced
  23 Des 2026).** Carrier, token warisan `pick`/`try`, capture
  closure, root parameter, dan argumen builtin/foreign membawa
  asal borrow-nya, sehingga mutasi pemilik lewat
  helper/metode/closure-call yang tidak terlihat checker AST
  tetap tertangkap sebagai konflik definite. Sejak 25 Des
  2026 sumber yang sebelumnya tanpa stamp ikut terlacak:
  hasil operator borrow (`a + b -> Str/Span/Maybe[Span]/
  Result[ref T, ArenaError]`, call method implisit — sumber
  eksak/statis terbukti atau may-set kandidat kedua operand,
  dicerminkan token kandidat frontend untuk merge/binding/
  argumen by-value/scrutinee; sebelumnya mutasi owner sumber
  di bawah hasil operator lolos `check`), proyeksi
  field/index ber-borrow (field view-shape `ref[s] Str`,
  carrier field), varian payload-less carrier scoped
  (`Maybe[Name[s]]` `None` statis), capture carrier closure
  `move`, dan carrier rekursif (`Maybe[ref T]` semua T,
  `Box[Name[s]]`, `Maybe[Name[s]]`). Foreign tetap hanya
  skalar (carrier borrow tidak bisa lahir darinya) dan
  builtin borrow-return ber-stamp receiver eksak/statis;
  residual lapisan MIR yang dijaga frontend pada probe:
  closure `move` campuran capture owned+carrier dan closure
  ber-capture carrier di dalam kontainer (`Vec[fn]`).
  Fixture `revise_borrow_carrier_stamp_provenance` +
  `revise_bad_borrow_carrier_stamp_operator_*`, unit
  `testStampedProvenanceSources`, changelog
  `2026-12-25-mir-stamp-provenance-operator-field.md`. Termasuk kelas
  escape borrow temporary anonim: borrow hasil method pengguna
  atas receiver temporary (`make().view()`) yang disimpan ke
  binding bernama, di-rebind/store ke binding atau agregat
  yang dideklarasikan lebih dulu, atau di-return adalah
  temuan definite `temporary-borrow-escape` yang diframe
  `CAT0202` bertutor ("keep the owner in its own variable
  first, then borrow from that variable"), bukan internal
  error; pemakaian transient di dalam statement/`pick`/`scan`
  pembuatnya tetap sah. Bukti: unit
  `testTemporaryBorrowEscape` di
  `compiler/claw_tests/ir/mir_borrow_analysis_tests.cpp`,
  fixture `mir-temporary-borrow-escape.cat` dan
  `mir-temporary-borrow-transient.cat` (definite 0) di
  `run_mir_check_tests.sh`, changelog
  `2026-12-23-mir-temporary-borrow-escape.md`. Bentuk binding
  fixture itu kini ditolak lebih awal di frontend `check`
  (`CAT0114` bertutor, paritas check/build), jadi tidak lagi
  mencapai temuan definite MIR; lapisan MIR tetap gerbang
  kedua untuk bentuk yang mencapainya. Residual itu ditutup
  24 Des 2026: `claw check` kini menurunkan MIR semua unit
  persis jalur build dan menjalankan `enforceMirCheck` yang
  sama tanpa LIR/codegen, jadi kelas yang hanya terlihat di
  MIR — terbukti: borrow temporary disimpan ke carrier
  `Maybe[Str]`/`Maybe[Span[T]]` (termasuk di cabang/loop dan
  di modul impor) dan closure yang mengembalikan borrow
  temporary — ditolak `check` dengan kode, span, dan tutor
  yang sama seperti build (`CAT0202`; span menunjuk file
  modul pendefinisi). Pasangan sah owner bernama tetap lolos
  `check` dan jalan exact; `CAT0301` tetap warning di
  `check`. Bukti: fixture
  `mir-temporary-borrow-maybe-escape.cat`,
  `mir-temporary-borrow-closure-escape.cat`,
  `mir-temporary-borrow-maybe-named.cat` (sah), dan
  `mir-check-imported-escape/` di `run_mir_check_tests.sh`,
  changelog `2026-12-24-check-mir-gate.md`. Yang tersisa
  bukan kelas MIR: penolakan yang hanya ada di admission
  backend/subset native staged dan promosi warning release
  tetap hanya di build, jadi `check` hijau bukan janji build
  sukses — hanya janji tidak ada temuan definite MIR.
- **M4 — Fallback tersegel.** Bentuk yang tidak bisa dilower ke MIR
  ditolak bernama, tidak diganti placeholder diam-diam (seal
  fallback MIR, 22 Des 2026). MIR yang tidak lengkap tidak pernah
  mencapai LIR menyamar sebagai program utuh.

### 3.5 LIR + admission backend (`compiler/claw_ir/lir/`, `claw_backend/codegen/direct/admission_*.cpp`)

- **L1 — LIR membawa layout, ABI, dan tagging `raw` eksplisit.**
  Klasifikasi pass agregat, linkage, dan batas raw-region tetap
  terlihat sampai backend; admission menolak bentuk yang tidak bisa
  dibuktikan aman dilower, dengan nama, bukan fallback.
- **L2 — Verifikasi state kepemilikan atas CFG (admission tidak
  percaya frontend).** `admission_ownership.cpp` menjalankan
  must-analysis per identitas (`Unknown`/`Uninit`/`Live`/`Dropped`/
  `Maybe`): pakai/drop nilai `Uninit`/`Dropped`/`Maybe` ditolak,
  move ke storage mematikan sumber, borrow store tidak mematikan
  pemilik. Inilah jaring kedua yang dulu menangkap celah O2
  short-circuit dan pola escape yang lolos `check` sebelum keduanya
  ditutup di frontend/gerbang MIR; kini program invalid yang
  mencapainya tetap ditolak sebelum codegen, walau sebagian
  diagnostiknya masih berbunyi "unsupported for native
  compilation" (§6 butir 10).
- **L3 — Admission foreign/raw.** Panggilan eksternal opaque/raw-only
  di luar `raw` dan signature di luar batas yang diakui ditolak
  bernama di admission (`admission_foreign.cpp`). Sejak keputusan
  keputusan desain teratifikasi 26 Des 2026 batas itu mencakup parameter `raw CStr`
  pinjaman dari `as_c_str()` -> `Result[raw CStr, CStrError]`:
  sema mengurung payload hanya sebagai argumen foreign di `raw`
  selagi owner tidak dimutasi/dipindah/drop (simpan/return/
  closure/generik/anotasi ditolak `CAT0115`), builder membuktikan
  terminator + ketiadaan NUL interior dengan scan O(n) tanpa
  alokasi/salinan (`Fail(InteriorNul)`/`Fail(NotTerminated)`),
  dan admission menerima argumen `CStr` hanya pada panggilan
  eksternal di region raw; return `raw CStr`/callback/variadic
  tetap ditolak bernama di sema pada deklarasi dan di admission
  sebagai jaring kedua. Provenance penuh payload dibuktikan
  sema/ownership, bukan admission sendirian.
- **L4 — Monomorphisasi tertutup.** Instansiasi generik yang
  di-lower adalah himpunan konkret yang terdaftar; template tak
  terpakai dibuang; argumen tipe yang tidak bisa diresolusi native
  (Float128, view, raw) ditolak bernama di admission, bukan
  di-lower kira-kira.

### 3.6 Builder LLVM + runtime IR (`claw_backend/codegen/direct/builder_*.cpp`, `compiler/claw_native/`)

- **B1 — Trap sebelum akses tak sah, semua mode.** Indeks/`span(a,b)`/
  `replace` dan range teks `text[a..b]` diperiksa batas di debug
  dan release (`builder_iteration.cpp::build_bounds_check`,
  `index_address`, `builder_ownership.cpp::build_str_range_view`);
  kegagalan menuju fungsi defect runtime bernama
  (`claw.runtime.defect.index_out_of_bounds` /
  `span_out_of_bounds` / `str_range_out_of_bounds`) yang mencetak
  `fatal: …` berisi indeks/range dan panjang ke stderr lalu
  `abort()` (SIGABRT), gaya yang sama dengan overflow. Nilai yang
  dicetak sudah termaterialisasi untuk compare batasnya, jadi
  jalur sukses tidak membayar apa pun di luar compare yang sudah
  ada.
  Overflow integer, bagi/modulo nol, shift ≥ lebar/negatif, dan
  cast integer menyempit/berubah tanda menuju fungsi defect runtime
  bernama (`fatal: …` + `abort()`, `runtime_memory.cpp`) di semua
  mode termasuk release; hanya `checked_*`/`wrapping_*`/
  `saturating_*` eksplisit yang memilih perilaku lain. Cast
  float→int saturasi (NaN→0) adalah semantik yang diratifikasi,
  bukan wrap diam-diam.
- **B2 — Alokasi gagal = abort bernama atau `None`/`Fail`, tidak
  pernah pointer invalid.** Operasi infallible (`push`, `alloc`,
  `String`/`Anchor`/closure-env) memakai `mallocOrFatal`:
  NULL → pesan `fatal:` + abort. Operasi fallible (`try_push`,
  `try_alloc`) mengembalikan `None` dan men-drop payload owned yang
  sudah dipindah tepat sekali. Kapasitas di luar rentang alokasi
  platform ditolak sebelum `malloc`, bukan overflow ukuran.
- **B3 — Arena/Pool: `try_*` tidak pernah panic, `get`/`get_mut`
  sesuai kontrak.** `try_get`/`try_get_mut` memeriksa
  generasi+tag+batas di semua mode dan mengembalikan
  `Result[ref T, ArenaError]`. `get`/`get_mut` memeriksa
  generasi+tag di debug (panic bernama) dan hanya batas di release
  (`runtime_memory.cpp` arena.check, `builder_builtin.cpp` pool
  get) — persis kontrak PRD §21/§22 butir 14, dibahas sebagai batas
  jaminan di §5. Pool penuh = OOM: `alloc` abort bernama,
  `try_alloc` `None`. `reset` men-drop payload owned tepat sekali
  urutan terbalik; keamanan `reset` terhadap borrow yang hidup
  dibuktikan borrow checker biasa (O3), bukan cek runtime.
- **B4 — `take()` atomik.** Klaim eksklusif static memakai
  `AtomicRMW Xchg` AcquireRelease atas satu flag per static
  (`builder_builtin.cpp`); klaim kedua panic bernama di semua mode.
  Ini satu-satunya sinkronisasi runtime; tidak ada thread lain yang
  bisa lahir dari program aman.
- **B5 — Drop yang diemit mengikuti jadwal yang terverifikasi.**
  Builder men-drop tepat nilai yang admission buktikan `Live`,
  termasuk elemen koleksi urutan terbalik dan environment closure
  tepat sekali; nilai yang sudah dipindah ke storage tidak di-drop
  lagi dari sumbernya (L2).
- **B6 — Modul terverifikasi sebelum objek.** `verifyModule` atas
  modul program dan modul runtime; kegagalan menghentikan build.
  Ini menangkap IR cacat bentuk, bukan kesalahan semantik Cat —
  jangan dibaca lebih dari itu.
- **B7 — Guard stack-overflow bernama, nol overhead per panggilan.**
  Wrapper `main` memanggil `claw.runtime.stack_guard.install`
  sekali sebelum kode pengguna: handler `SIGSEGV` di alternate
  signal stack 64 KiB (`sigaltstack` + `sigaction` `SA_SIGINFO|
  SA_ONSTACK`, runtime IR `runtime_stack_guard.cpp`, GNU/Linux
  x86_64 saja). Fault yang tampak sebagai kehabisan stack thread
  utama — kode hardware `SEGV_MAPERR`/`SEGV_ACCERR`, alamat dekat
  stack pointer fault, dan (bila batas stack diperoleh saat
  install dari `__libc_stack_end` − `RLIMIT_STACK`, tanpa
  alokasi) tepat di bawah batas bawah stack dalam jangkauan
  satu frame raksasa — berakhir
  `fatal: stack overflow; …` ke stderr lewat `write(2)` lalu
  `_exit(101)`, async-signal-safe, tanpa unwinding/cleanup (kelas
  fail-stop yang sama dengan B1/B2). Tidak ada cek di call site,
  jadi jalur sukses tidak membayar apa pun selain install sekali
  di awal program. `SIGSEGV` lain mempertahankan perilaku asal
  sejauh bisa dibedakan: handler yang terpasang sebelum program
  mulai di-chain, `SIG_IGN` dipertahankan, selain itu aksi
  default dipulihkan dan sinyal di-raise ulang sehingga proses
  tetap mati oleh `SIGSEGV` tanpa pesan stack overflow. Trap
  bernama yang sudah ada (OOB/overflow/div0/shift) tidak disentuh:
  mereka `abort()` (SIGABRT), bukan SIGSEGV. Batas diskriminasi
  dan cakupan dinyatakan di §5 butir rekursi.

- **B8 — Slot dummy zero-size tidak pernah dibaca/ditulis
  sebagai nilai.** Tipe zero-size (Unit, shape kosong, shape
  semua field zero-size, instansiasi generiknya; keputusan
  penulis 25 Desember 2026) berukuran 0/alignment 1 dan sah di
  semua kontainer/generik. Representasi awalnya slot dummy
  berstride 1 byte internal dari satu sumber kebenaran
  (`direct_slot_stride` backend, cermin frontend
  `storedSlotStrideBytes` untuk Array/Pool inline): load/store
  nilai zero-size mengakses 0 byte (agregat 0-byte di IR),
  `Arena`/`Pool`/`Anchor` alloc melewati store payload
  zero-size, hash/equality derive zero-size adalah
  konstanta/`true` tanpa load operand (sejajar Unit), drop
  no-op karena tidak ada field owned di tipe 0-byte, dan
  `Default` Array zero-size tidak men-zero dummy-nya.
  Growth buffer boleh menyalin slot bitwise seperti slot lain
  (realloc), tetapi isi dummy tidak pernah ditafsirkan,
  dibandingkan, atau di-drop. Karena itu isi dummy yang belum
  terinisialisasi tidak bisa bocor ke nilai program, dan
  mengganti representasi menjadi count-only tanpa alokasi
  (optimasi menyusul) tidak mengubah semantik yang dijamin.
  Bukti: audit jalur store/load/drop/hash/equality/scan/get/
  pop/replace di changelog 2026-12-25, fixture
  `revise_zero_size_containers.cat` exact debug+release,
  fault-injection OOM dengan alloc/free report seimbang, dan
  sanitizer pada fixture itu.

### 3.7 Driver (`compiler/claw_driver/`)

- **D1 — Satu jalur build, tanpa fallback diam-diam.** `claw build`
  tanpa flag = `llvm-direct-lld`; token backend legacy adalah opsi
  build tak dikenal generik; varian no-LLVM menolak build/run/`claw llvm`
  secara jujur. Program tidak pernah diam-diam dikompilasi jalur
  lain dengan jaminan berbeda.
- **D2 — Dead code: warning debug, error release.** `CAT0301`
  (fungsi/deklarasi/import tak terpakai) adalah warning di debug dan
  error di release sesuai aturan desain teratifikasi; ini aturan kebersihan,
  bukan penopang keamanan memori, dan tidak boleh dihitung sebagai
  bukti keamanan.
- **D3 — Artefak jujur.** Penolakan admission tidak meninggalkan
  executable setengah jadi yang menyamar sukses; link gagal
  menyebut simbol yang hilang.

## 4. Kewajiban bukti: apa yang menopang tiap invariant

Argumen di §3 adalah rantai: tiap lapisan hanya boleh mengasumsikan
invariant lapisan sebelumnya bila lapisan itu menegakkannya, dan
lapisan kritis (drop, borrow, state kepemilikan) diperiksa ulang di
lapisan berikutnya. Tabel berikut membedakan **jenis** bukti yang
ada hari ini. Jenis bukti tidak boleh dicampuradukkan:

1. **Bukti formal mekanis** — proof assistant/model terverifikasi
   mesin atas semantik formal. **Belum ada, untuk invariant mana
   pun.** Roadmap v2.0.
2. **Argumen formal tertulis** — dokumen ini: invariant dinyatakan
   persis, kewajiban tiap lapisan ditunjuk ke modul/fungsi nyata.
   Kekuatannya adalah ketepatan klaim dan keterlacakan, bukan
   kepastian mesin; counterexample §1.3 menunjukkan argumen tertulis
   bisa salah di titik yang tidak terpikirkan penulisnya.
3. **Invariant dicek saat compile** — checker/gate di dalam compiler
   (sema, ownership, gerbang MIR definite, admission). Ini penegakan
   per program, sekuat kebenaran implementasi checker-nya.
4. **Invariant dicek runtime** — bounds check, cek generasi/tag
   debug, trap defect, flag atomik `take()`. Berlaku per eksekusi,
   termasuk release untuk yang disebut semua mode.
5. **Sanitizer** — CI menjalankan suite penuh dengan compiler
   terinstrumentasi ASan/UBSan/LSan (job `linux-sanitizers`,
   `linux-product-sanitizers` di `.github/workflows/ci.yml`) dan
   subset target-sanitizer: modul gabungan program+runtime
   (transformasi whole-program release yang sama, atau bentuk
   library dengan ekspor `share` dipertahankan untuk suite harness
   C) ditandai `sanitize_address` oleh helper `claw-runtime-ir`
   lalu ditaut ulang satu modul dengan clang ASan/LSan di `-O0`,
   sehingga akses memori kode program dan runtime benar-benar
   terinstrumentasi (relik terpisah program/runtime tanpa atribut
   tidak menginstrumentasi akses apa pun — terukur 25 Des 2026 dan
   seluruh suite relink sanitizer dimigrasi ke modul gabungan
   26 Des 2026; `-fsanitize=undefined` atas IR tidak menciptakan
   cek UBSan di LLVM 23, jadi bukan klaim cakupan UBSan; LLD dan
   arsip LLVM prebuilt tidak terinstrumentasi). Sanitizer menemukan bug pada
   korpus yang dijalankan; ia tidak membuktikan ketiadaan bug di
   luar korpus.
6. **Property/fuzz** — gate deterministik
   `compiler/claw_tests/fuzz/run_property_fuzz_gate.py` (ctest
   `property-fuzz-gate`, juga di `run_all_tests.sh`): generator
   terstruktur berseed tetap untuk program sah (stdout exact),
   program berbahaya yang wajib ditolak berkode, dan program trap
   bernama (overflow/OOB/div-nol), ditambah mutasi berseed
   (truncation, byte acak, nesting, literal raksasa moderat, UTF-8
   rusak) dan input sampah yang wajib berakhir cepat tanpa crash
   compiler, hang, atau banjir diagnostik; korpus regresi seed
   yang pernah gagal disimpan di `compiler/claw_tests/fuzz/corpus/`.
   Perluasan 24 Des 2026 (427 → 628 kasus, stream lama byte-identik):
   jalur `--release` untuk valid exact + trap bernama (termasuk
   stack guard, Pool penuh, `take()` kedua, id basi/OOB terpaku
   namanya), generator multi-modul `share`/`import` (borrow
   `Span`/`ref` lintas modul sah dan berbahaya), generator
   `Arena`/`Pool` (alloc/get/reset/`take()`, id basi/asing) dan
   closure (tangkap pinjam/`move`, escape berbahaya wajib ditolak
   berkode CAT; simpan langsung satu scope ditolak `check`
    `CAT0114` dan escape lewat parameter/dispatch
    bound-contract tertolak di `check` sebagai `CAT0202`
    ber-span dari ringkasan param-escape
    sensitif-instansiasi frontend sejak slice 24 Des 2026;
    keluarga
   `closure-reject-build` fuzz kosong karenanya), serta mutasi
   berseed atas sumber terstruktur baru itu. Perluasan
   25 Des 2026 (628 → 778 kasus, 628 pertama byte-identik):
   operasi acak Set/Map/Queue melawan model Python (urutan
   insertion/FIFO terpaku scan akhir), kontainer zero-size di
   semua kontainer + kembaran berbahaya mutasi owner di bawah
   borrow hidup, bare case elemen literal koleksi dari sibling
   (dua urutan, pool kunci/nilai Map terpisah) + kembaran
   ditolaknya, merge carrier call kandidat-tunggal dengan
   cabang payload-less + mutasi kandidat/dua kandidat/kandidat
   lokal cabang, dan escape closure lewat dispatch bound di
   luar bentuk forwarding tunggal (dua hop, forwarding impl
   generik bersarang, dua bound satu fungsi) dengan instansiasi
   menyimpan sebagai kembaran ditolak, serta mutasi atas sumber
   sah baru itu. irisan kedua 25 Des 2026 (778 → 850 kasus, 778
   pertama byte-identik): kunci shape Set/Map dengan `Hash`
   manual konstan (collision total, hanya `Equal` manual yang
   membedakan, pada sebagian field sehingga duplikat membawa
   payload owned berbeda dan scan membuktikan kunci/payload
   pertama dipertahankan) melawan model Python — insert
   duplikat/remove/reinsert/get/scan/urutan insertion/drop,
   termasuk field zero-size/`Unit`, kunci zero-size `OnlyUnit`
   manual, payload bersarang `Vec[String]` di dalam kunci, dan
   growth 36–60 kunci bertabrakan — tiap kasus exact debug dan
   kembaran `--release`, ditambah trap bernama dari `Hash`/
   `Equal` manual yang menjebak (overflow `UInt64` saat
   insert/probe, bagi-nol saat insert duplikat) di kedua mode,
   serta mutasi atas sumber sah baru itu. irisan ketiga 25 Des 2026
   (850 → 922 kasus, 850 pertama byte-identik) menutup residual
   kunci choice/generik hash-konstan: kunci `choice` manual
   (`Equal` membedakan varian lalu id, tag owned di luar `Equal`,
   `alpha(k)`/`beta(k)` hidup berdampingan, duplikat alpha
   mempertahankan tag tersimpan) dan kunci generik `Wrap[T]`
   ber-impl `Hash`/`Equal` tak bersyarat atas `T` (hanya id yang
   membedakan; `Wrap[String]`/`Wrap[Int32]`/zero-size
   `Wrap[Empty]`/bersarang `Wrap[Vec[String]]` dan
   `Wrap[Wrap[String]]`) melawan model Python, tiap kasus exact
   debug + kembaran `--release`, trap bernama `Hash`/`Equal`
   manual choice/generik di kedua mode, serta mutasi atas sumber
   sah baru itu. Mutan yang diterima tetap hanya di-build, tidak
   dieksekusi.
   Pasangan coverage-guided-nya sejak irisan yang sama:
   `compiler/claw_tests/fuzz/fuzz_check.cpp` (harness libFuzzer
   atas lex/parse/sema/ownership/MIR/LIR, ASan/UBSan no-recover,
   hanya penolakan berkode `DiagnosticError` yang diharapkan;
   crash/laporan sanitizer/hang adalah temuan berartefak) dengan
   driver `run_coverage_fuzz_gate.py` (ctest `coverage-fuzz-gate`
   di build khusus `build-fuzz` ber-`-DCLAW_BUILD_FUZZ_HARNESS=ON`
   yang menginstrumentasi `claw_frontend`; juga di
   `run_all_tests.sh` bila `CLAW_FUZZ_EXE` diisi, skip bersuara
   bila tidak): seed kampanye dan jumlah input tetap tercatat,
   korpus seed digenerate deterministik dari sumber sah gate
   properti, direktori korpus tumbuh di temp bukan repo, dan
   reproduksi kanonis temuan adalah artefaknya standalone.
   Ini tetap bukan kampanye fuzzing berkelanjutan: seed dan
   jumlah kasus/input tetap agar selesai di CI dan kegagalan
   dapat direproduksi persis; codegen native di luar harness
   (keadaan proses LLVM/LLD), dan cakupan di luar keluarga
   generator, mutasi moderat, dan kampanye terpaku itu tidak
   diklaim. Fixture regresi seed lama juga tetap ada di suite
   frontend (mis. input hang seed 20261217).
7. **Test case biasa** — fixture frontend terhitung (suite
   `compiler/claw_tests/semantic/run_frontend_tests.sh`), fixture
   native exact debug+release, matriks penerimaan
   (`native-default-matrix`: exact run, trap batas, penolakan
   staged terpaku, subset sanitizer), `native-alloc-fault`
   (interposer allocator `LD_PRELOAD` yang menggagalkan satu
   alokasi growth persis untuk membuktikan jalur OOM `try_*` dan
   abort infallible), tes analisis MIR
   (`compiler/claw_tests/ir/`), dan doc tests + appendix guard.
   Test membuktikan perilaku pada kasusnya; generalisasi ke semua
   program adalah argumen §3, bukan test-nya.

| Invariant | Penegakan (compile/runtime) | Bukti pendukung terkuat hari ini |
|---|---|---|
| P1–P3 | Parser/lexer menolak bernama | Probe malformed audit false-accept 23 Des (96 probe, 0 crash/hang compiler, nesting 10.000 ditolak CAT0002); suite robustness input rusak `compiler/claw_tests/semantic/run_robustness_tests.py` (tanpa crash/hang/banjir diagnostik, jalan di `run_all_tests.sh`); fixture frontend |
| S1–S2, S4, S7 | Sema menolak bernama | Fixture frontend; probe audit (layout cycle, pick non-exhaustive, siklus import, must-use) |
| S3/O4 | Sema CAT0114 + ownership escape | Fixture + probe borrow audit 81/97 ditolak di `check`; counterexample choice-`Span` yang dulu menggugurkannya ditutup PR #101 sebagai fixture penolakan (§1.3) |
| S5 | Sema definisi generik/derive | Fixture generic_contracts; `@derive(Default)` choice ditolak sema `CAT0109` di `check` (§6 butir 4 tertutup) |
| S6/L3 | Sema + admission foreign | Audit FFI 23 Des: 72 probe, 70 benar, 2 false-accept deklarasi `raw CStr` mati — disegel di deklarasi sema (§6 butir 4 tertutup); 26 Des 2026 parameter `raw CStr` pinjaman `as_c_str()` native terkurung + `[link] libraries`, return/callback/variadic tetap `CAT0115`, fixture exact debug+release; ABI batas exact |
| O1, O3, O5 | Ownership checker CAT0201/CAT0202 | Probe borrow/dataflow audit; fixture last-use/rebind; gerbang MIR M2–M3 sebagai pemeriksa kedua |
| O2 | Ownership CAT0200 + admission L2 | Fixture uninit; celah short-circuit audit 23 Des ditutup join jalur skip di ownership, admission tetap jaring kedua (§6 butir 3 tertutup) |
| O6/B4 | Sema static + atomik builder | Fixture Pool static `take()`; probe `take()` dua kali tertolak build |
| M1–M4 (MS-06 di M3) | Gerbang definite tiap build dan tiap `claw check` (semua unit, tanpa codegen) | Tes analisis MIR termasuk `testTemporaryBorrowEscape`; fixture `mir-temporary-borrow-escape.cat` ditolak frontend `CAT0114` di check/mir-check/lir + `mir-temporary-borrow-transient.cat` definite 0; escape carrier `Maybe`/closure/impor ditolak `check`+lir `CAT0202` dan pasangan owner bernama lolos, di `run_mir_check_tests.sh`; `claw mir-check` melaporkan definite vs note |
| L1, L4 | Admission menolak bernama | Matriks penolakan staged terpaku; direct sweep fixture native |
| L2 | Must-analysis admission | Dulu menangkap 6 pola lolos-`check` + celah O2 pada audit 23 Des (keduanya kini ditutup lebih awal); fixture native |
| B1 | Bounds/trap runtime semua mode | Audit false-accept: 25 trap bernama + 11 trap SIGILL tanpa pesan — 11 itu kini bernama berisi indeks/panjang (irisan 23 Des 2026); matriks trap batas stderr eksak debug+release |
| B2 | `mallocOrFatal` / `try_*` | `native-alloc-fault` fault injection; Pool-penuh audit. OOM sungguhan skala besar tidak diprobe |
| B3 | Cek generasi/tag/batas runtime | Fixture arena_final + native; audit `try_get` Fail semua mode, `get` release bounds-only sesuai kontrak |
| B5 | Jadwal drop + L2 | Fixture native exact; subset sanitizer target. Drop tepat-sekali belum teramati lewat destructor pengguna (tidak ada permukaan itu); leak halus hanya teruji tidak-crash/tidak-double-free |
| B6, D1–D3 | Verifier LLVM, driver | Ctest produk; fixture token legacy sebagai opsi tak dikenal generik; CI Linux |

## 5. Batas jaminan eksplisit

Di luar batas berikut, teorema §1.2 tidak berlaku dan tidak boleh
dikutip seolah berlaku:

- **`raw` dan `foreign c`.** Sekali program mengandung `raw`,
  jaminan gugur untuk seluruh proses, bukan hanya blok itu: kode
  asing bisa menulis memori apa pun, melanggar aliasing, mengembalikan
  bit yang bukan nilai sah tipe return, atau tidak pernah kembali.
  Compiler hanya menjamin bentuk batasnya (signature skalar yang
  diakui, panggilan terkurung di `raw`, tanpa pemotongan ABI
  diam-diam — terbukti exact pada audit FFI) dan bahwa program
  *tanpa* `raw` tidak bisa mencapai permukaan itu. Kebenaran
  signature terhadap simbol C sebenarnya (mis. mendeklarasikan
  `abs` sebagai `Int64`) adalah tanggung jawab pemakai, seperti
  `unsafe` di bahasa lain. `abs(INT_MIN)` mengikuti perilaku glibc
  atas UB C; compiler meneruskan bit dengan benar, itu saja
  klaimnya. Float32 foreign belum terbukti jalan native (libm tidak
  tertaut; bukti hanya deklarasi IR).
- **OOM, panic, abort.** Trap terkendali menghentikan proses;
  tidak ada unwinding, tidak ada jaminan cleanup/destructor jalan
  saat abort, dan alokasi bisa bocor karena proses mati. Itu
  disengaja (fail-stop), bukan keamanan yang dilanggar — tetapi
  program yang membutuhkan pemulihan harus memakai bentuk
  `try_*`/`Result`/`Maybe`, bukan mengandalkan trap.
- **ABI.** ABI Cat-internal (layout, klasifikasi pass, nama simbol)
  belum stabil dan bukan kontrak publik; mencampur objek dari versi
  compiler berbeda, atau menebak layout dari luar, di luar jaminan.
  Batas foreign hanya skalar yang diakui plus parameter `raw CStr`
  pinjaman terkurung dari `as_c_str()` (26 Des 2026); agregat/
  `Bool`/`Char`/integer kecil/callback/variadic/return `raw CStr`
  belum kontrak. C yang menulis melalui pointer pinjaman itu
  melanggar kontrak raw/foreign, bukan fitur.
- **Bug trusted base.** Miscompile LLVM/LLD, bug glibc/allocator,
  bug kernel/hardware, dan UB di bootstrap C++ compiler menggugurkan
  jaminan (§2). Sanitizer CI mengurangi risiko terakhir, tidak
  menghapusnya.
- **Threading belum ada.** Tidak ada permukaan spawn/channel; fakta
  `Send`/`Sync` sudah diturunkan tetapi belum menegakkan apa pun.
  Ketiadaan data race pada teorema berasal dari ketiadaan thread,
  bukan dari pembuktian konkurensi. Thread yang lahir dari kode
  asing/`raw` atau sinyal yang mengubah memori proses berada di
  luar jaminan. Saat threading masuk (sesudah v1), teorema harus
  dirumuskan ulang, bukan diperluas diam-diam.
- **Rekursi dan stack.** Sejak 24 Desember 2026 (keputusan desain teratifikasi)
  kehabisan stack thread utama berakhir trap bernama
  `fatal: stack overflow; …` + `_exit(101)` lewat handler
  `SIGSEGV`+`sigaltstack` (B7), di debug dan release, tanpa
  overhead per panggilan; sebelumnya rekursi tak hingga mati
  `SIGSEGV` diam. Ini diagnostik fail-stop, bukan jaminan
  ketersediaan stack: tidak ada batas kedalaman yang dijanjikan,
  tidak ada unwinding/pemulihan, dan kedalaman sah maksimum tetap
  bergantung ukuran frame dan `RLIMIT_STACK` proses. Batas jujur
  diskriminasi: fault liar yang kebetulan jatuh di jendela
  deteksi (dekat stack pointer dan tepat di bawah batas bawah
  stack utama) tidak bisa dibedakan dari kehabisan stack dan
  dilaporkan sebagai stack overflow; sebaliknya frame tunggal
  raksasa yang melompat jauh melewati jendela itu, overflow di
  thread yang lahir dari kode asing/`raw` (alternate stack hanya
  untuk thread utama; Cat belum punya threading), atau install
  yang gagal (`sigaltstack`/`sigaction` ditolak — program jalan
  tanpa guard, tidak digagalkan) tetap berakhir `SIGSEGV` asal
  tanpa pesan. Handler bersifat process-wide: ia menggantikan
  handler `SIGSEGV` yang terpasang sebelum `main` tetapi
  meng-chain-nya untuk fault bukan-overflow (dan mempertahankan
  `SIG_IGN`); kode asing yang memasang handler-nya sendiri
  sesudah program mulai menimpa guard ini. Hanya GNU/Linux
  x86_64 yang terbukti; platform lain tidak diklaim. Jaminan
  memori tetap tidak mencakup ketersediaan stack.
- **Arena/Pool `get`/`get_mut` di release hanya bounds-check.**
  Sesuai kontrak yang diratifikasi: pemanggil menjamin `Id` valid;
  `Id` basi/asing di release membaca/menulis penghuni slot saat ini
  (bug logika, terbukti pada audit), di debug panic bernama.
  Jalur yang dijamin penuh di semua mode adalah
  `try_get`/`try_get_mut`. Mengutip teorema untuk mengklaim `get`
  release menolak `Id` basi adalah salah baca kontrak.
- **Alamat unik elemen zero-size bukan janji.** Slot dummy
  1 byte hari ini kebetulan memberi alamat berbeda per elemen
  di kebanyakan kontainer, tetapi itu representasi internal,
  bukan layout/ABI bahasa: program tidak punya operasi alamat
  atau kapasitas byte untuk mengamatinya, dan optimasi
  count-only menyusul boleh membuat semua elemen zero-size
  beralamat sama atau tanpa alamat. Mengutip teorema untuk
  mengklaim alamat elemen `Empty` berbeda adalah salah baca
  kontrak; yang dijamin hanya nilai, len, urutan, dan aturan
  borrow biasa (`CAT0202` mutasi owner di bawah pinjaman
  hidup tetap berlaku untuk elemen zero-size). `foreign c`
  zero-size tetap di luar batas: ditolak bernama `CAT0115`
  di deklarasi, dummy internal bukan layout C.
- **Platform lain.** Windows/macOS/AArch64 belum terbukti; Windows
  CI parkir nonaktif dan belum ada backend native Windows. Teorema
  hanya untuk GNU/Linux x86_64.
- **Bentuk staged/ditolak bernama.** Fitur di luar subset native
  (Float128, literal `Queue`, sebagian closure/generik, dan
  sejenisnya menurut lampiran sintaks; Set/Map/Queue sendiri sudah
  native menurut lampiran itu) ditolak bernama di
  check/admission. Penolakan itu aman, tetapi program yang
  membutuhkannya berada di luar teorema karena tidak pernah menjadi
  executable.
- **Kualitas diagnostik bukan bagian teorema.** Pesan bisa kasar,
  span meleset, atau membingkai penolakan by-design sebagai
  keterbatasan backend (§6) tanpa melanggar keamanan memori.
  Sebaliknya diagnostik yang bagus bukan bukti keamanan.

## 6. Celah argumen vs implementasi (keadaan 25 Desember 2026)

Daftar jujur pada basis `main` `01a75566` (batch integrasi 27). Butir yang
sudah tertutup sejak basis awal `80c39a6` ditandai tertutup dengan
buktinya, bukan dihapus, agar riwayat audit tetap terbaca; butir
tanpa tanda itu masih terbuka. Dokumen ini harus diperbarui pada
merge tiap perbaikan, dengan counterexample-nya menjadi fixture
regresi bernama.

1. **Counterexample soundness: `Span[T]` payload `choice` (S3/O4)
   — tertutup PR #101.** UAF-baca terbukti debug+release pada audit
   23 Des 2026 (§1.3), satu-satunya pelanggaran teorema yang
   terbukti pada audit itu, dari satu akar masalah; varian
   `Maybe[choice-Span]` dan payload ganda ikut lolos saat itu.
   Perbaikannya menolak payload borrowed `choice` CAT0114, sejajar
   perlakuan `ref`/`Str` di posisi yang sama, dan bentuknya kini
   fixture regresi penolakan.
2. **`check` lebih lemah dari build — tertutup untuk kelas
   gerbang MIR (24 Des 2026).** Enam pola escape borrow audit
   23 Des (closure disimpan keluar scope pemilik lewat var
   luar/`Maybe[fn]`/`Array[fn]`/generic identity/payload
   choice, dan `take()` dua kali) sudah ditolak frontend di
   `check` lebih dulu; residual sesudahnya adalah kelas yang
   hanya terlihat gerbang MIR (borrow temporary disimpan ke
   carrier `Maybe`, closure mengembalikan borrow temporary,
   termasuk di modul impor), yang lolos `check` dan ditolak
   build pada basis `941f1e1`. Kini `claw check` menjalankan
   gerbang MIR yang sama dengan build atas semua unit (M3),
   jadi tidak ada lagi hijau palsu dari kelas itu. Perbedaan
   check/build yang tersisa disengaja dan bukan kelas MIR:
   admission subset native staged dan promosi warning pada
   build release hanya ada di build.
3. **Definite assignment short-circuit (O2) — tertutup 23 Des
   2026.** Dulu assign di operand kanan `and`/`or` dianggap pasti;
   baca sesudahnya lolos `check` dan `mir-check` (note
   `maybe-use-of-uninitialized`, definite=0) dan baru ditolak
   admission build. Kini ownership men-join jalur skip operand
   kanan (`ownership_expressions.cpp`), jadi baca yang mungkin
   belum terisi ditolak di `check`; changelog
   `2026-12-23-short-circuit-definite-assignment.md` mencatat
   akar dan fixture-nya.
4. **Seal yang belum rapat di `check` — tertutup.** Dulu
   `@derive(Default)` pada `choice` lolos `check` dan build tanpa
   pemakaian dan pemakaian `default()` gagal di admission tanpa
   kode CAT; kini sema menolaknya `CAT0109` bertutor manual di
   deklarasi (`sema/sema_derive.cpp`). Dulu deklarasi `foreign c`
   `raw CStr` yang tidak pernah dipanggil lolos check+build karena
   admission hanya memeriksa panggilan terjangkau; kini sema
   menyegelnya di deklarasi, dipakai atau tidak
   (`sema/sema_top_level.cpp`). Keduanya cacat konsistensi seal,
   bukan UAF, dan keduanya sudah sejajar bunyi SPEC.
5. **Trap indeks/span tanpa pesan (B1) — tertutup irisan 23 Des
   2026.** Dulu 11 probe OOB berakhir SIGILL output kosong di semua
   mode. Kini indeks Array/Vec/Span (baca/tulis/compound),
   `replace`, `span(a,b)`, dan range teks `text[a..b]` berakhir
   `fatal: … out of bounds: …` berisi indeks/range dan panjang di
   stderr lalu `abort()`, debug dan release, terpaku stderr eksak
   di suite direct + matriks (21 fixture defect). Rekursi sangat
   dalam yang dulu mati SIGSEGV tanpa pesan kini ditangkap guard
   stack B7 (keputusan desain teratifikasi 24 Des 2026): `fatal: stack
   overflow; …` + `_exit(101)`, debug dan release, dengan batas
   diskriminasi jujur di §5 — bukan jaminan ketersediaan stack.
6. **Gerbang MIR hanya definite (M2).** Temuan "maybe" tidak
   memblokir build; argumen bergantung pada checker AST dan
   admission menangkap yang mungkin. Setiap kelas pelanggaran yang
   lolos ketiganya sekaligus adalah lubang — butir 1 adalah contoh
   nyatanya di lapisan sema/ownership, dan tidak ada bukti mekanis
   bahwa kelas lain tidak ada. Satu kelas yang dulu hanya
   untracked kini definite dan memblokir: escape borrow
   temporary anonim (MS-06 di M3, 23 Des 2026); itu menutup
   kelas tersebut, bukan batas maybe secara umum.
7. **Checker borrow belum dataflow CFG penuh.** Spesifikasi PRD
   adalah dataflow; implementasi utama lexical/path-based +
   last-use/rebind-kill + gerbang MIR. Residual false-reject
   yang tercatat ditutup 24 Des 2026 dengan fixture pasangan
   berbahaya masing-masing: two-phase borrow receiver
   `ref mut` berbentuk place ident/member-chain
   (`v.push(v[0].clone())` sah; Span hidup, argumen `ref`
   eksplisit yang mengalias receiver, move root receiver di
   argumen, dan closure self-capture yang disimpan ke Vec-nya
   sendiri tetap ditolak), carrier temporary langsung sebagai
   argumen by-value (`pass_result(h.result_ref())` sah; carrier
   dari temporary owner, mutasi di bawah carrier yang
   diteruskan, dan escape owner lokal tetap ditolak),
   loop-recreate closure/carrier ke var luar lewat bukti flow
   yang sama di `check` dan gerbang MIR (mutasi owner sebelum
   call terakhir closure hasil recreate dan use di kondisi
   loop tetap ditolak; closure yang menangkap owner lokal
   loop dan disimpan ke var luar tetap ditolak di `check`
   maupun admission native sebagai escape, bukan false-reject
   yang dibuka irisan ini), downgrade `ref mut` ke `ref`
   bersarang/terindeks (dua downgrade hidup untuk satu call
   yang sama tetap ditolak karena callee kedua dapat mutasi
   di bawah view pertama), dan rebind/definite-assign di scan
   atas literal `vec[...]`/`"..."` non-kosong yang must-enter
   seperti Array/range literal (scan atas variabel Vec atau
   Span tetap maybe-empty karena tipenya tidak membawa bukti
   panjang, dan rebind kondisional di scan literal tetap
   ditolak), dan merge carrier di ekspresi `if`/`pick`
   yang union may-set kandidatnya terbukti lengkap
   (termasuk dua owner berbeda dan call tak-terbukti
   berkandidat banyak; penerima mengikat semua kandidat,
   provenance tak terbukti tetap konservatif), dan
   provenance MIR flow-sensitive per titik program untuk
   rebind carrier payload-less (rebind `None`/`Fail` di
   semua jalur lalu mutasi owner sebelum carrier dipakai
   lagi, dan mutasi owner di cabang tempat carrier bernilai
   `None`, kini sah; join/back-edge yang mungkin masih
   memegang `Some(view)`, copy carrier, dan rebind tak
   dikenal tetap mengikat owner), dan return carrier
   multi-sumber (ringkasan may-set terbukti per parameter
   termasuk forwarding subset, rebind var, rekursi/forward
   reference lewat least fixpoint, dan ekspor share lewat
   walk may-set; dispatch kontrak bound konservatif semua
   input bertipe borrow di definisi generik, subset
   eksaknya dibuktikan per instansiasi dari persamaan
   badan implementasi tunggal, dispatch tak teresolusi
   atau impl tak terbukti tetap konservatif, dan hasil
   closure/foreign tetap tak terbukti). False-reject lain di luar daftar itu mungkin
   masih ada; false-reject tidak melanggar teorema, tetapi
   menekan pemakai ke workaround dan menandakan presisi analisis
   belum final — presisi yang sama yang, bila salah arah, menjadi
   false-accept.
8. **Bukti drop/leak tidak langsung.** Tidak ada destructor
   pengguna untuk mengamati drop tepat-sekali; buktinya tidak-crash,
   sanitizer subset, dan fault injection OOM. Leak pada join
   kondisional halus dan OOM skala besar belum terukur.
9. **Belum ter-cover audit 23 Des:** borrow lewat generic
   shape/contract bound lebih dalam, `view shape[s]` escape selain
   assignment, Anchor aliasing dalam, DA/move lintas
   closure/generik/Arena-Id/Array-`replace`, multi-modul/share
   penuh, fuzzing acak, dan release
   untuk seluruh probe (hanya subset). Ketiadaan temuan di area ini
   adalah ketiadaan probe, bukan bukti.
10. **Diagnostik.** Audit diagnostik 23 Des: 12/72 skenario cacat
    material (termasuk butir 4–5), ember semantik lama menampung 42/93
    diagnostik berkode (diganti taksonomi `CAT01xx` 24 Des 2026), span sering menunjuk keyword/receiver,
    cascade warning dead-code mendahului error utama. Tidak ada
    kata "lifetime", panic compiler, atau bahasa selain English
    pada probe. Ini utang kualitas tutor, dicatat agar tidak
    diklaim selesai.

## 7. Cara membaca klaim keamanan Cat sesudah dokumen ini

- Klaim yang sah hari ini: *"Desain Cat menargetkan teorema §1.2;
  invariant §3 ditegakkan checker/gate/runtime yang ditunjuk,
  termasuk gerbang MIR yang sama di `claw check` dan build;
  bukti pendukungnya test/sanitizer/fault-injection/audit terarah
  (§4); counterexample kelas-borrow yang diketahui sudah ditutup
  sebagai fixture dan audit ulang bersih pada korpusnya (§1.3),
  tetapi teorema belum berlaku tanpa syarat (§6 butir 6–10).
  Belum ada bukti formal mekanis."*
- Klaim yang tidak sah: "terbukti formal", "Rust-level memory
  safety" tanpa menyebut batas §5–§6, "`claw check`
  hijau berarti aman" (admission/native subset dan promosi
  warning release tetap hanya di build), atau mengutip teorema
  untuk program
  ber-`raw`/`foreign`, target selain GNU/Linux x86_64, atau
  `get` Arena/Pool release atas `Id` yang mungkin basi.
- Setiap perubahan yang menyentuh lapisan §3 wajib menyatakan
  invariant mana yang diubah/diperkuat dan menambah fixture
  counterexample-nya; perbaikan butir §6 wajib memperbarui dokumen
  ini pada merge yang sama. Teorema hanya boleh dinyatakan berlaku
  tanpa syarat sesudah counterexample §1.3 tertutup sebagai fixture
  penolakan dan audit borrow diulang bersih pada basis baru.
