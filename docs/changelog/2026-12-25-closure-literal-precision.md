# Presisi closure per-literal: dua literal dalam fungsi/generik/bound yang sama tidak saling meracuni atau meloloskan — 25 Des 2026

Di atas `6efc857` (Batch integrasi 25). Tipe `fn(A) -> R` tidak
membedakan tangkapan pinjam/milik, jadi nasib closure ditentukan
literalnya: satu literal tangkap-pinjam yang hanya dipanggil dan
satu literal `move` yang disimpan, dalam fungsi, generik,
dispatch bound-contract, atau `share` yang sama, harus dinilai
masing-masing. Probe basis menunjukkan tiga lapisan masih
mencampur keduanya: ringkasan escape MIR dan bukti admission LIR
melacak identitas turunan flow-insensitive (slot yang pernah
memegang literal pinjam tetap "turunan" sesudah direbind ke
literal `move`, dan sebaliknya), kategori Fn sema adalah snapshot
deklarasi (tidak mengikuti assignment/merge), dan cap penemuan
instansiasi generik 256 meloloskan escape terbukti bila ratusan
instansiasi mendahului yang berbahaya. Slice ini memperbaikinya
di akar ketiga lapisan, tanpa keputusan semantik baru: tidak
menolak semua, tidak meloloskan semua.

## Probe basis (`6efc857`)

52 probe `check` (legal `l*`, berbahaya `d*`, workspace
`share`/same-tail, cap), binary basis terverifikasi terhadap
fixture basis yang diketahui (legal pairs lolos, bound store
`CAT0202`, same-tail workspace lolos).

Legal yang false-reject di basis:

- Satu slot borrow dipanggil lalu direbind `move` dan disimpan
  lewat parameter: `CAT0202`; urutan sebaliknya (`move`
  disimpan, borrow dipanggil sesudah rebind): `CAT0202`; push
  langsung sesudah rebind ke `move`: `CAT0114`; push `move`
  lalu rebind borrow dipanggil: `CAT0202`.
- Dua cabang rebind ke `move` lalu store di merge: `CAT0202`;
  strong update di dalam satu cabang dan cabang lain yang tidak
  teracuni: `CAT0202` keduanya; loop yang membuat ulang slot
  tiap iterasi (borrow dipanggil, `move` disimpan): 2×
  `CAT0202`.
- Alias dari literal pinjam dipanggil sebelum slot direbind dan
  disimpan: `CAT0202`; alias yang tetap hidup melewati rebind:
  `CAT0201` "assign to borrowed owner" (alias satu-tangkapan
  meminjam slot sumbernya; alias dua-tangkapan sudah bersih).
- Slot beranotasi/deferred direbind ke `move` lalu push/store:
  `CAT0114`/`CAT0202`; return slot yang direbind ke `move`:
  `CAT0114`; index-assign literal `move` hasil rebind:
  `CAT0114`.
- Yang sudah benar di basis dan tidak boleh regresi: sibling
  shadow, dua parameter (borrow ke call-only, `move` ke
  storing), generik Caller, bound Caller/Stash, forwarding,
  rekursi, `share` dua arah, same-tail berbahaya `CAT0202`.

Berbahaya yang lolos atau salah kode di basis:

- Index-assign literal pinjam hasil rebind (`fs[0] = f` sesudah
  `f` direbind dari `move` ke borrow): **`check` lolos** —
  klasifikasi MIR `MirStoreIndexInst` hanya menilai
  object/index, bukan value yang disimpan (admission menilai
  value-nya).
- Cap ringkasan: 100 shape storing lalu literal pinjam ke shape
  storing berikutnya `CAT0202`; 300 shape storing lalu literal
  pinjam ke yang ke-301 **`check` lolos** (instansiasi berbahaya
  melewati cap 256, forwarding optimistis). Legal 300 dan
  rekursi polimorfik `poly[T] -> poly[Vec[T]]` lolos cepat.
- Kode salah walau ditolak: push literal pinjam hasil rebind
  sesudah push `move` pertama `CAT0201` use-of-moved (kategori
  snapshot Owned membuat `apply(f)` mengonsumsi literal pinjam);
  store di iterasi kedua loop `CAT0201` possibly-moved; alias
  disimpan sesudah rebind `CAT0201`; if-expression campuran
  move/borrow di-push `CAT0202` (bukan `CAT0114` langsung, dua
  urutan cabang); deferred slot diisi borrow lalu push
  `CAT0202`.

Bukan bentuk sumber, dicatat apa adanya: assignment ke parameter
`CAT0112` (parameter immutable; ringkasan parameter tetap
diuji unit MIR), pick atas Bool literal tidak ada bentuknya
(pick `Maybe` yang dipakai), dan tuple berisi Fn ditolak
`CAT0111`/`CAT0114`. Store lewat parameter di cabang
`if false` di basis `CAT0202`; sesudah perbaikan blok itu
tak terjangkau di MIR dan tidak dinilai (lihat residual).

