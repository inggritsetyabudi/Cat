# Set/Map/Queue diputuskan: `Hash` + `Equal`, urutan insertion, permukaan minimal — 24 Des 2026

Approved in the design decision rekomendasi
Set/Map/Queue pada 24 Des 2026; semantik bekunya dicatat normatif di
bagian akhir [`docs/design/prd/PRD.md`](../design/prd/PRD.md),
[`spec/semantics/README.md`](../../spec/semantics/README.md) butir 15
(konflik terbuka nomor 6 di dokumen itu ditutup sebagai keputusan,
bukan sebagai implementasi), dan ringkasannya di
[`spec/SPEC.md`](../../spec/SPEC.md) bagian "Decided 2026-12-24".
Contoh lama berkontrak gabungan di PRD §13 diganti pasangan
`Hash` + `Equal` dalam bentuk klausa `with` yang berlaku.

Keputusan, ringkas:

- **Kontrak kunci dua, bukan satu.** `Hash`
  (`fn hash(self: ref) -> UInt64`) dan `Equal`
  (`fn equal(self: ref, other: ref Self) -> Bool`) adalah kontrak
  builtin terpisah. Builtin untuk semua lebar integer, `USize`, `Bool`,
  `Char`, dan `String` tersimpan (atas byte UTF-8); `Str` hanya nilai
  pinjaman, elemen borrowed tidak disimpan. Shape lewat
  `@derive(Hash, Equal)` per field atau `implements` manual (orphan +
  overlap aturan biasa); derive `choice` staged bernama.
  `Float32`/`Float64`/`Float128` bukan kunci — ditolak di check
  bertutor kunci integer/teks atau bungkus bit pattern eksplisit.
  Invariant equal ⇒ hash sama tidak dibuktikan compiler untuk kode
  manual; melanggarnya bug logika, tidak pernah memory-unsafe, karena
  identitas diputuskan `Equal` dan hash hanya memilih ember.
- **Urutan insertion deterministik.** Scan mengikuti urutan insertion
  pertama, bebas hash/collision/kapasitas/rehash. Duplikat
  mempertahankan kunci dan posisi pertama; literal adalah insert
  berurutan (`map{1: 10, 1: 20}` satu entri, value `20`, value lama
  di-drop tepat sekali). Remove menghapus posisi; insert ulang masuk
  di akhir.
- **Permukaan minimal.** Set: literal `set(...)` atau kosong
  `Set[T].default()` (kontrak `Default` kontainer, sama seperti
  Vec/Queue; tanpa konstruktor `new`/`from`),
  `insert(T) -> Bool`, `contains(ref T) -> Bool`,
  `remove(ref T) -> Bool`, `len/is_empty`, `scan` (`ref T`).
  Map: literal `map{k: v}` atau kosong `Map[K, V].default()`, `insert(K, V) -> Maybe[V]` (value lama
  kembali, kunci+posisi dipertahankan), `get(ref K) -> Maybe[ref V]`,
  `contains(ref K)`, `remove(ref K) -> Maybe[V]`, `len/is_empty`,
  `scan entry` dengan `entry: ref (K, V)`. Hasil `Maybe` must-use.
  Tanpa `get_mut`, indeks `map[k]`, operator `in`,
  `capacity`/`clear`/`truncate` dan sejenisnya, dan tanpa `Show`
  kontainer ini — semuanya tetap ditolak bernama bertutor permukaan
  di atas sampai diratifikasi tersendiri.
- **Queue cermin Vec.** Konstruksi `Queue[T].default()` + `push`;
  literal Queue staged ditolak bernama bertutor bentuk itu,
  `Queue.new()` bukan bentuk Cat. `push` abort saat OOM,
  `try_push -> Maybe[T]` mengembalikan elemen saat gagal alokasi,
  `pop -> Maybe[T]` FIFO tidak pernah panic, `len/is_empty`, `scan`
  depan ke belakang. Tanpa syarat `Hash`/`Equal`.
- **Drop/OOM.** Sisa elemen/entri di-drop tepat sekali urutan terbalik
  scan; nilai yang berpindah keluar (`pop`, `remove` Map, value lama
  insert Map) tidak di-drop di dalam; nilai yang ditolak masuk
  (duplikat Set, argumen kunci duplikat Map, duplikat literal) di-drop
  tepat sekali oleh operasinya. Konstruksi literal dan insert/push
  yang gagal alokasi abort seperti `vec[...]`/`Vec.push`; hanya
  `Queue.try_push` yang mengembalikan elemennya.

