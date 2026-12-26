# Merge carrier kandidat ambigu lewat may-set frontend — 25 Des 2026

Menutup residual `2026-12-25-borrow-carrier-merge-call-candidate.md`
di atas basis `1d6a88a`: merge carrier yang union may-set
kandidatnya terbukti lengkap kini sah berapa pun owner yang
dinamainya, bukan hanya kandidat tunggal. Penerima merge
mengikat satu token per kandidat di frontend, jadi pasangan
berbahayanya ditolak di `check`, bukan hanya gerbang MIR.

## Probe di basis `1d6a88a`

38 program probe (legal + adversarial). Bentuk sah yang
ditolak merge `CAT0202` "Cannot merge borrowed views from
different branch owners" di basis: merge `if` dua owner
(`Some(a.span())`/`Some(b.span())`), `pick` tiga cabang
dua owner + `None`, merge `Span`/`Str`/`Maybe[Str]`/
`Result[ref, ArenaError]` dua owner, merge bersarang,
assignment merge + rebind `None`, copy carrier merge,
merge temporary sebagai argumen by-value, merge yang
ditangkap closure, merge field-path dengan mutasi field
disjoint, merge yang dibuat ulang tiap iterasi loop, call
dua kandidat di-merge `None`, call kontrak generic-bound
dua kandidat (receiver + argumen) di-merge `None`, carrier
multi-kandidat di-merge owner ketiga, carrier parameter
di-merge owner lokal, dan `try` atas merge `Result`.

Dua false-accept di `check` (dan build) ditemukan probe
yang sama dan ditutup irisan ini: mutasi kandidat kedua di
dalam cabang `pick` atas scrutinee temporary call dua
kandidat (`pick inner2(ref a, ref b, flag) { Some(s) {
b.push(...); println(s[0]) } }`), dan mutasi kandidat
kedua sesudah payload scrutinee itu di-rewrap ke carrier
luar. Keduanya lolos karena scrutinee temporary hanya
mengikat satu token resolusi dan payload binding hanya
mewarisi token representatif itu.

Sudah sah di basis dan tetap sah: merge statis terbukti
(call tanpa input borrow yang derivasi signature-nya
membuktikan statis), scrutinee call dua kandidat tanpa
mutasi kandidat, dan alias `ref` bersama atas kandidat
argumen by-value merge. Pasangan berbahaya di basis
tertutup merge error yang sama sehingga tidak terbedakan
dari bentuk sah: mutasi/move kandidat pertama maupun
kedua, copy lalu mutasi kandidat kedua, argumen
`ref mut`/move yang mengalias kandidat merge temporary,
mutasi di scrutinee/re-wrap, mutasi owner kedua sesudah
`try`, rebind `None` kondisional lalu mutasi, dan mutasi
di loop atas carrier merge luar. Kandidat lokal cabang
tetap escape `CAT0202`, return merge owner lokal tetap
`CAT0114`.

## Argumen keamanan dan perubahan

May-set kandidat yang sudah dihitung frontend
(`borrowCandidateSet`, himpunan yang sama dengan stamp
gerbang MIR) adalah bukti lengkapnya: body aman hanya
boleh mengembalikan borrow dari parameter/receiver
bertipe borrow atau nilai statis — mengembalikan view
dari receiver/argumen owned ditolak sema `CAT0114` di
body pendefinisi — dan merge cabang meminjam persis
kandidat cabangnya. Jadi carrier hasil merge mungkin
meminjam owner mana pun di union itu dan tidak ada owner
di luarnya; mengikat semua kandidat adalah guard yang
persis, bukan konservatif berlebih: mutasi owner
non-kandidat dan mutasi semua kandidat sesudah pemakaian
terakhir carrier tetap sah, mutasi/move kandidat mana
pun selagi carrier hidup ditolak. Provenance yang tidak
terbukti (hasil foreign/closure, input tak dikenal) tetap
ditolak di merge seperti sebelumnya.

- `ownership_expressions.cpp`: merge `if`/`pick` sah bila
  union kandidat terbukti (`candidatesKnown`), bukan lagi
  hanya ukuran <= 1; provenance `pick` direkam juga untuk
  union lebar tanpa token bersama. Scrutinee `pick`
  temporary mengikat semua kandidat ber-tag kunci
  scrutinee sintetis dan melepasnya per borrow-id sesudah
  join; scrutinee berkandidat tunggal terbukti mempertahankan
  token resolusi legacy persis, termasuk bukti mutable
  `Span` dari `try_span` atas receiver `ref mut`.
- `ownership_borrows.cpp`: `acquireClosureCallResultTokens`
  digeneralisasi menjadi `acquireCarrierCandidateTokens` —
  may-set terbukti diikat persis, koleksi konservatif lama
  hanya fallback untuk set tak terbukti (closure lewat fn
  parameter); token turunan carrier hidup bersarang di
  bawah token sumbernya seperti reborrow, upgrade
  shared-ke-`ref mut` tidak mendapat pengecualian.
  `acquireView`/`acquireReceiverView` mengikat semua
  kandidat argumen/receiver carrier temporary (merge
  by-value, sumber kontrak) selama argumen berikutnya dan
  call, dilepas per borrow-id, jadi alias `ref mut`/move
  atas kandidat mana pun konflik di `check`.
