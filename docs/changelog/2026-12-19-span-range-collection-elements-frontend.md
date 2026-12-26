# Span(a, b)/try_span + elemen koleksi bebas — frontend, 19 Des 2026

Keputusan desain final teratifikasi (19 Des 2026, PRD §22 butir 4–5): `Span[T]`
dibuat dengan `x.span(a, b)` (panic di luar rentang) atau
`x.try_span(a, b)` (`Maybe[Span[T]]`); `Array[T, N]` dan elemen
`Vec`/`Set`/`Map`/`Arena` tidak dibatasi termasuk tipe drop, drop
per elemen urutan terbalik; indeks berarti pinjam, mengambil elemen
keluar memakai `replace`; spesifikasi borrow adalah dataflow,
pemeriksa leksikal hanya perancah yang menolak lebih banyak.

## Irisan ini: frontend saja

- Sema: `span(a, b)`/`try_span(a, b)` atas `Array[T, N]`/`Vec[T]`
  (argumen `USize`, receiver pinjam, reborrow mengikuti jenis
  pinjaman sumber persis `span()`; `Maybe[Span[T]]` must-use,
  borrow-carrier, tidak boleh lolos dari sumber lokal; span hidup
  memblokir `push`/`pop`/`replace` lewat borrow biasa).
  `replace(i, v) -> T` receiver `ref mut`. Indeks meminjam:
  memindahkan elemen owned keluar lewat indeks ditolak dengan
  petunjuk `replace`; `scan` elemen owned mengikat `ref T`.
  Indexing koleksi dengan range ditolak dengan petunjuk
  `span(a, b)`/`try_span(a, b)` (view range byte `Str` tetap).
- Elemen bebas: `Array[T, N]`/`Vec[T]`/`Span[T]`/`Set[T]`/
  `Map[K, V]` menerima elemen owned/drop/agregat/bersarang di
  tipe, literal, parameter, field; Array berelemen owned adalah
  owned (drop terjadwal), layout inline `N` slot, siklus layout
  lewat Array ditolak bernama. Elemen borrowed (`Str`/`Span`/
  `ref`), `Unit` tersimpan, dan `Float128` tetap ditolak bernama
  di check. Literal `set(...)`/`map{...}` dan method `Set`/`Map`
  masih staged; `Queue` di luar keputusan §22, tetap staged.
- HIR mencetak tipe apa adanya; MIR/LIR melacak tag builtin
  `Array.span/try_span/replace` dan `Vec.span/try_span/replace`;
  LIR menandai `span(a, b)`/`replace` bounds-check-required
  (cek batas semua mode adalah kontrak lowering), `try_span`
  tanpa defect edge.
- Lowering native **belum ada** untuk span terbatas, `replace`,
  drop glue elemen umum, dan storage `Set`/`Map`: admission
  backend default dan jalur legacy menolak bernama, tidak
  diam-diam menurunkan sub-span tanpa cek atau swap tanpa drop.
  Irisan ter-lowering lama (elemen plain scalar/`Id[T]`,
  `span()` seluruh koleksi) tidak berubah.
- Konflik dicatat jujur: `span()` tanpa argumen adalah permukaan
  lama yang dipertahankan di samping `span(a, b)`; §22 menyebut
  `span(a, b)`/`try_span(a, b)` sebagai satu cara menggantikan
  indexing range. Penghapusan `span()` belum diputuskan.
  `ref values[i]` langsung atas `Vec` tetap ditolak (pinjam elemen
  Vec lewat `Span`, karena pertumbuhan bisa realokasi); atas
  `Array`/`Span` boleh.

## Bukti

- Fixture: `revise_span_range_frontend.cat` (seluruh permukaan di
  atas) + 9 fixture negatif (tipe bound, aritas, must-use,
  push saat span hidup, escape try_span, replace immutable,
  tipe replace, move lewat indeks, elemen borrowed) di runner
  frontend; penolakan admission terpin di matrix gate
  (`revise_span_range_rejected.cat`,
  `revise_array_drop_element_rejected.cat`).
- Gate: build produk (LLVM 23.1.3 SDK) 0 warning, build no-LLVM
  0 warning, frontend 615 counted cases, FEATURE-STATUS PASS.
  ctest produk 11: 8 lolos dalam satu run; divergence lolos pada
  rerun sendiri (206 dtk), direct-integration lolos dijalankan
  langsung (469 dtk, melewati timeout ctest 240 dtk di bawah
  beban VM), composition-default gagal lingkungan (runtime
  ASan clang-18 hilang sesudah VM reset, bukan regresi irisan
  ini).
