# Layout generik bersarang finite + claim static Pool — 26 Des 2026

Menutup residual layout cycle nominal dan dua celah claim
static Pool yang terbukti di basis `ecb1fe60` (batch integrasi 28).

## Layout: instansiasi bersarang finite bukan cycle

`shape Holder { w: Wrap[Wrap[Int32]] }` ditolak
`CAT0111 Owned type layout cycle: holder::Wrap -> holder::Wrap`
padahal instansiasinya berhingga: field-nya mengembang ke
`Wrap[Int32]` lalu berhenti. Akar: stack deteksi cycle
hanya menyimpan nama nominal, jadi kunjungan ulang nominal
yang sama selalu terlihat cycle.

Stack kini menyimpan instansiasi nominal beserta ukuran
argumen tipenya. Kunjungan ulang adalah cycle hanya bila
argumennya tidak menyusut terhadap ancestor terdekat:
`Wrap[Wrap[T]]` menyusut dan sah, sedangkan definisi
rekursif mengembang `Node[T] { next: Node[Vec[T]] }`
mengembang ke `Node[Vec[Vec[T]]]` tanpa akhir dan tetap
ditolak bernama `CAT0111` di definisinya
(`Node[T] -> Node[Vec[T]]`, bentuk mutual
`A[T] -> B[Vec[T]] -> A[Vec[T]]` sama), bukan hang/OOM.
Cycle langsung tanpa indirection (`A -> B -> A`,
`S[T] { x: S[T] }`, lewat `Maybe`/`Array`/`Pool` inline)
tetap ditolak dengan rantai instansiasi penuh dan tutor
indirection `Vec`/`Arena`/`Anchor`/`Id`. Kedalaman
ekspansi dibatasi 128 lapis bernama, sejajar cap layout.

Klasifikasi drop memakai stack yang sama. Sebelumnya
`typeNeedsDrop(Wrap[Wrap[String]])` menjawab tidak perlu
drop (kunjungan nominal kedua langsung berhenti), jadi
`static pool: Pool[Wrap[Wrap[String]], 2]` lolos `check`
padahal payload-nya memiliki `String` yang tidak pernah
di-drop. Kini klasifikasi mencapai payload owned-nya dan
static itu ditolak `CAT0111 needs drop` seperti
`Pool[String, N]`; `Pool[Wrap[Wrap[Int32]], 2]` static
tetap sah dan exact lewat `take()`.

Terbukti exact debug+release: field kedalaman 2-4,
payload `Vec`/`Arena`/`Pool`, payload choice, derive
`Show`/`Default`/`Hash`/`Equal` di atas tipe bersarang,
drop `Wrap[Wrap[String]]` tepat sekali di akhir scope,
dan static Pool plain bersarang. Matriks probe tambahan:
mutual finite `A[A[Int32]]`, `Pair[Pair[Int32]]`, field
`Array[Wrap[Wrap[Int32]], 2]`, kedalaman 20, dan
`Vec[S[Vec[T]]]` lewat indirection sah; `S[T]` sendiri,
lewat `Maybe`/`Array`/`Pool`, choice mengembang, dan
`Swap[T, U] { x: Swap[U, T] }` ditolak bernama.

## Claim: provenans closure + modul asal di diagnostik

Claim lewat closure yang body-nya meneruskan claim
(`val grab = || claim()`) lolos `check` dua kali selagi
keduanya hidup: hasil call closure provenansnya unknown
dan root claim tidak distamp. Kini binding closure yang
setiap jalur return-nya terbukti meneruskan claim root
static bernama (`|| claim()`, `|| pool.take()`, merge
cabang keduanya, copy binding, literal langsung) menstamp
root itu pada hasil call, jadi claim kedua selagi hidup
ditolak `CAT0202` di `check` persis claim langsung, dan
satu claim tetap sah. Provenans yang tidak terbukti
(parameter `fn`, return capture/parameter/local, rebind
dari sumber tak terbukti) tidak distamp tebakan: key
binding diracuni unknown dan hasil call-nya tetap
unknown, dengan panic runtime `take()` sekali sebagai
semantik terdokumentasi untuk jalur itu. Return claim
lewat closure dari sebuah `fn` tetap ditolak `CAT0114`
seperti sebelumnya, bukan ditebak.

Diagnostik konflik claim kini menyebut modul asal bila
diketahui: claim impor berbunyi
``Cannot create ref mut view of `src.lib::pool` ``, bukan
hanya `` `pool` `` yang bukan nama di modul pemanggil dan
bisa bertabrakan dengan static bernama sama di modul
lain. Claim yang modulnya unknown tetap tampil sebagai
nama telanjang, tanpa modul tebakan.

## Gate

Build produk SDK LLVM 23.1.3 (`clang++` SDK, Unix
Makefiles, `-j2`) rc=0, 0 warning. Frontend 1362 counted
cases lolos (6 registrasi baru). Fixture native baru
`nested-generic-field-layout` exact debug+release, dan
ctest relevan 5/5 lolos (`mir-analysis`,
`syntax-form-inventory`, `frontend-inventory-audit`,
`diagnostic-quality`, `native-direct-integration` penuh).
Robustness 21 kasus lolos, termasuk cycle mengembang
mutual bernama dan field bersarang finite. Residual jujur: claim lewat
parameter `fn`/elemen koleksi closure provenansnya tetap
unknown (tidak distamp tebakan; backend juga men-stage
signature `fn() -> ref Pool` bernama), dan field
`Maybe[Wrap[Wrap[T]]]` layout-nya sah tetapi pick payload
owned dari proyeksi field tetap ditolak aturan partial
move yang sudah ada.
