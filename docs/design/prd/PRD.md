# C@ — Paket Solusi untuk Seluruh Temuan Proposal PRD

**Dasar:** `Proposal_PRD___Sintaks_C__yang_Janggal...md` (15 temuan, 19 keputusan terbuka), `cat-language-design-summary_all.md`, dan `cat-language-design-summary.md`. **Slogan acuan:** Fast, Safe, Simple (PRD utama baris 3–4). **Status:** REVISI FINAL. Memuat keputusan terbaru: koleksi `vec[]`/`set()`/`map{}`, dataflow borrow checking, `super` dipertahankan, kebijakan release, aturan huruf kecil, dan `rewrite` di v1.x.

**Slogan (keputusan desain teratifikasi): Fast, Safe, Simple.** Fast = secepat kilat dikompilasi native ke mesin. Safe = memory safety lewat ownership. Simple = hanya satu cara best practice untuk melakukan sesuatu. Kriteria desain yang mengikat: fitur yang memberi dua cara untuk hal yang sama ditolak atau digabung ke cara yang sudah ada.

**Ratifikasi desain — 11 Oktober 2026:** seluruh keputusan diratifikasi secara eksplisit pada tabel ringkasan, termasuk entri yang saat dokumen disusun bertanda 🟦. Simbol 🟦 hanya merekam status penyusunan saat itu, bukan isu terbuka saat ini. Ratifikasi ini tidak mengubah substansi desain maupun batas versi dan staging pada roadmap.

**Cara membaca**

- **Status G2 kanonik:** lihat [inventaris fitur atomik](../FEATURE-STATUS.md). Setiap irisan yang dapat diuji mandiri memiliki tepat satu label di sana; heading gabungan bukan unit penerimaan. Bukti implementasi dan status doc-test dicatat terpisah. Penerimaan compiler tidak berarti bebas bug atau layak produksi.
- **Kewenangan desain:** reasoning, brainstorming, dan usulan perbaikan proaktif diperbolehkan. Keputusan yang telah diratifikasi dan PRD tetap otoritatif; usulan baru wajib jelas sebagai usulan, dan perubahan semantik material membutuhkan ratifikasi desain sebelum implementasi.
- ✅ = sudah diputuskan dalam keputusan desain teratifikasi.
- 🟦 = status usulan saat dokumen disusun; keputusan tersebut kini telah diratifikasi sebagaimana catatan di atas. Simbol ini bukan status implementasi.
- Label fence menunjukkan dukungan compiler saat ini, bukan status persetujuan desain: `cat proposal` berarti contoh sintaks belum didukung; status keputusan dan staging versi tetap ditentukan oleh teks bagian dan roadmap.
- Nama file/baris compiler dikutip dari proposal; bagian "cara kerja" menjelaskan desain dan bukan bukti implementasi.
- Contoh diagnostik adalah **target** pesan error, bukan output compiler asli.

- `[sudah]`, `[parsial]`, dan keterangan acceptance dalam teks lama adalah metadata historis batas implementasi, bukan label G2 tambahan. Untuk status terkini gunakan irisan, bukti, dan sisa pada ledger; catatan historis tidak dihapus atau dianggap ratifikasi baru.
- Frasa historis seperti "keputusan terbuka", "rumusan PRD yang diusulkan", dan "PRD lama belum diubah" merekam konteks penyusunan. Untuk keputusan yang tercakup ratifikasi 11 Oktober, frasa itu tidak membuka kembali keputusan; staging dan proposal roadmap yang sungguh belum diratifikasi tetap terpisah.

---

## 0. Pengaman lintas masalah (menutup risiko di semua bagian)

Ringkas: Doc-test, pemisahan keputusan dari implementasi, tes negatif, tabel normatif, daftar keputusan tertunda, dan milestone bertahap menjadi pengaman lintas bagian.

Enam mekanisme ini dipakai berulang. Karena itu risiko tiap bagian di bawah bisa dibilang kecil.

1. **Doc-test.** Fence `cat` wajib lolos `claw check`; `cat error: ...` wajib ditolak dengan diagnostik yang dicantumkan. Fence `cat proposal` dan `text` dilewati serta dihitung secara eksplisit; fence tanpa label atau dengan label tak dikenal menggagalkan gerbang.
2. **Status keputusan dan implementasi terpisah.** Tag doc-test tidak menyatakan bahwa fitur sudah selesai; dukungan compiler dan staging versi harus dibaca dari milestone serta bukti implementasi.
3. **Tes negatif.** Selain program yang harus lolos, ada daftar program yang **harus ditolak** beserta pesan errornya. Untuk slogan Safe, inilah buktinya.
4. **Tabel sebagai satu-satunya sumber kebenaran.** Presedensi operator dan grammar pattern ditulis sebagai tabel, dan parser dibangun dari tabel itu (bukan sebaliknya).
5. **Daftar keputusan tertunda.** Setiap hal yang ditunda punya tiga kolom: keputusan sementara, versi target, dan syarat selesai.
6. **Milestone bertahap** (bagian 18). Fitur besar dipecah supaya tidak ada satu perubahan raksasa yang berisiko.

---

## Ringkasan: 19 keputusan terbuka dan jawabannya

Ringkas: Tabel ini merangkum jawaban atas 19 keputusan proposal beserta keputusan tambahan tentang penulisan huruf, import super, dan mode release.

| # | Pertanyaan proposal | Jawaban | Status |
| --- | --- | --- | --- |
| 1 | Bentuk konstruksi shape | `Point { x: 1 }` hanya di modul pendefinisi; dari luar `Point.new(...)` | ✅ |
| 2 | Named arguments fungsi | Tidak ada; argumen posisional | ✅ |
| 3 | Literal koleksi | `[a]` Array, `vec[a]`, `set(a)`, `map{k: v}`; tanpa `.new/.from` | ✅ |
| 4 | Panjang `Array` | `Array[T, N]`, N konstanta saat kompilasi | 🟦 |
| 5 | Operator wajib | Semua yang ada di PRD, dalam 4 grup bertahap; satu tabel presedensi | 🟦 |
| 6 | `if`/`pick` sebagai expression | Ya; `else` wajib; `else if` langsung | 🟦 |
| 7 | Seberapa jauh pattern `pick` | Pattern penuh (varian, `_`, tuple, bersarang), bertahap | 🟦 |
| 8 | Casing varian | Case-sensitive; varian buatan pengguna huruf kecil; `Ok/Fail/Some/None` kapital | ✅ |
| 9 | Bentuk `try` | Hanya sebagai initializer `val`; error type harus identik | 🟦 |
| 10 | Tuple | Satu paket utuh: tipe, literal, `.0`, destructuring, pattern | 🟦 |
| 11 | Range | `Range[T]`, `..` eksklusif, `..=` inklusif, dipakai seragam | 🟦 |
| 12 | `scan item, i` | Ya; `i: USize`, mulai dari 0 | 🟦 |
| 13 | `var x: T` tanpa nilai | Tidak otomatis nol; wajib diisi sebelum dibaca | 🟦 |
| 14 | Klaim lifetime | Borrow check berbasis dataflow + elision + `ref[s]` saat ambigu; `ref mut[s]` ditolak di v1 | ✅ |
| 15 | `with` pada generics dan locality | Pertahankan `with`; aturan orphan | 🟦 |
| 16 | `slice` | Indexing dengan range sebagai satu-satunya bentuk publik | 🟦 |
| 17 | Literal numerik/Char/string/doc | Semua masuk v1, dengan aturan lexer yang tegas | 🟦 |
| 18 | `foreign c`, `rewrite`, annotation | `foreign c` dan annotation bawaan masuk v1; `rewrite` ke v1.x | ✅ |
| 19 | Dua PRD | Satu PRD otoritatif; ringkasan dibuat otomatis | 🟦 |
| + | Penulisan huruf | Kapital hanya untuk nama tipe (+ `Ok/Fail/Some/None`); sisanya huruf kecil | ✅ |
| + | `import super` | Dipertahankan untuk file di folder yang sama | ✅ |
| + | Mode release | Overflow `Int*` membungkus tanpa cek; cek batas indeks tetap; `noalias` | ✅ |

---

**Catatan 19 Des 2026:** baris "Mode release" pada tabel di atas superseded oleh §22 butir 13 (overflow panic di semua mode termasuk release; cek batas dan cek overflow dipertahankan di release). Keputusan final 19 Des 2026 lengkap ada di §22 dan menang atas teks lama yang bertentangan.

---

## 1. Konstruksi shape dan named arguments ✅

Ringkas: Argumen fungsi tetap posisional; literal shape hanya sah di modul pendefinisi, sedangkan pemanggil luar memakai konstruktor, dengan @constructor sebagai syarat v1.

**Aturan**

- Argumen fungsi selalu posisional. Tidak ada label.
- Literal shape `Point { x: 1, y: 2 }` hanya sah di modul tempat shape didefinisikan, termasuk `view shape` (keputusan desain teratifikasi 22 Des 2026: literal view lintas modul ditolak outright, tanpa pengecualian).
- Dari luar modul, satu-satunya cara adalah `Point.new(...)` untuk shape biasa, atau `share fn` factory dari modul pendefinisi untuk `view shape` yang belum punya `@constructor`.
- `new` otomatis lewat `@constructor` wajib ada sebelum rilis v1 (bagian 15).

```cat proposal
shape Config {
    share host: String
    share port: Int32
}

implements Config {
    share fn new(host: Str, port: Int32) -> Result[Config, String] {
        if port < 1 or port > 65535 { return Fail("port tidak valid".to_string()) }
        return Ok(Config { host: host.to_string(), port: port })
    }
}

// modul lain
val c = try Config.new("a", 80) else err { return Fail(err) }
```

**Cara kerja compiler:** parser menerima literal hanya sebagai `Nama { field: expr }` (sudah ada). Pemeriksaan di sema: semua field terisi, tidak ada field ganda, tipe cocok, dan **modul pemanggil sama dengan modul definisi shape**. LLVM: literal menjadi `alloca` lalu `store` per field, atau `insertvalue` untuk nilai kecil.

**Diagnostik target**

```text
error: shape 'Config' tidak boleh dibuat dengan literal di luar modulnya
 --> src/main.cat:4:11
  = bantuan: gunakan Config.new(...)
```

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Boilerplate `new` di v0.x | Dicatat sebagai utang; `@constructor` adalah syarat v1 (bagian 15) |
| Fungsi dengan banyak parameter sulit dibaca tanpa label | (a) lint peringatan jika parameter > 4; (b) language server menampilkan nama parameter sebagai inlay hint; (c) tipe berbeda untuk nilai berbeda, misalnya `Port` bukan `Int32` |
| Idiom "struct opsi" terhalang aturan literal | Dicatat di daftar tertunda: bila (a)–(c) tidak cukup, pertimbangkan modifier `open shape` untuk shape data murni (semua field `share`, tanpa invariant) |
| Contoh PRD lama (`Buffer(data: ...)`, `Circle(x: ...)`, `Vector2(...)`, `Config(host: ...)`, dan `Node(data: 1, next: None)` di bagian Arena) | Arah migrasi ke `Tipe.new(...)`; cuplikan pengganti parsial ada di [GLOBAL-EXAMPLES.md](../GLOBAL-EXAMPLES.md). Validator leksikal bukan bukti migrasi penuh atau acceptance compiler |

---

## 2. Literal koleksi dan panjang `Array` ✅

Ringkas: Array bertipe panjang tetap dan koleksi memakai literal vec, set, serta map; literal kosong memerlukan konteks tipe dan panjang generik tahap awal harus literal.

**Aturan**

- **Tipe** (huruf kapital): `Array[T, N]` (panjang tetap, N bagian dari tipe), `Span[T]` (view tanpa kepemilikan), `Vec[T]`, `Set[T]`, `Map[K, V]`, `Queue[T]`.
- **Literal** (huruf kecil):

| Literal | Tipe |
| --- | --- |
| `[1, 2, 3]` | `Array[Int32, 3]` |
| `vec[1, 2, 3]` | `Vec[Int32]` |
| `set(1, 2, 3)` | `Set[Int32]` |
| `map{1: 10, 2: 20}` | `Map[Int32, Int32]` |

- `vec`, `set`, `map` adalah kata cadangan, jadi `vec[`, `set(`, `map{` selalu dibaca sebagai literal dan tidak bentrok dengan indexing, pemanggilan fungsi, atau literal shape.
- Literal kosong (`vec[]`, `set()`, `map{}`) butuh tipe yang bisa dikenali dari anotasi, parameter, atau tipe return.
- Vec/Set/Map tidak punya nama konstruktor `new`/`from`: konstruksi lewat literal di atas, atau kosong lewat kontrak `Default` (`Vec[T].default()`/`Set[T].default()`/`Map[K, V].default()`). `Queue` dibangun kosong lewat `Queue[T].default()` lalu `push`; literal `Queue` staged dan ditolak bernama dengan tutor bentuk itu, dan `Queue.new()` bukan bentuk Cat (keputusan desain teratifikasi 24 Des 2026, bagian akhir dokumen).

```cat proposal
val a = [1, 2, 3]                       // Array[Int32, 3]
val v = vec[1, 2, 3]                    // Vec[Int32]
val s = set(10, 20)                       // Set[Int32]
val m = map{1: 10, 2: 20}                 // Map[Int32, Int32]
val e: Vec[Int32] = vec[]               // kosong: tipe dari anotasi
val first = v[0]                        // indexing: ada operan kiri
```

**Cara kerja compiler**

- Lexer: `vec`, `set`, `map` menjadi keyword. Parser: `vec [ ... ]`, `set ( ... )`, `map { k : v, ... }`.
- Sema: semua elemen satu tipe; kunci `map` dan elemen `set` harus punya kontrak `Hash` dan `Equal` (keputusan desain teratifikasi 24 Des 2026, bagian akhir dokumen); literal `Array` meng-infer panjang dari jumlah elemen.
- Argumen tipe boleh berupa literal integer (`Array[UInt8, 4]`).
- LLVM: `Array` menjadi `[N x T]`. `Vec` mengalokasikan heap sekali sebesar jumlah elemen lalu membentuk `{ ptr, len, cap }`.

**Pertumbuhan `Vec`: `push`/`try_push`/`pop` (diratifikasi desain, 19 Des 2026)**

- `push(value: T)` pada receiver `ref mut`, tanpa nilai return. Bila alokasi gagal, program abort, sama seperti `Arena.alloc` dan konstruksi `vec[...]`.
- `try_push(value: T) -> Maybe[T]` pada receiver `ref mut`: `None` berarti elemen tersimpan; `Some(value)` berarti alokasi gagal dan elemen dikembalikan ke pemanggil, `Vec` tidak berubah. Hasilnya must-use.
- `pop() -> Maybe[T]` pada receiver `ref mut`: `Some(value)` memindahkan elemen terakhir keluar ke pemanggil; `None` berarti `Vec` kosong dan tidak pernah panic. Hasilnya must-use.
- Pertumbuhan geometrik: kapasitas 0 menjadi 4, selain itu kapasitas digandakan. `capacity()` boleh diamati, tetapi angka persisnya bukan kontrak program; yang dijamin hanya `capacity() >= len()`.
- Elemen yang di-`pop` berpindah keluar dan tidak di-drop di dalam `Vec`. Elemen yang tersisa di-drop tepat sekali dalam urutan terbalik saat `Vec` di-drop. Implementasi (21 Des 2026): elemen owned ter-lowering native dengan drop glue ter-outline (rekursi `Node { kids: Vec[Node] }` lewat panggilan glue); elemen plain scalar dan `Id[T]` tanpa drop glue per elemen.
- `Span` yang masih hidup memblokir `push`/`try_push`/`pop` lewat aturan borrow biasa (receiver `ref mut` eksklusif), termasuk span hasil reborrow dari `ref mut` yang sama, karena pertumbuhan bisa realokasi buffer.
- `truncate`/`clear`/`reserve`/`shrink_to_fit` tetap staged dan ditolak bernama dengan hint sampai kebutuhan nyata meratifikasinya; satu cara best practice saja (Fast, Safe, Simple).

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| `vec`/`set`/`map` tidak bisa jadi nama variabel | Pesan error jelas ("kata cadangan"); daftar keyword tertulis di PRD |
| Literal kosong ambigu | Error yang menyarankan anotasi tipe |
| Const generics besar | Tahap 1 hanya N literal; fungsi yang menerima panjang berapa pun memakai `Span[T]` |
| Cek batas indeks dinamis | Dibuang optimizer bila terbukti aman; `scan` tidak butuh cek |

---

**Diperbarui 19 Des 2026 (§22 butir 5):** tipe elemen `Array[T, N]`/`Vec[T]`/`Set[T]`/`Map[K, V]`/`Arena[T]` bebas termasuk tipe dengan drop, indeks berarti pinjam, dan mengambil elemen keluar memakai `replace`. Keadaan implementasi: `Array`/`Vec`/`Span` elemen bebas ter-lowering native bila tipe elemen ter-resolve native; storage `Set`/`Map`/`Queue` semantiknya diputuskan 24 Des 2026 (bagian akhir dokumen) dan diterima native pada gate integrasi hari yang sama. Posisi `Unit` di ketiganya diputuskan 24 Des 2026: `Unit` punya `Hash`+`Equal` builtin (hash konstanta tetap, equality selalu `true`), jadi `Set[Unit]`/`Map[Unit, V]` sah di samping `Queue[Unit]`/value `Map[K, Unit]` yang native (bagian akhir dokumen).

## 3. `if` dan `pick` sebagai expression 🟦

Ringkas: if dan pick dapat menghasilkan nilai dengan else, tipe cabang seragam, dan pick exhaustive, sementara implementasinya bertahap bersama Never dan operator.

**Aturan**

- Boleh jadi nilai di posisi: initializer, argumen, operan, operan `return`, dan ekor blok.
- `if` sebagai nilai wajib punya `else`. `else if` ditulis langsung.
- Tipe semua cabang harus sama. Cabang yang berakhir `return` atau defect bertipe `Never` (tipe "tidak pernah kembali"), cocok dengan tipe apa pun.
- `pick` sebagai nilai wajib exhaustive (sudah dicek sema).

```cat proposal
fn abs(x: Int32) -> Int32 {
    if x < 0 { -x } else { x }
}

val label = if ok { "a" } else if warn { "b" } else { "c" }

val code = pick res {
    Ok(v)   { v }
    Fail(_) { return 1 }        // cabang bertipe Never
}
```

**Cara kerja compiler:** AST mendapat node `IfExpr` dan `PickExpr`. Sema menyatukan tipe cabang. LLVM: tiap cabang `br` ke blok gabungan yang memakai instruksi `phi` (memilih nilai sesuai cabang asal).

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Ambiguitas statement vs expression di akhir blok | Satu aturan: konstruksi terakhir di blok yang tipe harapannya bukan `Unit` adalah nilai; selain itu statement. Diuji kedua arah |
| `if` tanpa `else` dipakai sebagai nilai | Error khusus: "`if` sebagai nilai butuh `else`" |
| Bergantung pada unary minus | Dikerjakan bersama grup operator A (bagian 6) |

---

## 4. Aturan huruf dan grammar pattern `pick` ✅

Ringkas: Nama mengikuti aturan casing yang ketat dan pattern pick membedakan tag dari binding berdasarkan tipe, dengan exhaustiveness serta tuple dan nesting bertahap.

**Aturan huruf**

| Kategori | Huruf | Contoh |
| --- | --- | --- |
| Nama tipe buatan pengguna: shape, choice, contract | Kapital di awal | `Point`, `Shape` |
| Nama tipe/kontrak builtin dari daftar tertutup di bawah | Bebas kapital; pencocokan ASCII case-insensitive, satu identitas | `int32`, `Int32`, `INT32`, `vec[int32]`, `result[int32, string]` |
| Konstruktor tipe generic buatan pengguna | Kapital di awal | `Box`, `Pair` |
| Varian `Result` dan `Maybe` | Kapital (pengecualian tertutup) | `Ok`, `Fail`, `Some`, `None` |
| Varian choice buatan pengguna | huruf kecil | `circle`, `rect`, `none` |
| Lainnya: variabel, fungsi, field, modul | huruf kecil | `count`, `read_file` |