## Perbaikan

- **MIR** (`mir_closure_escape.cpp`): identitas turunan adalah
  may-set flow-sensitive di atas CFG bersama (`buildMirCfg`),
  digenerate di instruksi kreasi (atau entry untuk ringkasan
  parameter), dipropagasi lewat initializer binding/store slot
  lokal, di-kill saat slot direbind ke nilai bukan turunan.
  Merge mengunion (satu cabang mempertahankan literal pinjam
  membuktikan escape di store merge; dua cabang rebind `move`
  bersih), back-edge loop membawanya ke iterasi berikutnya,
  alias mempertahankan identitasnya, edge pick/scan meng-kill
  binding payload/item, edge try-fail men-snapshot set di
  instruksi try (mid-block), dan blok tak terjangkau tidak
  dinilai. `MirStoreIndexInst` kini menilai value yang
  disimpan, sama seperti admission. Fixpoint parameter menjadi
  worklist (dependen tercatat per forwarding turunan), jadi
  rantai forwarding sepanjang apa pun berbiaya satu evaluasi
  ulang per flip. Cap lebar naik 256 → 8192 supaya escape
  terbukti tidak terlolos hanya karena ratusan instansiasi
  mendahuluinya; yang dibatasi ketat adalah kedalaman
  substitusi (64, panjang 2048) supaya rekursi polimorfik tidak
  mengembang tanpa batas — melewati cap forwarding tetap
  optimistis dan monomorphization menolak bernama di build
  (cap-nya 128 instansiasi berbeda).
- **Admission LIR** (`admission_closure.cpp`): pelacakan yang
  sama flow-sensitive di atas CFG LIR, input phi dinilai per
  edge predecessor, definisi (store slot, object, hasil
  call/field/index/choice/unary/binary/str-range, item scan)
  meng-kill, binding switch/try/iter-next di-kill di edge-nya.
  Use turunan untuk bukti owner-drop hanya use yang benar-benar
  turunan di titik itu: slot yang direbind ke `move` lalu
  dipanggil sesudah owner pinjam lama drop bukan lagi use
  turunan. Komentar konservatif "slot reused keeps the derived
  identity" diganti penjelasan flow-nya.
- **Sema** (kategori Fn flow-current): kategori slot adalah
  provenance may-borrow literal yang sedang dipegangnya
  (View/Owned/Plain, pohon kategori untuk Fn bersarang),
  di-stamp persis dari initializer (termasuk di bawah anotasi
  `fn(...)` yang kategorinya sendiri Plain) dan dari assignment
  rebind biasa, di-join di merge if/if-expression/pick
  (cabang terminating dikecualikan; tanpa else/non-exhaustive
  entry ikut join), loop/scan (entry + akhir body), operand
  kanan `and`/`or`, dan dikembalikan sesudah blok fail `try`
  yang wajib terminate dan sesudah badan closure (assignment di
  badan closure adalah slot environment, bukan binding luar).
  Tipe gabungan if/pick-expression meng-join kategori Fn semua
  cabang (campuran move/borrow adalah View di urutan mana pun;
  move/move tetap Owned), tail cabang mempertahankan kategori
  literalnya sendiri, dan record bare-case deferred membawa
  state kategori cabangnya. Carrier `ref`/`ref mut` tidak pernah
  di-restamp. Push/index-assign/return langsung kini `CAT0114`
  persis saat slot mungkin memegang literal pinjam.
- **Ownership**: alias closure dengan candidate set terbukti
  (satu tangkapan, banyak, atau nol) menjaga owner tangkapannya,
  bukan meminjam slot sumbernya — alias satu-tangkapan yang
  hidup melewati rebind slot ke literal lain kini sah seperti
  alias dua-tangkapan yang sudah sah di basis, dan menyimpan
  alias itu tetap satu `CAT0202`. Set tak terbukti (parameter
  fn) mempertahankan token slot konservatif. Kategori Fn slot
  terlacak juga flow-current: assignment rebind menyalin pohon
  kategori nilai, merge meng-join-nya (View > Owned > Plain),
  dan perbedaan kategori saja di back-edge loop memicu pass
  revalidasi — slot `move` yang direbind borrow di ekor loop
  lalu disimpan iterasi berikutnya kini satu `CAT0202` dari
  gerbang escape, bukan `CAT0201` possibly-moved karena
  `apply(f)` mengonsumsi literal pinjam berkategori snapshot
  Owned.
- **Provenance MIR** (`mir_uses.cpp`): hasil
  `Closure.create_move` kini mencatat provenance statis
  (lingkungannya memiliki salinan tangkapan; mengonsumsi
  closure-nya tidak memindahkan owner tangkapan), kecuali
  tangkapan yang sendiri carrier pinjam (Span/ref/view) yang
  provenance-nya diteruskan. Tanpa catatan itu rebind slot
  dari literal pinjam ke literal `move` mempertahankan root
  tangkapan lama, dan menyimpan literal `move` ditolak
  `CAT0201` "'base' is moved while 'alias' still borrows it"
  padahal alias meminjam literal pinjam yang lain. Kreasi
  tanpa tangkapan juga statis.

