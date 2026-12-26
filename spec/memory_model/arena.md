# Arena final — kontrak normatif `Arena[T]` / `Id[T]`

Status: semantik **[diputuskan]** di [`docs/design/prd/PRD.md`](../../docs/design/prd/PRD.md)
bagian 21; penerimaan compiler per irisan S1–S2 di sana. Dokumen ini adalah
kontrak normatifnya, dan permukaan final di bawah adalah yang terimplementasi
hari ini (profil heap eksperimental lama — `Arena` tanpa tipe, `alloc`
mengembalikan `ref T` — sudah dihapus).
Fixture: [`compiler/claw_tests/semantic/fixtures/arena_final/`](../../compiler/claw_tests/semantic/fixtures/arena_final/README.md).

## 1. Tipe

- `Arena[T]` adalah tipe bawaan generik dengan tepat satu parameter tipe
  payload `T`. `Arena` tanpa `[T]`, `Arena[T, U]`, dan deklarasi pengguna
  bernama `Arena` atau `Id` adalah error semantik.
- `Id[T]` adalah tipe bawaan generik pegangan (handle) atas satu payload
  `T` di satu arena. `Id` tanpa `[T]` adalah error semantik.
- `Arena[T]` adalah nilai owned: boleh di-move, disimpan di field `shape`,
  dikembalikan dari fungsi; tidak boleh disalin dan tidak boleh dibuang
  sebagai statement. Ia men-drop payloadnya saat di-drop (bagian 5).
- `Id[T]` adalah nilai polos (plain): bebas disalin, disimpan di field
  `shape`/`choice`/tuple, di `Array[Id[T], N]`, `Vec[Id[T]]` dan
  `Span[Id[T]]` (literal, index baca/tulis, `scan`, move dan drop buffer
  mengikuti kontrak koleksi yang ada), dibungkus `Maybe[Id[T]]` dan
  `Result[Id[T], E]`, diteruskan dan dikembalikan bebas. Menyalin `Id`
  tidak menyalin payload dan tidak memperpanjang umur apa pun.
- `Id[T]` buram: tidak ada literal, konstruktor, akses field, konversi
  ke/dari integer atau pointer, aritmetika, perbandingan urutan, atau
  pencetakan. Operator yang sah hanya `==` dan `!=`, membandingkan
  identitas pegangan (tag arena pemilik, generasi, slot); dua `Id` dari
  arena berbeda tidak pernah sama, dan `Id` sebelum `reset` tidak pernah
  sama dengan `Id` sesudahnya walau slotnya sama.
- `Send`/`Sync` diturunkan otomatis dan tidak pernah ditulis manual
  (PRD bagian 22 butir 3, superseding pernyataan lama di sini): `Id[T]`
  adalah `Send` dan `Sync` tanpa syarat; `Arena[T]` dan `Pool[T, N]`
  adalah `Send` bila `T: Send` dan `Sync` bila `T: Sync`. Runtime
  threading mengikuti roadmap sesudah v1, jadi aturan ini belum
  dieksekusi thread mana pun hari ini.

## 2. Payload

- `T` harus tipe owned tanpa kandungan borrow, rekursif: skalar, `Char`,
  `Bool`, float, `shape`/`choice`/tuple/`Array` atas payload sah,
  `String`, `Anchor[...]`, koleksi atas payload sah, `Id[...]` (termasuk
  `Id[T]` itu sendiri, untuk struktur self-referential dan siklik),
  `Arena[...]` bersarang, dan `Unit`/zero-size lain (slot dummy satu
  byte; `Arena[Unit]`/`Pool[Unit, N]` native exact debug dan
  `--release`, fixture `revise_unit_collections.cat` dan
  `revise_pool_unit_payload.cat`).
- `T` yang mengandung `ref`, `ref mut`, `Span`, atau `Str` ditolak
  saat semantik, dengan diagnostik yang menyebut payload dan
  menyarankan `Id[...]` untuk tautan antar payload atau tipe owned
  (`String` untuk teks). Payload tipe fungsi `fn(...)` sah untuk
  closure owned/non-capturing (native exact, fixture
  `revise_closure_collection_native.cat`); tangkapan pinjam mengikuti
  aturan escape closure biasa. Aturan field borrow pada `shape` biasa
  tidak berubah; `Id[...]` bukan field borrow.