Daftar builtin yang case-insensitive (keputusan desain teratifikasi 23 Des 2026, memperluas aturan scalar 16 Okt 2026): scalar `Bool`, `Char`, `Unit`, `Int8`/`Int16`/`Int32`/`Int64`/`Int128`, `UInt8`/`UInt16`/`UInt32`/`UInt64`/`UInt128`, `USize`, `Float32`/`Float64`/`Float128`; teks `Str`/`String`; kontainer `Vec`, `Array`, `Span`, `Set`, `Map`, `Queue`, `Result`, `Maybe`, `Range`; `Arena`, `Pool`, `Id`, `Anchor`, `ArenaError`; kontrak builtin `Show`, `Default`, `Send`, `Sync`, `Hash`, `Equal` (dua terakhir keputusan desain teratifikasi 24 Des 2026); serta alias `Int`, `UInt`, dan `Float`. Pencocokan hanya melipat ASCII `A`–`Z` di posisi tipe (anotasi, parameter, return, field, payload, argumen tipe, bound, `@derive`, `implements`, cast, `to[T]`, head associated seperti `arena[int32].new()` dan `string.from(...)`); ejaan internal tetap canonical PascalCase, dengan alias `Int` → `Int64`, `UInt` → `UInt64`, dan `Float` → `Float64`. `claw fmt` menulis nama builtin dalam bentuk kecil (`int32`, `vec[int32]`, `show`). Ini tidak mengubah case sensitivity nama tipe buatan pengguna, parameter generic, varian, field, fungsi, maupun identifier lain, dan aturan import kapital tidak berubah. Variabel/fungsi yang namanya sama dengan ejaan kecil builtin (`string`, `result`, `show`) tetap sah dan menaungi head associated di scope-nya.

Compiler tetap memaksakan kapital di awal untuk deklarasi nama tipe dan huruf kecil di awal untuk kategori nama lain; pelanggaran adalah error dengan saran perbaikan. Pengecualian huruf kapital untuk varian tetap terbatas pada `Ok`, `Fail`, `Some`, dan `None`. Di luar daftar builtin tertutup di atas, penulisan nama tetap case-sensitive.

**Grammar pattern**

```text
Pattern := _                     // buang nilai, tidak pernah mengikat nama
         | nama                  // binding (hanya di posisi non-choice)
         | tag                   // varian tanpa data
         | tag(Pattern, ...)     // varian dengan data
         | (Pattern, ...)        // tuple
```

**Membedakan tag dari binding (berdasarkan tipe)**

- Di posisi bertipe `choice`, sebuah nama **harus** varian dari tipe itu. Bukan varian = error: "`nome` bukan varian dari `Shape`; untuk tangkap-semua pakai `_`". Tidak ada fallback diam-diam menjadi binding.
- Di posisi bertipe lain (angka, string, tuple, dst.), nama huruf kecil adalah binding.
- `_` sebagai cabang sendiri berarti tangkap-semua: wajib terakhir dan membuat `pick` exhaustive. Cabang yang tak terjangkau memberi peringatan.

```cat proposal
choice Shape { circle(Float64), rect(Float64, Float64), none }

val area = pick s {
    circle(r)   { 3.14 * r * r }      // 'circle' varian, 'r' binding (Float64)
    rect(w, h)  { w * h }
    none        { 0.0 }
}

pick result {
    Ok(v)    { use(v) }
    Fail(_)  { return 1 }
}
```

Karena tidak ada fallback ke binding, menambah varian baru ke sebuah `choice` tidak pernah mengubah arti pola lama secara diam-diam.

Payload `choice` hanya **posisional** (keputusan desain final teratifikasi, 19 Des 2026): deklarasi `circle(Float64)`, pattern `circle(r)`, konstruksi `circle(1.0)`. Payload bernama di ketiga posisi itu ditolak; butuh nama field, bungkus dalam shape, contoh `circle(Circle)`. `value is variant` menguji varian `choice` dan menghasilkan `Bool` tanpa mengikat payload dan tanpa mengonsumsi nilai; pengikatan nilai memakai `pick`.

**Cara kerja compiler:** parser Pattern rekursif; sema menentukan tipe tiap posisi lalu memutuskan tag atau binding. Exhaustiveness dihitung dengan algoritma matriks pola (memecah per varian sampai semua kasus tercakup). Pencarian varian case-insensitive di `choice_utils.cpp` dihapus. Tahap A: `tag`, `tag(a, b)`, `_`. Tahap B: tuple dan bersarang (setelah bagian 8).

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Fixture lama (`ok/FAIL`, `oK`) menjadi error | Diperbarui di PR yang sama; CI memastikan |
| Salah ketik nama varian | Error (bukan binding diam-diam) |
| Exhaustiveness bersarang rawan salah | Tes properti: bangkitkan tipe `choice` acak, bandingkan dengan enumerasi brute-force |

---

**Ditegaskan 19 Des 2026 (§22 butir 8):** payload `choice` hanya posisional seperti contoh di atas; payload bernama bukan bentuk final, dan kebutuhan nama field memakai shape pembungkus. Parser sudah hanya menerima payload posisional dan menolak bentuk bernama dengan hint shape pembungkus (poin 8 terimplementasi).

## 5. Bentuk `try` [parsial — menunggu acceptance]

Ringkas: try dibatasi sebagai initializer val pada Result, dengan shorthand yang mensyaratkan error identik dan form penuh yang berakhir Never; implementasi tetap parsial menunggu acceptance.

**Aturan**

- `try` hanya sebagai initializer `val`: `val x = try <ekspresi bertipe Result>`.
- Shorthand (tanpa `else`): error type `E` harus **identik** dengan error type fungsi pemanggil.
- Form penuh `else err { ... }`: blok wajib berakhir bertipe `Never` (`return`, defect, `break`, `continue`).
- `var x = try` tetap ditolak. Tulis `val t = try f()` lalu `var x = t`.
- Satu `try` membuka tepat satu `Result`. Rangkaian `Result` ditulis sebagai beberapa `val ... = try`.

```cat proposal
fn load(p: Str) -> Result[Config, String] {
    val text = try read(p)                         // E = String, identik: shorthand sah
    val cfg  = try parse(text) else err {          // E berbeda: form penuh
        return Fail(err)
    }
    return Ok(cfg)
}
```

**Status implementasi (2026-10-11):** §5 tetap parsial sambil menunggu acceptance gate yang relevan. Repro awal menemukan bahwa `try` tidak mengonsumsi `Result` owned (reuse berujung UAF/double-free) serta shorthand salah membandingkan imported nominal generic type melalui alias. Ownership move dan payload transfer `Ok`/`Fail` kini diterapkan. Metadata nominal pada export catalog dan imported binding sama-sama memakai path source ternormalisasi; regresi menerima alias untuk tipe sama, menolak generic mismatch, dan membedakan dua module dengan basename sama. Clean build, suite penuh disposable, native ASan/LSan, dan fresh independent review atas snapshot terkini semuanya lulus/READY. Status tetap parsial sampai acceptance gate dicatat; jangan menandai §5 selesai lebih awal.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Nilai owned `Result` pada jalur sukses/gagal `try` | Implementasi dan tes source-reuse, MIR/drop, serta native ASan/LSan lulus; independent review READY, acceptance masih menunggu |
| Identitas error type nominal lewat import alias | Alias same-type diterima; generic mismatch dan tipe bernama sama dari file berbeda tetap ditolak; independent review READY, acceptance masih menunggu |
| Konversi error otomatis tidak ada | Tidak ada konversi diam-diam (sesuai Safe). Kontrak `Convert` dicatat di daftar tertunda |

---

## 6. Operator, presedensi, asosiativitas 🟦

Ringkas: Tabel tunggal menetapkan presedensi dan asosiativitas operator dalam empat grup bertahap, dengan overflow panic di semua mode termasuk release (keputusan 19 Des 2026, §22).

**Tabel normatif** (tinggi ke rendah)

| Tingkat | Operator | Asosiativitas |
| --- | --- | --- |
| 1 | postfix: `.`, `()`, `[]`, `!` | kiri |
| 2 | unary: `-`, `not`, `~`, `ref` | kanan |
| 3 | `as` | kiri |
| 4 | `*` `/` `%` | kiri |
| 5 | `+` `-` | kiri |
| 6 | `<<` `>>` | kiri |
| 7 | `&` | kiri |
| 8 | `^` | kiri |
| 9 | `\|` | kiri |
| 10 | `<` `<=` `>` `>=` `==` `!=` `is` `in` | **non-asosiatif** |
| 11 | `and` | kiri |
| 12 | `or` | kiri |
| 13 | `..` `..=` | non-asosiatif |
| 14 | `=` `+=` `-=` `*=` `/=` `%=` dst. | kanan (statement) |

**Keputusan di dalam tabel**

- Bitwise berada **di atas** perbandingan (seperti Rust), supaya `a & b == c` tidak terbaca keliru seperti di C.
- Perbandingan non-asosiatif: `a < b < c` adalah error kompilasi.
- `and`/`or` short-circuit (operan kanan tidak dievaluasi jika hasil sudah pasti).
- `is` hanya menguji varian `choice` dan menghasilkan `Bool` (keputusan desain final teratifikasi, 19 Des 2026, menggantikan arti identitas `ref` sebelumnya); pengikatan payload memakai `pick`.
- Geser (`<<`/`>>`) dengan jumlah bit negatif atau sama/melebihi lebar tipe adalah defect runtime di semua mode; `>>` pada bilangan bertanda adalah geser aritmetik, pada tak bertanda geser logika.
- Compound assignment mengevaluasi sisi kiri **sekali**: `a[f()] += 1` memanggil `f` satu kali.

**Pembagi nol — keputusan 18 Oktober 2026 (otorisasi maintainer)**

Untuk builtin integer signed maupun unsigned, `/` dan `%` dengan pembagi nol menghasilkan **defect runtime deterministik yang tidak dapat dipulihkan**, baik debug maupun release. Aturan yang sama berlaku pada `/=` dan `%=`. Pembagi berupa literal nol, hasil ekspresi konstan, maupun nilai dinamis tidak mendapat kebijakan penolakan kompilasi khusus: bila ekspresi itu sah menurut aturan konteks yang sudah ada dan benar-benar dievaluasi, eksekusi menghentikan proses sebelum operasi pembagian/remainder yang tidak valid. Ekspresi dalam cabang atau operan short-circuit yang tidak dievaluasi tidak menimbulkan defect. Aturan literal-only pada initializer `static` dan pembatasan konteks lain tidak dilonggarkan.

Defect menulis diagnostik pembagi nol ke stderr dan menghentikan proses dengan status nonzero; tidak menghasilkan nilai, tidak melanjutkan eksekusi, dan tidak menjanjikan unwind atau destructor cleanup. Nomor exit/signal bukan kontrak lintas platform. Lowering tidak boleh menyerahkan operand tidak valid kepada LLVM, termasuk pada operasi yang akhirnya tidak dijalankan. Kebijakan ini mempertahankan Safe (tidak ada undefined behavior) dan Simple (satu aturan untuk konstanta/dinamis dan kedua profil), tanpa mengubah sintaks.

Operasi floating-point tetap mengikuti IEEE-754; aturan defect integer ini tidak diterapkan pada float. Overflow signed `MIN / -1` dan `MIN % -1` tetap mengikuti §19: debug defect, release quotient MIN dan remainder 0. Ini bukan perubahan aturan overflow yang sudah diratifikasi.

**Batas penerimaan:** keputusan ini selaras dengan arah implementasi PR #23, tetapi PR tersebut masih terbuka dan belum menjadi bukti penerimaan pada `main`; ledger mencatat pembagi nol sebagai keputusan, bukan penerimaan compiler. Profil target debug dan kepatuhan overflow tetap harus diuji terpisah.

**Bertahap**

| Grup | Isi |
| --- | --- |
| A | `+ - * / %`, unary `-`, `not`, perbandingan, `and`, `or` |
| B | compound assignment |
| C | bitwise (`& \| ^ ~ << >>`), hanya tipe integer |
| D | `as`, `is`, `in`, range |

**Cara kerja compiler:** parser Pratt (parser operator yang mengambil prioritas dari tabel binding-power), dibuat langsung dari tabel di atas. LLVM, **mode debug**: `Int*` memakai `llvm.sadd.with.overflow` (dan padanannya) lalu cabang ke defect, sesuai §19. **Mode release**: `add` biasa yang membungkus (*wrapping*), tanpa cek dan tanpa cabang. `UInt*` selalu membungkus (§23).

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Pekerjaan besar | 4 grup; tiap grup punya tes tabel (input, pohon AST yang diharapkan) |
| Perilaku debug berbeda dari release pada overflow | Aturan tertulis di PRD: debug = defect (menangkap bug saat tes), release = wrap yang terdefinisi dan tidak merusak memori. Untuk kode sensitif ada `checked_*`, `wrapping_*`, `saturating_*`; lint untuk aritmetika `Int*` atas nilai dari input luar |

---

**Superseded sebagian 19 Des 2026 (§22 butir 9 dan 13):** `is` hanya menguji varian `choice` (bukan membandingkan alamat `ref`), dan overflow operator biasa panic di semua mode termasuk release. Pernyataan debug-defect/release-wrapping, `UInt*` selalu membungkus, dan `MIN / -1` membungkus di release pada bagian ini adalah kebijakan lama; cek batas dan cek overflow dipertahankan di release. Keluarga `checked_*`/`wrapping_*`/`saturating_*` adalah pilihan eksplisitnya.

## 7. Range dan `scan item, i` 🟦

Ringkas: Range eksklusif atau inklusif dipakai seragam untuk iterasi, in, dan slicing; scan dapat mengikat indeks USize mulai nol dengan lexer dan batas inklusif yang aman.

**Aturan**

- `a..b` eksklusif di ujung; `a..=b` inklusif. Keduanya bertipe `Range[T]`, `T` integer atau `Char`.
- Satu tipe dipakai untuk iterasi, `in`, dan slicing.
- `scan item, i over xs`: `i` bertipe `USize`, mulai 0, berlaku untuk iterable apa pun.

```cat proposal
scan n over 0..5 { println(n) }               // 0 1 2 3 4
scan n over 0..=255_UInt8 { ... }             // berhenti benar, tanpa overflow
scan item, i over names { println(f"{i}: {item}") }
if x in 10..20 { ... }
```

**Cara kerja compiler**

- Lexer: titik setelah digit dianggap bagian angka **hanya bila diikuti digit**. Jadi `0..10` dilex sebagai `0`, `..`, `10`. Token `..=` ditambahkan.
- Iterasi inklusif: periksa batas sebelum menaikkan penghitung, sehingga `0..=255_UInt8` selesai.
- LLVM: loop dengan `phi` untuk penghitung.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Konflik `0..10` dengan literal float | Aturan lexer di atas + tes: `1.5`, `1..5`, `1.`, `x.0.1` |
| Overflow pada range inklusif | Algoritma "periksa dulu, naikkan kemudian" + tes batas tipe |

---

## 8. Tuple 🟦

Ringkas: Tuple mendukung tipe, literal, proyeksi, destructuring, dan pattern pick; nested binding plain sudah didukung, tetapi owned/view/generic, partial move, dan assignment masih belum.

**Aturan**

- Tipe `(T, U)`, literal `(a, b)`, tuple satu elemen `(a,)`, `()` = `Unit`.
- Akses `t.0`, `t.1`.
- Destructuring `val (a, b) = t` dan pattern tuple di `pick`, memakai `_` dari bagian 4. Nested binding pattern seperti `val ((a, b), c) = t` untuk tuple plain, konkret, non-view/non-owned **[sudah]**. Nested destructuring atas field owned/view/generic, partial moves, dan assignment tetap belum didukung.
- Destructuring **menghabiskan** tuple (milik penuh). Elemen `_` dibebaskan di statement itu juga.

```cat proposal
fn min_max(xs: Span[Int32]) -> (Int32, Int32) { ... }
val (lo, hi) = min_max(data)
val pair = (10, "hello")
println(pair.1)
```

**Cara kerja compiler**

- Parser: `(` expr diikuti koma membentuk tuple; tanpa koma tetap grouping.
- Lexer: setelah `.`, terima integer sebagai proyeksi; `x.0.1` dipecah menjadi dua proyeksi, bukan float `0.1`.
- LLVM: struct anonim `{ i32, ptr }`.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Urutan pembebasan elemen `_` mengejutkan | Satu aturan tertulis + tes memori |
| Tuple tergoda dipakai menggantikan shape | Lint: tuple dengan lebih dari 3 elemen disarankan jadi shape |

---

**Diperbarui 19 Des 2026 (§22 butir 12):** `Unit`/`()` adalah nilai yang boleh disimpan, bukan hanya tipe return; fungsi tanpa tipe kembalian mengembalikan `Unit`. `Unit` tersimpan diterima dan native di semua kontainer (binding/parameter/field/payload/tuple/generik, elemen `Vec`/`Array`/`Span`/`Set`/`Map`/`Queue`, payload `Arena`/`Pool`) dengan `Hash`+`Equal` builtin (keputusan desain teratifikasi 24 Des 2026, bagian akhir dokumen ini); slot dummy satu byte adalah representasi internal, bukan layout bahasa.

## 9. Lifetime: klaim yang akurat dan dataflow ✅

Ringkas: Borrow checking dirumuskan dengan dataflow dan liveness serta elision untuk kasus umum; ref mut bernama ditolak di v1 dan kriteria Safe memakai suite tes negatif.

**Rumusan PRD yang diusulkan** (menggantikan "full inference"):

> C@ tidak memakai anotasi lifetime bergaya `'a`. Compiler memeriksa pinjaman dengan **analisis aliran data (dataflow)**: sebuah pinjaman hidup sampai pemakaian terakhirnya di alur kontrol, bukan sampai akhir blok. Kasus umum disimpulkan otomatis, dan nama scope `[s]` hanya diminta ketika hubungannya ambigu.

**Cara kerja:** per fungsi, compiler membangun graf alur kontrol (CFG), menghitung *liveness* tiap `ref` (analisis mundur: apakah nilainya masih akan dipakai), lalu menandai pinjaman aktif dari pembuatannya sampai pemakaian terakhir. Konflik = pinjaman mutable yang tumpang tindih dengan pinjaman lain, atau pemilik dipindah/diubah selagi pinjaman masih hidup.

**Aturan elision (kasus umum tanpa `[s]`)**

```cat proposal
fn first(xs: ref Span[Int32]) -> ref Int32 { ... }       // satu parameter ref: hasil terikat ke xs

fn pick_longer[s](a: ref[s] Str, b: ref[s] Str) -> ref[s] Str { ... }   // dua parameter ref: wajib nama
```

- `ref mut[s]` **ditolak di v1** dengan pesan yang menjelaskan alasannya. Didaftarkan di daftar tertunda dengan syarat: bukti eksklusivitas peminjaman mutable.
- Ini tidak menghalangi self-hosting: parser dan state mutable cukup dipegang sebagai nilai milik, sedangkan `ref[s]` immutable sudah mendukung view atas sumber.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Dataflow lebih besar dari pemeriksaan per blok | Urutan pengiriman: versi per blok lebih dulu (lebih ketat, tidak pernah meloloskan kode tak aman), lalu dataflow melonggarkannya; melonggarkan tidak merusak kode lama |
| Klaim "Safe" dibaca sebagai bukti matematis | Rumusan diganti dengan **suite tes negatif**: use-after-move, dangling ref, aliasing mutable, baca sebelum init, indeks di luar batas. Kriteria Safe v1 = seluruh suite itu ditolak |
| Aturan elision tidak persis sama dengan sema | Cocokkan dengan `sema.cpp:1960–1979` sebelum PRD ditulis; selisih menjadi bug yang ditutup tes |

