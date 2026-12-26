# `Map.get_mut(ref K) -> Maybe[ref mut V]` — 26 Des 2026

Irisan batch integrasi 31 dari keputusan desain teratifikasi 26 Des 2026: bentuk
persis `Map.get_mut(ref K) -> Maybe[ref mut V]` pada receiver
`ref mut`, cermin `get`. `Set` tetap tanpa `get_mut`.
Basis integration batch 30 `305074c7`.

## Probe RED sebelum (basis `305074c7`)

- `pick scores.get_mut(ref ana) { Some(score) { score =
  score + 5 } ... }` ditolak `CAT0103: Type 'Map' does not
  provide method 'get_mut'` dengan tutor typo "did you mean
  `get()`?" — method-nya memang belum ada, bukan typo.
- `values.get_mut(ref one)` pada `Set` ditolak `CAT0103`
  dengan tutor permukaan generik yang tidak menyebut alasan
  (elemen adalah kunci).
- `m.get(ref mut k)` lolos `check` (downgrade `ref mut` ke
  parameter `ref` umum), padahal bentuk kontrak lookup
  adalah persis `ref K` read-only.
- `m.get(ref k) = 11` ditolak generik `CAT0112: Cannot
  assign to a call result` tanpa menutor bentuk sah.

## Semantik yang diimplementasikan

- **Tanda tangan**: receiver `ref mut Map[K, V]`, argumen
  persis `ref K`, hasil `Maybe[ref mut V]`
  (`viewReturnFromReceiver`, akar yang sama dengan `get`).
  Kunci owned atau `ref mut` ditolak `CAT0101` bertutor
  `get_mut(ref key)` — kunci hanya dibaca untuk lookup,
  tidak pernah dipindah/diubah, dan hanya borrow value yang
  mutabel. Aturan kunci yang sama berlaku untuk
  `get`/`contains`/`remove` Set/Map. Arity salah `CAT0104`.
  Receiver `val`/`ref`/temporary `CAT0112` menamai receiver
  mutabel. Hasil must-use `CAT0106` menamai `None` absent.
- **Borrow**: eksklusif terikat owner lewat aturan borrow
  biasa — insert/remove owner, `get_mut` kedua, dan `get`
  yang hidup bersamaan (dua urutan) ditolak `CAT0202` di
  `check`, move/reassign owner `CAT0201` (kode mapan
  move-while-borrowed), termasuk insert di dalam
  branch `pick` itu sendiri. Kunci tersimpan dan hash-nya
  tidak terjangkau lewat borrow value; urutan insertion
  tidak berubah; absent adalah `None` tanpa insert/panic;
  mutasi terlihat `get`/`scan` sesudah borrow berakhir.
- **Lowering**: pencarian yang sama persis dengan `get`
  (hash tersimpan menyaring, `Equal` memutuskan, urutan
  insertion), hanya borrow kind hasil yang berbeda —
  alamat value di buffer owner, tanpa alokasi/hash ulang/
  header write. Admission menolak receiver shared `ref`
  dan hasil bukan `Maybe[ref mut V]`; monomorphisasi
  menginstansiasi Hash/Equal manual kunci generik seperti
  `get`. Value skalar/String/shape/Vec/`Maybe`/choice/Pool
  diganti di tempat lewat binding `Some(cell)`, value lama
  di-drop tepat sekali.
- **Bentuk lain**: generik berbatas `K: Hash, K: Equal`,
  method shape berisi Map, lintas modul `share` (method
  shape + return `Maybe[ref mut V]` dari fn `ref mut Map`;
  provenance workspace kini tahu lookup Map meminjam
  receiver saja, bukan argumen kunci), tangkapan closure
  atas binding value, dan return dari fn `ref mut Map` sah
  exact; return borrow Map lokal dan receiver temporary
  ditolak bernama. `Maybe[ref mut V]` adalah borrow carrier
  ter-track seperti cermin `Maybe[ref V]`/`Result[ref mut]`
  Arena: bisa di-bind, di-pick, dan di-return dari parameter
  `ref mut`, token carrier-nya eksklusif (mutasi Vec/Pool
  lewat binding `Some(cell)` sah), dan tulis lewat binding
  itu adalah use untuk dead-code (release tidak menolak
  `CAT0301`). Kunci owned yang dulu auto-borrow diam-diam
  (kunci `String` by-value) kini ditolak bernama `CAT0101`
  untuk semua lookup. Closure `move` yang menangkap binding
  `Some(cell)` lalu disimpan ke kontainer luar ditolak
  `CAT0202` di `check` — keluarga double-free audit adversarial batch integrasi 31 pada
  `Map.get` (binding pola payload owned, store closure,
  lalu insert/remove owner) ditutup untuk `get_mut` dan
  cermin `get`-nya sekaligus: token capture kini mencatat
  binding asal capture, dan cek escape mengukur kedalaman
  binding itu, bukan hanya owner root-nya. Paritas
  check/build: tidak ada false-accept yang ditemukan probe
  irisan sesudah perbaikan itu.