- Literal skalar sebagai argumen `alloc`/`try_alloc` mengikuti inferensi
  yang sama seperti `Anchor.new` (integer `Int32` dengan cek rentang,
  float `Float64`) hanya bila `T` memang tipe itu; selain itu tipe
  argumen harus tepat `T`, tanpa konversi diam-diam.

## 3. Operasi

| Operasi | Receiver | Tanda tangan | Kegagalan |
| --- | --- | --- | --- |
| Konstruksi | — | `Arena[T].new() -> Arena[T]` | OOM: abort |
| Alokasi | `ref mut Arena[T]` | `alloc(value: T) -> Id[T]` | OOM: abort |
| Alokasi fallible | `ref mut Arena[T]` | `try_alloc(value: T) -> Maybe[Id[T]]` | `None` bila alokasi gagal |
| Baca | `ref Arena[T]` | `get(id: Id[T]) -> ref T` | `Id` tidak sah: bagian 4 |
| Baca fallible | `ref Arena[T]` | `try_get(id: Id[T]) -> Result[ref T, ArenaError]` | `Fail(ArenaError)` |
| Tulis fallible | `ref mut Arena[T]` | `try_get_mut(id: Id[T]) -> Result[ref mut T, ArenaError]` | `Fail(ArenaError)` |
| Tulis | `ref mut Arena[T]` | `get_mut(id: Id[T]) -> ref mut T` | `Id` tidak sah: bagian 4 |
| Reset | `ref mut Arena[T]` | `reset()` pernyataan | — |
| Ukuran | `ref Arena[T]` | `len() -> USize` | — |

- `get`/`get_mut` mengembalikan borrow langsung — `ref T` / `ref mut T` —
  bukan `Maybe[ref T]` / `Maybe[ref mut T]`. Tidak ada `Some`/`None` yang
  harus dibuka untuk membaca atau menulis payload; `Maybe` pada permukaan
  ini hanya hasil `try_alloc` (dan `Maybe[Id[T]]` pilihan pemakai untuk
  tautan opsional).
- Receiver `alloc`/`try_alloc`/`get`/`get_mut`/`reset`/`len` harus binding
  atau field bernama, bukan temporary: `Arena[Node].new().alloc(node)`
  ditolak. `alloc`/`try_alloc`/`get_mut`/`reset` menuntut arena yang bisa
  dimutasi (`var` atau `ref mut`); memanggilnya atas `val` adalah error
  dengan petunjuk mengganti `val` menjadi `var` atau meneruskan `ref mut`.
- `alloc`/`try_alloc` memindahkan `value` ke arena; pemakai tidak lagi
  memiliki nilai itu. `alloc` abort bila memori habis (OOM).
  `try_alloc` mengembalikan `Some(id)` bila berhasil dan `None` bila
  alokasi gagal; pada `None`, `value` yang sudah dipindahkan di-drop
  tepat sekali, tidak bocor dan tidak kembali ke pemakai. Hasil
  `try_alloc` adalah `Maybe` must-use: membuangnya sebagai statement
  adalah error must-use yang sama seperti `Maybe` lain.
- Alamat payload stabil selama payload hidup, tetapi alamat bukan bagian
  permukaan: tidak ada cara mengamatinya selain borrow hasil
  `get`/`get_mut`.
- `reset()` adalah pernyataan, bukan nilai; memakainya sebagai nilai
  adalah error. `reset` mempertahankan kapasitas untuk alokasi
  berikutnya, men-drop payload hidup (bagian 5), menaikkan generasi, dan
  membuat `len()` menjadi 0.
- Tidak ada operasi lain: indexing `arena[id]`, `remove`/`free` per
  elemen, `scan` atas arena, dan metode pengguna pada `Arena[T]`/`Id[T]`
  ditolak. Iterasi dilakukan atas koleksi `Id[T]` milik pemakai.

## 4. Validitas `Id`: prasyarat, bukan `None`

`try_get(id)`/`try_get_mut(id)` tidak pernah panic: keduanya memeriksa
generasi dan tag arena di debug maupun release dan mengembalikan
`Fail(ArenaError)` dengan sebab kegagalan (`StaleId`, `ForeignId`, atau
`OutOfBounds`) bila `Id` tidak sah, atau `Ok(borrow)` bila sah. `Id`
selalu membawa indeks + generasi; arena menyimpan penghitung generasi
yang naik saat `reset`. `ArenaError` adalah tipe error bawaan must-use
lewat `Result`.