---

**Ditegaskan 19 Des 2026 (§22 butir 5):** spesifikasi borrow checker adalah dataflow seperti dirumuskan di sini; pemeriksa leksikal hari ini hanya perancah yang menolak lebih banyak, dan penggantiannya oleh dataflow tidak merusak kode yang lolos leksikal.

## 10. Inisialisasi default 🟦

Ringkas: var boleh dideklarasikan tanpa nilai tetapi wajib diisi sebelum dibaca; aturan ini diterima pada irisan yang diuji, bukan klaim gerbang v1 atau kualitas production-grade.

**Aturan:** `var x: T` boleh tanpa nilai, tetapi dibaca sebelum diisi = error (sudah dilakukan compiler). Klaim "nol otomatis" dihapus dari §24.

**Status sintaks:** aturan inisialisasi pada dua doc-test di bawah dicatat sebagai irisan tersendiri di [ledger G2](../FEATURE-STATUS.md); bukan penerimaan seluruh analisis dataflow atau gerbang v1.

```cat
fn main() -> Int32 {
    var count: Int32            // sah, belum berisi
    count = 0                   // sekarang boleh dibaca
    return count
}
```

```cat error: Use of uninitialized value
fn main() -> Int32 {
    var count: Int32
    return count
}
```

Nilai default eksplisit lewat kontrak `Default` dengan `Tipe.default()` dicatat sebagai item tertunda.

**Risiko → penutup:** hampir nol. Analisis *definite initialization* (memastikan setiap jalur mengisi sebelum membaca) sudah ada dan teruji.

---

**Diperbarui 19 Des 2026 (§22 butir 3):** `Default` bukan lagi item tertunda tanpa bentuk — ia kontrak stdlib biasa dengan `Tipe.default()` dan dapat diturunkan lewat `@derive(Show, Default)`. Belum terimplementasi.

## 11. Literal numerik dan `Char` 🟦

Ringkas: Lexer mendukung pemisah digit, radix, suffix numerik, Char Unicode, escape, dan Float128, dengan pembedaan suffix-versus-pemisah serta pemeriksaan rentang.

**Aturan lexer**

| Bentuk | Aturan |
| --- | --- |
| Desimal | `1_000_000`: `_` di antara digit adalah pemisah |
| Radix | `0xFF`, `0b1010`, `0o755` |
| Suffix tipe | `32767_Int16`, `1.25_Float32`. Suffix numeric dikenali bila seluruh teks setelah `_` cocok secara ASCII case-insensitive dengan nama scalar numeric builtin (`Char`, tipe `Int*`/`UInt*`, `USize`, tipe `Float*`, atau alias `Int`/`UInt`/`Float`); tipe hasil tetap canonical. Selain itu `_` tetap pemisah, dan tail yang bukan digit/separator valid menghasilkan error literal |
| `Char` | Satu Unicode scalar value (U+0000–U+10FFFF tanpa surrogate), bertipe 32-bit; lexer men-decode UTF-8 |
| Escape | `\n \t \r \\ \' \" \0 \u{1F600}` |
| `Float128` | Literal diparse dengan `llvm::APFloat`, tipe LLVM `fp128` |

**Status compiler literal float:** konversi target langsung untuk `Float32`/`Float64`, validasi sebelum lowering, serta materialisasi lokal dan `static` **[sudah]** pada irisan yang diuji. Konversi bersama menerima nilai finite termasuk subnormal dan nol dengan eksponen; overflow serta nilai nonzero yang membulat ke nol ditolak. Literal tanpa konteks tetap default `Float64` setelah inferensi, bukan sebelum konteks operator diperiksa. Ini tidak menambahkan konversi implisit antar-lebar float atau inferensi baru antar-cabang. `Float128` tetap keputusan v0.4 yang **belum diimplementasikan**, bukan dukungan yang dapat disimpulkan dari nama/layout tipe. Lihat [bukti dan batas irisan](../../changelog/2026-10-18-target-direct-float-literals.md); milestone v0.4 belum selesai.

```cat proposal
val big   = 1_000_000
val mask  = 0xFF_UInt8        // suffix: "UInt8" adalah nama tipe
val n     = 0xAB_CD           // pemisah: "CD" bukan nama tipe
val heart = '\u{2764}'
```

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Bentrok `_` pemisah vs suffix, terutama di hex (`F`, `D` adalah digit hex) | Cocokkan seluruh suffix pada daftar tertutup secara ASCII case-insensitive; selain itu validasi digit/separator tetap menurut radix. Tes tabel: `0xFF_fLoAt32` (suffix), `0xFF_F` dan `0xAB_cD` (pemisah hex), `1_iNt8`, `1_0`, serta tail tak dikenal yang tetap error |
| Literal di luar rentang tipe | Error kompilasi: "32768 di luar rentang Int16" |

---

## 12. String, interpolasi, dan komentar dokumen 🟦

Ringkas: Str adalah view borrowed dan String adalah owned move-only dengan konversi eksplisit, batas borrow dan payload koleksi yang ketat; f-string diputuskan tanpa mini-bahasa format dan builder ditunda (§22).

**Aturan**

- **Status implementasi:** Fondasi borrowed `Str`/owned `String` di bawah — [sudah]. F-string/interpolasi dan string builder tetap ditunda.

- `Str`/`str` adalah alias tipe **view UTF-8 borrowed** `{ptr, len}` (konsepnya setara Rust `&str`), bukan string owned. `String`/`string` adalah alias tipe **owned, immutable, move-only** `{ptr, len, cap}`; pada target 64-bit ukurannya 24 byte dengan alignment 8.
- Literal string bertipe `Str` dan menunjuk ke storage statis read-only. Literal tidak mengalokasikan heap dan tidak disalin; tidak ada konversi implisit dari `Str` ke `String`.
- `str.to_string()` membuat salinan byte UTF-8 eksplisit ke storage owned — satu-satunya ejaan `Str` ke `String`. `value.as_str()` menghasilkan view yang hidupnya terikat otomatis ke owner; `value.clone()` adalah salinan owned eksplisit. `String.from` bukan jalur `Str`: ia diperluas ke sumber selain `Str` saja (keputusan desain teratifikasi 23 Des 2026) dan staged bernama sampai sumber non-`Str` pertama diratifikasi.
- **Pasangan konversi (keputusan desain teratifikasi, 23 Des 2026):** `Str` adalah teks borrowed/ref dan `String` teks owned. `as_str()` meminjam tanpa alokasi — pada `String` menghasilkan view owner-nya, pada `Str` pinjaman identitas yang terikat sumber yang sama (`"".as_str()` sah); `to_string()` pada `Str` menyalin byte yang dilihat menjadi `String` owned dengan alokasi (`"".to_string()` sah), bebas dari sumbernya dan di-drop tepat sekali. `String` tidak punya `to_string()` sendiri: salinan owned-nya `clone()`, atau pinjam dulu lewat `value.as_str().to_string()`. `String.from` diperluas ke sumber selain `Str` saja (keputusan desain teratifikasi 23 Des 2026, menyelesaikan konflik tumpang tindih dengan `to_string()`): `String.from(view)` untuk `Str` termasuk literal ditolak bernama `CAT0113` bertutor `view.to_string()`. Belum ada sumber non-`Str` yang diratifikasi — `Char`, byte/`UInt8`, dan `Span[UInt8]` masing-masing butuh semantiknya sendiri (validasi UTF-8 dan bentuk kegagalan), dan salinan `String` sudah punya `clone()` — jadi hari ini `String.from` staged bernama untuk semua sumber dan tidak menerima apa pun diam-diam; sumber non-`Str` pertama yang diratifikasi mengaktifkannya tanpa mengubah ejaan `Str`.
- Move, parameter owned, dan return `String` mentransfer kepemilikan; setiap alokasi owned dibebaskan tepat sekali. `Str` tidak memiliki destructor dan tidak pernah membebaskan storage. OOM pada alokasi `String` menghentikan proses secara deterministik.
- Borrow checker menyimpulkan hubungan view-owner tanpa anotasi lifetime pada source; view yang dapat lolos dari owner lokal atau dipakai setelah owner dipindahkan/diubah ditolak saat kompilasi. View dari owner temporary boleh dipakai langsung sampai akhir full-expression, tetapi tidak boleh disimpan, dikembalikan, atau dilewatkan melalui join nilai `if`; simpan owner `String` pada binding terlebih dahulu. Field pada shape normal tidak boleh menyimpan `Str`; gunakan `String` untuk teks yang harus dimiliki.
- Payload borrowed `Str` ditolak di `Vec`/`Set`/`Map`/`Queue` (elemen borrowed tidak disimpan). Payload owned `String` diterima: `Vec[String]` ter-lowering native dengan element-drop glue (21 Des 2026); storage `Set`/`Map`/`Queue` diterima native pada gate integrasi keputusan desain teratifikasi 24 Des 2026 (bagian akhir dokumen). Choice dan shape dengan payload/field owned `String` didukung bila recursive drop tersedia; `Maybe[ref Str]` adalah carrier terbatas untuk hasil opsional view.
- Jalur string statis tidak menambah alokasi, copy, atau runtime dispatch; hanya konversi owned eksplisit yang mengalokasikan. Error ownership harus menyertakan lokasi sumber, alasan jelas, hint tindakan, serta warna yang mengikuti kebijakan terminal; `NO_COLOR` dan kebijakan no-ANSI Windows tetap dihormati.
- Escape string sama dengan Char. Tidak ada raw string di v1.
- F-string/interpolasi dan string builder **ditunda**: lexer/parser, API builder, serta kontrak konversi teks belum menjadi bagian dari fondasi ini.
- `///` disimpan sebagai data dokumentasi dan dilekatkan ke deklarasi berikutnya. Di item non-`share` hasilnya peringatan. `claw doc` membuat dokumentasi dari item `share`.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Nested `{}` dan kutip di dalam interpolasi | Lexer bermode (mode string ↔ mode expression) + tes: `f"{f"{x}"}"`, `f"{{x}}"` |
| `///` tanpa deklarasi | Peringatan, bukan error |

---

**Superseded sebagian 19 Des 2026 (§22 butir 11 dan 12):** f-string diputuskan bentuknya `f"...{expr}..."` dengan `{{`/`}}` untuk kurung literal, ekspresi wajib berkontrak `Show`, dan tanpa mini-bahasa format `{x:spec}` (revisi eksplisit dari ringkasan chat sebelumnya); penundaan f-string di atas bukan lagi keputusan bentuk. `String` tidak bisa diindeks dengan bilangan. String builder tetap di luar keputusan ini. Irisan frontend f-string terimplementasi; lowering native interpolasi Show bawaan terimplementasi di backend default, interpolasi Show user/derive ditolak bernama di admission.

## 13. Generic contract, `with`, dan lokasi `implements` 🟦

Ringkas: Generic memakai with untuk kontrak, sementara orphan rule membatasi lokasi implements pada modul shape atau kontrak dan menolak duplikasi pasangan tipe-kontrak.

**Aturan**

- Pertahankan kata `with` (sesuai gaya bahasa dan PRD), tanpa menukar ke `:`.

```cat proposal
fn largest[T with Comparable](a: T, b: T) -> T { ... }
fn show_all[K, V](m: ref Map[K, V]) with K: Hash, K: Equal, V: Show { ... }
implements Vector2 with Add[Vector2] { ... }
```

- Parameter tipe := `Nama (with Kontrak (and Kontrak)*)?`. Pembatas jelas karena `with` adalah kata kunci.
- **Aturan lokasi (orphan rule):**
  - `implements Shape { ... }` (metode) harus berada di modul shape.
  - `implements Shape with Kontrak { ... }` harus berada di modul shape **atau** modul kontrak.
  - Di modul ketiga = error. Dua `implements` untuk pasangan (Tipe, Kontrak) yang sama di seluruh program = error.

**Cara kerja compiler:** `parseTypeParameterList` menerima `with`; `parseImplementsDeclaration` menerima tipe lengkap (termasuk argumen generic) setelah `with`. Sema memeriksa aturan orphan memakai graf modul dari keputusan modularitas.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Aturan orphan terlalu ketat | Memang tujuannya: mencegah konflik implementasi di pustaka berbeda. Dua kasus (modul shape, modul kontrak) mencakup hampir seluruh kebutuhan nyata |
| Substitusi tipe generik kompleks | Dibangun bertahap di v0.5; mulai dari satu kontrak per parameter, lalu `and` |

---

**Superseded sebagian 19 Des 2026 (§22 butir 1 dan 2):** kendala generic ditulis sebagai klausa `with` sesudah daftar parameter (`fn print_all[T](items: Span[T]) with T: Show`), bukan di dalam kurung siku (`[T with Comparable]`); `implements` boleh generik dengan kendala, tumpang tindih pasangan (tipe, kontrak) ditolak saat definisi, dan tidak ada specialization. Aturan orphan di atas tetap berlaku; mengimpor `share contract` tidak membuat modul pengimpor menjadi modul kontrak. Contoh `show_all` di atas diperbarui 24 Des 2026: kontrak contoh lama diganti pasangan kontrak builtin `Hash` + `Equal` keputusan desain teratifikasi hari itu (bagian akhir dokumen), ditulis dalam bentuk klausa `with` yang berlaku.

## 14. `slice` 🟦

Ringkas: View range byte Str melalui indexing range dengan pemeriksaan batas dan UTF-8, get menyediakan Maybe; Span koleksi dibuat dengan span(a, b)/try_span(a, b) (§22).

**Aturan**

- Satu bentuk publik: indexing dengan range.

```cat proposal
val part  = text[2..5]            // Str view (pinjaman dari text)
val chunk = data[1..=3]           // Span[Int32]
val safe  = text.get(2..5)        // Maybe[ref Str], tidak defect
```

- Ujung kiri `a`, kanan `b`, wajib `a <= b <= panjang`; melanggar = defect, kecuali lewat `get` yang mengembalikan `Maybe`.
- Unit indeks `Str` = byte, dan kedua ujung harus jatuh di batas karakter UTF-8; kalau tidak, defect.
- Hasil selalu **borrowed `Str` view** yang terikat otomatis ke owner sumbernya. Ingin salinan milik: `part.to_string()`; tidak ada konversi `Str.from` atau `.to_owned()`. Sejak keputusan desain teratifikasi 23 Des 2026 (§12) pinjaman identitas dieja `part.as_str()`, dan `String.from(part)` ditolak bertutor `part.to_string()` karena `String.from` hanya untuk sumber selain `Str` (staged sampai sumber itu diratifikasi).

**Cara kerja compiler:** LLVM menghitung `ptr = base + a` dan `len = b - a` setelah cek batas (GEP + `sub`), lalu membentuk struct view. Sub-view koleksi adalah `span(a, b)`/`try_span(a, b)` dari owner (§22 butir 4), bukan method pada view itu sendiri.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| Defect pada slicing berbahaya untuk input pengguna | `get(...)` mengembalikan `Maybe`, jadi jalur aman tersedia |
| Batas karakter UTF-8 | Cek `(byte & 0xC0) != 0x80` pada kedua ujung; tes dengan string multibyte |

---

**Superseded sebagian 19 Des 2026 (§22 butir 4):** Span atas koleksi dibuat dengan `x.span(a, b)` (panic di luar rentang) atau `x.try_span(a, b)` (`Maybe[Span[T]]`), dengan cek batas semua mode dan borrow dataflow; indexing range untuk menghasilkan `Span` (`data[1..=3]`) bukan lagi bentuk publiknya. View range byte `Str` dan `get(range)` di atas tetap berlaku dan sudah terimplementasi pada irisan yang diuji.

## 15. `foreign c`, annotation, dan `rewrite` 🟦

Ringkas: foreign c dan annotation bawaan menjadi bagian v1 dengan foreign hanya di raw dan wrapper safe; rewrite memerlukan ekspansi macro dan ditunda ke v1.x.

**`foreign c`:** jadi bentuk resmi deklarasi fungsi C. Hasil parse diisi ke struktur *external contract* raw-only, satu-satunya jalur signature foreign; `claw.toml` tidak mendeklarasikan signature.

```cat proposal
foreign c {
    fn strlen(s: raw CStr) -> USize
}

fn length(s: ref Str) -> Result[USize, CStrError] {
    val c = try s.as_c_str()
    raw { return Ok(strlen(c)) }
}
```

- Panggilan `foreign` hanya sah di dalam `raw { }` (sesuai §10) dan harus dibungkus fungsi safe.
- Keputusan desain teratifikasi 26 Des 2026 persis: "as_c_str pinjaman raw/foreign saja, interior NUL Result, return CStr ditolak, link libraries di claw.toml." Bentuk API: `Str.as_c_str()`/`String.as_c_str()` -> `Result[raw CStr, CStrError]`, must-use, didiskriminasi `pick`/`try`; `CStrError` = `InteriorNul` (NUL di dalam teks) atau `NotTerminated` (view `Str` yang byte sesudahnya bukan NUL). Payload `Ok` pinjaman tanpa alokasi/salinan ke byte sumber, hanya sah sebagai argumen parameter `raw CStr` foreign di dalam `raw { }` selagi owner tidak dimutasi/dipindah/drop; tidak disimpan kontainer/field/static, tidak dikembalikan, tidak ditangkap closure, tidak dianotasi. Scan interior NUL O(n) jujur. Return `raw CStr`, callback, dan variadic tetap ditolak bernama `CAT0115` bertutor.
- `claw.toml` hanya menyimpan konfigurasi dan opsi link, bukan signature. Bentuk penautan yang dipin: `[link] libraries = ["m"]` (nama pustaka polos tervalidasi anti-injeksi, duplikat dibuang deterministik kemunculan pertama; search path belum diputuskan dan ditolak bernama staged). Entri berbentuk signature di toml = error generik kunci config tak dikenal yang menutor `foreign c` di kode (dihapus total 24 Des 2026).

**Annotation:** token `@` ditambahkan ke lexer. Untuk v1, **hanya annotation bawaan compiler**: `@constructor`, `@test`, `@deprecated`. Annotation wajib berawalan `@` dan annotation yang tidak dikenal compiler adalah error, bukan diabaikan (keputusan desain final teratifikasi, 19 Des 2026).

```cat proposal
@constructor                // compiler menulis new(x, y) di modul ini
shape Point {
    share x: Int32
    share y: Int32
}
```

`@constructor` dibangkitkan di modul yang sama, sehingga aturan "literal hanya di modul pendefinisi" tidak dilonggarkan. Ini memenuhi syarat v1 untuk menghapus boilerplate `new`.

**`rewrite` (macro dengan postfix `!`):** perlu fase ekspansi, kebersihan nama (*hygiene*), dan introspeksi AST. Pekerjaannya sebesar fitur tersendiri. ✅ Diputuskan: masuk **v1.x**, bukan v1.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| `foreign c` membuka celah Safe | Aturan "hanya di `raw` + pembungkus safe" + tes negatif untuk pemanggilan di luar `raw` |
| Annotation bawaan berkembang liar | Daftar annotation bawaan tertutup di PRD; menambah satu butuh perubahan PRD |

---

**Ditegaskan dan diperbarui 19 Des 2026 (§22 butir 6 dan 7):** signature foreign hanya di kode `foreign c { ... }`; `claw.toml` hanya penautan (di samping konfigurasi proyek §17), dan entri signature di `claw.toml` dihapus total pada irisan eksekusi 24 Des 2026. Annotation wajib berawalan `@`, annotation tak dikenal adalah error, dan `@derive(Show, Default)` bergabung dengan annotation bawaan di atas. Annotation sudah terimplementasi; `foreign c` kini terparse dan terlacak frontend (signature masuk external contract raw-only, panggilan hanya di `raw { }`, tipe signature terbatas pada skalar terbukti; `raw CStr` waktu itu ditolak bernama di frontend). **Pembaruan 21 Des 2026:** irisan skalar `foreign c` (parameter Int32/Int64/UInt32/UInt64/USize/Float32/Float64, return skalar/Unit, panggilan hanya di `raw { }`) ter-lower native dan tertaut ke libc default; kunci penautan `claw.toml` waktu itu belum dipin. **Pembaruan 26 Des 2026 (keputusan desain teratifikasi):** parameter `raw CStr` dari `as_c_str()` -> `Result[raw CStr, CStrError]` native terkurung raw/foreign (interior NUL `Fail(InteriorNul)`, view tak berterminator `Fail(NotTerminated)`, tanpa alokasi/salinan), return `raw CStr`/callback/variadic tetap `CAT0115`, dan `[link] libraries = [...]` menautkan pustaka non-libc termasuk libm. **Pembaruan 24 Des 2026 (breaking, keputusan desain teratifikasi):** entri signature di `claw.toml` dihapus total — `claw.toml` hanya konfigurasi proyek/dependensi dan penautan; entri berbentuk signature adalah error generik kunci config tak dikenal yang menutor `foreign c` di kode, tanpa penolakan bernama khusus bentuk lama.