## Fixture dan gate

- Frontend legal `revise_closure_literal_precision_pairs.cat`
  (satu slot borrow→move→borrow→move, urutan sebaliknya, alias
  hidup melewati rebind, dua cabang/pick rebind `move`, strong
  update cabang, loop buat-ulang, deferred, if-expression
  move/move push, index-assign `move`, return hasil rebind,
  forwarding/rekursi/dua parameter, bound Caller/Stash, kreator
  generik) dan `revise_closure_literal_share_pairs` (`share`
  dua arah + kreator shared); berbahaya
  `revise_bad_closure_literal_*`: rebind-store `CAT0202`,
  one-branch-push `CAT0114`, alias-store `CAT0202`, loop-store
  `CAT0202`, generic-both `CAT0202` (satu diagnostik di literal
  yang diteruskan), share-store `CAT0202`, bound-same-tail
  `CAT0202`, index-assign `CAT0114`, ifexpr-mixed-push
  `CAT0114`, return-rebind `CAT0114` — semuanya di `check`.
- Native `closure-literal-precision-native` exact debug+release
  (`11 12 13 14 11 15 11 11 13 12 28 11 0 18`) dan rejected
  `closure-literal-rebind-escape` `CAT0202` di build.
- Unit MIR `testClosureEscapePerLiteralRebind`: rebind lurus,
  satu cabang vs dua cabang, parameter direbind vs kondisional,
  alias, back-edge loop, index store — hand-built MIR.
- Fixture native lama `closure-borrow-return-binding-staged`
  berubah kode dengan sengaja: slot beranotasi direbind borrow
  di cabang lalu di-return kini `CAT0114` langsung dari
  kategori flow-current (basis `CAT0202` ringkasan MIR);
  needle runner dan komentar fixture diperbarui.
- Probe sesudah perbaikan diulang semua: legal `l1`–`l30`
  yang berbentuk sumber lolos (kecuali parameter-assign
  `CAT0112`, pick Bool, tuple Fn — bukan bentuk), berbahaya
  `d*` masing-masing tepat satu `CAT0114`/`CAT0202` termasuk
  alias-store dan loop-store yang di basis salah kode
  `CAT0201`, index-assign yang di basis lolos kini `CAT0114`,
  `share`/same-tail tetap benar dua arah. Cap: 100 storing
  `CAT0202` (~0,4 dtk), 300 storing kini `CAT0202`
  (~2,3 dtk; basis lolos), legal 300 dan legal-borrow 300
  lolos (~2,9/3,4 dtk), rekursi polimorfik lolos ~0,3 dtk.
- Gate (binary worktree eksplisit, build `-O1 -DNDEBUG`):
  frontend penuh `[frontend/pass] 1199 counted cases`;
  ctest `mir-analysis` + `syntax-form-inventory` +
  `frontend-inventory-audit` + `diagnostic-quality` 4/4;
  `property-fuzz-gate` 778/778; native subset closure dari
  runner yang sama 14 admitted exact debug+release + 13
  rejected (sentinel utuh), termasuk fixture baru exact
  `11 12 13 14 11 15 11 11 13 12 28 11 0 18` dua mode dan
  rebind-escape `CAT0202` di build. Suite native penuh
  (181 admitted) tidak dijalankan irisan ini.

## Residual jujur

- Tipe `fn(A) -> R` tetap tidak membedakan tangkapan
  pinjam/milik; ini presisi identitas/flow/ringkasan, bukan
  keputusan semantik baru. Slot yang direbind dari nilai
  bertipe parameter generik `T` tidak di-stamp kategorinya
  (struktur tidak cocok) — ringkasan MIR per instansiasi yang
  otoritatif di jalur itu.
- Store lewat parameter di cabang konstan-salah (`if false`)
  kini lolos `check`: bloknya tak terjangkau di CFG MIR dan
  escape flow-sensitive hanya menilai blok terjangkau, sama
  seperti admission. Push langsung di cabang mati tetap
  `CAT0114` sema. Inkonsistensi cabang-mati itu dicatat, bukan
  keputusan semantik baru.
- Melewati cap lebar/kedalaman substitusi forwarding tetap
  optimistis di `check`; program itu ditolak bernama
  monomorphization di build, bukan `CAT0202` yang tidak bisa
  dibuktikan ringkasan.
- Build compiler lokal irisan ini `-O1 -DNDEBUG` dengan clang++
  SDK LLVM 23.1.3 (bukan Release kanonis) karena rebuild
  berulang di VM bersama; mode debug/release yang exact adalah
  mode program Cat (`claw build` vs `claw build --release`).