`ArenaError` adalah `choice` bawaan tanpa payload dengan tepat tiga kasus
— `StaleId`, `ForeignId`, `OutOfBounds` — dan satu-satunya cara
mendiskriminasi sebab kegagalan adalah `pick` biasa, langsung pada nilai
`ArenaError` atau sebagai pola bersarang di dalam `Fail(...)`. Tidak ada
metode, field, atau perbandingan khusus:

```cat
pick arena.try_get(id) {
    Ok(node) { println(node.value) }
    Fail(error) {
        pick error {
            StaleId { println("stale") }
            ForeignId { println("foreign") }
            OutOfBounds { println("out of bounds") }
        }
    }
}
```

`pick` atas `ArenaError` wajib exhaustive seperti `choice` lain: kasus
yang hilang disebut dalam diagnostik. Nilai `ArenaError` adalah nilai
polos biasa — boleh disimpan, disalin, diteruskan ke fungsi berparameter
`ArenaError`, dan di-`pick` di sana; kasusnya juga boleh dikonstruksi
dengan tipe yang diharapkan (`val e: ArenaError = StaleId`), sama seperti
`None` pada `Maybe`. Nama `ArenaError` tidak boleh dideklarasikan ulang.

Urutan pemeriksaan `try_get`/`try_get_mut` adalah tag arena, lalu
generasi, lalu batas slot. Konsekuensinya `OutOfBounds` tidak dapat
dihasilkan lewat permukaan yang aman: `Id` yang tag dan generasinya
cocok pasti diterbitkan arena ini sejak `reset` terakhir, jadi slotnya
di dalam batas; sesudah `reset` generasi berubah sehingga sebabnya
`StaleId`. Kasus `OutOfBounds` tetap ada agar `pick` exhaustive menyebut
semua sebab yang mungkin secara kontraktual, dan pemeriksaan batas tetap
dijalankan di semua profil.

`get(id)`/`get_mut(id)` mensyaratkan `id` diterbitkan oleh arena
penerima ini sendiri sejak `reset` terakhirnya. Memakai `Id` basi
(diterbitkan sebelum `reset` terakhir) atau `Id` arena lain adalah bug
logika program pemakai. Ia tidak menghasilkan `None`, dan ia tidak
pernah menjadi akses memori yang tidak aman:

- **Debug:** `get`/`get_mut` memeriksa tag arena dan generasi `id`
  (selain batas slot) dan **panic** bila tidak cocok, dengan pesan
  berbahasa Inggris (bagian 6). Tag arena tidak pernah dipakai ulang
  oleh arena lain selama proses hidup, jadi pemeriksaan ini tidak
  mengalami ABA.
- **Release:** pemeriksaan tag dan generasi dihilangkan; yang tersisa
  hanya **bounds check** slot terhadap `len()` arena penerima. Bila slot
  di luar batas, panic. Bila slot di dalam batas — misalnya slot `Id`
  basi sudah diisi payload baru sesudah `reset`, atau slot `Id` arena
  lain kebetulan ada di arena penerima — borrow yang dikembalikan
  menunjuk payload hidup yang kini menempati slot itu di arena penerima.
  Itu hasil yang salah secara logika, tetapi tetap borrow sah atas
  payload hidup: bukan dangling, bukan use-after-free, bukan undefined
  behavior. Program yang benar tidak pernah bergantung padanya; debug
  build adalah alat menemukannya.
- Konsekuensi bounds check: `Id` basi yang dipakai tepat sesudah
  `reset`, sebelum slotnya terisi ulang, panic juga di release karena
  `len()` sudah 0.

`Id[T]` dengan `T` tidak cocok dengan arena penerima adalah error
compile, bukan panic dan bukan `None`. `Id` sendiri tidak bisa dipakai
tanpa arena penerima, jadi tidak ada jalur memakai `Id` dari arena yang
sudah di-drop: `get`/`get_mut` selalu meminjam arena yang masih hidup.

## 5. Borrow dan drop

