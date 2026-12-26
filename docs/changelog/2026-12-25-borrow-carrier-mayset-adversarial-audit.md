# Audit adversarial borrow/carrier sesudah may-set — 25 Des 2026

Audit adversarial di atas basis `6efc857` (batch integrasi 25):
175 program probe sistematis — merge carrier multi-owner,
cabang/`pick`/`try`/`scan`/loop/closure/return metode/
generik/`share`, mutasi/move/reassign owner, alias copy,
rebind payload-less, dan escape (kontainer/tuple/Anchor/
static/return lokal). Klasifikasi di basis: 24 legal exact
debug (keluaran persis), 102 berbahaya ditolak `check` dan
`build`, 9 false-accept penuh (`check`+`build`+run lolos),
3 false-accept `check` saja (closure call; `build` menolak
karena signature closure carrier masih staged di backend),
5 unknown diterima dan memang sah, 27 unknown ditolak
(konservatif/staged/bentuk tak valid/residual dikenal), 4
legal ditolak (1 residual `CAT0116` scrutinee merge `pick`,
1 bentuk `Result[Span]` memang tak valid `CAT0114`, 1
inferensi return closure `CAT0116`, 1 konservatif
granularitas receiver metode `CAT0202`), 1 legal `check`
lolos tetapi backend staged, 0 crash.

## Bug terbukti dan perbaikan akar

1. **Argumen generik carrier tidak diguard transient.**
   `gpair[Maybe[Span[Int32]]](merge(a, b), ref mut b)` dan
   varian move/`Span` lolos `check`, `build`, dan run:
   guard argumen call hanya menyala bila tipe parameter
   menamai carrier, padahal parameter `T` terinstansiasi ke
   carrier. `ownership_calls.cpp` kini mengguard berdasarkan
   tipe argumen aktual bila tipe parameter tidak menamai
   carrier.
2. **Call closure/fn-typed tidak mengguard argumen carrier.**
   `f(merge(a, b), ref mut b)` dan urutan terbalik lolos
   `check` di kedua urutan: jalur call tanpa signature
   hanya mengecek argumen satu-satu tanpa menahan token
   carrier/`ref mut` melintasi argumen berikutnya. Jalur
   itu kini menahan argumen borrow-carrier persis jalur
   signature dan melepasnya sesudah call.
3. **Forwarding carrier terbukti kehilangan kandidat.**
   `pair_mut(identity_m(merge(a, b)), ref mut b)` (dan
   bentuk metode `h.forward(...)`, serta `share
   identity_m`) lolos penuh, walau binding hasil yang sama
   sudah ditolak: may-set call yang sumbernya terbukti
   runtuh ke satu token resolusi, padahal input sumbernya
   sendiri carrier multi-kandidat. `borrowCandidateSet`
   kini mengikuti may-set terbukti input sumber yang
   ditunjuk ringkasan proven, rekursif.
4. **`share` fn merge dua sumber hanya menjaga sumber
   cabang pertama.** `either(ref a, ref b, flag)` dari
   modul lain yang me-merge `Some(a.span())`/
   `Some(b.span())` lewat variabel carrier lokal: mutasi
   `b` sesudahnya lolos `check`, `build`, dan run (bentuk
   lokal identik sudah ditolak; tukar urutan argumen/cabang
   memindahkan owner yang tak dijaga). Akarnya di walk
   provenance summary ekspor
   (`workspace_borrow_provenance.cpp`): statement `if`/`pick`
   adalah expression statement, dan classify cabang tanpa
   tail value (cabang yang mengassign carrier) mengembalikan
   unknown seketika tanpa berjalan ke cabang berikutnya,
   jadi assignment cabang kedua hilang dari environment dan
   return carrier terbukti bersumber cabang pertama saja.
   Classify `if`/`pick` kini berjalan ke semua cabang dan
   menggabung assignment tiap cabang sebelum vonis unknown;
   summary merge dua sumber jadi tak terbukti dan pemanggil
   menjaga semua kandidat input seperti bentuk lokal.

Fixture: tujuh `revise_bad_borrow_carrier_*` baru
(generic arg `ref mut`/move, closure call dua urutan,
forwarding fn/metode nested arg, `share` merge sumber
kedua multi-file) ditolak `check` `CAT0202`/`CAT0201`, dan
`revise_borrow_carrier_merge_audit_legal` memin pasangan
sah audit (dua merge independen, copy+rebind `None` dua
binding, loop/scan rebind, argumen generik carrier di
samping alias `ref` bersama) exact debug+release lewat
`run_native_tests.sh` dan `run_llvm_direct_tests.py`.

## Residual jujur

- Mutasi owner di cabang `None` sebuah `pick` atas carrier
  merge tetap `CAT0202`: belum ada refinement varian
  payload-less di flow ownership, walau bentuk itu aman
  secara semantik (pasangan rebind per cabang sudah sah).
  Konservatif, bukan lubang keamanan; tidak dipin sebagai
  fixture bad agar tidak mengukuhkan false-reject.
- Return merge langsung dari parameter `ref`
  (`return if flag { Some(a.span()) } else { Some(b.span()) }`)
  tetap `CAT0114` dan scrutinee `pick` berupa merge `if`
  tetap `CAT0116`: residual dikenal batch integrasi 25, keputusan
  penulis, tidak diubah audit ini.
- Carrier yang ditangkap closure tetap tidak melepas
  borrow sesudah pemakaian terakhir closure (false-reject
  lama), dan mutasi field disjoint di bawah carrier hasil
  metode tetap konservatif granularitas receiver.
- Escape carrier ke Vec/Array/tuple/Map/Queue/Set/Anchor/
  static/shape field semua ditolak `CAT0114`/`CAT0116`;
  tidak ada jalur store baru yang terbuka oleh may-set.

Gate: build produk cmake worktree rc=0 (percobaan pertama
clang frontend crash di bawah beban paralel slice lain,
build lanjutan `--parallel 2` selesai); frontend suite
1195 kasus lolos dengan binary cmake itu (1187 + 8 fixture
audit); fixture legal exact debug+release
`1 11 28 9 9 1 10 20 39 7`; tujuh fixture bad ditolak
`check` dan `build`; 175 probe dicek ulang sesudah fix:
114 berbahaya semua ditolak `check` (12 false-accept basis
tertutup), 24 legal exact tetap, 0 crash; subset sanitizer
(tiga TU berubah diinstrumentasi ASan/UBSan, link manual)
bersih atas fixture audit + legal build/run. Suite native
penuh, llvm-direct penuh, dan ctest tidak dijalankan di
irisan ini (registrasi fixture legal di kedua suite native
sudah masuk; gate integrasi wajib menjalankannya).