## 16. Sinkronisasi dua PRD 🟦

Ringkas: PRD panjang menjadi sumber otoritatif dan dokumen ringkas dihasilkan otomatis dari baris Ringkas dalam encoding UTF-8; contoh main kanonis dan audit Arena tetap mengikuti ketentuan bagian ini.

- **Satu PRD otoritatif** (yang panjang, bagian 1–38). Dokumen ringkas tidak ditulis tangan lagi, tetapi dibuat otomatis dari baris `Ringkas:` yang ditulis di tiap bagian PRD panjang.
- Normalisasi encoding ke UTF-8 pada dokumen ringkas (kerusakan karakter yang disebut proposal).
- Pilih satu contoh `main` kanonis: `fn main() -> Int32` dengan `return 0`; bentuk `fn main() {}` ditandai "varian sah".
- Arena: PRD menandai \[sudah\], tetapi proposal tidak mengauditnya. Masukkan ke audit berikutnya (dan perbaiki contoh yang memakai `Node(data: ..., next: ...)`).

**Risiko → penutup:** ringkasan otomatis tidak bisa tertinggal, karena dibuat dari sumber yang sama.

---

## 17. Modularitas ✅

Ringkas: Satu file menjadi modul dan folder namespace; share mengatur visibilitas, import memiliki bentuk namespace, langsung, dan super yang deterministik, sementara siklus serta kebocoran tipe privat ditolak.

- Satu file = satu modul; folder = namespace; tidak ada `modules.cat` dan tidak ada kata kunci `pub`.
- `share` adalah satu-satunya aturan visibilitas (`share fn`, `share shape`, `share choice`, `share contract`). Tanpa `share`, item hanya terlihat di file itu; `share contract` diekspor-diimpor sebagai kontrak itu sendiri (keputusan desain teratifikasi 22 Des 2026), dan implementasi manualnya menyeberang bersama `share shape`/`share contract`-nya.
- `import src.math` membawa namespace (`math.add(1, 2)`); `import src.math.{ add }` membawa item langsung; dua modul berakhiran sama memerlukan alias.
- `import super.{ ... }` dipakai untuk file di folder yang sama (hanya satu level); folder lain selalu `import src....`. Aturannya deterministik, jadi bukan dua cara untuk satu hal. ✅ Dipertahankan agar penulisan impor pendek.
- Siklus impor = error. Tipe privat tidak boleh bocor lewat signature `share`.
- LLVM: simbol `path.modul.nama`; `share` → `external`, privat → `internal`; gabungkan semua modul LLVM sebelum optimasi untuk v1.
- `work` adalah nama workspace: `import work.modul.nama`, `import work.modul.{ nama, Shape }`, `import work.modul.Shape`; semua item `share` tersedia di bawah `work`. Import shape/choice (enum)/contract wajib huruf kapital depan.
- Workspace: satu folder, `main.cat` di root sebagai entry point memuat `fn main()` khusus; `fn main` tidak boleh di file lain, `main.cat` tidak boleh di subfolder (error), dinyatakan `entry = "main.cat"` di `claw.toml`. `claw.toml` memuat konfigurasi, edisi, nama project, lisensi, dan package yang dipakai. `paw.toml` (package manager Paw) menyusul nanti.
- `claw run`: ada `claw.toml` = project (entry dari claw.toml/main.cat); tanpa `claw.toml` = single-file, satu file langsung jadi binary; file/folder lain ditambah tanpa `claw.toml` ditolak dengan arahan `claw init` karena entry point tidak diketahui. `claw init` membuat `claw.toml` + `main.cat` minimal.
- Sintaks legacy (`realm`, `hold`, `Rune`, `slot`, `give`, `look`, `edit`, `when`, `otherwise`) dihapus, bukan bagian bahasa. Generic `of` dikecualikan oleh keputusan desain teratifikasi (20 Des 2026): masih boleh dipakai dengan pemakaian disesuaikan ke desain saat ini; bentuk permukaan penyesuaiannya keputusan desain yang masih terbuka, tidak dipin ditolak. `as`: alias pada import, casting tipe bila dipakai dengan tipe.

---

## 18. Rencana milestone

Ringkas: Milestone v0.1–0.3 mematangkan bahasa dan lowering, 0.4 menyiapkan prasyarat stdlib Cat/IO/Set-Map/foreign, self-hosting dimulai pada 0.5 (lexer/parser dalam Cat) dan self-hosted penuh menuju 1.0 lewat sema/ownership/backend (keputusan desain teratifikasi 23 Des 2026 di akhir dokumen); `rewrite` tetap v1.x, dan tabel lama di bawah dipertahankan sebagai arsip urutan awal.

| Versi | Isi | Bukti selesai |
| --- | --- | --- |
| v0.1 | Konsistensi dasar: doc-test, label status, modularitas, aturan shape, default init, casing varian, satu PRD otoritatif | Semua fence diklasifikasikan; `cat` lulus, `cat error:` ditolak, `cat proposal`/`text` dilaporkan terlewati |
| v0.2 | Ekspresi: operator grup A–B, `if`/`pick` expression, tipe `Never`, aturan `try` | Tes tabel presedensi + tes cabang |
| v0.3 | Data: tuple, range, `scan item, i`, literal `[...]` + `Array[T, N]` (N literal), pattern penuh, slicing | Tes properti exhaustiveness |
| v0.4 | Literal dan teks: radix, `Char`, escape, f-string, `///` | Tes tabel lexer |
| v0.5 | Tipe lanjutan: operator grup C–D, generic `with`, aturan orphan, kontrak operator overloading, `@constructor` | Boilerplate `new` hilang |
| v0.6 | FFI: `foreign c`, annotation bawaan | Tes negatif FFI |
| v0.7 | Borrow checker berbasis dataflow (CFG + liveness) menggantikan versi per blok | Suite tes negatif tetap ditolak; program valid yang dulu ditolak kini lolos |
| v0.8 | Optimasi release: overflow wrap tanpa cek, `noalias` untuk `ref mut`, cek batas dibuang bila terbukti aman | Benchmark inti; IR dibandingkan dengan C setara |
| v0.9 | Pengerasan: suite tes negatif Safe, fuzzing parser, benchmark Fast, audit Arena | Semua kriteria di bawah terpenuhi |
| **v1.0** | Gerbang rilis | Daftar periksa di bawah |
| v1.x | `rewrite` (macro); **self-hosting dimulai** (compiler ditulis dengan C@) | Compiler C@ membangun dirinya sendiri |

**Daftar periksa gerbang v1** (usulan; penetapannya keputusan desain):

- **Safe:** seluruh suite tes negatif ditolak; tidak ada use-after-free, dangling ref, atau data race tanpa `raw`/`foreign`.
- **Simple:** tidak ada dua cara untuk satu hal; tidak ada boilerplate yang bisa dibangkitkan compiler; setiap contoh PRD lulus doc-test.
- **Fast:** selisih waktu ≤ 10% dari C setara (clang -O3) pada benchmark inti; release tanpa cek overflow, `noalias` pada `ref mut`, cek batas indeks dibuang bila terbukti aman; tidak ada biaya runtime tersembunyi.
- Dua prasyarat self-hosting yang tidak dibahas proposal: pustaka standar untuk file I/O, string builder, `Vec`, dan `Map` harus cukup.

---

**Superseded sebagian 19 Des 2026 (§22 butir 11 dan 13):** f-string bukan lagi sekadar jadwal v0.4 — bentuknya diputuskan tanpa mini-bahasa format; dan baris v0.8 serta gerbang Fast "release tanpa cek overflow" adalah kebijakan lama, karena cek overflow dipertahankan di semua mode termasuk release. Urutan milestone lain di tabel tidak diubah oleh keputusan ini.

**Superseded sebagian 23 Des 2026 (keputusan self-hosting di akhir dokumen):** baris v1.x "self-hosting dimulai" dan butir prasyarat pustaka standar sebagai gerbang v1 digantikan staging baru — 0.1–0.3 pematangan bahasa dan lowering, 0.4 prasyarat stdlib Cat/IO/Set-Map/foreign, 0.5 lexer/parser dalam Cat, lanjut sema/ownership/backend, self-hosted penuh menuju 1.0. `rewrite` tetap v1.x. Tabel dan butir lama dipertahankan apa adanya sebagai arsip; acuan yang berlaku adalah bagian keputusan self-hosting 23 Des 2026 di akhir dokumen ini.

## 19. Keputusan dari celah di luar proposal

Ringkas: Bagian ini menetapkan import super dan noalias untuk ref mut; overflow release-nya superseded §22 (panic semua mode) dan audit Arena ditutup §21/§22.

1. **`import super`** ✅ dipertahankan (bagian 17). Catatan: di bahasa lain `super` berarti folder induk; kalau nanti membingungkan pengguna, nama bisa diganti tanpa mengubah aturan.
2. **Overflow di release** ✅ membungkus tanpa cek; debug = defect; `checked_*`/`wrapping_*`/`saturating_*` eksplisit. Cek batas indeks tetap ada (kalau dibuang, klaim Safe gugur). `ref mut` eksklusif, sehingga pointer-nya ditandai `noalias` di LLVM.
3. **Arena** sudah ditandai \[sudah\] di PRD tetapi di luar cakupan audit proposal; contohnya masih memakai sintaks named-argument yang dihapus. Masuk audit v0.9.

---

**Superseded sebagian 19 Des 2026 (§22 butir 13 dan 14):** overflow release tidak lagi membungkus tanpa cek — operator biasa panic di semua mode, dan pilihan eksplisitnya `checked_*`/`wrapping_*`/`saturating_*`. Audit Arena butir 3 sudah ditutup §21 dan direvisi §22 butir 14 (`Pool[T, N]` sejajar `Arena[T]`).

## 20. Keputusan penutup ✅ (diputuskan agar tidak ada yang menggantung)

Ringkas: Keputusan penutup menetapkan bentuk Maybe, aturan penyempitan as, nama kontrak, batas Fast v1, perilaku closure, dan casing konstanta static.

1. **`Maybe`**: sudah dipakai PRD sendiri (`Maybe[Id[Node]]` untuk tautan Arena opsional, `Some`, `None`), jadi final: `Maybe[T]` dengan varian `Some(T)` dan `None`.
2. **`as` untuk penyempitan**: integer → integer yang tidak muat = defect di debug dan terpotong (*truncate*) di release; float → integer memakai saturasi (di luar rentang menjadi nilai batas, NaN menjadi 0; LLVM `llvm.fptosi.sat`); `UInt32` → `Char` hanya lewat `Char.from(n)` yang mengembalikan `Maybe`. Konversi yang aman untuk nilai dari luar: `x.to[Int8]()` mengembalikan `Maybe`.
3. **Nama kontrak**: konversi teks untuk f-string = `Show`; nilai awal = `Default`; thread = `Send` dan `Sync`.
4. **Batas Fast untuk gerbang v1**: selisih waktu ≤ 10% dari C setara (dikompilasi dengan clang -O3) pada benchmark inti.
5. **Closure**: capture default meminjam (`ref`), `move` untuk mengambil kepemilikan; `return` di dalam closure keluar dari closure.
6. **Penulisan konstanta `static`**: huruf kecil, mengikuti aturan huruf umum.

### Contoh entrypoint kanonis dan varian sah (G6)

Contoh kanonis berikut mengembalikan kode keluar `Int32` dengan `return 0` eksplisit. Fence ini diuji sendiri oleh doc-test.

```cat
fn main() -> Int32 { return 0 }
```

**Varian sah — Unit:** return type yang dihilangkan berarti `Unit`. Contoh ini berada dalam fence terpisah dan juga diuji sendiri; kelulusan contoh Int32 tidak dipakai sebagai bukti varian Unit.

```cat
fn main() {}
```

Bukti ini hanya `claw check` untuk dua signature di atas, bukan matriks exit-code native atau semua aturan entrypoint. [Contoh migrasi bernama](../GLOBAL-EXAMPLES.md) merupakan pendamping dokumentasi, bukan acceptance compiler.

---

**Diperbarui 19 Des 2026 (§22 butir 3, 10, dan 13):** `Show`/`Default` adalah kontrak stdlib yang dapat di-`@derive` dengan pemeriksaan field; `Send`/`Sync` diturunkan otomatis dan tidak pernah ditulis manual, runtime threading sesudah v1. Closure berbentuk `|x| x * 2` / `move |x| ...`, menangkap lewat pinjaman secara bawaan, dan closure yang lolos dari variabel tangkapannya wajib `move`. Penyempitan integer lewat `as` yang tidak muat panic di semua mode (bukan terpotong di release); `x.to[T]()` tetap konversi aman yang mengembalikan `Maybe`, dan saturasi float ke integer tidak berubah.

## 21. Arena final: `Arena[T]` dan `Id[T]`

Ringkas: Arena final bertipe homogen `Arena[T]`; `alloc` (receiver `ref mut`, abort saat OOM) mengembalikan pegangan polos `Id[T]`, `try_alloc` mengembalikan `Maybe[Id[T]]`, dan `get`/`get_mut` mengembalikan borrow langsung `ref T`/`ref mut T` — bukan `Maybe`. `Id` basi atau milik arena lain adalah bug logika: debug memeriksa generasi+tag lalu panic, release hanya bounds check, tidak pernah `None` dan tidak pernah memory-unsafe. Payload owned di-drop urutan terbalik saat `reset`/drop; `Pool[T, N]` inline sejajar `Arena[T]` diputuskan di §22, bump campur tipe ditolak.

> **Pembaruan sesudah bagian ini (24–25 Des 2026):** `Pool[T, N]` diputuskan sejajar Arena di §22 butir 14 (bukan cadangan v1.x seperti butir 8 di bawah), payload `Unit`/zero-size dan tipe fungsi sah native (butir 6 sudah diselaraskan), dan permukaan Arena/Pool diterima compiler native exact debug+release — status **[diputuskan]** dan irisan penerimaan butir 9 di bawah adalah catatan tanggal keputusan, bukan keadaan kini. Kontrak berlaku: `spec/memory_model/arena.md` + STATUS.

Bagian ini menutup ambiguitas Arena yang tersisa (bagian 19 butir 3, audit v0.9): profil heap eksperimental hari ini (`Arena` tanpa tipe, `alloc` mengembalikan `ref T`, payload polos saja, lihat `docs/changelog/2026-12-14-arena-heap-plain.md`) adalah irisan penerimaan pertama, bukan permukaan final. Permukaan final di bawah menggantikannya; karena profil heap dinyatakan eksperimental tanpa jaminan API, penggantian ini boleh breaking. Semantik bagian ini berstatus **[diputuskan]**; penerimaan compiler berjalan per irisan (butir 9) dan label G2 yang ada (`G2-ARENA-HEAP-PLAIN` [diterima compiler]) tidak naik oleh dokumen ini. Kontrak normatif rinci: [`spec/memory_model/arena.md`](../../../spec/memory_model/arena.md). Fixture positif/negatif: `compiler/claw_tests/semantic/fixtures/arena_final/`.

1. **Homogen dan bertipe.** Satu arena menyimpan satu tipe payload: `Arena[T]`. `Arena` tanpa parameter tipe bukan bentuk final dan ditolak dengan petunjuk menulis `Arena[T]`. Heterogen memakai beberapa arena, atau satu arena atas `choice` payload. `Arena` dan `Id` adalah nama bawaan cadangan; pengguna tidak dapat mendeklarasikan tipe bernama itu.
2. **`Id[T]` adalah pegangan, bukan referensi.** `alloc`/`try_alloc` mengembalikan `Id[T]`: nilai polos yang bebas disalin, disimpan di field `shape`/`choice`/tuple, di `Array[Id[T], N]`/`Vec[Id[T]]`/`Span[Id[T]]` (literal, index, `scan`, move, drop buffer mengikuti kontrak koleksi), dibungkus `Maybe[Id[T]]`, dan dibandingkan dengan `==`/`!=` (tag arena, generasi, slot). Inilah yang membuka struktur self-referential dan siklik yang profil heap tolak hari ini: payload boleh memuat `Id[T]`/`Maybe[Id[T]]` yang menunjuk payload lain di arena yang sama, termasuk siklus. `Id[T]` buram (opaque): tidak ada literal, konstruktor, field, aritmetika, urutan (`<`), atau pencetakan; satu-satunya cara memperolehnya adalah `alloc`/`try_alloc`. `Id[T]` bukan borrow: ia tidak memblokir `reset`, tidak memperpanjang umur apa pun, dan tidak membawa parameter lifetime ke permukaan.
3. **API final.** Tepat permukaan berikut; tidak ada indexing `arena[id]`, tidak ada `remove` per elemen, tidak ada iterasi `scan` atas arena (iterasi memakai koleksi `Id[T]` milik pemakai).

   | Operasi | Receiver | Hasil | Arti |
   | --- | --- | --- | --- |
   | `Arena[T].new()` | — | `Arena[T]` | Arena heap yang tumbuh; kegagalan alokasi adalah abort |
   | `arena.alloc(value)` | `ref mut Arena[T]` | `Id[T]` | Pindahkan `value: T` masuk; pegangan baru; OOM abort |
   | `arena.try_alloc(value)` | `ref mut Arena[T]` | `Maybe[Id[T]]` | Seperti `alloc`, tetapi kegagalan alokasi adalah `None`, bukan abort |
   | `arena.get(id)` | `ref Arena[T]` | `ref T` | Borrow baca langsung atas payload `id` |
   | `arena.get_mut(id)` | `ref mut Arena[T]` | `ref mut T` | Borrow eksklusif langsung untuk mutasi |
   | `arena.try_get(id)` | `ref Arena[T]` | `Result[ref T, ArenaError]` | Tidak pernah panic; `Fail(ArenaError)` untuk id basi/arena lain/di luar batas, cek generasi+tag semua profil |
   | `arena.try_get_mut(id)` | `ref mut Arena[T]` | `Result[ref mut T, ArenaError]` | Seperti `try_get`, borrow eksklusif |
   | `arena.reset()` | `ref mut Arena[T]` | pernyataan | Drop semua payload urutan terbalik, naikkan generasi, kapasitas dipertahankan |
   | `arena.len()` | `ref Arena[T]` | `USize` | Jumlah payload hidup sejak `reset` terakhir |

   `ArenaError` adalah `choice` bawaan tanpa payload dengan tepat tiga kasus — `StaleId`, `ForeignId`, `OutOfBounds` — dan satu-satunya cara mendiskriminasi sebab kegagalan `try_get`/`try_get_mut` adalah `pick` biasa (langsung pada nilai `ArenaError` atau pola bersarang `Fail(StaleId)`), wajib exhaustive; tidak ada metode/field/perbandingan khusus (Simple: satu cara). Pemeriksaan berjalan tag → generasi → batas, jadi `OutOfBounds` tidak terjangkau lewat permukaan aman (tag+generasi cocok berarti slot hidup; sesudah `reset` sebabnya `StaleId`), tetapi kasusnya tetap wajib disebut `pick` exhaustive.

   `alloc`/`try_alloc`/`get_mut`/`reset` memakai receiver `ref mut` (bukan `ref` seperti profil heap): mutasi arena terlihat di permukaan, tanpa interior mutability, dan pola yang benar adalah melepas borrow hasil `get`/`get_mut` sebelum `alloc` berikutnya lalu mengambil ulang lewat `Id`. `get`/`get_mut` mengembalikan borrow langsung, bukan `Maybe[ref T]`/`Maybe[ref mut T]`; satu-satunya `Maybe` yang must-use di permukaan ini adalah hasil `try_alloc`, sama seperti `Result`/`Maybe` lain. Pada `try_alloc` yang menghasilkan `None`, `value` yang sudah dipindahkan di-drop tepat sekali.