- `ref T` dari `get` meminjam arena penerima secara baca; `ref mut T`
  dari `get_mut` meminjamnya eksklusif. Selama borrow mana pun hidup,
  `alloc`, `try_alloc`, `reset`, dan `get_mut` atas arena yang sama
  ditolak compiler; selama borrow `get_mut` hidup, `get` juga ditolak.
  Borrow baca dari `get` boleh hidup bersamaan satu sama lain. Aturan ini
  adalah borrow checker yang ada atas receiver, bukan aturan khusus
  arena, dan diagnostiknya tidak menyebut lifetime. Pola yang benar:
  simpan `Id`, selesaikan pemakaian borrow, lalu ambil ulang lewat
  `get`/`get_mut` bila perlu.
- `Id[T]` sendiri bukan borrow: menyimpan `Id` tidak memblokir `reset`,
  `alloc`, `try_alloc`, move arena, atau drop arena. Move arena tidak
  menginvalidasi `Id` yang sudah diterbitkan; `Id` tetap sah terhadap
  arena yang sama di pemilik barunya.
- `reset` dan drop arena men-drop setiap payload hidup tepat sekali,
  dalam urutan terbalik dari alokasi. Payload yang mengandung `Id`
  (termasuk siklus self-referential) tidak di-drop lewat `Id` itu. Drop
  payload tidak boleh meminjam arena yang sedang di-reset/di-drop; drop
  yang dihasilkan compiler tidak melakukannya.
- Drop bersifat rekursif: payload yang mengandung arena setipenya
  (`shape Node { text: String, children: Arena[Node] }`) di-drop tepat
  sekali di setiap tingkat,
  urutan terbalik per arena, pada `reset` maupun drop arena terluar.
  `Arena` dan `Anchor` adalah dua indireksi heap tempat tipe owned dapat
  bersiklus; glue drop-nya adalah fungsi outlined per tipe payload, jadi
  rekursi menyeberangi batas panggilan, bukan ekspansi inline. Payload
  `Anchor` yang mengandung `Anchor` lain (termasuk lewat `shape`) tetap
  ditolak bernama di semantik; batas itu tidak berubah oleh irisan ini.
- Setelah `reset`, payload lama tidak dapat diakses lewat jalur yang
  sah: borrow lama sudah ditolak compiler, dan `Id` lama melanggar
  prasyarat bagian 4.

## 6. Diagnostik dan pesan panic (Inggris)

Setiap penolakan compile membawa span sumber dan petunjuk perbaikan
lokal, dalam istilah program pemakai, tanpa istilah lifetime. Diagnostik
dan pesan panic runtime berbahasa Inggris. Bentuk yang dituju (redaksi
persis milik compiler, isi wajib setara):

```text
error: `Arena` needs a payload type, for example `Arena[Node]`
error: `alloc` needs `Node`, but got `Int32`
error: this arena's `get` needs `Id[Node]`, but got `Id[Edge]`
error: arena payloads must be owned and cannot borrow (`Str`); use
       `String` for owned text or `Id[...]` to link payloads
error: `Id[Node]` cannot be constructed directly; handles only come
       from `arena.alloc(...)` or `arena.try_alloc(...)`
error: `alloc` needs a mutable arena (`var` or `ref mut`), not `val`
error: `arena` is changed by `reset()` while the borrow from `get` is
       still in use
       the right way: finish using that borrow before `reset()`, or
       keep the `Id` and call `get` again afterwards
error: the `Maybe` from `try_alloc` must be used; handle `None` for
       allocation failure
```

Pesan panic runtime (debug untuk tag/generasi, semua profil untuk
bounds):

```text
panic: arena id belongs to a different arena
panic: arena id is stale: it was issued before the last `reset()`
panic: arena id is out of bounds for this arena
```

## 7. Staging dan non-tujuan

- Irisan S1 (payload polos) dan S2 (payload owned + drop) didefinisikan
  di PRD bagian 21 butir 9.
- `Pool[T, N]` **diputuskan** (PRD bagian 22 butir 14, revisi Arena
  19 Des 2026), bukan lagi dicadangkan v1.x: penyimpanan inline
  sebanyak `N` slot tanpa heap, `N` konstanta compile-time, API
  identik dengan `Arena[T]` (`alloc`, `try_alloc`, `get`, `get_mut`,
  `try_get`, `try_get_mut`, `reset`), pool penuh adalah semantik OOM
  (`alloc` abort, `try_alloc` mengembalikan `Maybe[Id[T]]`), tanpa
  `free` per slot, dan alamat tetap lewat `static`. Lowering native
  inline-nya **terimplementasi** sejak 21 Des 2026 (G2-POOL-NATIVE),
  dan `static` Pool payload tanpa drop beserta `take()` sejak
  keputusan desain teratifikasi 21 Des 2026 (G2-STATIC-TAKE). Arena/pool
  campur tipe tidak ada, dan ref yang disimpan di dalam arena/pool
  tetap ditolak sebagai keputusan desain, bukan penundaan. `try_get_mut` ada
  (ditegaskan dalam keputusan desain 19 Des 2026 19:13 WIB) sebagai cermin `try_get`:
  tidak pernah panic, `Result[ref mut T, ArenaError]`, cek
  generasi+tag semua mode; `get_mut` panic pada id basi di debug
  karena pemanggil menjamin id valid.
