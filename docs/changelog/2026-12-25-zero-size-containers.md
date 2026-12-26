# Zero-size di semua kontainer: semantik dummy diratifikasi, optimasi count-only menyusul — 25 Des 2026

Keputusan desain teratifikasi, 25 Desember 2026: **"Tetap dummy dulu, buktikan
semantik, optimasi tanpa alokasi menyusul."** Ini menutup batas
staged di
[`2026-12-24-queue-zero-size-element-staged.md`](./2026-12-24-queue-zero-size-element-staged.md)
dengan memilih opsi (a) slot dummy yang disempurnakan di bawah,
dan memperluas posisi `Unit`
([`2026-12-24-unit-hash-equal.md`](./2026-12-24-unit-hash-equal.md))
ke semua tipe zero-size. Catatan normatifnya di bagian akhir
[`docs/design/prd/PRD.md`](../design/prd/PRD.md); semantiknya
disalin di `spec/semantics` butir 16 (konflik 12 selesai) dan
`spec/SPEC.md`.

## Probe merah basis (d1d8089)

Binary basis worktree integration batch 22 (commit sama `d1d8089`,
`claw 0.3.0` LLVM backend). `claw check` meloloskan semuanya;
`claw build` menolak bernama di admission
`zero-size stored type 'Empty' is staged` (rc 1) untuk:
`Vec[Empty]`, `Array[Empty,3]`+`Span[Empty]`, `Set[Empty]`
(derive Hash/Equal), `Map[Empty,Int32]`, `Map[Int32,Empty]`,
`Queue[Empty]`, `Pool[Empty,4]`, `Vec[OnlyUnit]`+`Set[OnlyUnit]`,
`Vec[Nested]`/`Set[Nested]` (`Nested { e: Empty, o: OnlyUnit }`),
generik `collect[T] -> Vec[T]` diinstansiasi `Empty` +
`Wrap[Empty]` + bound Hash/Equal (monomorphization staged karena
`Vec[Empty]` tak resolve native), dan field shape
`Holder { q: Queue[Empty], v: Vec[OnlyUnit], a: Array[Empty,2] }`.
Yang sudah jalan di basis dan tidak boleh regresi:
`Arena[Empty]` build+run exact (`1`, `ok`). Batas yang memang
tetap: `foreign c` parameter `Empty` ditolak `CAT0115` di
`check`, dan mutasi owner di bawah scan borrow `Vec[Empty]`
ditolak `CAT0202` di `check`.

## Semantik final

- Shape kosong dan shape semua field zero-size (termasuk
  instansiasi generik `Wrap[Empty]`): ukuran tipe 0, alignment
  1. Sah di `Vec`/`Array`/`Span`/`Set`/`Map` (kunci dan
  value)/`Queue`/`Arena`/`Pool`, field shape, dan generik
  fn/metode/shape — satu aturan, tanpa pengecualian per
  kontainer. Drop no-op.
- `@derive(Hash, Equal)` zero-size: hash satu konstanta tetap
  (`0x9e3779b97f4a7c15`, konstanta yang sama dengan `Unit`),
  equality selalu `true`, tanpa membaca memori elemen.
  Implementasi manual tetap menang. Maka `Set[Empty]` maks
  satu elemen dan `Map[Empty, V]` satu kunci (insert
  mengganti value, value lama kembali); field zero-size ikut
  derive shape lain menyumbang konstanta/`true`.
- **Alamat unik bukan janji bahasa.** Tidak ada operasi alamat
  atau kapasitas byte di permukaan; program tidak boleh
  bergantung pada alamat elemen yang berbeda. Borrow elemen
  zero-size aturan biasa (`CAT0202` tetap).
- `foreign c` tidak dibuka: signature zero-size ditolak
  bernama di deklarasi (`CAT0115`) seperti agregat lain.
  Tangkapan closure zero-size tetap staged bernama (batas
  closure lama, tidak diperluas diam-diam).

## Representasi: satu sumber stride, dummy internal

- Satu sumber kebenaran backend `direct_is_zero_size` +
  `direct_slot_stride` di
  `compiler/claw_backend/codegen/direct/admission.h`
  (size 0 → stride 1, selain itu size dibulatkan ke alignment),
  dipakai admission semua kontainer/Pool/Arena, builder
  (literal/push/scan/index/replace/drop glue/Set-Map hashed
  slot), dan stride runtime Arena. Cermin frontend satu
  helper `storedSlotStrideBytes` di `types_layout.cpp` untuk
  layout inline `Array`/`Pool` (tiga salinan rumus lama
  diganti helper itu). `slot_abi_type` (`i8` untuk semua tipe
  zero-size, dulu hanya `Unit`) hanya untuk addressing slot;
  load/store nilai memakai ABI zero-size (`{}`,
  `{[0 x i8]}`) dan mengakses 0 byte. Cabang
  `max(payload.size, 1)` tersebar di Anchor/Arena/Pool alloc
  diganti sumber yang sama; penolakan admission zero-size per
  kontainer dan pesan staged-nya dihapus total (tidak ada sisa
  `zero_size_staged` di compiler).
