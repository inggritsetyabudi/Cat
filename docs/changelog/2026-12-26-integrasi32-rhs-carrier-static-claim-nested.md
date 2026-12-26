# Batch integrasi 32 irisan P1: mutasi owner di cabang RHS carrier + claim static closure bersarang — 26 Des 2026

Menutup dua false-accept P1 audit eksternal independen yang tervalidasi
mandiri di basis `0663d229`: check/build lolos, run debug
abort 134 double-free (release exit 0 pada jalur sama),
dan claim static lewat closure bersarang lolos check/build
lalu panic already-taken 134.

## Mutasi owner di cabang nilai assignment carrier

`cell = pool.get_mut(id)` lalu
`cell = if flag { pool.reset(); None } else { Some("bb") }`
lolos karena walker last-use mencatat use target
write-through sebelum nilai: borrow carrier terlihat mati
di dalam cabang, reset men-drop payload, store men-drop
lagi. Bentuk lurus sudah ditolak `CAT0202`.

Use target kini dicatat sesudah nilai (store terjadi
sesudah nilai ada), shortcut tekstual last-use tidak lagi
melepas borrow yang use-nya tertunda sesudah statement
cabang, dan proof flow mengenal cabang yang terbukti mati
(literal `if`/`loop false`/short-circuit) sehingga bentuk
sah exact tetap sah. Destination place plain store
(`bags[0].value = ...`) direservasi dua-fase selama nilai
dievaluasi: push/reset/insert/helper `ref mut` atas owner
yang sama di cabang mana pun konflik `CAT0202`, sedangkan
baca shared transient, mutasi field disjoint, mutasi owner
lain, cabang mati terbukti, dan mutasi sesudah last-use
carrier tetap sah exact. Compound assignment tetap
dua-fase sesuai kontraknya
(`growing[0] += grow(ref mut growing)`).

Terbukti `CAT0202` di check (paritas validate/build):
reset/alloc/helper/loop di cabang if, Arena reset, binding
baru, argumen sesudah carrier, destination push. Legal
exact debug+release di fixture native.

## Claim static lewat closure bersarang

Ringkasan claim hanya mengenal literal closure yang
langsung mengembalikan claim, jadi `make_grabber()`
mengembalikan closure peng-claim tanpa stamp: dua grab
hidup lolos check/build, run panic already-taken.

Ringkasan claim kini bersarang per path tempat dan
kedalaman call (`FnClaimSummary`, fixpoint antar deklarasi
modul): maker lokal/named, dua grabber, triple nesting,
generik identity/maker, forwarder parameter, field Holder
(shape literal dan field store), dan merge if semuanya
merambatkan root static ke call yang meng-claim. Callee
yang diserahkan closure peng-claim terbukti lewat parameter
`fn` di-recheck dengan ringkasan itu ter-seed, jadi dua
claim hidup lewat parameter konflik `CAT0202` di check.
Provenance tak terbukti (parameter `fn` tanpa seed, maker
impor tanpa ringkasan body) tetap unknown dan tidak
di-stamp dengan tebakan.

Kontrak `take()` tidak berubah: sekali claim sah exact
debug+release, claim kedua sesudah hasil pertama last-use
tetap panic bernama `static value was already taken` di
kedua mode, bukan error compile.

## Gate

Build produk 0 warning. Frontend 1463 counted cases lulus.
CTest 16/16 lulus (property/coverage fuzz di luar slice
ini), termasuk native direct/matrix/sanitizer. Fixture
frontend bad/legal untuk kedua akar, fixture native exact
legal dan panic after-drop debug+release.

Residual: maker impor (antar modul) belum membawa ringkasan
claim bersarang di signature ekspor, jadi claim lewat maker
impor tetap unknown; keputusan tertunda lain tidak
diputuskan di irisan ini.