- `Pool[T, N]` (revisi Arena penulis, 19 Des 2026) adalah profil kedua
  dengan API identik: `alloc`, `try_alloc`, `get`, `get_mut`,
  `try_get`, `try_get_mut`, `reset`, `len`. Penyimpanannya inline
  sebanyak `N` slot (konstanta compile-time positif, bagian dari tipe)
  tanpa heap; pool penuh diperlakukan seperti OOM (`alloc` abort,
  `try_alloc` mengembalikan `None`). Tidak ada `free` per slot, tidak
  ada arena campur tipe (kebutuhan campur tipe dipenuhi beberapa
  `Arena[T]`/`Pool[T, N]`). Nama associated
  tak dikenal di Arena adalah error konstruktor generik bertutor
  `Arena[T].new()`. Aturan borrow, payload owned, `Id[T]`
  indeks+generasi+tag, `ArenaError`, drop urutan terbalik saat
  `reset`/drop, dan semantik `get`/`get_mut` (debug panic id
  basi/asing, release bounds check) serta `try_get`/`try_get_mut`
  (tidak pernah panic, cek generasi+tag semua profil) sama persis
  dengan `Arena[T]`. Karena slot inline, siklus layout lewat
  `Pool[T, N]` (mis. `shape Node { children: Pool[Node, 2] }`) tidak
  punya ukuran berhingga dan ditolak semantik; `Arena[T]` heap adalah
  indireksi dan tetap sah untuk rekursi. Alamat tetap lewat `static`
  adalah bagian kontrak revisi dan diterima compiler dalam bentuk
  `take()` (keputusan desain teratifikasi 21 Des 2026): `static pool: Pool[Node, 64]
  = Pool[Node, 64].new()` hanya bila payload `T` tidak butuh drop
  (kebutuhan drop mengikuti `T`; `Pool[String, N]` ditolak karena
  static tidak pernah di-drop), akses eksklusif hanya lewat
  `var taken = pool.take()` — aturan umum static yang tipenya punya
  method pengubah, satu flag atomik per static, `take()` kedua panic
  semua mode, sesudahnya pool biasa tanpa biaya tambahan; penggunaan
  langsung static pool ditolak bernama.
- Status implementasi Pool: **native inline** di backend default
  sejak 21 Des 2026 (G2-POOL-NATIVE). Parser, sema (tipe, kapasitas,
  payload, borrow, must-use), HIR, MIR dan LIR (tag builtin `Pool.*`
  terpisah dari `Arena.*`) melacaknya; representasi inline adalah
  header `{tag, generation, len}` lalu `N` slot payload di dalam
  nilai owner (layout frontend), bukan diam-diam dialokasikan di
  heap seperti `Arena[T]`. `alloc` penuh abort diagnostik fatal,
  `try_alloc` penuh `None` dengan payload owned yang dipindah
  di-drop tepat sekali, `get`/`get_mut` panic debug id basi/asing
  dan bounds check release, `try_get`/`try_get_mut` tidak panic
  dengan cek generasi+tag semua mode, `reset`/drop meng-drop payload
  owned tepat sekali urutan terbalik, tag unik lintas Arena/Pool.
  Payload `Unit`/zero-size sah native exact dengan batas yang sama
  seperti `Arena[Unit]` (slot dummy satu byte), bukan pekerjaan
  tersisa. Fixture:
  `compiler/claw_tests/codegen/native/fixtures/revise_pool_native.cat` beserta
  fixture panic/penolakan pendamping.
- Bukan tujuan: arena heterogen tanpa `choice`, penghapusan per elemen,
  generational `Id` yang bisa ditempa pengguna, akses `raw` ke slot,
  dan jaminan tata letak/ABI `Id[T]` atau `Arena[T]`.