- Biaya jujur representasi awal: 1 byte/elemen + alokasi
  buffer kontainer; growth/OOM persis elemen 1 byte
  (cap 0→4 lalu ×2; `push`/`insert` abort bernama
  `fatal: collection allocation failed.`, `try_push`
  mengembalikan elemen tepat sekali). `Set[Empty]` dan
  `Map[Empty, Int32]` slot hashed-nya 16 byte karena hash
  tersimpan i64 di offset 8 — itu biaya slot hash yang sudah
  ada untuk semua kunci, bukan biaya dummy. `Pool[Empty, N]`
  inline header + N byte dummy tanpa heap. Tidak ada
  permukaan yang mengunci dummy: tidak ada kapasitas byte,
  alamat, atau stride yang bisa diamati program.
- Optimasi count-only/tanpa alokasi ala Rust ZST adalah
  rencana tertulis (PRD/SPEC/butir 16), bukan irisan ini;
  tidak boleh mengubah semantik di atas, dan perubahan
  perilaku OOM yang terlihat program harus diputuskan
  eksplisit saat itu.

## Audit byte dummy tidak dibaca/ditulis sebagai nilai

Metode: audit kode semua jalur + inspeksi IR fixture +
sanitizer + fault-injection alloc report (bukan poison
runtime; dinyatakan apa adanya). Jalur yang diaudit:

- **Store**: literal/push/try_push Vec/Queue, append hashed
  slot Set/Map, literal/index-store Array, `replace`, dan
  shift-remove Set/Map/Queue semuanya `store_to` dengan ABI
  zero-size (0 byte; pasangan Map menulis hanya field
  nyatanya). `Arena`/`Pool`/`Anchor` alloc melewati store
  payload zero-size eksplisit. Field shape zero-size store
  agregat 0-byte di offset bersama. Payload choice zero-size
  murni hanya tag yang disimpan. `Default` Array zero-size
  tidak lagi men-zero dummy-nya.
- **Load**: index/scan/pop/replace/`get` mengikat ref slot
  atau load agregat 0-byte; tidak ada load byte dummy.
- **Hash/equality**: early constant/`true` untuk shape
  zero-size di `emit_hash_value`/`emit_equal_values` sesudah
  dispatch manual; kedua operand tidak di-load. Hash
  tersimpan Set/Map adalah nilai hash i64 nyata, bukan dummy.
- **Drop**: tipe zero-size tidak punya field owned
  (kontainer/skalar owned semuanya berukuran > 0), jadi
  `owned_drop == false` rekursif; drop kontainer elemen
  zero-size hanya membebaskan buffer tepat sekali, pasangan
  Map dengan sisi owned lain men-drop sisi itu saja dan
  melewati field zero-size; Arena/Pool payload drop no-op.
- **Scan/get/pop/replace/remove**: addressing GEP atas slot
  `i8`/hashed stride/slot Pool `[N x i8]`/stride runtime
  Arena 1; nilai yang dibaca/dipindah 0 byte; urutan
  insertion/FIFO dari len+indeks, bukan isi slot.
- **Growth**: `realloc` boleh menyalin slot dummy bitwise
  seperti slot lain, tetapi isinya tidak pernah ditafsirkan,
  dibandingkan, atau di-drop — isi dummy tak terinisialisasi
  tidak bisa bocor ke nilai program.

Inspeksi IR fixture utama (`zero-debug.ll`): tipe
`Empty = {}`, `OnlyUnit = { [0 x i8] }`, `Nested` agregat
keduanya, slot Array/Pool `[2 x i8]` di Holder; load/store
nilai Empty/OnlyUnit/Nested adalah load/store agregat 0-byte,
dan di seluruh IR fixture ada **0** `load i8`/`store i8` —
byte dummy tidak pernah diakses sebagai byte. Konstanta hash
`0x9e3779b97f4a7c15` muncul 60 kali sebagai nilai langsung.

## Piagam

Pinjam mekanisme, tolak biaya permukaan. Rust membuktikan ZST
count-only bisa tanpa alokasi — itu target optimasi Cat,
bukan titik mulai, karena membuktikan semantik di delapan
kontainer + generik lebih dulu lebih berharga daripada
menghemat 1 byte/elemen hari ini (Safe sebelum Fast di titik
ini, tanpa mengunci jalan ke Fast). C struct kosong adalah
ekstensi GNU berukuran 0 yang tak portabel dan tak punya
jawaban kontainer — Cat tidak meniru layout-nya dan
`foreign c` tetap tertutup untuk zero-size. Zig `void`/
zero-bit type menunjukkan zero-size warga kelas satu itu
koheren — Cat mengambil keberaniannya tanpa menambah konsep
permukaan. Nilai Fast/Safe/Simple: satu aturan elemen untuk
semua kontainer tanpa pengecualian dan tanpa konsep
alamat/stride yang dipelajari pemakai (Simple), semantik
terbukti exact + OOM + sanitizer sebelum optimasi (Safe),
dummy 1 byte tanpa cabang khusus per operasi untuk sekarang
dan count-only tercatat sebagai langkah Fast berikutnya.

