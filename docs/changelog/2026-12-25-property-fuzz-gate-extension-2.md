# Perluasan property/fuzz gate 2: Set/Map/Queue model, zero-size, bare-case sibling, carrier merge, closure bound — 25 Des 2026

Di atas `1d6a88a` (bare-case elemen literal koleksi). Lokal di
branch kerja; saat catatan ditulis belum di-push/PR/merge
(integrasi oleh maintainer). Inventaris gate 628 kasus
menunjukkan keluarga yang mendarat sesudah perluasan
24 Des 2026 belum punya cakupan generator: Set/Map/Queue,
zero-size kontainer, bare case dari sibling koleksi, merge
carrier kandidat-tunggal dengan cabang payload-less, dan
escape closure lewat dispatch bound di luar satu bentuk
forwarding yang sudah ada (satu valid + satu reject).
Compiler tidak disentuh; ini murni generator + dokumen.

## Yang berubah

- 628 → 778 kasus (scale 1, +150). 628 kasus pertama
  byte-identik untuk seed yang sama: hash stream
  (id/kind/file/stdout/expect) sebelum dan sesudah perubahan
  sama persis (`fbdd3d5a…`); keluarga baru dari stream
  berseed sendiri yang ditambahkan sesudahnya, deterministik
  (dua kali `build_cases` identik).
- `coll-model-valid` 24: urutan operasi acak Set/Map/Queue
  (insert/contains/remove/get/push/try_push/pop, domain kunci
  kecil supaya duplikat, remove kunci absen, dan reinsert
  sering terjadi; elemen `Int32` dan `String` owned) dicek
  per operasi melawan model Python, ditutup scan yang memaku
  urutan insertion (Set/Map) atau FIFO (Queue), bukan hanya
  keanggotaan. Sampel release 8 kasus berputar keluarga
  (periode sampling 3 melawan siklus keluarga 4).
- `zero-size-valid` 12 / `zero-size-reject` 6: elemen
  zero-size (`Empty`, `OnlyUnit`, nested, generik
  `Wrap[Empty]`) di Vec/Array/Span/Set/Map kunci+value/
  Queue/Arena/Pool dengan hitungan termodel (Set maks satu,
  `Map[Empty, V]` satu kunci, Pool penuh `try_alloc` None,
  id Arena basi `StaleId`); kembaran berbahaya memutasi owner
  di bawah borrow scan/span/`get` yang hidup — zero-size
  tidak dapat pengecualian borrow, wajib ditolak berkode.
- `bare-case-valid` 12 / `bare-case-reject` 12: bare case
  elemen `vec`/`array`/`set` dan pool kunci/nilai `map`
  diresolusi sibling penentu dua urutan (payload case, nama
  ambigu dipilih sibling, variabel shadow menang); kembaran
  ditolak: semua elemen bare, sibling menentukan choice lain,
  pool Map saling menentukan, elemen bare tunggal, sibling
  numerik.
- `carrier-merge-valid` 12 / `carrier-merge-reject` 12:
  carrier hasil call yang provenance-nya may-set kandidat
  (metode kontrak lewat bound generik, dua argumen borrow
  menamai owner yang sama) di-merge cabang payload-less
  (`None`, `Fail(...)`, `Str` statis) dalam bentuk
  `if`/`pick`, `Some(call)`, `Ok(call)`, dengan mutasi owner
  bukan kandidat selagi carrier hidup; flag bergantian antar
  putaran supaya cabang carrier dan cabang payload-less
  sama-sama dieksekusi. Kembaran ditolak: mutasi kandidat
  tunggal, mutasi salah satu dari dua kandidat may-set
  berbeda (termasuk bersarang), kandidat lokal cabang,
  tulis kandidat di bawah merge `Ok`,
  push owner receiver kontrak.
- `closure-bound-valid` 12 / `closure-bound-reject` 12:
  closure tangkap-pinjam lewat dispatch bound di luar bentuk
  forwarding tunggal lama — dua hop forwarding, forwarding
  impl generik `Wrap[T]` (termasuk bersarang `Wrap[Wrap[T]]`),
  tangkapan `String` owned, metode bound berargumen ekstra,
  dua bound dalam satu fungsi generik. Implementasi menyimpan
  selalu ada di program dan menerima closure `move`, jadi
  penerimaan datang dari instansiasi, bukan ketiadaan
  kandidat menyimpan; instansiasi menyimpan tiap bentuk
  adalah kembaran ditolaknya (`CAT0202` di `check`).
- `mutate-extended` 36: mutasi berseed atas sumber sah baru
  di atas, properti check yang sama, mutan diterima sampel
  terkap 6 di-build saja, tidak pernah dieksekusi.
- README gate, docstring runner, dan
  `docs/design/memory-safety-invariants.md` §6 diperbarui ke
  hitungan dan cakupan baru.

## Bukti

- Gate produk penuh binary sendiri: 778/778 lolos 14,3 dtk
  jobs=4; `--check-only` binary no-LLVM sendiri 778/778
  2,3 dtk. Keluarga baru saja 150/150 dalam 12,0 dtk pada
  jalan pertama di bawah load VM 11–23 dari pekerjaan paralel
  (gate penuh saat itu 112,3 dtk). Budget gate 540 dtk dan
  timeout ctest 600 dtk tidak terancam.
- Berburu bug di luar seed gate: keluarga baru pada seed 777
  dan 20261225, scale 2 (300 kasus per seed): 600/600 lolos.
  Total eksekusi keluarga baru 750, bug compiler ditemukan:
  nol. Kegagalan awal 21 kasus semuanya template generator
  (pick payload owned dari temporary memang `CAT0201` —
  diikat ke variabel dulu seperti fixture; varian choice tak
  terkonstruksi dan shape tak terpakai adalah error dead-code
  release — template kini mengkonstruksi semua varian dan
  header zero-size disesuaikan per keluarga), bukan bug.
- Build produk + no-LLVM dari tree ini rc 0, 0 warning
  (clang++ SDK LLVM 23.1.3, ninja portabel). ctest relevan
  `property-fuzz-gate` hijau di kedua varian dengan binary
  sendiri (produk 21,30 dtk, no-LLVM check-only 10,90 dtk).
  Frontend suite binary produk sendiri: 1180 counted cases
  lolos (tidak berubah; compiler dan fixture tidak disentuh).

## Residual coverage

- Tetap bukan coverage-guided; mutan diterima hanya di-build.
- Keluarga valid baru build debug dengan sampel release
  (coll 8/24, sisanya 3/12), bukan keduanya untuk semua.
- Set/Map kunci shape derive/manual dengan hash konstan
  (collision total) tetap di fixture native audit, belum
  jadi generator model; model di sini kunci `Int32`/`String`.
- Bare case receiver method/scrutinee `pick`/isi closure
  tetap residual inferensi tercatat, bukan target generator
  (bentuk ditolaknya sudah di fixture frontend).
- Merge carrier kandidat ambigu dibuka slice may-set
  frontend pada integrasi yang sama; generator reject
  disamakan saat integrasi: yang dipaku ditolak adalah
  mutasi salah satu kandidat selagi carrier hidup, bukan
  merge dua kandidatnya sendiri (bentuk tanpa mutasi sah
  dan jalan exact).
- Closure bound: dispatch abstrak/ambigu tanpa instansiasi
  konkret yang menamai impl tetap di unit test MIR slice
  abstrak/ambigu, tidak direproduksi generator sumber.