4. **`Id` tidak sah adalah bug logika, bukan `None`.** `get(id)`/`get_mut(id)` mensyaratkan `id` diterbitkan arena penerima ini sejak `reset` terakhirnya. `Id` basi (sebelum `reset`) atau `Id` arena lain melanggar prasyarat itu: **debug** memeriksa tag arena dan generasi lalu **panic**; **release** menghilangkan pemeriksaan tag/generasi dan hanya menyisakan **bounds check** slot terhadap `len()` arena penerima — slot di luar batas panic, slot di dalam batas menghasilkan borrow sah atas payload hidup yang kini menempati slot itu. Hasil release itu salah secara logika tetapi tidak pernah dangling, use-after-free, atau undefined behavior, dan tidak pernah `None`. Tag arena tidak dipakai ulang selama proses hidup sehingga pemeriksaan debug tidak mengalami ABA. `Id[T]` dengan `T` yang salah tetap error compile biasa. Diagnostik compile dan pesan panic berbahasa Inggris, tanpa istilah lifetime.
5. **Borrow tetap aturan yang ada.** `ref T` dari `get` dan `ref mut T` dari `get_mut` adalah borrow biasa atas arena: selama borrow hidup, `alloc`/`try_alloc`/`reset`/`get_mut` atas arena yang sama ditolak compiler dengan diagnostik tutor berbahasa Inggris tanpa istilah lifetime (kontrak `spec/ownership/`); borrow baca boleh hidup bersamaan. Arena yang bisa ditulis tidak lagi menunggu `ref mut[s]`: eksklusivitas datang dari receiver `ref mut Arena[T]` pada `get_mut`, dan pegangan yang disimpan adalah `Id`, bukan referensi.
6. **Payload owned, tanpa borrow.** `T` boleh tipe owned apa pun yang tidak mengandung borrow: skalar, `shape`/`choice`/tuple/`Array`, `String`, `Anchor`, koleksi, `Id[...]` lain (termasuk `Id[T]` sendiri), dan `Arena[...]` bersarang. `ref`/`ref mut`/`Span`/`Str` sebagai payload ditolak; `Unit`/zero-size lain sah (slot dummy internal satu byte, keputusan 24–25 Des 2026) dan payload tipe fungsi `fn(...)` sah untuk closure owned/non-capturing (tangkapan pinjam tetap aturan escape closure biasa). `reset` dan drop arena men-drop setiap payload hidup tepat sekali, urutan terbalik dari alokasi; siklus lewat `Id` tidak menyebabkan double-drop karena `Id` polos. Drop rekursif: payload yang mengandung arena setipenya (`Node { children: Arena[Node] }`) di-drop tepat sekali di setiap tingkat (glue outlined per tipe payload di backend default, dibuktikan sanitizer); payload `Anchor` bersarang tetap ditolak bernama di semantik. Ini menggantikan batas payload-polos profil heap, yang ada hanya karena reset hari ini tidak men-drop isi.
7. **Kepemilikan dan thread.** `Arena[T]` owned dan hanya bisa di-move, tidak bisa disalin; membuang arena sebagai statement ditolak seperti owned temporary lain. Move arena tidak menginvalidasi `Id` yang sudah diterbitkan. `Arena[T]` dan `Id[T]` tidak `Send`/`Sync` pada bentuk final ini: arena hidup di thread pemiliknya; pemindahan antar thread adalah keputusan threading tersendiri, bukan celah lewat `Id` polos.
8. **Pool/bump dicadangkan v1.x.** Profil pool tetap di atas buffer pemakai dan bump allocation tanpa heap dicadangkan untuk v1.x: namanya dicadangkan, konstruktor dan tanda tangannya belum normatif, dan keduanya tidak boleh dikarang sebelum desainnya diratifikasi. `try_alloc` bukan lagi nama cadangan: ia sudah normatif untuk arena heap (`Maybe[Id[T]]`, `None` saat OOM), dan `alloc` heap yang abort saat OOM tidak berubah oleh profil v1.x itu.
9. **Irisan penerimaan compiler.** (S1) `Arena[T]`/`Id[T]` dengan payload polos: `new`/`alloc`/`try_alloc`/`get`/`get_mut`/`reset`/`len`, borrow langsung dari `get`/`get_mut`, panic debug generasi+tag untuk `Id` basi/arena lain dan bounds check release, fixture `arena_final/` terdaftar di runner. (S2) Payload owned dengan drop tepat-sekali urutan terbalik saat `reset`/drop. Pool/bump bukan irisan penerimaan sekarang; ia menunggu v1.x (butir 8). Setiap irisan mendapat label G2 sendiri saat diterima; dokumen ini tidak mengklaim irisan mana pun sudah diterima.

```cat proposal
shape Node {
    value: Int32
    next: Maybe[Id[Node]]
}

fn main() -> Int32 {
    var arena: Arena[Node] = Arena[Node].new()
    val tail = arena.alloc(Node { value: 2, next: None })
    val head = arena.alloc(Node { value: 1, next: Some(tail) })
    println(arena.get(head).value)
    scope link {
        val tail_node = arena.get_mut(tail)
        tail_node.next = Some(head)
    }
    arena.reset()
    println(arena.len())
    return 0
}
```

**Migrasi dari profil heap eksperimental:** `Arena` → `Arena[T]`; `val r = arena.alloc(v)` (dulu `ref T`) → `val id = arena.alloc(v)` lalu `arena.get(id)` yang mengembalikan `ref T` langsung; field `Maybe[ref Node]` → `Maybe[Id[Node]]`; `alloc`/`reset` lewat `ref Arena` → lewat `ref mut Arena[T]`; payload `String`/owned yang dulu ditolak menjadi sah pada irisan S2.

**Risiko → penutup**

| Risiko | Penutup |
| --- | --- |
| `Id` basi dipakai setelah `reset` | Bug logika: debug panic generasi, release bounds check saja; tidak pernah `None`, tidak pernah memory-unsafe |
| `Id` arena lain tertukar | Bug logika: debug panic tag, release bounds check saja; `T` salah tetap error compile |
| OOM saat alokasi | `alloc` abort; `try_alloc` mengembalikan `None` must-use |
| Siklus `Id` bocor/double-drop | Payload dimiliki arena, di-drop sekali urutan terbalik; `Id` polos |
| Borrow hasil `get` hidup saat `reset` | Ditolak borrow checker yang ada, diagnostik Inggris tanpa istilah lifetime |
| Permukaan membengkak (indexing, remove, iterasi, pool/bump dini) | Ditolak eksplisit di butir 3; koleksi `Id` milik pemakai untuk iterasi; pool/bump dicadangkan v1.x |

---

**Superseded sebagian 19 Des 2026 (§22 butir 3 dan 14):** `Pool[T, N]` (inline, tanpa heap, API identik dengan `Arena[T]`, pool penuh adalah semantik OOM) kini diputuskan, bukan dicadangkan v1.x; bump campur tipe dan ref yang disimpan di dalam arena tetap ditolak sebagai keputusan desain. `Id[T]` adalah `Send`/`Sync` tanpa syarat dan `Arena[T]`/`Pool[T, N]` mengikuti `T`, menggantikan butir 7 di atas. `try_get_mut` ditegaskan ada (keputusan desain teratifikasi 19 Des 2026 19:13 WIB) sebagai cermin `try_get`: tidak pernah panic, `Result[ref mut T, ArenaError]`, cek generasi+tag semua mode.

## 22. Keputusan final 19 Desember 2026: 13 keputusan dan revisi Arena

Ringkas: Tiga belas keputusan desain final teratifikasi (19 Des 2026) dan revisi Arena menetapkan generic fn/implements, kontrak bawaan, Span, elemen koleksi bebas, foreign c, annotation, payload posisional, bitwise/is, closure, f-string tanpa format-spec, Char/Unit, overflow panic semua mode, serta Pool[T, N] sejajar Arena[T]; keputusan bukan bukti implementasi.

**Status dan otoritas.** Bagian ini mencatat keputusan desain final teratifikasi 19 Desember 2026 (dokumen keputusan poin 1–13 dan PRD Arena revisi) dalam sintaks Cat yang sebenarnya (`val`/`var`, `Arena[T]`/`Id[T]`/`Pool[T, N]`/`Vec[T]`, `ref`/`ref mut`, `pick`, `Maybe[T]`/`Result[T, E]` dengan `Some`/`None`/`Ok`/`Fail`, `Int32`/`UInt8`, `share fn`/`share shape`, `import work.module.nama`). Contoh kode pada dokumen sumber adalah ilustrasi bergaya bahasa lain, bukan desain sintaks Cat, dan tidak disalin ke sini. Bila teks bagian terdahulu bertentangan dengan bagian ini, bagian ini yang berlaku; teks lama ditandai superseded di tempatnya, bukan dihapus. Setiap keputusan diuji terhadap Fast, Safe, Simple. **Diputuskan bukan berarti terimplementasi:** status penerimaan compiler per irisan tetap di ledger G2 ([FEATURE-STATUS.md](../FEATURE-STATUS.md)), dan butir di bawah menyebut keadaan implementasi hari ini secara jujur.

1. **Fungsi generik dan klausa `with`.** Parameter tipe memakai kurung siku sesudah nama fungsi, kendala ditulis sebagai klausa `with` sesudah daftar parameter: `fn print_all[T](items: Span[T]) with T: Show { ... }`. Badan fungsi diperiksa terhadap kendalanya saat definisi, bukan saat pemakaian. Compiler membuat satu salinan per tipe konkret (monomorphization), tanpa dispatch dinamis dan tanpa specialization. Argumen tipe disimpulkan dari pemanggilan dan boleh ditulis eksplisit, misalnya `print_all[Int32](xs)`. Bentuk lama §13 (`fn largest[T with Comparable](...)`, kendala di dalam kurung siku) superseded oleh bentuk ini. Harga: ukuran biner dan waktu kompilasi naik seiring jumlah tipe berbeda. Implementasi: frontend selesai (parser/sema/HIR/MIR/LIR melacak template, bound, dan instansiasi per panggilan; badan dicek terhadap bound saat definisi); lowering native monomorphization irisan 1-3 jalan di backend default (satu-satunya backend sejak Fase 3/4, 20 Des 2026): fungsi generik bebas dan metode generik pada argumen tipe/penerima konkret — skalar, owned, agregat, teks — dengan bound builtin maupun kontrak pengguna, satu salinan per set argumen tipe (dedupe), template tak terpakai dibuang; closure yang menyebut parameter tipe (tangkapan, signature, atau hanya badan) diinstansiasi per argumen konkret, tangkapan carrier `ref T` dan signature owned pada argumen owned tetap ditolak bernama di admission seperti padanan konkretnya. Fixture: `compiler/claw_tests/semantic/fixtures/generic_contracts/`, `compiler/claw_tests/codegen/native/fixtures/revise_monomorph_scalar.cat`, `compiler/claw_tests/codegen/native/fixtures/revise_monomorph_method_owned.cat`, `compiler/claw_tests/codegen/native/fixtures/revise_monomorph_closure.cat`.

2. **`implements` generik dan aturan orphan.** `implements` boleh generik dengan kendala, misalnya `Vec[T]` mengimplementasikan `Show` bila `T: Show`. Aturan orphan: sebuah `implements` sah hanya bila kontrak atau tipenya didefinisikan di modul yang sama (§13 menang atas kata "paket" lama di butir ini; mengimpor `share contract` tidak membuat modul pengimpor menjadi modul kontrak). Dua `implements` yang bisa berlaku pada pasangan (tipe, kontrak) yang sama ditolak saat definisi; tidak ada specialization, jadi selalu tepat satu implementasi per pasangan. Implementasi untuk tipe pihak ketiga memakai shape pembungkus milik sendiri. Penempatan persis klausa kendala pada deklarasi `implements` mengikuti pola klausa `with` butir 1 dan harus dipin persis sebelum pekerjaan parser dimulai; semantiknya yang diputuskan di sini, bukan ejaan contoh. Pin ejaan implementasi (19 Des 2026): `with` pertama menamai kontrak, `with` kedua adalah klausa bound — `implements Box[T] with Show with T: Show { ... }`; blok inherent generik membawa bound saja, `implements Box[T] with T: Show { ... }`. Implementasi: frontend selesai termasuk orphan rule dan penolakan overlap generik-vs-konkret tanpa specialization; lowering native metode generik masih staged dan ditolak bernama di admission.

3. **`Show`, `Default`, `Send`, `Sync`.** `Show` (konversi teks) dan `Default` (nilai awal, `Tipe.default()`) adalah kontrak biasa di stdlib. Keduanya dapat diturunkan dengan `@derive(Show, Default)`; compiler memeriksa bahwa semua field punya kontrak itu. **Keputusan desain teratifikasi 23 Des 2026:** `@derive(Show)` mencetak persis bentuk konstruksinya — shape `Point { x: 1, y: 2 }`, choice `ok(1)` / `none` (nama varian seperti dideklarasikan), field/payload rekursi lewat `Show`-nya sendiri tanpa pengutipan khusus (field `String`/`Char` tampil apa adanya); `@derive(Default)` pada choice tetap ditolak bernama dengan tutor menulis implementasi manual — compiler tidak memilih varian pertama. `Send` dan `Sync` diturunkan otomatis dari isi tipe dan tidak pernah ditulis manual. `Id[T]` hanya berisi bilangan, jadi `Send` dan `Sync` tanpa syarat. `Arena[T]` dan `Pool[T, N]` adalah `Send` bila `T: Send` dan `Sync` bila `T: Sync`; akses bersama hanya membaca, mengubah butuh pinjaman eksklusif (`ref mut`). Ini supersedes pernyataan §21 butir 7 bahwa `Arena[T]`/`Id[T]` tidak `Send`/`Sync`. Aturannya ditetapkan sekarang; runtime threading mengikuti roadmap sesudah v1. Implementasi: frontend selesai — `Show` (`fn show(self: ref) -> String`), `Default` (`fn default() -> Self`, dipanggil `Type.default()`), `@derive(Show, Default)` tercek per field/payload (kondisional untuk tipe generik), `Send`/`Sync` turunan otomatis dan ditolak bila ditulis manual; lowering native `Show` bawaan skalar/teks/`Unit` (dirender seperti interpolasi f-string menjadi `String` owned), `@derive(Show)` shape/choice dalam bentuk konstruksi (bersarang, generik pada argumen tipe konkretnya, tuple dan `Maybe`/`Result` rekursi cara yang sama; `.show()` dan interpolasi f-string), `Show` kontainer (`Vec`/`Array`/`Span` sebagai literal koleksi `[elemen, ...]`, `Range` sebagai `1..3`/`1..=3`), dispatch `Show` tulisan tangan dari field/payload derive, elemen kontainer, f-string, dan bound `T: Show` (impl generik pada argumen konkret termasuk), dan `ArenaError` sebagai nama variannya, dan `Anchor[T]` sebagai bentuk konstruksinya `Anchor.new(payload)` bila payload-nya `Show` (irisan `G2-ANCHOR-SHOW-NATIVE`; **Keputusan desain teratifikasi 23 Des 2026:** `Id`/`Arena`/`Pool` tidak bisa di-`Show` — ditolak bernama di semua posisi (`.show()`, interpolasi f-string, field `@derive(Show)`, bound `T: Show`) dengan tutor mengambil elemennya lewat `get(id)` (atau `try_get(id)`) lalu men-`Show` elemen itu, bukan handle/kontainernya; `Anchor` tetap `Show` bentuk konstruksi), dan `Default` bawaan skalar/teks/`Unit` (nilai awal nol), kontainer (`Vec` kosong, `Array` per elemen, `Maybe` `None`), dan shape `@derive(Default)` per field (shape generik pada argumen tipe konkretnya) terimplementasi di backend default; derive `choice` `Default` ditolak bernama di admission sesuai keputusan 23 Des 2026 di atas, `Show` `Set`/`Map`/`Queue` tetap staged bernama dan ditolak di `claw check` (`CAT0109`, tutor `scan`/`len()`, semua posisi Show termasuk bersarang dan lintas modul; bukan penolakan admission backend), `Show` view/closure/parameter generik belum terinstansiasi tetap staged bernama, dan `Show` `Id`/`Arena`/`Pool` ditolak by design per keputusan 23 Des 2026 di atas, metode kontrak tulisan tangan pada tipe konkret tetap lowering biasa. Daftar tipe bawaan yang `Show`/`Default` dan aturan `Send`/`Sync` untuk borrow/raw adalah pin implementasi di changelog 2026-12-19-generic-contracts-derive, menunggu ratifikasi bila penulis ingin mengubahnya.

4. **`Span[T]`.** `Span[T]` adalah pandangan pinjaman (alamat + panjang) ke elemen berurutan dari `Array` atau `Vec`. Dibuat dengan `x.span(a, b)` (panic bila di luar rentang) atau `x.try_span(a, b)` yang mengembalikan `Maybe[Span[T]]`. Span tidak boleh hidup lebih lama dari sumbernya; dari pinjaman bersama ia hanya-baca, dari pinjaman eksklusif ia boleh menulis. Selama span hidup, sumbernya tidak boleh berubah ukuran; ini ditegakkan borrow checker dataflow (butir 5). Cek batas aktif di semua mode dan dibuang bila terbukti aman. Bentuk indexing range atas koleksi untuk menghasilkan Span (§14, `data[1..=3]`) superseded oleh `span(a, b)`/`try_span(a, b)` sebagai satu cara; view range byte atas `Str` (§14) adalah permukaan terpisah yang sudah terimplementasi dan tidak berubah. Implementasi: `span(a, b)`/`try_span(a, b)` terlacak frontend (sema/HIR/MIR/LIR, borrow reborrow sama seperti `span()`, `Maybe[Span[T]]` must-use dan tidak boleh lolos dari sumber, LIR menandai kebutuhan cek batas untuk `span(a, b)`) dan ter-lowering native di backend default untuk elemen yang ter-resolve native, termasuk elemen owned (half-open, cek batas semua mode; `span(a, b)` di luar rentang trap diam seperti cek batas indeks — pilihan implementasi, belum diratifikasi terpisah; `try_span` tidak pernah trap); span tidak pernah men-drop elemennya, owner yang men-drop tepat sekali. `span()` tanpa argumen atas `Array`/`Vec` tetap ada sebagai bentuk seluruh koleksi yang sudah ter-lowering untuk elemen yang sama — ini permukaan lama yang dipertahankan, bukan bentuk kedua yang diputuskan di sini; bila diputuskan kemudian satu cara mutlak, penghapusannya irisan tersendiri.