- `ownership_statements.cpp`: binding, assignment, dan
  `try` mengambil jalur multi-kandidat bila may-set
  terbukti lebih lebar dari satu owner atau sumber call
  tak terbukti; copy carrier multi-kandidat kini mengikat
  semua kandidat di `check` (sebelumnya kandidat kedua
  hanya dijaga gerbang MIR). Scrutinee `pick` statement
  sama seperti ekspresi.
- `ownership_core.cpp`: payload binding `pick` mengklon
  token scrutinee ber-tag kunci scrutinee bila set-nya
  lebih dari satu, jadi kandidat payload lengkap untuk
  re-wrap; token tunggal tidak diklon agar bukti
  unique-mutable `Span` tidak terduplikasi jadi dua token
  `ref mut` yang konflik.
- Gerbang MIR tidak berubah: provenance temp hasil merge
  sudah union stamp kandidat, jadi `check` dan `build`
  menerima bentuk sah yang sama dan menolak pasangan
  berbahaya yang sama.

Fixture lama yang bentuknya kini sah diperbarui ke
pasangan berbahayanya: `revise_bad_borrow_carrier_merge_two_owners`
dan `revise_bad_borrow_carrier_merge_call_two_candidates`
kini mutasi kandidat kedua, `revise_bad_borrow_carrier_merge_unproven`
kini konflik kandidat argumen, dan
`revise_bad_str_pick_different_owners` kini konflik move
owner atas merge `Str` tiga cabang yang sah.

## Bukti

Fixture `revise_borrow_carrier_merge_mayset` (frontend
check + native exact debug dan release lewat
`run_llvm_direct_tests.py` dan `run_native_tests.sh`: merge
`if`/`pick` dua owner, `Span`/`Str`/`Maybe[Str]`/`Result`
+ `try`, assignment/copy/rebind `None`, temporary
by-value, identity generik, call + kontrak dua kandidat
di-merge `None`, scrutinee + re-wrap, merge bersarang,
carrier multi di-merge owner ketiga, carrier parameter,
field disjoint, `ref mut` merge, loop recreate; keluaran
persis 23 baris `6 14 7 4 3 3 8 41 2 1 5 1 1 1 8 13 1 1 1
1 12 101 21`) dan enam
`revise_bad_borrow_carrier_merge_mayset_*` (mutasi
kandidat kedua, alias `ref mut` argumen by-value, mutasi
di scrutinee, mutasi sesudah re-wrap, copy lalu mutasi,
mutasi owner kedua sesudah `try`) ditolak `check` dan
`build` `CAT0202`. Probe ulang sesudah fix: semua bentuk
sah di atas lolos `check` dan exact debug+release,
pasangan berbahayanya ditolak `CAT0202`/`CAT0201` konflik
kandidat (bukan lagi merge error), kandidat lokal cabang
tetap escape, dan adversarial rebind kondisional,
assignment satu cabang, dua merge bersamaan, alias
bersama, move kandidat, scan, dan mutasi loop sesuai
harapan.

Gate: build produk 0 warning compiler (clang SDK LLVM
23.1.3 + ninja dari `~/workspace/tools`; `llvm-config`
wrapper lokal mengarah libzstd/libxml2 ke
`~/workspace/tools` karena paket apt hilang sesudah VM
reset), frontend 1187 counted cases (1180 + 7 baru),
ctest produk penuh 15/15.

## Residual

- Return merge langsung maupun lewat var
  (`return if flag { Some(a.span()) } else { Some(b.span()) }`
  dari parameter `ref` a/b) tetap ditolak sema `CAT0114`:
  ringkasan sumber return signature menamai satu parameter
  sumber, jadi merge yang menyeberangi batas fungsi butuh
  ringkasan multi-sumber tersendiri, bukan kelanjutan
  mekanis may-set lokal ini. Bentuk yang sudah sah
  (assign per cabang ke var carrier lalu return var, call
  dua kandidat di sisi pemanggil) tidak berubah.
- Scrutinee `pick` berupa merge `if` dengan case telanjang
  (`pick if flag { Some(a.span()) } else { Some(b.span()) }`)
  tetap `CAT0116`: expected type scrutinee dari nama case
  pattern adalah keluarga inferensi bare-case tersendiri.
  Binding dulu, atau scrutinee call, sah.
- Merge provenance tak terbukti (hasil foreign/closure,
  call tak terbukti tanpa input borrow yang derivasinya
  tidak membuktikan statis) tetap ditolak konservatif di
  merge.
- Tulis lewat `Span` hasil merge dua sumber `ref mut`
  tetap ditolak bukti unique-mutable (kind token merge
  diturunkan ke `ref`); baca sah. Carrier yang ditangkap
  closure tetap tidak melepas borrow-nya sesudah pemakaian
  terakhir closure (false-reject lama yang juga menimpa
  carrier satu owner, di luar irisan ini).
- Varian payload-less choice buatan user di luar
  `Maybe`/`Result` carrier tetap konservatif seperti
  residual sebelumnya.
