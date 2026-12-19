# Arena final — kontrak normatif `Arena[T]` / `Id[T]`

Status: semantik **[diputuskan]** di [`design/prd/PRD.md`](../../design/prd/PRD.md)
bagian 21; penerimaan compiler per irisan S1–S2 di sana. Dokumen ini adalah
kontrak normatifnya, dan permukaan final di bawah adalah yang terimplementasi
hari ini (profil heap eksperimental lama — `Arena` tanpa tipe, `alloc`
mengembalikan `ref T` — sudah dihapus).
Fixture: [`tests/semantic/fixtures/arena_final/`](../../tests/semantic/fixtures/arena_final/README.md).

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
- `Arena[T]` dan `Id[T]` tidak `Send` dan tidak `Sync`. Tidak ada operasi
  arena yang aman dipanggil bersamaan dari thread lain.

## 2. Payload

- `T` harus tipe owned tanpa kandungan borrow, rekursif: skalar, `Char`,
  `Bool`, float, `shape`/`choice`/tuple/`Array` atas payload sah,
  `String`, `Anchor[...]`, koleksi atas payload sah, `Id[...]` (termasuk
  `Id[T]` itu sendiri, untuk struktur self-referential dan siklik), dan
  `Arena[...]` bersarang.
- `T` yang mengandung `ref`, `ref mut`, `Span`, `Str`, `Unit`, atau tipe
  fungsi ditolak saat semantik, dengan diagnostik yang menyebut payload
  dan menyarankan `Id[...]` untuk tautan antar payload atau tipe owned
  (`String` untuk teks). Aturan field borrow pada `shape` biasa tidak
  berubah; `Id[...]` bukan field borrow.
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
- Profil pool/bump (pool tetap di atas buffer pemakai, bump allocation
  tanpa heap) **dicadangkan untuk v1.x**: namanya dicadangkan, tetapi
  konstruktor dan tanda tangannya belum normatif dan belum ada fixture
  positif untuknya. Ia bukan bagian permukaan final di atas dan tidak
  boleh dikarang sebelum desainnya diratifikasi. `try_alloc` di atas
  adalah bentuk fallible yang sudah normatif untuk arena heap (`None`
  saat OOM); `alloc` heap yang abort saat OOM tidak berubah oleh profil
  v1.x itu.
- Bukan tujuan: arena heterogen tanpa `choice`, penghapusan per elemen,
  generational `Id` yang bisa ditempa pengguna, akses `raw` ke slot,
  dan jaminan tata letak/ABI `Id[T]` atau `Arena[T]`.