5. **`Array[T, N]`, elemen koleksi, dan borrow dataflow.** Pada `Array[T, N]`, `N` adalah konstanta compile-time bagian dari tipe dan `T` bebas, termasuk tipe dengan drop. Elemen `Vec[T]`, `Set[T]`, `Map[K, V]`, dan `Arena[T]` juga tidak dibatasi; drop berjalan per elemen dalam urutan terbalik. Indeks berarti pinjam, bukan pindah: `names[0]` meminjam elemen, dan mengambil elemen keluar memakai `replace`, misalnya `val old = names.replace(0, "z")`. Literal array dievaluasi penuh sebelum array terbentuk. Cek batas aktif di semua mode dan dibuang bila terbukti aman. Spesifikasi borrow checker adalah **dataflow** (pinjaman hidup sampai pemakaian terakhir di alur kontrol, §9); pemeriksa leksikal hari ini hanya perancah implementasi yang menolak lebih banyak, sehingga program yang lolos leksikal juga lolos dataflow dan penggantiannya tidak merusak kode lama. Implementasi: elemen `Array[T, N]`/`Vec[T]`/`Span[T]`/`Set[T]`/`Map[K, V]`/`Queue[T]` bebas termasuk drop terlacak frontend (literal, indeks pinjam, `scan` elemen owned sebagai `ref T`, `replace` receiver `ref mut`, layout Array inline, siklus layout lewat Array ditolak bernama); elemen borrowed/`Float128` ditolak bernama di check. Lowering native: `Array[T, N]`/`Vec[T]`/`Span[T]` menerima elemen yang ter-resolve native termasuk drop (drop glue urutan terbalik, `replace`/store/scan `ref T`, `push`/`try_push`/`pop` elemen owned, rekursi lewat `Vec[Node]`; elemen `Unit` slot dummy sejak 21 Des 2026), dan storage `Set`/`Map`/`Queue` buffer urutan-insertion native sejak gate integrasi 24 Des 2026. Literal `set(...)`/`map{...}`, method `Set`/`Map`, dan `Queue` semantiknya diputuskan 24 Des 2026 (bagian akhir dokumen: `Hash`+`Equal`, urutan insertion deterministik, permukaan method minimal, `Queue` cermin `Vec` dengan literal staged) dan diterima compiler pada gate itu. Posisi `Unit` diputuskan 24 Des 2026 (bagian akhir dokumen): `Unit` mendapat `Hash`+`Equal` builtin — hash konstanta tetap dan equality selalu `true` — sehingga `Set[Unit]` (paling banyak satu elemen), kunci `Map[Unit, V]` (satu kunci; insert mengganti value), `Queue[Unit]`, dan value `Map[K, Unit]` semuanya sah dan native. Elemen zero-size non-`Unit` (shape kosong, shape semua field zero-size, instansiasi generiknya) diputuskan 25 Des 2026 (bagian akhir dokumen): sah di semua kontainer dan generik dengan slot dummy internal satu byte, alamat unik bukan janji, optimasi count-only tanpa alokasi menyusul tanpa ubah semantik. Checker leksikal masih primer (perancah) dengan gerbang MIR parsial; spesifikasi tetap dataflow.

6. **`foreign c` dan `claw.toml`.** Signature fungsi asing ditulis hanya di kode, dalam blok `foreign c { ... }` (§15). `claw.toml` hanya berisi hal terkait penautan (nama library, path pencarian) di samping konfigurasi proyek §17; entri signature dependensi di `claw.toml` tidak ada — satu sumber kebenaran, tidak bisa saling bertentangan. Eksekusi penghapusannya mendarat 24 Des 2026 (breaking): entri berbentuk signature di `claw.toml` adalah error generik kunci config tak dikenal yang menutor `foreign c` di kode. Panggilan foreign tetap hanya sah di dalam `raw { }` dan dibungkus fungsi safe (§15). Implementasi (19 Des 2026, frontend-first): `foreign c { fn ... }` terparse dan terlacak sema/HIR/MIR/LIR sebagai satu-satunya external contract bertipe, raw-only; tipe signature dibatasi skalar yang sudah terbukti di admission (Int32/Int64/UInt32/UInt64/USize/Float32/Float64) plus parameter `raw CStr` pinjaman dari `as_c_str()` (keputusan desain teratifikasi 26 Des 2026: `Result[raw CStr, CStrError]` must-use, interior NUL/view tak berterminator sebagai `Fail` bernama, payload terkurung argumen foreign di `raw`, return `raw CStr`/callback/variadic tetap ditolak bernama `CAT0115`); irisan skalar `foreign c` ter-lower native melawan libc default (21 Des 2026), signature di `claw.toml` dihapus total (24 Des 2026), dan `[link] libraries = [...]` di `claw.toml` menautkan pustaka non-libc termasuk libm dengan nama polos tervalidasi anti-injeksi (26 Des 2026; search path belum diputuskan).

7. **Annotation.** Annotation wajib berawalan `@`: `@derive(Show)`, `@inline`, dan annotation bawaan §15 (`@constructor`, `@test`, `@deprecated`). Annotation yang tidak dikenal compiler adalah error, bukan diabaikan, supaya salah ketik tidak lolos diam-diam. Implementasi: terimplementasi — annotation wajib `@`, daftar tertutup `@constructor`/`@test`/`@deprecated` (ditambah `@derive(Show, Default)` butir 3), tak dikenal error berkode; irisan diterima G2-PRD-6-KEPUTUSAN-FE1, fixture `revise_annotation_builtins.cat` dan negatifnya di runner frontend.

8. **Payload `choice` posisional.** Payload varian `choice` hanya posisional, konsisten dengan argumen fungsi yang posisional (§1, §4): `choice Shape { circle(Float64), rect(Float64, Float64), none }`. Butuh nama field: bungkus dalam shape, misalnya varian `circle(Circle)` dengan `shape Circle { radius: Float64 }`. Harga: varian dengan banyak field posisional sulit dibaca, jadi pakai shape. Implementasi: terimplementasi — payload hanya posisional, bentuk bernama ditolak dengan hint shape pembungkus, dan fixture repo sudah dimigrasi; irisan diterima G2-PRD-6-KEPUTUSAN-FE1.

9. **Bitwise dan `is`.** Operator bitwise adalah `&`, `|`, `^`, `~`, `<<`, `>>`, hanya untuk tipe integer. Presedensi bitwise lebih tinggi dari perbandingan mengikuti tabel §6, jadi `a & b == c` berarti `(a & b) == c`, tidak seperti C. Geser dengan jumlah bit sama atau melebihi lebar tipe adalah panic di semua mode. `>>` pada bilangan bertanda adalah geser aritmetik, pada tak bertanda geser logika. `is` hanya menguji varian `choice` dan menghasilkan `Bool`; pengikatan nilai memakai `pick`. Ini supersedes §6 yang menetapkan `is` untuk membandingkan alamat `ref`. Implementasi: terimplementasi — bitwise integer-only di atas perbandingan, overshift defect semua mode di backend default, overflow geser kiri (`<<`/`<<=` yang hasilnya di luar rentang tipe; hasil batas tepat seperti `-1 << 31` = MIN tetap sah) defect overflow semua mode sejak 20 Des 2026, `>>` aritmetik untuk bertanda dan logika untuk tak bertanda, `is` hanya menguji varian `choice` menghasilkan `Bool` tanpa binding/konsumsi; irisan diterima G2-PRD-6-KEPUTUSAN-FE1, fixture `revise_bitwise_is_annotation.cat` dan `run_shift_defect_tests.py`.

10. **Closure.** Sintaks closure adalah `|x| x * 2` untuk bentuk ekspresi dan `|x, y| -> { ... }` untuk bentuk blok. Closure menangkap lewat pinjaman secara bawaan; `move |x| ...` mengambil kepemilikan nilai yang ditangkap. Closure yang dikembalikan atau disimpan lebih lama dari variabel yang ditangkap wajib `move`; bila tidak, borrow checker menolaknya. `return` di dalam closure keluar dari closure itu (§20 butir 5 tetap berlaku). Tipe fungsi untuk parameter ditulis `fn(Int32, Int32) -> Int32`. Implementasi: irisan frontend terimplementasi (parser/sema/ownership/HIR/MIR/LIR tag `Closure.create`/`Closure.create_move`/`Closure.call`, fixture `closure_fstring/`); lowering native terimplementasi di backend default (tangkapan pinjam plain/owned/agregat yang tetap lokal dengan bukti non-escape di admission, tangkapan `move` owned/agregat termasuk mutasi lewat slot environment, parameter skalar/Str, return skalar/Str/Unit, exact debug+release), dan closure owned (non-capturing atau `move`) dapat disimpan di field, elemen `Vec`/`Array`, payload `Arena`/`Pool`/`Anchor`/`Maybe`/`Result`/choice, di-return sebagai binding/parameter, atau disimpan lewat parameter, dengan environment di-drop tepat sekali; closure tangkapan pinjam yang disimpan/di-return/di-capture ditolak bernama dengan hint `move`. **Keputusan desain teratifikasi 26 Des 2026 — provenance `fn` implisit dari parameter sumber, tanpa sintaks baru, compiler yang melacak:** closure `move` yang menangkap carrier parameter (`Span`/`Str`/`ref T`/`ref mut T` baca-saja, termasuk yang tersembunyi di kontainer/field/generik) sah di-return/disimpan lintas frame; pemanggil tidak boleh mutasi/move/drop/reassign sumber selagi closure hidup; banyak sumber/cabang adalah union may-set; store ke static/global ditolak; `share` lintas modul menurunkan provenance deterministik dari parameter; sumber lokal/rekursi/ambigu yang tidak terbukti parameter ditolak `CAT0202` bertutor owning capture; nol alokasi/salinan diam-diam, nol lifetime permukaan, dan `check`/`validate`/`build` debug+release paritas (fixture `revise_closure_provenance_native.cat`, `revise_closure_provenance_workspace/`, negatif `revise_bad_closure_provenance_*.cat`). Tipe `fn` belum membedakan tangkapan pinjam/milik di tipenya sendiri: sema melacak literal pinjam sebagai view dan admission membuktikan non-escape untuk rute lain (fixture `revise_closure_collection_native.cat`, changelog 2026-12-23-closure-collection).

11. **F-string.** Bentuknya `f"titik = {pt}"`; `{{` dan `}}` menulis kurung literal. Ekspresi di dalam `{}` harus punya kontrak `Show` (butir 3), diperiksa saat compile, dan f-string diperluas saat compile menjadi penambahan string tanpa parser format di runtime. **Tidak ada mini-bahasa format** (`{x:spec}`): pemformatan angka dan lebar memakai method biasa di stdlib. Ini adalah revisi eksplisit dari ringkasan chat sebelumnya yang menyebut `{expr:spec}` — spec membutuhkan tata bahasa kedua yang tidak bisa didefinisikan tanpa mengarang dan bertentangan dengan Simple — dan supersedes penundaan f-string di §12 serta jadwal v0.4 di §18 sebagai keputusan bentuk; irisan frontend terimplementasi (lexer bermode nested, sema wajib `Show`, HIR/MIR/LIR tag `FString.format`, fixture `closure_fstring/`); lowering native interpolasi Show bawaan (semua lebar integer, Bool, Char sebagai dirinya, Float dirender seperti print, Str/String dipinjam) dan interpolasi `@derive(Show)` dalam bentuk konstruksi (butir 3, keputusan 23 Des 2026) terimplementasi di backend default menjadi String owned, sedangkan interpolasi tipe Show tulisan tangan/kontainer ditolak bernama di admission (interpolasi `value.show()` jalan).

12. **`Char`, `String`, dan `Unit`.** `Char` adalah satu Unicode scalar value, bukan byte; byte memakai `UInt8`. `String` selalu UTF-8 valid dan tidak bisa diindeks dengan bilangan, karena posisi byte dan posisi karakter berbeda; aksesnya lewat iterasi eksplisit (view range byte `Str` adalah permukaan byte yang dinyatakan terang-terangan, bukan indeks karakter; Cat tidak punya method posisi byte di teks menurut keputusan desain teratifikasi 20 Des 2026 — pertanyaan awal/akhir dijawab `starts_with`/`ends_with`/`scan`/view range, cari/hitung/mengandung dijawab `contains`/`scan` — dan nama lamanya dihapus dari permukaan aktif 23 Des 2026 (tanpa registrasi builtin/diagnostik khusus; method teks tak dikenal adalah error umum bertutor bentuk yang sah itu), menggantikan kalimat permukaan method byte sebelumnya). `Unit` adalah tipe nilai kosong, ditulis `()`, dan boleh disimpan sebagai nilai; fungsi tanpa tipe kembalian mengembalikan `Unit`. Implementasi (19 Des 2026, irisan scalar-final): `Char` scalar, penolakan indeks bilangan atas `String`/`Str` dengan diagnostik UTF-8 eksplisit (iterasi byte eksplisit `scan`, view range byte `Str`, tanpa method posisi byte di teks sejak 20 Des 2026, nama lamanya dihapus dari permukaan aktif 23 Des 2026; permukaan iterasi scalar yang menghasilkan `Char` belum diputuskan dan belum ada), dan `Unit` sebagai nilai tersimpan di frontend (binding, parameter, field shape, payload choice, elemen tuple, `Maybe[Unit]`/`Result[Unit, E]`, payload Arena/Pool, `ref Unit`, `static`, `==`/`!=`) terimplementasi dan terlacak HIR/MIR/LIR; elemen koleksi `Vec[Unit]`/`Span[Unit]`/`Array[Unit, N]` dan lowering native `Unit` tersimpan terimplementasi 21 Des 2026 (slot dummy satu byte; kesetaraan `Unit` ter-lowering konstan di backend default). Keputusan desain teratifikasi 24 Des 2026 menutup konflik posisi `Unit` di `Set`/`Map`/`Queue` (bagian akhir dokumen; spec/semantics butir 11 selesai): `Unit` punya `Hash`+`Equal` builtin (hash konstanta tetap, equality selalu `true`), jadi `Set[Unit]`/`Map[Unit, V]` sah sama seperti `Queue[Unit]`/value `Map[K, Unit]` yang sudah native, dan `@derive(Hash, Equal)` pada shape berfield `Unit` sah (field itu menyumbang konstanta hash dan equality `true`). Keputusan desain teratifikasi 25 Des 2026 (bagian akhir dokumen) memperluasnya ke semua tipe zero-size: shape kosong dan shape semua field zero-size berukuran 0/alignment 1, sah di semua kontainer dan generik, `@derive(Hash, Equal)`-nya hash konstanta tetap dan equality selalu `true` sejajar `Unit`, representasi awal slot dummy internal satu byte (bukan layout/ABI, alamat unik bukan janji), optimasi count-only tanpa alokasi menyusul, dan `foreign c` tetap tertutup untuknya. Aritmetika `Char` tidak diputuskan oleh butir ini dan tetap terbuka.

13. **Overflow dan aritmetika eksplisit.** Overflow tidak pernah undefined behavior. Operator biasa (`+`, `-`, `*`, `/`, negasi, dan konversi menyempit lewat `as`) diperiksa di **semua mode**, termasuk release: di luar rentang berarti panic, dan pembagian dengan nol selalu panic (§6). Tidak ada saklar per mode yang mengubah perilaku ini; ini supersedes kebijakan lama §6/§18/§19/§20 (debug defect, release membungkus tanpa cek, penyempitan integer terpotong di release, `UInt*` selalu membungkus, dan `MIN / -1` membungkus ke `MIN` di release — `MIN / -1` kini overflow dan panic). Perilaku lain dipilih eksplisit lewat method: `checked_*` mengembalikan `Maybe`, `wrapping_*` melingkar tanpa cek, `saturating_*` tertahan di batas; konversi aman dari nilai luar tetap `x.to[T]()` yang mengembalikan `Maybe` (§20 butir 2). Compiler membuang cek yang terbukti tidak perlu (konstanta, batas loop, indeks yang sudah dibuktikan). Bilangan float mengikuti IEEE 754 dan tidak panic; konversi float ke integer tetap saturasi dengan NaN menjadi 0 (§20 butir 2). Keputusan ini memutuskan benturan antara aturan efisiensi release dan pilar Safe: cek keamanan (cek batas, cek overflow) dipertahankan di release dan dibuat semurah mungkin, bukan dimatikan. Harga: akumulasi seperti `total = total + x` tidak bisa dibuktikan aman, jadi cek tetap ada kecuali pemakai menulis `wrapping_add`; biayanya belum diukur. Implementasi: terimplementasi 19 Des 2026 di backend default `llvm-direct-lld` (legacy clang pensiun Fase 3, 20 Des 2026): operator biasa, negasi, geser kiri `<<`/`<<=` yang hasilnya di luar rentang (ditutup 20 Des 2026; batas jujur irisan 19 Des), dan cast `as` di luar rentang defect `claw.runtime.defect.integer_overflow` di semua mode termasuk `--release`; keluarga `checked_*`/`wrapping_*`/`saturating_*` (add/sub/mul/div/rem/neg) untuk 11 tipe integer; `MIN % -1` = 0 karena hasilnya dalam rentang; elisi cek hanya lewat optimizer LLVM, belum ada representasi proven-safe di MIR/LIR; `x.to[T]()` belum terimplementasi. Pilihan semantik yang tidak dienumerasi butir ini diratifikasi desain 19 Des 2026 23:54 WIB: enumerasi keluarga eksplisit adalah add/sub/mul/div/rem/neg; `MIN % -1` = 0 dan `checked_rem(MIN, -1)` = `Some(0)`; cast `as` defect juga untuk perubahan tanda selebar sama dan negatif signed ke unsigned lebih lebar; `checked_div`/`checked_rem` oleh nol = `None`, sedangkan `wrapping_*`/`saturating_*` div/rem oleh nol tetap defect pembagi-nol.

