# Return carrier multi-sumber lewat may-set ringkasan — 25 Des 2026

Menutup residual `2026-12-25-borrow-carrier-merge-mayset.md`
di atas basis `6efc857` (PR #131): fungsi, metode, generik,
dan `share` lintas modul yang mengembalikan carrier borrow
(`Maybe[Span]`/`Maybe[Str]`/`Maybe[ref]`/`Result[ref]`/
`Result[Str]`/`ref`/`Str`/`Span`) dari beberapa
parameter/cabang kini menamai **semua** sumbernya di
ringkasan return. Pemanggil mengikat tepat owner-owner itu:
mutasi input non-sumber selagi carrier hidup sah, mutasi
sumber mana pun ditolak `CAT0202` di `check`.

## Probe di basis `6efc857`

37 program probe (17 sah, 17 berbahaya, 3 eksplorasi
predikat carrier) + workspace share sah/berbahaya, di
`claw check` binary basis:

- Sah: 15/17 ditolak `CAT0114` di fungsi pendefinisi
  (return langsung `if`/`pick`, explicit return ganda +
  `None`, tail + explicit, `Str`/`Maybe[Str]`/`Result[ref]`/
  `ref`, metode receiver-vs-argumen, generik, forwarding
  subset, kontrak bound, rekursi, rekursi mutual, forward
  reference, `try`, by-value non-alias) karena ringkasan
  signature hanya menamai satu parameter sumber. Var
  per-cabang lolos definisi tetapi mutasi non-sumber `c`
  ditolak `CAT0202` (kandidat = semua input). Hanya rebind
  tanpa syarat (sumber tunggal sesudah ganti) dan merge
  statis yang sah persis. Share sah ditolak `CAT0114` sama.
- Berbahaya: semua ditolak, tetapi mayoritas `CAT0114` di
  definisi, bukan `CAT0202` di titik mutasi — penolakan
  yang benar untuk alasan yang salah, dan bentuk sahnya
  ikut tertolak.
- `Result[Span, ArenaError]` tetap ditolak bernama
  `CAT0114` (carrier bersarang di payload, owner tak
  terlacak) sebelum dan sesudah irisan ini; tidak ada
  perluasan predikat carrier.

Sesudah slice: 17/17 sah + share sah lolos `check`;
berbahaya ditolak `CAT0202` di titik mutasi (move/reassign
owner `CAT0201`), kecuali escape owner lokal, parameter
owned, dan argumen/receiver temporary yang tetap `CAT0114`
di return. Probe tambahan: share rekursi + mutual exact
(mutasi non-sumber sah, run exact), alias owner sama untuk
dua sumber `CAT0202`, scan atas payload merge sah.

## Argumen keamanan

Ringkasan return sekarang may-set parameter terbukti
(`FunctionSignature::viewReturnSourceParams`, metode
menghitung `self` = 0; kosong + proven = statis):

- Badan lokal membentuk persamaan sumber simbolik: union
  semua explicit return + tail implisit; `if`/`pick` union
  cabang; konstruktor `Some`/`Ok` meneruskan payload,
  `None`/`Fail`/literal statis kosong; binding/assignment
  carrier meneruskan sumber (kondisional = union, tanpa
  syarat = ganti); `try`/payload `pick`/item `scan`
  mewarisi sumber scrutinee/iterable.
- Call lokal adalah term persamaan, bukan tebakan:
  least fixpoint atas semua persamaan modul sesudah semua
  badan dianalisis. Rekursi/forward reference hanya
  menyumbang parameter yang benar-benar dicapai return
  basis (`pick_rec(a,b,c)` = `{a,b}`, bukan `{a,b,c}`);
  input tak terbukti hanya meracuni hasil bila ringkasan
  callee benar-benar memilih indeks itu, dan bila dipilih
  return-nya ditolak `CAT0114` di titik return (escape
  owner lokal lewat forwarding callee tidak lolos).
- Kontrak bound tanpa badan dan ekspor yang walk-nya gagal:
  may-set konservatif = semua input bertipe borrow
  (termasuk view shape berscope), himpunan guard yang sama
  dengan stamp kandidat MIR. Badan aman hanya boleh
  mengembalikan borrow dari input bertipe borrow atau
  statis, jadi tidak ada owner di luar himpunan itu.
  Closure/foreign tetap tak terbukti.
- Ekspor `share`: walk provenance badan membuktikan
  may-set penuh lintas modul, termasuk fixpoint rekursi
  sibling; gagal walk jatuh ke konservatif di atas.
- Ownership frontend mengikat token per sumber may-set
  terbukti (binding/assignment/`try`/`pick`/by-value),
  dan MIR men-stamp semua `borrowSourceArgs` + receiver
  sebagai provenance hasil call; stamp kandidat hanya
  untuk may-set tak terbukti. Temporary pada sumber mana
  pun dalam may-set menolak hasil sebagai borrow dari
  temporary. Scope hasil call hanya diwarisi bila semua
  sumber sepakat scope yang sama; validasi scoped source
  memeriksa setiap root may-set.

## Fixture dan gate

- `revise_borrow_return_merge_mayset` — exact debug +
  release (26 baris): direct `if`, explicit + `None`,
  `pick`, tail + explicit, `Span`/`Str`/`Maybe[Str]`/
  `Result[ref]`/`Result[Str]`/`ref`/`Maybe[ref]`, metode
  receiver/argumen, generik, forwarding subset, forward
  reference, rekursi, var per-cabang, rebind kondisional
  vs ganti, kontrak bound, by-value non-alias, scrutinee
  temporary, copy + rebind `None`; mutasi non-sumber
  selagi carrier hidup dan mutasi sumber sesudah
  pemakaian terakhir.
- `revise_borrow_return_merge_workspace` — share fn +
  metode + generik + rekursi, exact debug + release.
- `revise_bad_borrow_return_merge_*` (7 berkas + workspace)
  — mutasi sumber kedua, receiver, argumen, sumber ketiga
  forwarding, sumber pertama rebind kondisional, sumber
  kedua `Result` sesudah `try`, alias by-value, share
  sumber kedua: semua `CAT0202` di `check`.
- Unit MIR: call may-set terbukti `{a,b}` dengan input
  non-sumber `c` — mutasi `a`/`b` konflik definit,
  mutasi `c`/owner lama bersih, carrier terlacak.
- Gate: frontend 1197 counted cases, MIR analysis tests,
  native suite, llvm-direct suite (entri baru exact debug +
  release), ctest 15/15, doc tests (appendix tetap 191
  entri). Versi tetap
  `0.3.0` development build.

## Residual

- Kontrak bound tanpa badan tidak bisa exact subset:
  may-set semua input bertipe borrow adalah yang benar
  dari signature saja; mutasi input yang implementasi
  konkret tidak pakai tetap ditolak konservatif.
- Hasil closure/foreign tetap tak terbukti; forwarding
  bentuk itu tetap ditolak/dijaga konservatif.
- Union scope berbeda tidak punya nama scope tunggal;
  ownership mengikat semua owner, pewarisan `viewScope`
  hanya untuk scope bersama.
- Carrier bersarang (`Result[Span, E]`, `Vec[Maybe[Span]]`)
  tetap ditolak bernama; bukan dibuka irisan ini.
