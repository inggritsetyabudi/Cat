# Pool payload carrier Maybe/choice/Map, tutor jujur, carrier owned — 26 Des 2026

Irisan batch integrasi 30 dari temuan audit eksternal independen (Pool payload
Maybe/choice/Map tidak bisa dimutasi di tempat `CAT0112`,
help menunjuk `var`/`ref mut` yang tidak tersedia di binding
pola/`get`, Map tanpa `get_mut`), basis i29 lokal `3d1db962`.
Semua temuan divalidasi mandiri dengan repro sebelum dipercaya;
hasilnya campuran terbukti, tidak terbukti, dan satu lubang
soundness yang lebih mahal dari laporan awal.

## Repro sebelum (basis `3d1db962`)

1. **Tidak terbukti untuk alloc.** `Pool[Maybe[String], 2]`,
   `Pool[Payload, N]` (choice berpayload `String`), dan
   `Pool[Map[String, Int32], N]` alloc di tempat, `get`,
   `try_alloc` penuh (`None`, payload di-drop sekali),
   `reset`, dan padanan Arena semuanya exact debug+release di
   basis. Mutasi di tempat lewat carrier ter-bind juga sudah
   exact: `val cell = pool.get_mut(id)` lalu `cell = value`
   mengganti payload utuh Maybe/choice/Map/String/shape di
   slot owner, dan `pool.get_mut(id).insert(k, v)` mengganti
   value Map di tempat. Jadi permukaan tujuh metode
   Arena/Pool tidak kurang; yang kurang adalah jalan menuju
   bentuk sah itu dari diagnostik, plus dua akar di bawah.
2. **Terbukti: `pick` langsung atas `try_get`/`try_get_mut`
   payload choice ditolak palsu.** `pick pool.try_get_mut(id)
   { Ok(cell) { cell = None } ... }` atas
   `Pool[Maybe[String], N]` (juga choice payload, Arena,
   `try_get`, pola bersarang `Ok(Some(s))`, dan `Map.get`
   atas value choice `Maybe[ref Payload]`) ditolak
   `CAT0201: Cannot pick an owned choice payload from a
   temporary`. Payload Map/String/shape lolos. Akar:
   `pickTypeContainsOwned` mengecualikan view non-container
   saja, jadi `Result[ref mut Maybe[String], ArenaError]`
   dihitung mengandung owned karena parameternya view
   container, padahal binding `Ok(cell)` adalah carrier
   borrow itu sendiri — tidak ada yang move atau di-drop.
   Mengikat Result ke lokal dulu lolos, jadi penolakannya
   murni klasifikasi.
3. **Terbukti: tutor bohong di tiga tempat.**
   - Assignment langsung `pool.get_mut(id) = Some(...)`
     ditolak `CAT0112` (keputusan tertunda, benar) tetapi
     help-nya menyatakan "replacing the whole payload is not
     supported" — padahal bentuk carrier ter-bind di butir 1
     exact. Sama untuk payload shape/Array/Map.
   - Assignment ke binding pola (`Some(text) { text = ... }`
     atas `pool.get_mut(id)`, `Some(value) { value = 2 }`
     atas `Map.get`) ditutor "declare it `ref mut` at the
     source" / "declare it with `var`" — ejaan yang tidak
     ada di binding pola. Bentuk plain `Map.get` juga
     menumpuk cascade `CAT0101: expected ref Int32`.
   - Store field lewat binding pola (`Some(node) {
     node.value = 2 }`) ditutor `var`/`ref mut` yang sama
     tidak tersedianya.
4. **Terbukti, lebih mahal: double-free carrier owned.**
   `val cell = pool.get_mut(id)` atas
   `Pool[Maybe[String], N]`, lalu `pool.reset()`, lalu
   `cell = None` lolos `check`/`build`/`validate`/
   `mir-check` dan abort `free(): double free detected`:
   reset men-drop payload yang kemudian di-drop lagi oleh
   write-through. Sama untuk payload String/Map/choice,
   Arena, dan `alloc` di antara carrier dan write-nya.
   Payload skalar dan store field shape sudah benar
   ditolak `CAT0202`. Akar: analisis liveness borrow
   (`isCarrierRebind`) hanya mengecualikan write-through
   carrier skalar dari kill rebind; `cell = Some(...)`
   atas pointee owned dihitung rebind, jadi borrow carrier
   dilepas sebelum `reset` padahal write-nya masih di
   depan. Predikat sema bersama `isRefMutWriteThrough`
   sudah mengklasifikasikan bentuk ini benar di sema,
   ownership statements, dan MIR — liveness satu-satunya
   yang menyimpang.
5. **Map tanpa `get_mut`: benar, dan tetap keputusan
   penulis.** Value Map tidak bisa dimutasi di tempat lewat
   binding `get`; bentuk sah hari ini `insert(key, value)`
   mengganti value dan mengembalikan yang lama (exact,
   termasuk lewat carrier Pool/Arena). irisan ini tidak
   menambah `Map.get_mut`/`Set.get_mut` dan tidak
   mengarang sintaks; opsi untuk maintainer di bawah.

## Fix

- **Liveness carrier** (`ownership_liveness.cpp`):
  `isCarrierRebind` memakai predikat bersama
  `isRefMutWriteThrough` persis seperti
  `ownership_statements.cpp` — write-through pointee plain
  maupun owned adalah use carrier, bukan kill; rebind
  eksplisit `a = ref mut y` tetap kill/acquisition.
  `reset`/`alloc` sebelum write carrier owned kini
  `CAT0202` di `check`, sama seperti skalar; write sebagai
  use terakhir tetap melepas borrow sesudahnya.