14. **Revisi Arena: `Pool[T, N]` sejajar `Arena[T]`.** Arena menyediakan alokasi massal yang dibebaskan sekaligus; `alloc` mengembalikan `Id[T]` (indeks + generasi), bukan `ref`, dan keamanan `reset` dibuktikan aturan borrow yang sudah ada tanpa analisis tambahan. Dua tipe memakai API identik — `alloc`, `try_alloc`, `get`, `get_mut`, `try_get`, `try_get_mut`, `reset`: `Arena[T]` adalah heap yang tumbuh, dan `Pool[T, N]` adalah penyimpanan inline sebanyak `N` slot tanpa heap dengan `N` konstanta compile-time. Pool penuh diperlakukan seperti OOM: `alloc` abort, `try_alloc` mengembalikan `Maybe[Id[T]]`. Pool tidak punya `free` per slot; alamat tetap didapat dengan menaruh pool di `static`. `alloc` dan `reset` butuh receiver `ref mut`; `get` dan `get_mut` meminjam arena, dan ref yang hidup melewati `alloc` atau `reset` ditolak; arena dan pool otomatis di-drop di akhir scope dengan urutan yang sama dengan `reset` (payload owned di-drop tepat sekali, urutan terbalik alokasi). Self-reference lewat `Id[T]`, bukan ref: menyimpan `Id[T]` di dalam payload tidak membuat arena meminjam dirinya sendiri, dan tidak ada ref yang disimpan di dalam arena atau pool — aturan tetap, bukan penundaan. Payload owned aman dan tipe elemen tidak dibatasi (butir 5); tidak ada arena campur tipe, kebutuhan campur tipe dipenuhi beberapa `Arena[T]`. Alamat stabil tidak dijanjikan untuk `Arena[T]` (implementasi bebas chunk atau realloc karena `alloc` butuh `ref mut`). Id basi atau id dari arena lain: `get` mensyaratkan id valid — id basi atau asing panic di debug, di release hanya bounds check sehingga salah pakai menjadi bug logika, bukan memory-unsafe; `try_get` tidak pernah panic, mengembalikan `Result[ref T, ArenaError]` dengan sebab kegagalan (`StaleId`/`ForeignId`/`OutOfBounds`, didiskriminasi `pick` exhaustive), dan cek generasi serta tag arena aktif di debug maupun release (§21). Return dan closure tidak punya aturan khusus; `get` menghasilkan borrow biasa yang ditangani borrow checker dataflow. Ini supersedes §21 butir 8 (pool/bump dicadangkan v1.x, konstruktor belum normatif): `Pool[T, N]` kini diputuskan sebagai tipe sejajar `Arena[T]`, dan bump campur tipe tetap ditolak sebagai keputusan desain. `try_get_mut` ada sebagai bagian API ini (ditegaskan dalam keputusan desain 19 Des 2026 19:13 WIB): semantiknya cermin `try_get` — `get_mut` panic pada id basi di debug karena pemanggil menjamin id valid, sedangkan `try_get_mut` tidak pernah panic, mengembalikan `Result[ref mut T, ArenaError]` dengan sebab kegagalan yang didiskriminasi `pick` exhaustive, dan cek generasi serta tag aktif di semua mode. Alasannya pola `x`/`try_x` yang seragam pada `alloc`/`get`/`get_mut` (Simple), tidak ada jendela balapan antara `try_get` lalu `get_mut` (Safe), dan satu pencarian saja (Fast). Implementasi: `Arena[T]`/`Id[T]` beserta `alloc`/`try_alloc`/`get`/`get_mut`/`try_get`/`try_get_mut`/`reset` sudah terimplementasi dan teruji (§21, STATUS); `Pool[T, N]` terlacak frontend (parser/sema/HIR/MIR/LIR tag `Pool.*`, kapasitas literal positif, siklus layout inline ditolak; irisan diterima G2-POOL-FRONTEND, fixture `revise_pool_basic.cat`) dan lowering native inline-nya terimplementasi di backend default sejak 21 Des 2026 (header tag+generasi+len lalu `N` slot payload di dalam nilai owner, tanpa heap; pool penuh abort/`None`, drop payload owned urutan terbalik saat `reset`/akhir scope, cek generasi+tag semua mode pada `try_get`/`try_get_mut`; irisan diterima G2-POOL-NATIVE, fixture `revise_pool_native.cat`); `static` Pool untuk alamat tetap diputuskan 21 Des 2026 dalam bentuk `take()`: deklarasi `static pool: Pool[Node, 64] = Pool[Node, 64].new()` diterima hanya bila payload `T` tidak butuh drop — kebutuhan drop `Pool[T, N]` mengikuti `T` (klasifikasi mengikuti API, bukan isi implementasinya; Pool tidak punya interior mutability di level bahasa karena semua perubahan butuh akses eksklusif), jadi `Pool[Node, 64]` dengan Node polos lolos tanpa mengubah aturan static, sedangkan `Pool[String, 64]` di `static` tetap ditolak karena jaminan drop saat program selesai tidak bisa dipenuhi (panic/abort melewatinya dan program embedded tidak pernah selesai; itu janji palsu dan melanggar Safe). Aturan lama tetap: `static` tidak boleh punya efek drop. Akses eksklusif hanya lewat `var taken = pool.take()`: `take()` adalah aturan umum untuk semua `static` yang tipenya punya method pengubah, bukan pengecualian Pool — static bersifat bersama secara default sehingga tidak ada yang bisa memanggil `alloc` langsung, `take()` mengambil akses eksklusif sekali untuk seluruh program memakai satu flag atomik per static, panggilan kedua panic di semua mode, dan sesudahnya pool biasa tanpa biaya tambahan per panggilan (Fast, Safe, Simple: satu aturan umum tanpa pengecualian). Penggunaan langsung static pool (method, borrow, atau nilai) ditolak bernama dengan hint `take()`; static skalar/teks tidak punya method pengubah, tetap dibaca langsung dan tidak punya `take()`. Tipe static yang diterima tetap whitelist skalar/teks ditambah `Pool[T, N]` payload tanpa drop; `static` Vec/shape tidak ikut diterima. Implementasi irisan ini: frontend (sema/HIR/MIR/LIR tag `Pool.take`) dan lowering native backend default (penyimpanan inline zeroed di alamat tetap tanpa heap, flag atomik per static, tag identitas dimintai saat `take()` pertama) teruji fixture `revise_pool_static_take.cat` dan panic `take()` kedua.

```cat proposal
shape Node {
    value: Int32
    next: Maybe[Id[Node]]
}

fn main() -> Int32 {
    var nodes: Arena[Node] = Arena[Node].new()
    val tail = nodes.alloc(Node { value: 2, next: None })
    val head = nodes.alloc(Node { value: 1, next: Some(tail) })
    println(nodes.get(head).value)
    nodes.reset()
    return 0
}
```

Contoh di atas adalah fence proposal: bentuk `Arena[T]`-nya sendiri sudah terimplementasi (§21), tetapi fence ini tidak dipakai sebagai bukti penerimaan baru.


---

## Keputusan modul 22 Des 2026: `share contract` dan literal view

Ringkas: `share contract` diekspor-diimpor sebagai kontrak itu sendiri beserta implementasi manualnya, dan literal `view shape` lintas modul ditolak outright.

Keputusan desain menetapkan dua hal yang sebelumnya terbuka:

1. **`share contract` diekspor-diimpor sebagai slice tersendiri.** Kontrak adalah antarmuka: tanpa ekspor, implementasi manual tidak menyeberang modul dan kontrak pustaka seperti `Show`/`Default` akan mentok. Pengimpor boleh menyebut kontrak impor (termasuk lewat alias) dalam bound `with T: Kontrak`, mengimplementasikannya untuk tipenya sendiri, dan memakai implementasi manual dari modul pendefinisi. Identitas kontrak adalah modul pendefinisinya, bukan ejaannya: alias adalah kontrak yang sama, kontrak bernama sama dari modul lain adalah kontrak berbeda. Implementasi manual menyeberang bersama `share shape`/`share choice` dan/atau `share contract`-nya; kontrak privat tidak bocor lewat shape bersama, dan shape privat tidak bocor lewat kontrak bersama. `share implements` tetap ditolak karena blok implements bukan item yang bisa diimpor, dan `share fn` di dalam implementasi kontrak tetap ditolak karena implementasi diekspor sebagai satu unit.
2. **Literal `view shape` lintas modul ditolak outright**, tanpa pengecualian, sama seperti literal shape biasa (§1). Literal view lokal di modul pendefinisi tetap sah; konstruksi dari modul lain lewat `share fn` factory modul pendefinisi. Keputusan ini hanya soal literal: pengecualian visibilitas field `view shape` yang masih ada adalah permukaan terpisah dan belum diputuskan.

## Keputusan deref 22 Des 2026: tanpa operator bintang, auto-deref penuh

Ringkas: Cat tidak punya operator deref `*`; `ref` dan `ref mut` dereference otomatis, satu cara saja (Simple).

Disetujui dalam keputusan desain rekomendasi ini pada 22 Des 2026. `ref`/`ref mut` sudah auto-deref untuk field dan method; operator bintang ala Rust hanya akan menjadi cara kedua untuk hal yang sama. Nilai skalar polos di balik pinjaman dipakai langsung dalam ekspresi — aritmetika, bitwise, unary, perbandingan, inisialisasi, assignment, return, dan argumen call membaca menembus pinjaman dan menyalin skalarnya. Assignment menembus `ref mut` (`value = 5`, `value += 1`) menulis ke pemilik. Agregat owned tidak pernah disalin keluar menembus pinjaman, karena itu memindahkan nilai dari penyimpanan pinjaman; `*value` ditolak parser dengan pesan tutor yang menunjuk ejaan auto-deref. Bila kelak ada kasus yang benar-benar perlu membedakan pinjamannya dari isinya, jalannya adalah method bernama jelas, bukan operator bintang yang ambigu dengan perkalian.

## Keputusan uninit var/val 22 Des 2026: definite assignment dataflow

Ringkas: `var` dan `val` boleh dideklarasikan tanpa inisialisasi, wajib diisi sebelum dipakai di mana pun, dan dataflow definite assignment yang membuktikannya di semua jalur; `val` tepat sekali di semua jalur lalu immutable.

Keputusan desain menetapkan: `var test_var: Int32` tanpa inisialisasi itu sah dan tidak punya nilai nol bawaan. Kalau tidak pernah diisi, ada warning. Kalau dipaksa dipakai sebelum diisi, ditolak dengan error bertutor. Inisialisasi boleh terjadi di tempat lain, misalnya `if true { test_var = 1 }`, dan sesudah itu pemakaian sah — dataflow harus paham variabel itu sudah diisi dan tidak menyimpulkan dari satu jalur saja: cabang kondisional yang hanya mengisi di satu sisi, scan yang mungkin kosong, dan badan loop yang membaca sebelum mengisi tetap ditolak sebagai mungkin-belum-diisi. Cabang literal yang mati tidak mengalir keluar, `pick` exhaustive dan `return`/`stop` dini dihitung sebagai jalur nyata, loop tanpa kondisi hanya keluar lewat `stop`, dan scan atas `Array` selalu masuk minimal sekali. Assignment majemuk dan pinjaman membaca nilai, jadi butuh inisialisasi dulu; mengisi lewat parameter `ref mut` tidak menginisialisasi variabel pemanggil. `val` juga boleh tanpa inisialisasi: wajib diisi tepat sekali di semua jalur (assignment kedua, assignment di jalur yang mungkin sudah terisi, dan assignment sesudah move ditolak), sesudah itu immutable; tanpa anotasi tipe, assignment pertama menginfer tipe seperti `var`. View deferred (`val r: ref T; r = ref x`) memperoleh pinjamannya pada assignment tunggal itu. Nilai owned yang hanya ada di sebagian jalur (diisi di satu cabang atau di-move di satu cabang) di-drop lewat drop-flag tersembunyi yang diset saat store dan dibersihkan saat move-out: tepat sekali, tidak pernah drop uninit, binding definite tidak membayar apa pun, dan jalur baca nol runtime check (Fast/Safe/Simple satu aturan).

## Keputusan nama tipe builtin 23 Des 2026: bebas kapital, fmt huruf kecil

Ringkas: nama tipe/kontrak builtin bebas kapital dan artinya sama; tipe buatan pengguna tetap PascalCase, import kapital tidak berubah, `claw fmt` merapikan builtin ke bentuk kecil.

Keputusan desain menetapkan: untuk tipe data, besar kecil hurufnya tidak masalah dan artinya sama, karena kapital terus-menerus menyulitkan programmer. Cakupannya dibatasi ke tipe bawaan: `int32`, `string`, `bool`, `vec`, `result`, dan sejenisnya (daftar tertutup §4) sama persis dengan bentuk kapitalnya di semua posisi tipe, termasuk bound kontrak builtin, `@derive(show)`, dan head associated (`arena[int32].new()`, `string.from(...)`, `int32.default()`, `x.to[int32]()`). Compiler menormalisasi ke satu identitas canonical; `claw fmt` menulis bentuk kecilnya. Tipe buatan pengguna tetap PascalCase (`point` ditolak bertutor), aturan import kapital tidak berubah, dan varian builtin `Ok`/`Fail`/`Some`/`None` tetap kapital. Nama variabel/fungsi yang sama dengan ejaan kecil builtin tetap sah dan tidak ambigu: binding menaungi head associated di scope-nya.
---

## Keputusan self-hosting 23 Des 2026: mulai 0.5, penuh menuju 1.0

Ringkas: Self-hosting Cat dimulai pada 0.5 (lexer/parser ditulis dalam Cat sesudah prasyarat stdlib Cat/IO/Set-Map/foreign pada 0.4) dan self-hosted penuh menuju 1.0 lewat sema/ownership/backend; selesai bila stage1 hasil bootstrap meng-compile dirinya menjadi stage2, stage2 membangun stage3 yang setara, dan gate penuh hijau; LLVM/LLD tetap library asing dan Claw C++ tetap bootstrap sampai stage2 terbukti.

Keputusan desain menetapkan pada 23 Des 2026: Cat self-hosting mulai versi 0.5 dan self-hosted penuh menuju 1.0. Keputusan ini supersedes penempatan lama self-hosting sesudah v1 — baris v1.x pada tabel §18, prasyarat pustaka standar sebagai gerbang v1, urutan v1.1 (pustaka standar/tooling) lalu v1.2 (bootstrap) pada roadmap pasca-v1, dan rumusan stdlib ditulis Cat sendiri "mendekati versi major". `rewrite` (macro) tidak diubah keputusan ini dan tetap v1.x. Ini keputusan staging, bukan bukti implementasi: tidak ada pekerjaan self-hosting yang dimulai oleh catatan ini, status sintaks/lampiran/ledger tidak berubah, dan tidak ada tanggal target yang dijanjikan.

| Tahap | Isi | Bukti selesai |
| --- | --- | --- |
| 0.1–0.3 | Pematangan bahasa dan lowering | Gate bahasa/lowering yang berlaku hijau |
| 0.4 | Prasyarat self-hosting: stdlib ditulis dalam Cat — file I/O, string builder, `Vec`, `Set`/`Map` — dan akses `foreign` yang cukup untuk kebutuhan compiler | Compiler Cat bisa ditulis hanya dengan stdlib dan foreign ini |
| 0.5 | Self-hosting dimulai: lexer dan parser ditulis dalam Cat | Lexer/parser Cat lolos gate yang sama dengan padanan bootstrap-nya |
| sesudah 0.5 menuju 1.0 | Lanjut sema/ownership, lalu backend, ditulis dalam Cat; stage1 self-compile dan stage2 setara terbukti sebelum 1.0 | Definisi selesai di bawah |
| 1.0 | Self-hosted penuh | Definisi selesai di bawah terpenuhi |

**Definisi selesai.** Stage0 adalah Claw C++ bootstrap yang meng-compile sumber compiler Cat menjadi stage1; stage1 hasil bootstrap itu meng-compile dirinya sendiri menjadi stage2; stage2 membangun stage3 yang setara dengan stage2; dan gate penuh hijau. Self-hosted penuh menuju 1.0 berarti definisi ini terpenuhi sebelum 1.0 dinyatakan, bukan sekadar sebagian compiler sudah ditulis dalam Cat.

**Batas yang tetap.** LLVM dan LLD tetap library asing: yang ditulis dalam Cat adalah compiler Cat-nya, bukan pengganti LLVM/LLD, dan backend tetap memakai keduanya sebagai library asing lewat batas foreign yang sama. Claw C++ adalah bootstrap sampai stage2 terbukti dan tidak dihapus sebelum bukti itu ada; penghapusannya sesudah bukti adalah keputusan tersendiri, bukan akibat otomatis catatan ini.

---

## Keputusan Set/Map/Queue 24 Des 2026: `Hash` + `Equal`, urutan insertion, permukaan minimal

Ringkas: Disetujui dalam keputusan desain rekomendasi pada 24 Des 2026 — kunci `Set`/`Map` memakai dua kontrak builtin `Hash` dan `Equal` (bukan satu kontrak gabungan), iterasi mengikuti urutan insertion secara deterministik, permukaan method minimal `insert`/`get`/`contains`/`remove`/`len`/`is_empty` plus `scan`, `Queue` mencerminkan `Vec` (`push`/`try_push`/`pop`), literal `set(...)`/`map{...}` adalah konstruksi `Set`/`Map`, dan literal `Queue` staged (`Queue[T].default()` + `push` adalah satu-satunya cara hari ini).

**Status jujur.** Keputusan desain teratifikasi 24 Des 2026 ini diterima compiler pada gate integrasi hari yang sama: frontend + storage buffer insertion-order + lowering native exact debug+release (`revise_set_map_queue_native.cat`) + fault-injection OOM, dan lima label ledger `G2-PRD-2-SET/MAP/QUEUE/HASH-EQUALITY/EQUALITY` naik `[diterima compiler]`. Batasnya tetap sempit: literal Queue, indeks, `in`, capacity/clear/reserve, dan `Show` kontainer ini belum diputuskan dan ditolak bernama (`Map.get_mut` diputuskan kemudian 26 Des 2026, bagian akhir dokumen ini; `Set` tetap tanpa `get_mut`); pencarian linear terfilter hash belum dibenchmark. Daftar probe adversarial dan hasil gate ada di changelog `docs/changelog/2026-12-24-set-map-queue-hash-equal.md`.

**Kontrak `Hash` dan `Equal`.**

- `Hash` adalah kontrak builtin dengan satu method `fn hash(self: ref) -> UInt64`; `Equal` adalah kontrak builtin dengan satu method `fn equal(self: ref, other: ref Self) -> Bool`. Keduanya masuk daftar builtin bebas kapital (§4) dan boleh ditulis sebagai bound generik, misalnya `with K: Hash, K: Equal`.
- Implementasi builtin: semua lebar integer (`Int8`–`Int128`, `UInt8`–`UInt128`, `USize`, alias `Int`/`UInt`), `Bool`, `Char`, teks owned `String` (hash/kesamaan atas byte UTF-8-nya), dan `Unit` (keputusan desain teratifikasi 24 Des 2026: hash-nya satu konstanta tetap untuk semua nilai `Unit` dan equality-nya selalu `true` — satu-satunya nilai yang ada memang sama dengan dirinya; tidak ada memori elemen yang dibaca). Akibatnya `Set[Unit]` sah dan berisi paling banyak satu elemen (insert kedua adalah duplikat biasa), `Map[Unit, V]` sah dengan tepat satu kunci (insert mengganti value dan mengembalikan value lama seperti kunci duplikat lain), dan field `Unit` pada shape `@derive(Hash, Equal)` menyumbang konstanta hash itu dan equality `true`. `Str` juga `Hash`/`Equal` sebagai nilai pinjaman untuk perbandingan, tetapi elemen borrowed tetap tidak disimpan: `Set[Str]`/`Map[Str, V]` ditolak seperti elemen borrowed lain (§22 butir 5); kunci teks yang disimpan adalah `String`.
- `Float32`/`Float64`/`Float128` bukan kunci: tidak ada `Hash`/`Equal` builtin untuk float, jadi `Set[Float64]` dan `Map[Float64, V]` ditolak di `check` dengan tutor memakai kunci integer/teks atau membungkus bit pattern secara eksplisit. Alasannya `NaN != NaN` dan `0.0 == -0.0` membuat kesamaan float tidak bisa menjadi identitas kunci yang sehat (Safe).
- Shape buatan pengguna mendapat keduanya lewat `@derive(Hash, Equal)` (masing-masing boleh di-derive sendiri-sendiri): compiler memeriksa setiap field punya kontrak itu, hash menggabungkan hash field menurut urutan deklarasi, dan kesamaan membandingkan field per field. Shape generik derive-nya kondisional pada parameter tipenya, sama seperti derive `Show`/`Default`. Derive untuk `choice` tidak diputuskan di sini dan tetap staged bernama; `choice` yang jadi kunci menulis `implements ... with Hash` dan `implements ... with Equal` manual.
- Implementasi manual selalu boleh (`implements Tipe with Hash { ... }`), tunduk aturan orphan dan larangan overlap §22 butir 2; derive dan manual untuk pasangan (tipe, kontrak) yang sama adalah overlap dan ditolak.
- Invariant kontrak: bila `a.equal(ref b)` benar maka `a.hash() == b.hash()` wajib benar. Compiler tidak membuktikan invariant ini untuk implementasi manual; melanggarnya adalah bug logika program (kunci bisa tidak ketemu), tidak pernah memory-unsafe — identitas selalu diputuskan `Equal`, hash hanya memilih ember. Nilai hash builtin bukan kontrak program: jangan disimpan atau diandalkan antar versi compiler; yang dijamin hanya invariant di atas dan determinisme dalam satu eksekusi program yang sama.
- `Equal` tidak menambah operator baru: `==`/`!=` mengikuti aturan yang sudah ada (method `equal` tulisan tangan/derive yang mengembalikan `Bool` adalah method yang sama yang dipakai operator pada tipe yang mendukungnya). `Set`/`Map`/`Queue`/`Vec` sendiri tidak punya `Hash`/`Equal`/`Show` yang diputuskan di sini, jadi kontainer sebagai kunci ditolak bernama sampai diputuskan tersendiri.

**Urutan dan duplikat.**

- Urutan iterasi adalah urutan insertion pertama, deterministik: tidak bergantung pada nilai hash, collision, kapasitas, atau rehash. `scan` mengunjungi elemen/entri persis urutan itu.
- Duplikat mempertahankan kunci dan posisi pertama. Pada `Set`, insert elemen yang sudah ada tidak mengubah set. Pada `Map`, insert kunci yang sudah ada mengganti value-nya, kunci tersimpan dan posisinya tidak berubah, dan value lama dikembalikan ke pemanggil. Literal dievaluasi sebagai insert berurutan dari kiri ke kanan, jadi aturan yang sama berlaku di literal: `map{1: 10, 1: 20}` berisi satu entri berkunci `1` di posisi pertama dengan value `20`, dan value lama `10` di-drop tepat sekali karena tidak ada penerima; elemen duplikat `set(1, 1)` yang kedua di-drop tepat sekali.
- `remove` menghapus posisi entri itu; insert ulang kunci yang sama sesudah remove adalah insertion baru di akhir urutan. Tidak ada tombstone yang terlihat program: urutan scan sesudah remove adalah urutan insertion entri yang tersisa.