- **`Set.get_mut`** ditolak bernama `CAT0103` dengan alasan
  jujur (elemen adalah kunci, mutasi merusak hash tersimpan)
  dan tutor `remove` + `insert`; `Queue.get_mut` sama
  ditutor `pop`/`push`/`scan`.
- **Assignment langsung** `get_mut(...) = value` (dan
  `get(...) = value`, store field/elemen lewat hasil call)
  tetap keputusan tertunda terpisah: tidak
  diimplementasikan, ditolak bernama `CAT0112` bertutor
  bentuk sah — bind `Maybe`-nya lalu `pick`, atau `pick`
  langsung, tulis lewat binding `Some(cell)`.

Dinilai bertiga: Fast — satu pencarian `get`, tanpa
alokasi/hash ulang/value baru untuk mutasi kecil; Safe —
kunci read-only, borrow eksklusif biasa, tidak ada jalan
mengubah kunci di bawah hash-nya; Simple — satu cermin
persis `get`/`try_get_mut`, tanpa method Set yang
berbahaya.

## Fixture

- Native exact debug+release: `revise_map_get_mut_native`
  (skalar absent/order/insert-remove sesudah borrow,
  String/shape/Vec/`Maybe`/choice/Pool value, collision
  Hash manual konstan, generik bound, method shape, return
  borrow, closure capture) dan
  `revise_map_get_mut_workspace/` (share lintas modul).
- Frontend negatif 24 fixture: insert/remove/move/reassign
  saat borrow hidup, dua get_mut, get+get_mut dua urutan,
  insert di branch pick, receiver val/ref, Set.get_mut,
  assignment langsung get_mut/get, store field lewat hasil,
  kunci owned/`ref mut`, get kunci owned, arity, must-use,
  temporary, return lokal, generik tanpa bound, dan store
  closure capture binding `Some(cell)` get_mut/get — plus
  MIR/LIR tag `Map.get_mut` terpin.
- Diagnostic-quality: tutor Set.get_mut (terlarang "did you
  mean"), assignment langsung (terlarang generik call
  result), kunci `ref mut` (terlarang kata lifetime).

## Gate

- Build produk LLVM SDK 23.1.3 (`build-product`, Release,
  clang SDK): exit 0, 0 warning.
- Frontend counted: 1433 kasus lolos
  (`run_frontend_tests.sh`).
- ctest relevan: diagnostic-quality, syntax-form-inventory,
  frontend-inventory-audit, mir-analysis, driver-fs 5/5;
  native-direct-integration 1/1 (117,4 dtk, semua fixture
  admitted termasuk dua fixture get_mut baru exact
  debug+release).
- Fixture baru dijalankan manual debug+release: output
  identik persis, tanpa `CAT0301`.

Ledger G2 tidak berubah: 509 ID 101/284/124, label
`G2-PRD-2-MAP` tetap `[diterima compiler]`, cakupannya
meluas ke `get_mut`. Lampiran sintaks tidak ada
entri/status baru (195 entri 123N/6C/64R/2?); cakupan
entri metode Set/Map kelompok 7 meluas.

## Residual

- Assignment langsung `get_mut(...) = value` tetap
  keputusan desain teratifikasi terpisah.
- Lookup kunci `String` lewat `Str` pinjaman, indeks
  `map[k]`, `in`, capacity/clear/reserve, Show Map tetap
  belum diputuskan ditolak bernama.
- Pencarian tetap linear terfilter hash tersimpan, belum
  hash table; kinerja kunci besar belum dibenchmark.