Status sesudah gate integrasi 24 Des 2026: literal, method, `scan`,
dan storage buffer urutan-insertion ketiganya native exact
debug+release, dan baris ledger `G2-PRD-2-SET`, `G2-PRD-2-MAP`,
`G2-PRD-2-QUEUE`, `G2-PRD-2-HASH-EQUALITY`, `G2-PRD-2-EQUALITY`
naik `[diterima compiler]` (509 ID, 101/284/124; lampiran sintaks
121/6/62/2 dari 191). Hasil gate dan batas jujurnya di bagian
"Gate integrasi" di akhir catatan ini.

## Usulan baris ledger untuk maintainer finalisasi

Baris usulan awal irisan dokumen (historis): maintainer tidak menambah
atom baru; lima atom yang sudah ada di `FEATURE-STATUS.md` yang naik
label sesudah gate, dengan manifest/source-index bergerak bersama:

| ID usulan | Irisan | Bukti yang dituntut sebelum label naik |
|---|---|---|
| `G2-SMQ-HASH-EQUAL` | Kontrak builtin `Hash`/`Equal`, derive shape, manual implements, Float bukan kunci | Fixture frontend positif/negatif derive+manual+bound generik, penolakan Float/shape tanpa kontrak bernama, native kunci skalar/teks/shape |
| `G2-SMQ-SET-NATIVE` | Literal `set(...)` + insert/contains/remove/len/is_empty/scan native | Fixture exact urutan+duplikat+remove/reinsert, drop tepat sekali elemen owned, OOM abort fault-injection |
| `G2-SMQ-MAP-NATIVE` | Literal `map{...}` + insert/get/contains/remove/len/is_empty/scan entry native | Fixture exact duplikat (kunci+posisi pertama, value lama kembali), borrow get/scan, drop kunci/value tepat sekali, OOM abort |
| `G2-SMQ-QUEUE-NATIVE` | `Queue[T].default()` + push/try_push/pop/len/is_empty/scan native | Fixture exact FIFO interleaved, try_push OOM fault-injection elemen kembali, drop sisa tepat sekali, literal Queue + `Queue.new()` ditolak bernama |

## Daftar probe adversarial (wajib sebelum label naik)

Probe ditulis sebagai kewajiban gate integrasi, bukan hasil: belum ada
yang dijalankan terhadap implementasi karena implementasinya belum
ada di irisan ini. Setiap probe positif menuntut output exact
debug+release dan bersih sanitizer; probe negatif menuntut penolakan
di `check` (bukan lolos check lalu gagal admission/backend) dengan
diagnostik berkode bertutor bentuk sahnya.

### Collision dan invariant hash

1. Hash manual konstan `0` untuk shape kunci `K { id, tag }` dengan
   `Equal` per `id`: insert 1000 kunci, `contains`/`get`/`remove`
   tiap kunci benar, `len` benar, scan persis urutan insertion —
   collision total tidak mengubah identitas maupun urutan.
2. Hash konstan + `Equal` selalu `true`: Set `len` 1 dan insert kedua
   `false`; Map insert kedua `Some(value_lama)`, scan menunjukkan
   kunci pertama (tag pertama) di posisi pertama dengan value baru.
3. Hash melanggar invariant (nilai equal, hash beda): program tidak
   crash dan bersih sanitizer; hasil lookup boleh salah sebagai bug
   logika yang terdokumentasi — probe ini tidak boleh mengassert
   kunci ketemu, hanya keamanan memori.
4. Pertumbuhan/rehash: insert `0..10000` kunci `Int32`, scan exact
   urutan insertion; remove separuh, scan sisa urut; insert ulang
   yang terhapus masuk di akhir. Dua eksekusi program yang sama
   menghasilkan scan identik; nilai hash builtin tidak diassert.
5. Kunci batas: `Int64` minimum, `UInt64` maksimum, `Bool`, `Char`
   non-ASCII, `String` kosong, `String` Unicode, dan `String`
   mengandung NUL sebagai kunci berbeda yang semuanya ketemu lagi.

### Equality manual beda struktural dan derive

6. `Equal` per `id` saja (tag diabaikan), hash per `id`: insert
   duplikat beda tag ditolak Set (`false`, tag tersimpan yang
   pertama) dan Map mempertahankan kunci pertama sambil
   mengembalikan value lama; argumen kunci baru di-drop tepat sekali.
7. Wrapper teks dengan `Equal`/`Hash` case-insensitive manual:
   `"A"` lalu `"a"` adalah duplikat, yang pertama dipertahankan.
8. `@derive(Hash, Equal)` shape bersarang (field `String`, field
   shape derive lain, shape generik pada argumen konkret) jalan
   sebagai kunci; derive hanya `Hash` tanpa `Equal` (dan sebaliknya)
   sebagai kunci ditolak bertutor kontrak yang kurang.