**Permukaan `Set[T]`** (syarat `T: Hash` dan `T: Equal`, dicek di `check` pada literal dan setiap method; elemen borrowed/`Float128` ditolak bernama mengikuti §22 butir 5; `Unit` sah sebagai elemen lewat `Hash`+`Equal` builtin-nya — keputusan desain teratifikasi 24 Des 2026 di bawah — dan set-nya berisi paling banyak satu elemen).

- Konstruksi literal `set(a, b, c)`; `set()` kosong butuh konteks tipe `Set[T]` dari anotasi/parameter/return, atau kosong lewat kontrak `Default` kontainer `Set[T].default()` (sama seperti `Vec[T].default()`/`Queue[T].default()`). Tidak ada nama konstruktor `new`/`from`.
- `insert(value: T) -> Bool` pada receiver `ref mut`: `true` bila elemen baru masuk, `false` bila sudah ada (set tidak berubah dan nilai yang dimasukkan di-drop tepat sekali). Kegagalan alokasi abort, sama seperti `push` `Vec` dan konstruksi literal; tidak ada `try_insert` yang diputuskan.
- `contains(value: ref T) -> Bool` pada receiver `ref`; `remove(value: ref T) -> Bool` pada receiver `ref mut`: `true` bila elemen ada dan terhapus (elemen tersimpan di-drop tepat sekali), `false` bila tidak ada.
- `len() -> USize` dan `is_empty() -> Bool` pada receiver `ref`.
- `scan item over set` meminjam set selama scan; elemen terikat sebagai `ref T` (plain maupun owned, tanpa salinan). Selama pinjaman scan/get hidup, `insert`/`remove` ditolak aturan borrow biasa karena receiver-nya `ref mut` eksklusif.

**Permukaan `Map[K, V]`** (syarat `K: Hash` dan `K: Equal`; `V` bebas termasuk tipe dengan drop; kunci/value borrowed dan `Float128` ditolak bernama; `Unit` sah sebagai kunci lewat `Hash`+`Equal` builtin-nya — satu kunci, insert mengganti value — dan sebagai value, keputusan desain teratifikasi 24 Des 2026 di bawah).

- Konstruksi literal `map{k: v, ...}`; `map{}` kosong butuh konteks tipe `Map[K, V]`, atau kosong lewat kontrak `Default` kontainer `Map[K, V].default()`. Tidak ada nama konstruktor `new`/`from`.
- `insert(key: K, value: V) -> Maybe[V]` pada receiver `ref mut`, hasilnya must-use: `None` bila kunci baru, `Some(value_lama)` bila kunci sudah ada (value diganti, kunci tersimpan dan posisinya dipertahankan, argumen kunci yang baru di-drop tepat sekali, value lama berpindah ke pemanggil dan tidak di-drop di dalam map). Kegagalan alokasi abort; tidak ada `try_insert`.
- `get(key: ref K) -> Maybe[ref V]` pada receiver `ref`, hasilnya must-use: `Some` meminjam value tersimpan selama pinjaman receiver hidup, `None` bila kunci tidak ada; `get` tidak pernah panic dan tidak memasukkan apa pun. `contains(key: ref K) -> Bool` pada receiver `ref`. Lookup memakai `ref K` persis tipe kuncinya — lookup kunci `String` dengan `Str` pinjaman tidak diputuskan di sini dan tidak boleh dikarang sebagai overload diam-diam.
- `remove(key: ref K) -> Maybe[V]` pada receiver `ref mut`, hasilnya must-use: `Some(value)` memindahkan value keluar (kunci tersimpan di-drop tepat sekali, value tidak di-drop di dalam map), `None` bila kunci tidak ada.
- `len() -> USize`, `is_empty() -> Bool` pada receiver `ref`.
- `scan entry over map` meminjam map selama scan dan mengikat `entry` sebagai `ref (K, V)`: `entry.0` kunci tersimpan dan `entry.1` value-nya, keduanya pinjaman baca — kunci tidak pernah bisa diubah di dalam map, jadi hash kunci tersimpan tidak bisa dirusak dari luar (Safe). Pada keputusan 24 Des ini belum ada `get_mut`; mengubah value adalah `insert` ulang (value lama kembali) atau `remove` lalu `insert`. `Map.get_mut` diratifikasi kemudian 26 Des 2026 (bagian akhir); `Set` tetap tanpa `get_mut` karena elemennya adalah kunci.

**Permukaan `Queue[T]`** (tanpa syarat `Hash`/`Equal`; elemen bebas termasuk drop, borrowed/`Float128` ditolak bernama; `Queue[Unit]` sah dan native dengan slot dummy satu byte seperti `Vec[Unit]`, keputusan desain teratifikasi 24 Des 2026 di bawah).

- Konstruksi `Queue[T].default()` (kontrak `Default` kontainer: antrean kosong), lalu `push`. Literal `Queue` staged: bentuk literal apa pun untuk `Queue` ditolak bernama dengan tutor `Queue[T].default()` + `push`, dan `Queue.new()` bukan bentuk Cat. Konsistensi literal dengan `vec`/`set`/`map` adalah keputusan masa depan, bukan janji bentuk.
- `push(value: T)` pada receiver `ref mut` menambah di belakang, tanpa nilai return; kegagalan alokasi abort. `try_push(value: T) -> Maybe[T]` cermin `Vec`: `None` tersimpan, `Some(value)` gagal alokasi dan antrean tidak berubah, must-use. `pop() -> Maybe[T]` pada receiver `ref mut` memindahkan elemen paling depan keluar, `None` bila kosong dan tidak pernah panic, must-use. Urutan `pop` adalah FIFO persis urutan `push` yang belum di-`pop`.
- `len() -> USize`, `is_empty() -> Bool` pada receiver `ref`; `scan item over queue` meminjam antrean dan mengunjungi elemen depan ke belakang sebagai `ref T` (plain maupun owned) tanpa mengeluarkannya. Selama pinjaman scan hidup, `push`/`try_push`/`pop` ditolak aturan borrow biasa.

**Keputusan `Unit` di `Set`/`Map`/`Queue` (keputusan desain teratifikasi, 24 Des 2026).** Konflik yang tercatat hari yang sama — teks permukaan di atas semula menyatakan elemen `Unit` `Set` ditolak bernama dan `Unit` di `Map`/`Queue` staged, sedangkan compiler menjalankan `Queue[Unit]`/value `Map[K, Unit]` native dan menolak `Set[Unit]`/kunci `Map[Unit, V]` hanya lewat gerbang `Hash`/`Equal` — ditutup penulis dengan memilih opsi (c): `Unit` mendapat `Hash`+`Equal` builtin. Hash `Unit` adalah satu konstanta tetap untuk semua nilai `Unit` dan equality-nya selalu `true`, tanpa membaca memori elemen zero-size. Konsekuensinya persis semantik umum di atas, tanpa kasus khusus: `Set[Unit]` berisi paling banyak satu elemen dan insert kedua adalah duplikat (argumen di-drop tepat sekali, `insert` mengembalikan `false`); `Map[Unit, V]` punya tepat satu kunci dan insert mengganti value sambil mengembalikan value lama `Maybe[V]` must-use; `remove` lalu insert lagi berjalan seperti kunci lain; `@derive(Hash, Equal)` pada shape berfield `Unit` sah, field itu menyumbang konstanta hash dan equality `true`; bound generik `with T: Hash`/`T: Equal` terinstansiasi `Unit` sah. `Queue[Unit]` dan value `Map[K, Unit]` tetap native apa adanya (slot dummy satu byte seperti `Vec[Unit]`; §22 butir 5 elemen koleksi tidak dibatasi, butir 12 `Unit` nilai tersimpan). `Float` tetap bukan kunci. Bukti: fixture native `revise_smq_unit_hash_equal.cat` exact debug+release di samping `revise_smq_unit_elements.cat`, changelog `2026-12-24-unit-hash-equal.md`; cermin di spec/semantics butir 11 (selesai).

**Yang sengaja tidak ada.** Permukaan di atas adalah seluruh permukaan yang diputuskan: `capacity`/`has_capacity`/`reserve`/`shrink_to_fit`/`clear`/`truncate`, indeks `map[k]`/`set[i]`/`queue[i]`, operator `in` untuk keanggotaan, dan `Show` untuk `Set`/`Map`/`Queue` tidak diputuskan di sini (`Map.get_mut` diputuskan 26 Des 2026, bagian akhir) dan tetap ditolak bernama dengan tutor permukaan di atas (`get`/`contains`/`scan`) sampai kebutuhan nyata meratifikasinya satu per satu — satu cara best practice saja (Simple), dan tidak ada method yang diterima diam-diam lalu gagal di backend.

**Drop dan OOM.** Kontainer yang di-drop men-drop elemen/entri tersisa tepat sekali dalam urutan terbalik dari urutan scan-nya. Nilai yang berpindah keluar (`pop`, `remove` `Map`, value lama dari `insert` `Map`) tidak di-drop di dalam kontainer; nilai yang ditolak masuk (duplikat `Set`, kunci baru pada insert `Map` duplikat, duplikat literal) di-drop tepat sekali oleh operasi itu. Konstruksi literal dan pertumbuhan yang gagal alokasi abort deterministik seperti `vec[...]`/`Vec.push`; hanya `Queue.try_push` (cermin `Vec.try_push`) yang mengembalikan elemennya pada kegagalan alokasi.

```cat proposal
@derive(Hash, Equal)
shape Point {
    x: Int32
    y: Int32
}

fn main() -> Int32 {
    var seen = set(10, 20, 10)              // Set[Int32], len 2, scan 10 lalu 20
    val added = seen.insert(30)             // true
    val again = seen.insert(20)             // false, posisi 20 tidak berubah
    var scores = map{"a".to_string(): 1}    // Map[String, Int32]
    val old = scores.insert("a".to_string(), 2)  // Some(1), kunci+posisi pertama dipertahankan
    var queue: Queue[Int32] = Queue[Int32].default()
    queue.push(1)
    val front = queue.pop()                 // Some(1)
    return 0
}
```

Contoh di atas fence proposal bentuk yang diputuskan; bukti penerimaannya adalah fixture native exact dan gate di changelog, bukan contoh ini.

---

## Keputusan zero-size 25 Des 2026: semantik dulu, slot dummy, optimasi menyusul

Ringkas: Keputusan desain menetapkan 25 Des 2026 — "Tetap dummy dulu, buktikan semantik, optimasi tanpa alokasi menyusul." Tipe zero-size sah di semua kontainer dan generik; representasi awalnya slot dummy internal satu byte; optimasi count-only tanpa alokasi menyusul tanpa mengubah semantik.

**Semantik.** Shape kosong (`shape Empty {}`) dan shape yang semua field-nya zero-size (mis. `shape OnlyUnit { u: Unit }`, bersarang termasuk shape generik terinstansiasi zero-size seperti `Wrap[Empty]`) berukuran tipe 0 dengan alignment 1. Tipe seperti itu sah sebagai elemen/payload `Vec`/`Array`/`Span`/`Set`/`Map`/`Queue`/`Arena`/`Pool` (termasuk kunci dan value `Map`), field shape, dan argumen tipe generik pada fn/metode/shape generik — satu aturan untuk semua kontainer, tanpa pengecualian per kontainer (asimetri lama `Arena[Empty]` jalan sedangkan kontainer lain ditolak bernama, tercatat di changelog `2026-12-24-queue-zero-size-element-staged.md`, ditutup keputusan ini dengan memilih opsi (a) slot dummy generik di sana, disempurnakan di bawah). `@derive(Hash, Equal)` pada tipe zero-size adalah hash satu konstanta tetap dan equality selalu `true`, sejajar `Unit` (24 Des 2026), tanpa membaca memori elemen; konsekuensinya persis semantik umum: `Set[Empty]` berisi paling banyak satu elemen (insert kedua duplikat biasa), `Map[Empty, V]` tepat satu kunci (insert mengganti value dan mengembalikan value lama), dan field zero-size ikut derive shape lain menyumbang konstanta/`true` itu. Drop nilai zero-size adalah no-op (tidak ada field owned yang bisa hidup di tipe berukuran 0); drop kontainer tetap membebaskan buffer-nya tepat sekali dan men-drop elemen owned lain seperti biasa.

**Alamat unik bukan janji bahasa.** Program tidak boleh bergantung pada alamat elemen zero-size yang berbeda-beda, dan dokumen ini tidak menjanjikannya: permukaan Cat tidak punya operasi alamat, jadi tidak ada invariant alamat yang perlu dijaga. `ref Empty` hasil `scan`/`get`/indeks adalah pinjaman biasa yang tunduk aturan borrow yang sama (mutasi owner selama pinjaman hidup tetap ditolak, `CAT0202`); yang dijamin hanya nilai dan urutan/len kontainernya.

**Representasi awal (bukan layout/ABI bahasa).** Implementasi hari ini menyimpan tiap elemen zero-size di slot dummy berstride 1 byte internal — biaya jujurnya 1 byte per elemen ditambah alokasi buffer kontainer seperti elemen lain (growth/`try_push`/OOM berperilaku persis seperti elemen berukuran 1: `push`/`insert` abort bernama saat alokasi gagal, `try_push` mengembalikan elemennya). Byte dummy tidak pernah dibaca atau ditulis sebagai nilai: load/store nilai zero-size mengakses 0 byte, hash/equality tidak menyentuh slot, drop no-op; buffer growth boleh menyalin slot secara bitwise seperti slot lain, tetapi isinya tidak pernah ditafsirkan. Stride dummy ini bukan layout bahasa, bukan ABI, dan tidak terekspos ke permukaan (tidak ada kapasitas byte yang bisa diamati program), sehingga representasi boleh diganti tanpa mengubah program yang sah. Satu sumber kebenaran stride dipakai semua kontainer: `direct_slot_stride` di backend (`admission.h`, cermin frontend `storedSlotStrideBytes` di layout Array/Pool); tidak ada cabang stride per kontainer.

**Optimasi menyusul, tanpa ubah semantik.** Target optimasinya adalah representasi count-only tanpa alokasi ala Rust (di bawah): kontainer zero-size hanya menyimpan len, tanpa buffer elemen. Itu pekerjaan optimasi berikutnya, bukan sekarang, dan tidak boleh mengubah semantik di atas — termasuk perilaku OOM yang terlihat program harus diputuskan ulang secara eksplisit saat optimasi itu dikerjakan (push yang tidak mengalokasi tidak bisa gagal alokasi), bukan berubah diam-diam.

**FFI tidak dibuka.** Tipe zero-size tetap ditolak di signature `foreign c` seperti agregat lain (`CAT0115`, bertutor konversi di wrapper): slot dummy internal bukan layout C, dan tidak ada ABI C untuk struct kosong yang portabel untuk dijanjikan.

**Piagam: pinjam mekanisme, tolak biaya permukaan.** Rust membuktikan tipe zero-size (ZST) count-only bisa tanpa alokasi sama sekali — itu target optimasi Cat, bukan titik mulai, karena membuktikan semantik di semua kontainer lebih dulu (Safe) dan dummy satu byte adalah mekanisme yang sudah terbukti untuk `Unit`/`Arena[Empty]` tanpa cabang khusus per operasi (Fast cukup untuk sekarang: 1 byte/elemen, tanpa cek tambahan). C punya struct kosong sebagai ekstensi GNU berukuran 0, tetapi tidak portabel dan alamatnya tidak unik — Cat tidak meminjam janji alamat/ABI-nya. Zig punya `void`/tipe zero-bit sebagai warga kelas satu — Cat meminjam keberaniannya menjadikan zero-size sah di mana-mana, tanpa menambah konsep permukaan baru: tidak ada konsep alamat, stride, atau ukuran yang harus dipelajari pemakai (Simple: satu aturan, elemen bebas termasuk zero-size, §22 butir 5). Batas yang tetap staged bernama di luar keputusan ini: tangkapan closure zero-size (batas closure lama, bukan dibuka di sini).

Bukti: fixture native `revise_zero_size_containers.cat` exact debug+release (semua kontainer, generik fn/metode/shape, derive Hash/Equal/Show/Default, duplikat Set/Map, scan/get/pop/replace/remove dan urutan, Arena/Pool reset dan id basi, field shape, kontainer bersarang), fault-injection OOM `Vec`/`Queue[Empty]` `try_push` mengembalikan elemen dan `push`/`Set`/`Map` insert abort bernama, penolakan `foreign c` dan mutasi owner saat scan (`CAT0202`) terpin, changelog `2026-12-25-zero-size-containers.md`.

---

## Keputusan `Map.get_mut` 26 Des 2026: cermin `get`, `Set` tetap tanpa

Ringkas: Disetujui dalam keputusan desain 26 Des 2026 `Map.get_mut(ref K) -> Maybe[ref mut V]` pada receiver `ref mut` sebagai cermin `get`, kunci read-only, borrow value eksklusif terikat owner, absent `None` must-use; `Set` tetap tanpa `get_mut` karena elemennya adalah kunci, dan assignment langsung `get_mut(...) = value` tetap keputusan tertunda terpisah.

Disetujui dalam keputusan desain 26 Des 2026 bentuk persis
`Map.get_mut(ref K) -> Maybe[ref mut V]` pada receiver
`ref mut`, cermin `get(ref K) -> Maybe[ref V]`. Dinilai
bertiga: Fast — satu pencarian yang sama dengan `get`
(hash tersimpan menyaring, `Equal` memutuskan), tanpa
alokasi, tanpa hash ulang, tanpa membangun value baru untuk
mutasi kecil; Safe — kunci tetap read-only (argumen persis
`ref K`; kunci owned/`ref mut` ditolak bernama berkode),
borrow value eksklusif terikat owner Map sehingga
insert/remove/move/reassign owner dan get/get_mut lain
selama borrow hidup ditolak `CAT0202` di `check`, kunci dan
hash tersimpan tidak pernah terjangkau lewat borrow value;
Simple — satu bentuk cermin `get` dan `try_get_mut`
Arena/Pool, absent adalah `None` must-use (tidak pernah
insert/panic), urutan insertion tidak berubah, mutasi
terlihat `get`/`scan` sesudah borrow berakhir, value
owned/carrier/choice/Pool diganti di tempat lewat binding
`Some(cell)` dengan value lama di-drop tepat sekali.

`Set` tetap tanpa `get_mut`: elemen Set adalah kuncinya,
jadi borrow mutabel atasnya bisa mengubah nilai yang hash
tersimpannya dihitung darinya dan elemen tidak akan pernah
ketemu lagi; `Set.get_mut` ditolak bernama dengan alasan itu
dan tutor `remove` + `insert`. Assignment langsung
`get_mut(...) = value` tetap keputusan tertunda terpisah:
tidak diimplementasikan di irisan ini, ditolak bernama
bertutor bentuk sah (bind `Maybe`-nya lalu `pick`, atau
`pick` langsung, dan tulis lewat binding `Some(cell)`).

Bukti: fixture native `revise_map_get_mut_native.cat` dan
`revise_map_get_mut_workspace/` exact debug+release (value
skalar/String/shape/Vec/`Maybe`/choice/Pool, collision Hash
manual konstan, kunci generik berbatas Hash/Equal, method
shape berisi Map, return dari fn `ref mut Map`, tangkapan
closure, lintas modul `share`), fixture negatif frontend
untuk tiap konflik owner dan bentuk kunci/receiver/arity
salah, changelog `2026-12-26-map-get-mut`. Label ledger
`G2-PRD-2-MAP` tidak berubah; cakupannya meluas ke method
ini.