- **Predikat pick owned** (`sema_pick_patterns.cpp`):
  view apa pun (termasuk view choice/tuple) tidak memiliki
  apa pun; yang menandai binding payload borrowed adalah
  flag borrowed di validasi pola/registrasi ownership,
  bukan predikat ini. `pick` langsung atas
  `try_get`/`try_get_mut` payload Maybe/choice dan
  `Map.get` value choice kini sah; temporary owned
  sungguhan (`pick v.pop()` payload choice) tetap
  `CAT0201` staged bernama.
- **Tutor assignment langsung** (`sema_statements.cpp`):
  help `get_mut(...) = value` menutor bentuk yang
  benar-benar exact — bind carrier lalu `cell = value`
  mengganti payload utuh (shape/Array juga field/elemen),
  payload Map juga `cell.insert(key, value)`. Pernyataan
  "not supported" yang palsu dihapus.
- **Tutor binding asal-usul**: symbol mencatat asal binding
  (lokal/parameter/pola/scan/try). Assignment ke binding
  pola/scan/try ditutor ke API mutabel owner (carrier
  `get_mut` + `cell = value`, `table.insert(key, value)`)
  dengan pernyataan jujur binding itu tidak bisa
  dideklarasikan `var`/`ref mut`; parameter plain ditutor
  bind lokal `var`, parameter `ref` ditutor `ref mut` di
  signature (ejaan yang memang ada). Store field lewat
  binding pola/scan/try sama. Nilai assignment ke binding
  `ref` immutable dicek terhadap pointee, jadi cascade
  `expected ref Int32` hilang dan `CAT0112` jadi satu-satunya
  diagnostik.

Semantik permukaan tidak berubah: assignment langsung ke
hasil `get_mut(...)` tetap ditolak menunggu keputusan
penulis, `Map`/`Set` tetap tanpa `get_mut`, binding pola
tetap read-only. Yang berubah hanya klasifikasi yang salah
dan tutor yang menunjuk bentuk yang tidak ada/bohong.

## Fixture

- Native exact debug+release:
  `revise_pool_carrier_payload_native` (Pool+Arena payload
  Maybe/choice/Map: alloc, get, carrier `cell = value`,
  `cell.insert`, `pick` langsung try_get/try_get_mut
  termasuk `Ok(Some(...))`/`Ok(text(...))`, penuh, stale,
  foreign, reset).
- Frontend negatif: reset/alloc saat carrier owned hidup
  (Pool Maybe, Arena Map, Pool alloc) `CAT0202`; tutor
  binding pola, `Map.get` binding, store field pola,
  assignment langsung Maybe/Map.
- Diagnostic-quality: tutor binding pola Pool (terlarang
  "declare it `ref mut` at the source") dan tutor assignment
  langsung Maybe (terlarang "not supported").

## Gate

Build produk SDK LLVM 23.1.3 (`clang++` SDK, `claw 0.3.0`
development): rc=0, 0 warning. Frontend runner
`[frontend/pass] 1394 counted cases` (1386 basis + 8 fixture
negatif baru). ctest relevan hijau: `mir-analysis`,
`syntax-form-inventory`, `frontend-inventory-audit`,
`diagnostic-quality` (termasuk 2 kasus tutor baru) 4/4;
`native-direct-integration` 1/1 (fixture carrier baru exact
debug+release di dalamnya); `property-fuzz-gate` +
`native-alloc-fault` 2/2. Probe irisan sesudah fix: alloc/
carrier/try-pick sah exact debug+release, pasangan berbahaya
(reset/alloc/dua get_mut/RHS membaca owner/reset di cabang
try) ditolak `CAT0202` di check, move-out payload ditolak
`CAT0101`, stale/foreign try terpin di fixture native,
temporary owned sungguhan tetap `CAT0201`.
`native-default-matrix` tidak selesai di irisan ini (timeout
110 dtk di bawah kontensi CPU pekerjaan paralel, tanpa kegagalan
tercatat); integrasi yang menjalankan gate penuh termasuk
subset sanitizer.

## Keputusan desain yang masih terbuka

Dua permukaan yang tidak disentuh irisan ini karena keputusan
terunda:

1. **`Map.get_mut`/`Set.get_mut`** (method baru): mutasi
   value/elemen di tempat tanpa `insert` ganti. Opsi:
   (a) tambah `Map.get_mut(ref K) -> Maybe[ref mut V]`
   cermin `get`, Set tetap tanpa (elemen adalah kunci,
   mutasi merusak hash); (b) tetap `insert` satu-satunya
   cara. Dinilai bertiga: Fast — (a) tanpa alokasi/hash
   ulang, (b) hash+probe sekali; Safe — (a) borrow owner
   biasa, value saja yang mutabel, kunci tetap read-only;
   Simple — (a) cermin persis `get` dan `try_get_mut`
   Arena/Pool, (b) satu cara tetapi memaksa bangun value
   baru untuk mutasi kecil. Rekomendasi: (a) untuk Map
   saja bila diputuskan kemudian; tidak diimplementasikan di irisan ini.
2. **Assignment langsung `get_mut(...) = value`**:
   pilihan lama di changelog
   `2026-12-24-get-mut-assign-diagnostic` tetap berlaku;
   keadaan sekarang tutor-nya jujur menunjuk carrier
   ter-bind yang exact untuk semua payload.