9. Derive pada shape berfield `Float64` atau berfield tanpa
   `Hash`/`Equal` ditolak bernama menyebut field-nya; derive pada
   `choice` ditolak staged bernama; derive + manual pasangan
   (tipe, kontrak) yang sama ditolak overlap; manual di modul ketiga
   ditolak orphan.
10. Bound generik: fungsi `with K: Hash` saja yang meng-insert ke
    `Map[K, V]` ditolak di definisi; `with K: Hash, K: Equal` sah dan
    instansiasi pada kunci `Float64` ditolak di pemanggilan.

### Urutan remove/reinsert dan duplikat literal

11. Set insert `a b c`, remove `b`, insert `d`, insert ulang `b`:
    scan `a c d b`. Map padanannya sama, dan insert duplikat di
    tengah tidak memindah posisi. Remove kunci tak ada:
    `false`/`None`, urutan dan `len` tidak berubah. Remove semua
    lalu insert lagi: urutan mulai segar dari insertion baru.
12. `set(1, 2, 1, 3, 2)`: `len` 3, scan `1 2 3`.
    `map{1: 10, 2: 20, 1: 30}`: `len` 2, scan `(1, 30)` lalu
    `(2, 20)`. `set()`/`map{}` berkonteks tipe: `len` 0,
    `is_empty` true, `pop`/`get`/`remove` padanannya `None`/`false`.
    Literal kosong tanpa konteks ditolak bertutor anotasi; literal
    heterogen ditolak.
13. Queue interleaved: push 1, push 2, pop (=1), push 3, scan
    `2 3`, pop pop pop (=2, 3, `None`), pop lagi `None`, push 4,
    scan `4` — FIFO tidak rusak oleh drain dan isi ulang.

### Drop tepat sekali

14. Elemen owned (`String`, `Vec[String]`, shape berfield `String`,
    kunci shape derive berfield `String`): duplikat insert Set,
    argumen kunci duplikat Map, duplikat literal Set/Map (termasuk
    value lama Map literal), remove, dan drop kontainer semuanya
    bersih sanitizer tanpa double-free/leak; value lama insert Map
    dan value hasil `remove`/`pop` tetap hidup dan bisa dipakai
    sesudah kontainernya di-drop.
15. Kontainer bersarang dan tersimpan: `Map[String, Vec[String]]`,
    Set/Map/Queue di field shape, di `Maybe`, dan sebagai elemen
    `Vec`; early `return`/`stop`/`skip` di dalam scan; kontainer
    di-move di satu cabang `if`/`pick` — drop tepat sekali di semua
    jalur, bersih sanitizer.
16. Urutan drop terbalik scan tidak teramati dari program tanpa
    destructor pengguna: probe-nya adalah glue/MIR drop per elemen
    urutan terbalik plus sanitizer bersih, bukan assert output —
    jangan mengarang side effect untuk membuktikannya.

### Borrow scan/get

17. Pinjaman `get` yang hidup memblokir `insert`/`remove` Map yang
    sama; sesudah pemakaian terakhir pinjaman, insert sah lagi
    (dataflow, bukan leksikal semata). `contains` di bawah pinjaman
    `get` yang hidup sah (sama-sama baca).
18. Di dalam `scan` Set/Map/Queue: `insert`/`remove`/`push`/
    `try_push`/`pop` atas kontainer yang sama ditolak; scan bersarang
    baca-baca atas kontainer yang sama sah; mutasi kontainer lain sah.
19. Hasil `get` disimpan lalu owner di-move/di-reassign ditolak;
    `Maybe[ref V]` hasil `get` atas parameter `ref Map` boleh
    di-return, atas Map lokal ditolak; `entry.0`/`entry.1` di-assign
    ditolak (kunci tersimpan tidak bisa diubah); `entry` di-move
    keluar dari scan ditolak.

### OOM

20. Fault injection kegagalan alokasi pada: konstruksi literal
    Set/Map besar, insert Set/Map yang menumbuhkan storage, dan
    `Queue.push` — abort deterministik bernama, tanpa double-drop
    elemen owned yang sudah tersimpan (sanitizer pada jalur abort
    sejauh harness mendukung).
21. `Queue.try_push` saat alokasi gagal: `Some(value)` kembali,
    antrean tidak berubah (`len` dan scan sama), value yang kembali
    bisa dipakai/di-drop tepat sekali.
22. Pin yang harus diputuskan maintainer sebelum probe diassert:
    insert duplikat Set/Map saat storage penuh — apakah wajib sukses
    tanpa alokasi (`false`/`Some(value_lama)`) atau boleh abort
    seperti insert biasa; `contains`/`get`/`remove` tidak boleh
    mengalokasi. Sampai dipin, probe ini mencatat perilaku aktual,
    bukan mengassert salah satu.