## Bukti dan gate

- Fixture native baru `revise_zero_size_containers.cat`
  (107 baris stdout exact debug+release): derive
  Hash/Equal/Show/Default Empty/OnlyUnit/Nested/Wrap[Empty],
  generik fn (`collect`/`collect_set`/`hash_of`/`same`/
  `identity`) + metode generik `Wrap[T] with T: Hash` +
  shape generik, Vec literal/push/try_push/index/store/
  replace/span/try_span/scan/pop + churn 200 push/drain,
  Array/Span/OnlyUnit/Nested, Set duplikat/remove/reinsert,
  Map satu kunci/insert ganti/remove/reinsert, Map value
  zero-size urutan scan/remove, Map[Empty,Empty],
  Map[Empty,String] value lama kembali, Queue FIFO
  push/try_push/pop/is_empty, Arena alloc/get/get_mut/
  try_get/try_alloc/reset id basi, Pool penuh `try_alloc`
  None/reset/realloc, holder berfield
  Queue/Vec/Array/Set/Map/Pool, bersarang Vec[Vec[Empty]]/
  Vec[Set[Empty]], Maybe[Empty], Anchor[Empty].
- Fault-injection OOM (`run_alloc_fault_tests.py`):
  `Vec[Empty]`/`Queue[Empty]` `try_push` growth cap 4→8
  `realloc:8` gagal mengembalikan elemen tepat sekali
  (equal `true`, len tetap, retry stored) dengan alloc/free
  report size 8 seimbang 1/1 di kontrol dan gagal;
  `push` Vec/Queue `realloc:8`, insert Set/Map pertama
  `realloc:64` (cap 4 × slot hashed 16) abort SIGABRT stdout
  kosong stderr `fatal: collection allocation failed.`.
- Penolakan terpin: `revise_foreign_zero_size_rejected.cat`
  (`CAT0115`) dan `revise_zero_size_borrow_mutate_rejected.cat`
  (`CAT0202`) di direct runner + sweep EXPECTED_BUILD_FAIL;
  tiga fixture penolakan zero-size lama dihapus karena
  bentuknya kini sah dan tercakup fixture utama.
- Sanitizer: IR fixture utama direlink dengan runtime IR
  memakai clang SDK 23.1.3 `-fsanitize=address,undefined,leak`
  (ASan+UBSan+LSan, `detect_leaks=1:halt_on_error=1`): rc 0,
  stdout exact 107 baris, stderr kosong — alloc/free
  seimbang, tanpa leak/UB.
- Gate (GNU/Linux x86_64, clang SDK 23.1.3, ninja portabel,
  TMPDIR disk): build produk rc 0, 0 warning; build no-LLVM
  (`CLAW_WITHOUT_LLVM=ON`) rc 0, 0 warning; fixture utama
  exact debug+release 107 baris; probe sesudah 12/12 bentuk
  kontainer/generik build+run exact (Arena tidak regresi),
  foreign `CAT0115` dan borrow `CAT0202` tetap ditolak;
  alloc-fault 23 eksekusi exact; frontend suite 1156 kasus
  pass; ctest subset mir-analysis + syntax-form-inventory +
  frontend-inventory-audit + diagnostic-quality +
  native-object-api 5/5, native-direct-sweep +
  native-alloc-fault 2/2, native-direct-lld-integration
  38 exact runs; doc: PRD summary in sync + 14 test summary
  OK, FEATURE-STATUS PASS + 83 unittest feature-status OK, examples PASS, syntax appendix
  ok 191 entri (N=121 C=6 R=62 ?=2, tanpa entri/label baru),
  diagnostic-codes ok, PRD doc-test complete (4 executable
  blocks: 3 pass, 1 expected rejection). Seluruh ctest produk 15/15 pass (dijalankan dalam empat
  kelompok: subset di atas, sweep+alloc-fault, direct-lld,
  dan sisanya property-fuzz-gate/native-direct-integration/
  public-examples/composition/default-matrix/overflow/
  stack-guard 8/8 dalam 165,73 dtk).

## Residual

Optimasi count-only/tanpa alokasi (termasuk keputusan OOM
terlihatnya) menyusul tanpa ubah semantik. Tangkapan closure
zero-size tetap staged bernama. `foreign c` zero-size tetap
ditolak. Alamat unik elemen bukan janji dan tidak akan
dijadikan invariant. Selain itu tidak ada residual zero-size
yang diketahui di kontainer/generik GNU/Linux x86_64; klaim
tetap hanya platform itu.
