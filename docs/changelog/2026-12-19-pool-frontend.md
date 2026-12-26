# Pool[T, N] frontend — 19 Des 2026

Revisi Arena teratifikasi (19 Des 2026): dua tipe, API identik. `Arena[T]`
heap tumbuh; `Pool[T, N]` penyimpanan inline `N` slot tanpa heap, `N`
konstanta compile-time positif bagian dari tipe. API keduanya:
`alloc`, `try_alloc`, `get`, `get_mut`, `try_get`, `try_get_mut`,
`reset`, `len`. Pool penuh = OOM (`alloc` abort, `try_alloc`
mengembalikan `None`); tidak ada `free` per slot; tidak ada arena
campur tipe (`bump` bukan bagian desain); `Arena.pool(...)` bukan
konstruktor.

## Irisan ini: frontend saja

- Parser: tipe `Pool[T, N]` dan konstruktor `Pool[T, N].new()`
  (encoding type-args yang sama dengan `Arena[T].new()`; aritas salah
  menjadi diagnostik sema bernama).
- Sema: `Pool` tipe owned bawaan aritas 2; kapasitas wajib literal
  positif; payload mengikuti aturan Arena (owned, tanpa borrow,
  termasuk `String`/nested `Arena[T]`/`Pool[T, N]`/`Id[T]`); method
  surface identik dengan receiver borrow yang sama (`alloc`/
  `try_alloc`/`get_mut`/`try_get_mut`/`reset` butuh `ref mut`,
  `get`/`try_get`/`len` membaca); must-use `try_alloc`/`try_get`/
  `try_get_mut`; temporary receiver, `reset` sebagai nilai, indexing,
  shape literal, dan discard ditolak seperti Arena; siklus layout
  lewat Pool inline ditolak (bukan indireksi seperti Arena heap).
- Layout frontend: header tag+generasi+len (satu word tiap) + `N` slot
  payload; overflow ukuran ditolak.
- HIR mencetak tipe `Pool[Node, 4]`; MIR/LIR melacak tag builtin
  terpisah `Pool.new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/
  reset/len`.
- Lowering native inline **belum ada**: admission backend default dan
  jalur legacy menolak bernama (`Pool[T, N] inline storage lowering is
  staged`), tidak diam-diam heap seperti `Arena[T]`. `static` Pool
  juga masih ditolak aturan static saat ini.

## Bukti

- Fixture: `revise_pool_basic.cat` (seluruh API termasuk
  `try_get_mut`), `revise_pool_field_param.cat` (field shape,
  `ref mut` parameter, payload `Arena[Pool[Node, 2]]`), 7 fixture
  negatif Pool, asersi HIR/MIR/LIR di runner frontend.
- Gate lokal (product build LLVM 23.1.3 SDK, clang++ SDK, Makefiles
  karena ninja/clang sistem hilang sesudah drift VM): build 0
  warning, frontend 584 counted cases lolos, ctest product 11/11
  lolos (termasuk `native-default-matrix` dengan penolakan Pool
  terpin + sentinel, dan `native-text-direct-divergence`).
- Spy PATH: `claw build` fixture Pool ditolak admission tanpa
  memanggil clang eksternal.

## Tersisa (jujur)

Representasi inline + drop glue slot hidup urutan terbalik,
`alloc`/`try_alloc` penuh=OOM dieksekusi, `get`/`get_mut` debug
panic generasi+tag dan release bounds-only, `try_get`/`try_get_mut`
`ArenaError` semua profil, `reset`/drop, `static` Pool untuk alamat
tetap, fixture runtime + fault/full-pool di backend default (legacy
parity beku). Send/Sync mengikuti keputusan poin 3 (Id Send+Sync;
Arena/Pool Send bila T Send, Sync bila T Sync) belum diimplementasikan
dan bertentangan dengan teks lama `spec/memory_model/arena.md` yang
menyatakan Arena/Id bukan Send/Sync — konflik dilaporkan, runtime
threading tetap roadmap sesudah v1.