### Kunci terlarang dan permukaan tertutup

23. `Set[Float64]`, `Map[Float32, V]`, literal `set(1.5)` berkonteks
    `Set[Float64]`: ditolak di check bertutor kunci integer/teks atau
    bungkus bit pattern. Shape kunci tanpa derive/manual ditolak
    menyebut kontrak yang kurang dan tutor `@derive(Hash, Equal)`.
    `Vec[Int32]`/`Set[Int32]` sebagai kunci, kunci `Str`, elemen
    borrowed (`Span`), dan elemen `Unit` ditolak/staged bernama
    masing-masing dengan sebabnya sendiri.
24. Permukaan tertutup ditolak bernama bertutor bentuk sah:
    `map[k]`, `k in map`, `get_mut`, `capacity`/`clear`/`truncate`,
    `Queue.new()`, literal Queue, `Set.new()`/`Map.from(...)`,
    `Show`/interpolasi f-string
    Set/Map/Queue; method tak dikenal adalah error umum yang sama
    seperti kontainer lain, tanpa nama lama dikhususkan.
25. Must-use: hasil `insert` Map, `get`, `remove` Map, `pop`, dan
    `try_push` yang dibuang sebagai statement ditolak; hasil
    `insert` Set (`Bool`) yang dibuang mengikuti aturan `Bool` biasa
    — pin perilakunya di fixture, jangan diam-diam must-use khusus.
26. Lintas modul: `share shape` ber-`@derive(Hash, Equal)` diimpor
    jadi kunci jalan; implementasi manual dari modul pendefinisi
    menyeberang bersama shape/kontraknya; shape bernama sama dari
    modul lain adalah tipe kunci berbeda dan tidak tercampur.

## Gate integrasi (24 Des 2026)

Empat parallel work (frontend Hash/Equal+derive, backend storage
native, Queue+scan/borrow, docs) digabung maintainer; celah yang
ditemukan dan ditutup saat integrasi: `Queue.try_push` belum ada
(ditambah cermin Vec di sema/MIR/admission/builder), layout
frontend Set/Map/Queue masih handle opak 8 byte sehingga field
shape ditolak admission (disamakan buffer 24 byte), `scan`
Set/Map/Queue belum diadmission backend (ditambah, item wajib
`ref T`/`ref (K, V)`, indeks kontainer ini tetap ditolak), fixture
borrow `Map.get` slice queue cacat (ditulis ulang, `CAT0202` terbukti),
contoh bound PRD `with K: Hash, K: Equal` salah ditolak doc-checker
G4 (checker kini mengenal parameter generik di klausa bound), dan
pesan abort OOM bersama diganti `fatal: collection allocation
failed.` (sebelumnya menyebut Vec untuk semua kontainer buffer).

Bukti yang dijalankan maintainer pada tree integrasi:
`revise_set_map_queue_native.cat` exact debug+release identik
(73 baris: collision Hash konstan manual, Equal beda struktural,
duplikat literal/insert, remove/reinsert urutan, scan Set/Map/Queue,
derive Hash/Equal, String owned, field shape Bag, `try_push`);
program semantik `revise_smq_set_map_queue.cat` jalan native;
probe adversarial terpisah (Token collision + remove/reinsert +
Map duplikat + Queue try_push/scan/pop) exact debug+release;
fault-injection OOM 15 eksekusi exact (Queue `try_push` owned
mengembalikan elemen tepat sekali terhitung alloc/free report dan
antrean tak berubah; Set/Map insert dan Queue/Vec push abort
bernama); frontend counted cases dan fuzz gate dari run_all
(1103 counted, 628 fuzz) sebelum run_all berhenti di kegagalan
linker `No space left on device` pada tmpfs `/tmp` (bukan kegagalan
tes; tmp dibersihkan dan gate diulang sesudahnya — hasil akhir di
laporan PR). Ledger lima atom naik `[diterima compiler]`
(101/284/124), lampiran sintaks 121/6/62/2 dari 191.

Batas jujur: pencarian hash-terfilter linear atas urutan insertion
(bukan tabel hash terbuka; kinerja set kunci besar belum
dibenchmark dan `pop` Queue menggeser O(n)); `Show` Set/Map/Queue,
`get_mut`, indeks, `in`, capacity/clear/reserve, literal Queue,
derive Hash/Equal `choice`, dan lookup kunci String lewat `Str`
tetap ditolak bernama/belum diputuskan; invariant manual
equal⇒hash sama tidak dibuktikan compiler.
