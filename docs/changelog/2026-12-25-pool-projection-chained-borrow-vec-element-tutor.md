# Pool proyeksi place, rantai borrow proyeksi, tutor elemen Vec — 25 Des 2026

Irisan batch integrasi 28 dari audit adversarial koleksi
(`collections/LAPORAN.md` butir 2–5), basis `01a75566`
(batch integrasi 27). Validasi ulang di basis ini sebelum fix:

1. **Terbukti.** `Pool.alloc/reset` (dan `try_alloc/get_mut/
   try_get_mut`) lewat proyeksi field shape, field bersarang,
   elemen `Array`, dan elemen `Span` mutabel: `claw check`
   lolos, `claw build` menolak admission
   `builtin 'Pool.alloc' receiver '%t2' does not resolve to a
   Pool place` — paritas check/build pecah dan nama temporary
   internal bocor ke pesan user. Bentuk Arena yang sama persis
   jalan exact (handle heap). Berbahaya sudah benar di basis:
   borrow `get` hidup lalu `reset` lewat proyeksi yang sama
   ditolak `CAT0202` di check (field/Array/Span), dua
   `get_mut` alias ditolak `CAT0202`, field `val`/`ref`
   ditolak `CAT0112`.
2. **Tidak terbukti di basis ini.** Literal shape generik
   bersarang di konteks `set(...)`, `Set.insert`, literal
   `map{...}` kunci+value, `vec[...]`/`push`, `Queue.push`,
   `Arena/Pool.alloc`, dan return sudah build+run exact di
   basis (repro laporan hanya menyisakan `val k = Wrap {...}`
   tanpa anotasi, yang memang `CAT0117` benar, dan
   `pick m.insert(...)` temporary `CAT0201` yang sudah
   dikenal). Dipin sebagai fixture regresi exact, tanpa
   perubahan compiler untuk butir ini. Mismatch bersarang
   tetap `CAT0101`, tanpa konteks tetap `CAT0117`.
3. **Terbukti.** `a.get(id)[0].get(ref k)` (payload Arena
   `Vec[Map[String, Queue[Int32]]]`) ditolak
   `CAT0114: This view refers to a temporary value`, sama
   untuk `get_mut`, payload Pool, payload Anchor, dan span
   sementara `v.span(0, 1)[0].get(ref k)`. Bentuk field
   (`h.maps[0].get`) dan span terikat sudah jalan. Elemen
   Vec temporary sungguhan (`make()[0].get(ref k)`) tetap
   harus ditolak.
4. **Terbukti.** `outer[0].push(2)`, `ss[0].insert(..)`,
   `v[0].alloc(..)` pada owner `var` ditolak
   `CAT0112: ... needs a mutable Vec (var or ref mut), not
   val` — tutor menyesatkan; yang dilarang adalah borrow
   elemen Vec langsung (elemen `Array` dan span mutabel
   jalan). `Queue.try_push` lewat field juga ditemukan
   sekelas butir 1: check+build lolos tetapi elemen tidak
   tersimpan di owner (len tetap 0).

## Fix

- **MIR place receiver** (`mir_expressions.cpp`): daftar
  receiver proyeksi yang diturunkan ke alamat place owner
  (sebelumnya Vec push/try_push/pop, Set/Map insert/remove,
  Queue push/pop) diperluas ke **semua method Pool** —
  storage Pool inline di nilai owner, jadi
  alloc/try_alloc/get_mut/try_get_mut/reset menulis
  header/slot di tempat dan get/try_get/len meminjam slot
  owner, bukan salinan lepas — dan ke `Queue.try_push`
  (menyimpan seperti push). Arena tidak perlu place: salinan
  handle menunjuk storage heap yang sama. Method Pool
  mutasi memakai place `ref mut`, baca-saja `ref`.
- **Admission** (`admission_builtin.cpp`):
  `Queue.try_push` dihitung mutasi (receiver harus place
  nyata, bukan salinan). Pesan receiver place/shared-ref
  tidak lagi mencetak nama temporary compiler (`%t2`);
  nama yang ditulis user tetap disebut.
- **Provenance temporary** (`sema_helpers.cpp`): proyeksi
  dari borrowed storage bukan owned temporary —
  `arena.get(id)[0]` adalah Map di payload arena,
  `pool.get(id).items` dan `values.span(0, 1)[0]` sama —
  kecuali borrow yang diproyeksikan itu sendiri meminjam
  owned temporary (`make_arena().get(id)[0]`,
  `make_values().span()[0]` tetap ditolak). Borrow hasil
  rantai tetap berakar di owner bernama, jadi `reset`
  saat borrow rantai hidup ditolak `CAT0202`.
- **Tutor elemen Vec** (`sema_calls.cpp`): method mutasi
  pada elemen Vec (termasuk lewat field di dalam elemen,
  `v[0].pool.alloc(..)`) dan elemen span shared/sementara
  ditolak `CAT0112` yang menamai aturan borrow elemen
  lewat `.span()` dan bentuk sahnya persis: bind
  `var owner: ref mut Vec[...] = ref mut outer`, lalu
  `var elements = owner.span(0, owner.len())`, lalu
  `elements[0].push(...)` (bentuk konkret dari tipe/nama
  owner bila owner penyimpanan bernama; dari `ref mut`
  langsung span-nya; dari `ref` diarahkan ke borrow
  `ref mut` owner). `Queue.try_push` masuk keluarga
  diagnostik yang sama. Penolakan temporary Arena/Pool
  tidak lagi menumpuk di atas tutor ini, dan receiver
  Arena/Pool hasil proyeksi dari borrowed storage di
  kedalaman berapa pun (`arena.get_mut(id).pool.alloc(..)`,
  `values.span(0, 1)[0].get(id)`) bukan temporary —
  sebelumnya ditolak `CAT0114` palsu.

Semantik permukaan tidak berubah: borrow elemen Vec
langsung tetap dilarang, satu cara sah lewat span;
paritas Pool/Arena lewat proyeksi dipulihkan tanpa bentuk
baru.

## Fixture

- Native exact debug+release:
  `revise_pool_projection_native` (field, field bersarang,
  elemen Array independen, elemen Span mutabel, field
  payload Arena, baca lewat elemen span sementara,
  try_alloc/get_mut/try_get/try_get_mut lewat proyeksi,
  `Queue.try_push` field tersimpan di owner),
  `revise_chained_borrow_projection_native` (rantai
  Arena get/get_mut, Pool, Anchor, span sementara),
  `revise_nested_generic_literal_native` (pin butir 2).
- Frontend negatif: tutor span untuk
  `outer[0].push`/`v[0].alloc`/`ss[0].insert`, reset saat
  borrow hidup lewat field Pool/elemen Span/rantai
  `a.get(id)[0].get(ref k)` (`CAT0202`), borrow elemen
  Vec temporary (`CAT0114`).
- Diagnostic-quality: kasus `vec_element_push_span_tutor`
  (span receiver persis, help bentuk span mutabel,
  terlarang memuat "not `val`").

## Gate

Build produk SDK LLVM 23.1.3 (`clang++ 23.1.3`,
`claw 0.3.0` development): rebuild empat file compiler yang
diubah 0 warning. Frontend runner 1297 counted cases lolos.
ctest relevan lolos: `mir-analysis`, `diagnostic-quality`
(termasuk kasus tutor baru), `syntax-form-inventory`,
`frontend-inventory-audit`, `native-direct-integration`
(semua fixture admitted exact debug+release, termasuk tiga
fixture baru), `native-direct-lld-integration`,
`native-alloc-fault`, `property-fuzz-gate`. Matriks probe
slice (sah field/Array/Span/field bersarang/payload Arena/
rantai get/span sementara/literal bersarang; berbahaya
reset/alias saat borrow hidup, `val`/`ref`, mismatch,
temporary sungguhan) exact debug+release untuk yang sah
dan berkode CAT di check untuk yang berbahaya. ctest
penuh (sweep/matrix/composition/overflow/stack-guard/
public-examples/native-object-api) tidak dijalankan di
irisan ini; integrasi yang menjalankan gate penuh.
Residual jujur: mutasi elemen Vec langsung tetap
ditolak by design (span satu-satunya cara); span shared
terikat dari `var` lokal tetap tidak bisa mutasi elemen
(`CAT0202` borrow checker) — bentuk sahnya span dari
borrow `ref mut` owner seperti tutor; field shape
`Wrap[Wrap[Int32]]` ditolak `CAT0111` layout cycle
nominal (di luar lingkup irisan ini, tercatat sebagai
temuan validasi).
