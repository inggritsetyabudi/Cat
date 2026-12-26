# spec/semantics — semantik normatif keputusan final

Dokumen ini adalah kontrak semantik normatif untuk 13 keputusan final
penulis (19 Desember 2026), revisi Arena/`Pool[T, N]` termasuk butir 14
`static` + `take()` (21 Desember 2026), dan keputusan `Set`/`Map`/`Queue`
(24 Desember 2026, butir 15 di bawah), sebagaimana diputuskan di
[`docs/design/prd/PRD.md`](../../docs/design/prd/PRD.md)
[bagian 21](../../docs/design/prd/PRD.md#21-arena-final-arenat-dan-idt) dan
[bagian 22](../../docs/design/prd/PRD.md#22-keputusan-final-19-desember-2026-13-keputusan-dan-revisi-arena).
Aturan di bawah ditulis dalam sintaks Cat yang sebenarnya (`val`/`var`,
`ref`/`ref mut`, `pick`, `Maybe[T]`/`Result[T, E]`); contoh bergaya bahasa
lain di dokumen keputusan sumber adalah ilustrasi dan tidak normatif.

Otoritas: PRD menang untuk desain yang diputuskan. Keadaan implementasi
hari ini dirujuk dari ledger G2
[`docs/design/FEATURE-STATUS.md`](../../docs/design/FEATURE-STATUS.md) dan
[`docs/compiler/STATUS.md`](../../docs/compiler/STATUS.md); permukaan yang
terimplementasi dan teruji juga diringkas di
[`SPEC.md`](../../spec/SPEC.md). Dokumen ini tidak menaikkan label G2 mana pun:
label per butir di bawah menyalin label atom ledger, dan bila hanya irisan
yang diterima compiler, irisan itu disebut namanya dan sisa butir tetap
**[diputuskan]** atau staged bernama. Diputuskan bukan berarti
terimplementasi, dan diterima compiler untuk satu irisan bukan berarti
butirnya selesai.

Kontrak terkait: ownership di
[`spec/ownership/`](../ownership/README.md), kontrak rinci
`Arena[T]`/`Id[T]`/`Pool[T, N]` di
[`spec/memory_model/arena.md`](../memory_model/arena.md). Sintaks dan ABI
tetap penanda staged di `spec/syntax/` dan `spec/abi/`; dokumen ini tidak
mengubah keduanya.

## Ringkasan status per butir

| Butir | Keputusan | Label atom ledger | Irisan diterima / sisa |
| --- | --- | --- | --- |
| 1 | Fungsi generik + `with` | `G2-PRD-22-GENERIC-FN`, `G2-MONOMORPH-SCALAR-NATIVE`, `G2-MONOMORPH-METHOD-OWNED-NATIVE` [diterima compiler] | Frontend penuh; monomorphization native irisan 1-2 (fn bebas dan metode generik, argumen tipe konkret termasuk owned/agregat/teks, bound builtin dan kontrak pengguna) eksekusi; closure yang menyebut parameter tipe diinstansiasi per argumen konkret |
| 2 | `implements` generik + orphan | `G2-PRD-22-GENERIC-IMPLEMENTS` [diterima compiler] | Frontend + lowering native metode generik pada argumen/receiver konkret (monomorphization irisan 2) |
| 3 | `Show`/`Default`/`Send`/`Sync` | `G2-PRD-22-BUILTIN-CONTRACTS` [diterima compiler] | Frontend + lowering native Show bawaan skalar/teks/Unit, `@derive(Show)` bentuk konstruksi (23 Des 2026), dan Default bawaan/kontainer/`@derive(Default)` shape; derive choice Default ditolak by design, Show kontainer/field tulisan tangan/`ArenaError` native bentuk konstruksi, `Set`/`Map`/`Queue` Show staged bernama ditolak di `check` `CAT0109` tutor `scan`/`len()`, threading sesudah v1 |
| 4 | `Span[T]` | `G2-PRD-22-SPAN` [diterima compiler] | Frontend + native backend default elemen ter-resolve native; konflik `span()` terbuka |
| 5 | Elemen koleksi bebas + borrow dataflow | `G2-PRD-22-COLLECTION-ELEMENTS` [diterima compiler] | Frontend + native `Array`/`Vec`/`Span`/`Set`/`Map`/`Queue` (24 Des 2026); checker dataflow penuh staged; `Unit` sah di semua posisi Set/Map/Queue lewat `Hash`+`Equal` builtin (keputusan desain teratifikasi 24 Des 2026, butir 11 selesai) |
| 6 | `foreign c` + `claw.toml` | `G2-PRD-22-FOREIGN` [diterima compiler] | Frontend + lowering native skalar ke libc default; `as_c_str` pinjaman `Result[raw CStr, CStrError]` + `[link] libraries` native (keputusan desain teratifikasi 26 Des 2026), return CStr/callback/variadic/search path ditolak bernama |
| 7 | Annotation `@` | `G2-PRD-22-ANNOTATION` [diputuskan] | Irisan `G2-PRD-6-KEPUTUSAN-FE1` [diterima compiler]; `@inline` konflik terbuka |
| 8 | Payload `choice` posisional | (tanpa atom §22 sendiri) | Irisan `G2-PRD-6-KEPUTUSAN-FE1` [diterima compiler] |
| 9 | Bitwise + `is` | `G2-PRD-22-BITWISE-IS` [diputuskan] | Irisan `G2-PRD-6-KEPUTUSAN-FE1` [diterima compiler]; varian shift eksplisit belum diputuskan |
| 10 | Closure | `G2-PRD-22-CLOSURE` [diputuskan] | Irisan `G2-CLOSURE-FRONTEND` dan `G2-CLOSURE-NATIVE` [diterima compiler] (tangkapan pinjam lokal, tangkapan move owned/agregat, simpan closure owned di field/koleksi/payload, return binding/parameter); signature owned/agregat staged bernama |
| 11 | F-string tanpa format-spec | `G2-PRD-22-FSTRING` [diputuskan] | Irisan `G2-FSTRING-FRONTEND` + `G2-FSTRING-NATIVE` [diterima compiler]; interpolasi Show derive bentuk konstruksi + tulisan tangan/kontainer/`ArenaError`/`Anchor` native; Show `Set`/`Map`/`Queue` staged bernama ditolak `check` |
| 12 | `Char`/`String`/`Unit` | `G2-PRD-22-CHAR-STRING-UNIT` [diputuskan] | Irisan `G2-SCALAR-FINAL` [diterima compiler]; elemen koleksi `Unit` + lowering `Unit` tersimpan native (21 Des 2026); aritmetika Char terbuka |
| 13 | Overflow panic semua mode | `G2-PRD-22-OVERFLOW` [diterima compiler] | Backend default; `x.to[T]()` integer→integer `Maybe[T]` terimplementasi (21 Des 2026) |
| 14 | `Pool[T, N]` + `static` `take()` | `G2-PRD-22-POOL` [diputuskan] | Irisan `G2-ARENA-FINAL`, `G2-POOL-FRONTEND`, `G2-POOL-NATIVE`, `G2-STATIC-TAKE` [diterima compiler] |
| 15 | `Set`/`Map`/`Queue`: `Hash`+`Equal`, urutan insertion (24 Des 2026) | `G2-PRD-2-SET`, `G2-PRD-2-MAP`, `G2-PRD-2-QUEUE`, `G2-PRD-2-HASH-EQUALITY`, `G2-PRD-2-EQUALITY` [diterima compiler] | Semantik beku di butir 15; literal/method/scan/storage native exact debug+release sejak gate integrasi 24 Des 2026; posisi `Unit` ditutup keputusan desain teratifikasi 24 Des 2026 (`Hash`+`Equal` builtin, butir 11 selesai) |
| 16 | Zero-size di semua kontainer + generik (25 Des 2026) | `G2-PRD-22-COLLECTION-ELEMENTS` [diterima compiler] (tanpa label baru) | Shape kosong/semua field zero-size ukuran 0 alignment 1 sah di `Vec`/`Array`/`Span`/`Set`/`Map`/`Queue`/`Arena`/`Pool` + generik; `@derive(Hash, Equal)` konstanta/`true`; slot dummy internal 1 byte (bukan layout/ABI, alamat unik bukan janji); optimasi count-only tanpa alokasi menyusul; `foreign c` tetap tertutup |

## 1. Fungsi generik dan klausa `with`

- Parameter tipe ditulis kurung siku sesudah nama fungsi; kendala ditulis
  klausa `with` sesudah daftar parameter (dan sesudah tipe kembalian bila
  ada): `fn show_it[T](value: ref T) -> String with T: Show { ... }`.
  Bentuk lama kendala di dalam kurung siku (`fn f[T with Show](...)`)
  superseded dan ditolak.
- Badan fungsi diperiksa terhadap kendalanya saat definisi, bukan saat
  pemakaian: di dalam badan, `T` hanya boleh memakai operasi yang dijamin
  kendala `with`-nya.
- Instansiasi adalah monomorphization: satu salinan per tipe konkret,
  tanpa dispatch dinamis dan tanpa specialization. Argumen tipe disimpulkan
  dari pemanggilan dan boleh ditulis eksplisit, misalnya
  `show_it[Int32](ref n)`.

Status: `G2-PRD-22-GENERIC-FN` **[diterima compiler]** untuk irisan
frontend terbatas (parser/sema/HIR/MIR/LIR melacak template, bound, dan
instansiasi per panggilan; bound dicek saat definisi).
`G2-MONOMORPH-SCALAR-NATIVE` **[diterima compiler]** untuk irisan native
pertama: fungsi generik bebas yang dipanggil pada argumen tipe skalar
konkret (lebar integer, USize, Bool, Char, Float32/Float64, Unit) dengan
bound builtin Show/Default/Send/Sync diturunkan satu salinan per set
argumen tipe (dedupe, rekursi biasa memakai salinannya sendiri, panggilan
generik bersarang diinstansiasi rekursif); template tak terpakai tidak
meracuni build native. Metode generik, argumen tipe owned/agregat/teks,
bound kontrak pengguna, tipe generik bersarang di tanda tangan, dan
closure yang menyebut parameter tipe diinstansiasi per argumen konkret
dan lowering native (monomorphization irisan 2–3); yang tetap staged
bernama di admission adalah tangkapan carrier `ref T` dan signature
closure owned pada argumen owned. Bukti: fixture
[`compiler/claw_tests/semantic/fixtures/generic_contracts/generic_fn_show.cat`](../../compiler/claw_tests/semantic/fixtures/generic_contracts/generic_fn_show.cat)
dan negatifnya di direktori yang sama, runner
`compiler/claw_tests/semantic/run_frontend_tests.sh`.

## 2. `implements` generik dan aturan orphan

- `implements` boleh generik dengan kendala: `Vec[T]` mengimplementasikan
  `Show` bila `T: Show`. Ejaan yang terimplementasi adalah pin
  implementasi 19 Des 2026: `with` pertama menamai kontrak, `with` kedua
  adalah klausa bound — `implements Box[T] with Show with T: Show { ... }`;
  blok inherent generik membawa bound saja,
  `implements Box[T] with T: Show { ... }`. Pin ejaan ini menunggu
  ratifikasi desain (lihat konflik terbuka); semantiknya yang diputuskan.
- Aturan orphan: sebuah `implements` sah hanya di modul yang
  mendefinisikan tipenya atau modul yang mendefinisikan kontraknya
  (PRD §13; mengimpor `share contract` tidak membuat modul pengimpor
  menjadi modul kontrak). Implementasi untuk tipe pihak ketiga
  memakai shape pembungkus milik sendiri.
- Dua `implements` yang bisa berlaku pada pasangan (tipe, kontrak) yang
  sama ditolak saat definisi, termasuk tumpang tindih generik-vs-konkret
  dan derive-vs-manual. Tidak ada specialization: selalu tepat satu
  implementasi per pasangan.

Status: `G2-PRD-22-GENERIC-IMPLEMENTS` **[diterima compiler]** untuk
irisan frontend terbatas termasuk orphan rule dan penolakan overlap.
Lowering native metode generik pada argumen/receiver konkret jalan (monomorphization irisan 2); implementasi manual
menyeberang modul bersama `share shape`/`share contract`-nya sejak
22 Des 2026, dan impor tetap diperlakukan asing untuk orphan. Bukti:
fixture
[`compiler/claw_tests/semantic/fixtures/generic_contracts/generic_implements.cat`](../../compiler/claw_tests/semantic/fixtures/generic_contracts/generic_implements.cat)
dan negatif orphan/overlap di direktori yang sama.

## 3. `Show`, `Default`, `Send`, `Sync`

- `Show` (konversi teks, `fn show(self: ref) -> String`) dan `Default`
  (nilai awal, `fn default() -> Self`, dipanggil `Tipe.default()`) adalah
  kontrak biasa di stdlib.
- Keduanya dapat diturunkan dengan `@derive(Show, Default)` pada `shape`
  dan `choice`; compiler memeriksa semua field/payload punya kontrak itu,
  dan derive atas tipe generik bersifat kondisional mengikuti parameter
  tipenya.
- `Send` dan `Sync` diturunkan otomatis dari isi tipe dan tidak pernah
  ditulis manual; menuliskannya adalah error. `Id[T]` adalah `Send` dan
  `Sync` tanpa syarat. `Arena[T]` dan `Pool[T, N]` adalah `Send` bila
  `T: Send` dan `Sync` bila `T: Sync`; akses bersama hanya membaca,
  mengubah butuh pinjaman eksklusif (`ref mut`). Ini supersedes pernyataan
  PRD bagian 21 butir 7 bahwa `Arena[T]`/`Id[T]` tidak `Send`/`Sync`.
- Aturan `Send`/`Sync` ditetapkan sekarang; runtime threading mengikuti
  roadmap sesudah v1, jadi aturan ini belum dieksekusi thread mana pun.

Status: `G2-PRD-22-BUILTIN-CONTRACTS` **[diterima compiler]** untuk irisan
frontend terbatas plus lowering native `Show` bawaan skalar/teks (dirender
seperti interpolasi f-string) dan `Default` bawaan skalar/teks/`Unit`
(nilai awal nol), kontainer (`Vec` kosong, `Array` per elemen, `Maybe`
`None`), dan shape `@derive(Default)` per field — shape generik pada
argumen tipe konkretnya — di backend default
(`G2-DERIVE-DEFAULT-NATIVE`); lowering derive `Show` bentuk konstruksi native;
derive `choice` `Default` ditolak bernama di frontend pada deklarasi
(keputusan desain teratifikasi 23 Des 2026: tidak ada varian yang dipilihkan,
tutor menulis `implements ... with Default` manual);
metode kontrak tulisan tangan pada tipe konkret tetap lowering biasa. Daftar tipe bawaan yang `Show`/`Default` dan aturan
`Send`/`Sync` untuk borrow/raw adalah pin implementasi, menunggu
ratifikasi bila penulis ingin mengubahnya. Bukti: fixture
[`derive_show_default.cat`](../../compiler/claw_tests/semantic/fixtures/generic_contracts/derive_show_default.cat)
dan
[`send_sync_bounds.cat`](../../compiler/claw_tests/semantic/fixtures/generic_contracts/send_sync_bounds.cat).

## 4. `Span[T]`

- `Span[T]` adalah pandangan pinjaman (alamat + panjang) ke elemen
  berurutan dari `Array` atau `Vec`; ia tidak memiliki elemennya dan tidak
  pernah men-drop elemennya — pemilik yang men-drop tepat sekali.
- Dibuat dengan `x.span(a, b)` (rentang half-open; panic bila di luar
  rentang) atau `x.try_span(a, b)` yang mengembalikan `Maybe[Span[T]]`
  must-use dan tidak pernah panic. Indexing range atas koleksi untuk
  menghasilkan `Span` superseded oleh dua bentuk ini; view range byte atas
  `Str` adalah permukaan terpisah (butir 12).
- Span tidak boleh hidup lebih lama dari sumbernya dan tidak boleh lolos
  dari sumbernya. Dari pinjaman bersama span hanya-baca; dari pinjaman
  eksklusif span boleh menulis. Selama span hidup, sumbernya tidak boleh
  berubah ukuran (misalnya `push` ditolak); ini ditegakkan aturan borrow
  yang sama seperti borrow biasa, dengan spesifikasi dataflow butir 5.
- Cek batas aktif di semua mode dan dibuang hanya bila terbukti aman.
  Sub-span dari span (`Span.span`) ditolak bernama; buat span baru dari
  pemiliknya.

Status: `G2-PRD-22-SPAN` **[diterima compiler]**: pelacakan frontend
(sema/HIR/MIR/LIR) plus lowering native backend default untuk elemen yang
ter-resolve native termasuk owned. Bentuk lama `span()` tanpa argumen atas
seluruh koleksi tetap ada dan ter-lowering untuk elemen yang sama — itu
permukaan lama yang dipertahankan, dicatat sebagai konflik terbuka, bukan
bentuk kedua yang diputuskan di sini. Trap diam `span(a, b)` di luar
rentang (seperti cek batas indeks) adalah pilihan implementasi yang belum
diratifikasi terpisah. Bukti: fixture
[`revise_span_range_frontend.cat`](../../compiler/claw_tests/semantic/fixtures/revise_span_range_frontend.cat),
native
[`revise_span_range.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_span_range.cat)
dan
[`revise_span_owned_elements.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_span_owned_elements.cat).

## 5. `Array[T, N]`, elemen koleksi, dan borrow dataflow

- Pada `Array[T, N]`, `N` adalah konstanta compile-time bagian dari tipe
  dan `T` bebas, termasuk tipe dengan drop. Elemen `Vec[T]`, `Set[T]`,
  `Map[K, V]`, dan `Arena[T]` juga tidak dibatasi; drop berjalan per
  elemen dalam urutan terbalik. Elemen borrowed dan `Float128`
  ditolak bernama di check. Posisi `Unit`: elemen `Vec`/`Span`/`Array`/
  `Queue`, payload `Arena[Unit]`/`Pool[Unit, N]`, value
  `Map[K, Unit]`, elemen `Set[Unit]`, dan kunci
  `Map[Unit, V]` semuanya berjalan native — keputusan desain teratifikasi
  24 Des 2026 memberi `Unit` `Hash`+`Equal` builtin (hash konstanta
  tetap, equality selalu `true`; butir 15, konflik 11 selesai).
  Elemen zero-size non-`Unit` (shape kosong, shape semua field
  zero-size, instansiasi generiknya) sah di semua kontainer di
  atas plus `Arena`/`Pool` dan generik sejak keputusan desain teratifikasi
  25 Des 2026 (butir 16).
- Indeks berarti pinjam, bukan pindah: `names[0]` meminjam elemen, dan
  mengambil elemen keluar memakai `replace`, misalnya
  `val old = names.replace(0, "z")` dengan receiver `ref mut`. `scan` atas
  elemen owned mengikat elemen sebagai `ref T`. Literal array dievaluasi
  penuh sebelum array terbentuk; siklus layout lewat `Array` inline
  ditolak bernama. Cek batas indeks aktif di semua mode.
- Spesifikasi borrow checker adalah **dataflow**: pinjaman hidup sampai
  pemakaian terakhirnya di alur kontrol (PRD bagian 9), dan pesan error
  tidak pernah membahas lifetime (kontrak
  [`spec/ownership/`](../ownership/README.md)). Pemeriksa leksikal hari ini
  hanya perancah implementasi yang menolak lebih banyak, ditambah gerbang
  MIR parsial; program yang lolos leksikal juga lolos dataflow, sehingga
  penggantian checker tidak merusak kode lama.

Status: `G2-PRD-22-COLLECTION-ELEMENTS` **[diterima compiler]** untuk
pelacakan frontend plus lowering native `Array[T, N]`/`Vec[T]`/`Span[T]`
atas elemen yang ter-resolve native termasuk owned (drop glue urutan
terbalik, `replace`/store/`scan` `ref T`, `push`/`try_push`/`pop` elemen
owned, rekursi lewat `Vec[Node]`). Storage, literal, dan method
`Set`/`Map`/`Queue` semantiknya diputuskan 24 Des 2026 (butir 15) dan
diterima native pada gate integrasi hari yang sama. Checker dataflow penuh belum menggantikan
perancah leksikal. Bukti: fixture
[`revise_span_range_frontend.cat`](../../compiler/claw_tests/semantic/fixtures/revise_span_range_frontend.cat),
native
[`revise_array_owned_elements.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_array_owned_elements.cat)
dan
[`revise_vec_owned_elements.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_vec_owned_elements.cat).

## 6. `foreign c` dan `claw.toml`

- Signature fungsi asing ditulis hanya di kode, dalam blok
  `foreign c { fn ... }`. `claw.toml` hanya berisi hal terkait penautan
  (nama library, path pencarian) di samping konfigurasi proyek; entri
  signature dependensi lama di `claw.toml` dihapus — satu sumber
  kebenaran.
- Panggilan foreign hanya sah di dalam `raw { }` dan dibungkus fungsi
  safe. Bahasa selain `c`, body, `self`, `share`, annotation, dan blok
  kosong pada blok `foreign c` ditolak bernama.
- Tipe signature dibatasi skalar yang sudah terbukti di admission
  (`Int32`/`Int64`/`UInt32`/`UInt64`/`USize`/`Float32`/`Float64`);
  parameter `raw CStr` hanya dari payload `as_c_str()`
  (keputusan desain teratifikasi 26 Des 2026, di bawah); return `raw CStr`,
  callback, variadic, dan bentuk lain ditolak bernama.

Status: `G2-PRD-22-FOREIGN` **[diterima compiler]** untuk irisan frontend
plus irisan skalar native dan irisan `as_c_str`/link 26 Des 2026:
signature terparse dan terlacak sema/HIR/MIR/LIR sebagai external
contract raw-only, panggilan skalar (parameter
`Int32`/`Int64`/`UInt32`/`UInt64`/`USize`/`Float32`/`Float64`, return
skalar/`Unit`) ter-lower native dan tertaut libc default. Keputusan
the author persis: "as_c_str pinjaman raw/foreign saja, interior NUL Result,
return CStr ditolak, link libraries di claw.toml."
`Str.as_c_str()`/`String.as_c_str()` ->
`Result[raw CStr, CStrError]` must-use (`pick`/`try`): `Ok` adalah
pinjaman tanpa alokasi/salinan ke byte sumber berterminator NUL dan
tanpa NUL interior, hanya sah sebagai argumen parameter `raw CStr`
foreign di dalam `raw { }` selagi owner tidak dimutasi/dipindah/drop
(tidak disimpan kontainer/field/static, tidak dikembalikan, tidak
ditangkap closure/generik, tidak dianotasi); `Fail(InteriorNul)` untuk
NUL di dalam teks dan `Fail(NotTerminated)` untuk view `Str` yang byte
sesudahnya bukan NUL, scan O(n) tanpa truncasi/panic. `[link]
libraries = [...]` di `claw.toml` menautkan pustaka non-libc termasuk
libm (`fabs`/`fabsf` exact debug+release) dengan nama polos
tervalidasi anti-injeksi dan duplikat dibuang deterministik; search
path belum diputuskan ditolak bernama staged. Return `raw CStr`,
callback `fn(...)`, variadic `...`, konversi teks implisit, dan
`OwnedCStr` tetap ditolak bernama bertutor (`CAT0115` untuk batas
raw/foreign); entri berbentuk signature di `claw.toml` adalah error
generik kunci config tak dikenal yang menutor `foreign c` di kode
(dihapus 24 Des 2026, breaking). Bukti: fixture
[`compiler/claw_tests/semantic/fixtures/foreign_c/revise_foreign_c_basic.cat`](../../compiler/claw_tests/semantic/fixtures/foreign_c/revise_foreign_c_basic.cat),
[`compiler/claw_tests/codegen/native/fixtures/revise_foreign_c_cstr_native.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_foreign_c_cstr_native.cat),
dan `revise_foreign_c_link_m/` di folder yang sama.

## 7. Annotation

- Annotation wajib berawalan `@`: `@constructor`, `@test`, `@deprecated`,
  dan `@derive(Show, Default)` (butir 3). Menulis nama annotation tanpa
  `@` ditolak bernama.
- Daftarnya tertutup: annotation yang tidak dikenal compiler adalah error
  berkode, bukan diabaikan, supaya salah ketik tidak lolos diam-diam.
  Annotation pada jenis deklarasi yang salah ditolak dengan target yang
  benar disebut; argumen liar dan duplikat ditolak.
- `@constructor` pada `shape` non-generik membangkitkan
  `Name.new(field, ...)` di modul yang sama (shape generik/view ditolak
  bernama); `@test` pada `fn` tingkat atas adalah akar dead-code dengan
  signature tetap tanpa parameter, non-generik, return `Unit` (parameter,
  generik, `@test` pada `main`, dan return nilai termasuk `Bool` ditolak
  `CAT0002` karena runner dan arti pass/fail return belum diratifikasi);
  `@deprecated` pada `fn`/metode membuat tiap call site memperingatkan.

Status: atom `G2-PRD-22-ANNOTATION` **[diputuskan]**; irisan
`G2-PRD-6-KEPUTUSAN-FE1` **[diterima compiler]** untuk daftar tertutup di
atas. `@inline`, yang disebut PRD bagian 22 butir 7, hari ini tidak dikenal
dan ditolak sebagai annotation tak dikenal — konflik terbuka di bawah,
bukan semantik yang berlaku. Bukti: fixture
[`revise_annotation_builtins.cat`](../../compiler/claw_tests/semantic/fixtures/revise_annotation_builtins.cat)
dan negatif `revise_bad_annotation_*.cat`.

## 8. Payload `choice` posisional

- Payload varian `choice` hanya posisional, konsisten dengan argumen
  fungsi yang posisional: `choice Shape { circle(Float64), rect(Float64, Float64), none }`.
- Payload bernama pada deklarasi, pattern, dan konstruksi ditolak dengan
  hint membungkusnya dalam `shape`, misalnya varian `circle(Circle)`
  dengan `shape Circle { radius: Float64 }`.

Status: terimplementasi pada irisan `G2-PRD-6-KEPUTUSAN-FE1`
**[diterima compiler]** (butir 7–9); butir ini tidak punya atom §22
sendiri di ledger dan dokumen ini tidak membuat label baru. Bukti: fixture
[`revise_choice_positional_payload.cat`](../../compiler/claw_tests/semantic/fixtures/revise_choice_positional_payload.cat)
dan negatif `revise_bad_choice_named_payload_*.cat`.

## 9. Bitwise dan `is`

- Operator bitwise adalah `&`, `|`, `^`, `~`, `<<`, `>>` (dan bentuk
  compound-nya), hanya untuk tipe integer dengan operan satu tipe.
- Presedensi bitwise lebih tinggi dari perbandingan, jadi `a & b == c`
  berarti `(a & b) == c`, tidak seperti C.
- Geser dengan jumlah bit negatif, sama, atau melebihi lebar tipe adalah
  panic/defect di semua mode. Geser kiri yang hasilnya di luar rentang
  tipe juga defect overflow semua mode; hasil batas tepat seperti
  `-1 << 31` = MIN tetap sah. `>>` pada bilangan bertanda adalah geser
  aritmetik, pada tak bertanda geser logika.
- `is` hanya menguji varian `choice` dan menghasilkan `Bool`, tanpa
  binding dan tanpa mengonsumsi nilai; pengikatan nilai memakai `pick`.
  Arti lama `is` sebagai perbandingan alamat `ref` superseded.

Status: atom `G2-PRD-22-BITWISE-IS` **[diputuskan]**; irisan
`G2-PRD-6-KEPUTUSAN-FE1` **[diterima compiler]** termasuk overshift defect
semua mode di backend default. Varian shift eksplisit
`checked_*`/`wrapping_*`/`saturating_*` untuk geser belum diputuskan dan
ditolak bernama. Bukti: fixture
[`revise_bitwise_is_annotation.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_bitwise_is_annotation.cat),
[`revise_is_operator.cat`](../../compiler/claw_tests/semantic/fixtures/revise_is_operator.cat),
dan suite `compiler/claw_tests/codegen/native/run_shift_defect_tests.py`.

## 10. Closure

- Sintaks closure adalah `|x| x * 2` untuk bentuk ekspresi dan
  `|x, y| -> { ... }` untuk bentuk blok. Tipe fungsi untuk parameter,
  binding, dan field ditulis `fn(Int32, Int32) -> Int32`, dan panggilan
  lewat tipe itu dicek aritas dan tipenya.
- Closure menangkap lewat pinjaman secara bawaan; `move |x| ...` mengambil
  kepemilikan nilai yang ditangkap. Closure yang dikembalikan atau
  disimpan lebih lama dari variabel yang ditangkap wajib `move`; closure
  pinjam yang lolos ditolak borrow checker, dan memutasi tangkapan pinjam
  ditolak.
- `return` di dalam closure keluar dari closure itu.

Status: atom `G2-PRD-22-CLOSURE` **[diputuskan]**; irisan
`G2-CLOSURE-FRONTEND` **[diterima compiler]** untuk pelacakan frontend
(parser/sema/ownership/HIR/MIR/LIR) dan irisan `G2-CLOSURE-NATIVE`
**[diterima compiler]** untuk lowering native tangkapan pinjam
plain/owned/agregat yang tetap lokal (admission membuktikan
non-escape) dan tangkapan `move` owned/agregat termasuk mutasi
lewat slot environment, parameter skalar/Str, return
skalar/Str/Unit, exact debug+release di backend default. Closure
owned (non-capturing atau `move`) dapat disimpan di field, elemen
`Vec`/`Array`, payload `Arena`/`Pool`/`Anchor`/`Maybe`/`Result`/
choice, di-return sebagai binding/parameter, atau disimpan lewat
parameter, dengan environment di-drop tepat sekali; closure
tangkapan pinjam yang disimpan/di-return/di-capture ditolak
bernama dengan hint `move`. Di luar irisan itu (signature
owned/agregat/pinjaman/fn bersarang, tangkapan pinjam borrowed
storage, tangkapan mutasi bersarang, tangkapan zero-size) lowering
staged dan ditolak bernama di admission. Tipe `fn` belum
membedakan tangkapan pinjam/milik di tipenya sendiri: sema
melacak literal pinjam sebagai view, ringkasan param-escape
sensitif-instansiasi frontend di gerbang MIR membuktikan
non-escape lewat parameter/method/generik/`share`/dispatch
bound-contract di `check` (`CAT0202`; implementasi bound
dipilih per instansiasi konkret, yang hanya memanggil tetap
sah), dan admission menjaga bukti yang sama sebagai backstop.
Bukti: fixture
[`compiler/claw_tests/semantic/fixtures/closure_fstring/revise_closure_basic.cat`](../../compiler/claw_tests/semantic/fixtures/closure_fstring/revise_closure_basic.cat),
[`compiler/claw_tests/codegen/native/fixtures/revise_closure_native.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_closure_native.cat),
[`compiler/claw_tests/codegen/native/fixtures/revise_closure_collection_native.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_closure_collection_native.cat),
dan negatif `revise_bad_closure_*.cat` di direktori yang sama.

## 11. F-string

- Bentuknya `f"titik = {pt}"`; `{{` dan `}}` menulis kurung literal, dan
  interpolasi bersarang mengikuti lexer bermode.
- Ekspresi di dalam `{}` harus punya kontrak `Show` (butir 3), diperiksa
  saat compile; hasil f-string adalah `String`, diperluas saat compile
  menjadi penambahan string tanpa parser format di runtime.
- **Tidak ada mini-bahasa format**: `{x:spec}` ditolak bernama.
  Pemformatan angka dan lebar memakai method biasa di stdlib. Ini revisi
  eksplisit dari ringkasan sebelumnya yang menyebut `{expr:spec}` dan
  supersedes penundaan f-string di PRD bagian 12.

Status: atom `G2-PRD-22-FSTRING` **[diputuskan]**; irisan
`G2-FSTRING-FRONTEND` **[diterima compiler]** untuk pelacakan frontend
(lexer bermode nested, sema wajib `Show`, HIR/MIR/LIR) dan irisan
`G2-FSTRING-NATIVE` **[diterima compiler]** untuk lowering native
interpolasi `Show` bawaan di backend default: semua lebar integer,
`Bool`, `Char` (dirender sebagai dirinya, UTF-8), `Float32`/`Float64`
(dirender persis seperti `print`: `%.9g`/`%.17g`), serta `Str`/`String`
yang dipinjam; hasil `String` milik pemanggil di-drop tepat sekali dan
temporary owned yang diinterpolasi di-drop tepat sekali sesudah
ekspansi. Interpolasi tipe `Show` tulisan tangan atau `@derive` masih
staged dan ditolak bernama di admission (panggil `show()` lalu
interpolasi `String` hasilnya). Bukti: fixture
[`compiler/claw_tests/semantic/fixtures/closure_fstring/revise_fstring_basic.cat`](../../compiler/claw_tests/semantic/fixtures/closure_fstring/revise_fstring_basic.cat),
negatif `revise_bad_fstring_*.cat` di direktori yang sama, dan
[`compiler/claw_tests/codegen/native/fixtures/revise_fstring_native.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_fstring_native.cat)
exact debug+release plus penolakan terpin
`revise_fstring_rejected.cat`/`revise_fstring_derived_rejected.cat`.

## 12. `Char`, `String`, dan `Unit`

- `Char` adalah satu Unicode scalar value, bukan byte dan bukan grapheme
  cluster; byte memakai `UInt8`. `Char` bukan target `as`:
  `Char.from(n)` mengambil `UInt32` dan mengembalikan `Maybe[Char]`
  (`None` untuk surrogate dan nilai di atas U+10FFFF).
- `String` selalu UTF-8 valid dan tidak bisa diindeks dengan bilangan,
  karena posisi byte dan posisi karakter berbeda; `text[0]` atas
  `String`/`Str` adalah error berkode yang menyebut batas UTF-8. Byte
  dijelajahi eksplisit dengan `scan byte over text` (menghasilkan
  `UInt8`), dan view range byte `text[a..b]` atas `Str` adalah permukaan
  byte yang dinyatakan terang-terangan, bukan indeks karakter
  (`String` lewat `as_str()` dulu). Cat tidak punya method posisi
  byte di teks (keputusan desain teratifikasi, 20 Des 2026; nama lamanya dihapus dari
  permukaan aktif 23 Des 2026): awal/akhir lewat
  `starts_with`/`ends_with`/`scan`/view range, cari/hitung/mengandung
  lewat `contains`/`scan`, dan method teks tak dikenal adalah error
  umum bertutor bentuk yang sah itu. Permukaan iterasi scalar yang menghasilkan `Char` belum
  diputuskan dan belum ada.
- `Unit` adalah tipe nilai kosong, ditulis `()`, dan boleh disimpan
  sebagai nilai; fungsi tanpa tipe kembalian mengembalikan `Unit`.

Status: atom `G2-PRD-22-CHAR-STRING-UNIT` **[diputuskan]**; irisan
`G2-SCALAR-FINAL` **[diterima compiler]**: `Char` scalar, penolakan indeks
bilangan atas teks, dan `Unit` tersimpan di frontend (binding, parameter,
field shape, payload choice, elemen tuple, `Maybe[Unit]`/`Result[Unit, E]`,
payload Arena/Pool, `ref Unit`, `static`, `==`/`!=`). Elemen koleksi
`Vec[Unit]`/`Span[Unit]`/`Array[Unit, N]`, payload `Arena[Unit]`/
`Pool[Unit, N]`, dan lowering native `Unit` tersimpan terimplementasi
21 Des 2026 (slot dummy satu byte mengikuti stride layout
`max(size, 1)`; nilai tersimpan `[0 x i8]`; exact debug+release).
Elemen `Unit` di `Queue[Unit]`, value `Map[K, Unit]`, elemen
`Set[Unit]`, dan kunci `Map[Unit, V]` semuanya sah dan native:
keputusan desain teratifikasi 24 Des 2026 memberi `Unit` `Hash`+`Equal` builtin
(hash konstanta tetap, equality selalu `true`), menutup konflik
terbuka 11 (butir 15). Elemen zero-size non-`Unit` sah di
semua kontainer dan generik sejak keputusan desain teratifikasi 25 Des 2026
(butir 16: ukuran 0, alignment 1, slot dummy internal satu
byte, `@derive(Hash, Equal)` konstanta/`true` sejajar `Unit`).
Aritmetika `Char` tidak diputuskan butir ini dan tetap
terbuka. Bukti: fixture
[`compiler/claw_tests/semantic/fixtures/scalar_final/revise_unit_value.cat`](../../compiler/claw_tests/semantic/fixtures/scalar_final/revise_unit_value.cat),
`compiler/claw_tests/codegen/native/fixtures/revise_unit_collections.cat`, dan
fixture `scalar_final/` lainnya di runner frontend.

## 13. Overflow dan aritmetika eksplisit

- Overflow tidak pernah undefined behavior. Operator biasa (`+`, `-`, `*`,
  `/`, `%`, negasi, compound assignment, geser kiri `<<`/`<<=` yang
  hasilnya di luar rentang, dan konversi menyempit lewat `as`) diperiksa
  di **semua mode**, termasuk release: di luar rentang berarti
  panic/defect, dan pembagian atau sisa dengan nol selalu panic. Tidak
  ada saklar per mode yang mengubah perilaku ini; kebijakan lama release
  membungkus tanpa cek superseded, dan `MIN / -1` adalah overflow yang
  panic. `MIN % -1` = 0 karena hasilnya dalam rentang.
- Perilaku lain dipilih eksplisit lewat method untuk 11 tipe integer:
  `checked_add`/`checked_sub`/`checked_mul`/`checked_div`/`checked_rem`/
  `checked_neg` mengembalikan `Maybe[T]` must-use (`None` di luar rentang;
  `checked_div`/`checked_rem` oleh nol adalah `None`, dan
  `checked_rem(MIN, -1)` = `Some(0)`); `wrapping_*` melingkar tanpa cek;
  `saturating_*` tertahan di batas. `wrapping_*`/`saturating_*` div/rem
  oleh nol tetap defect pembagi-nol.
- Cast `as` di luar rentang defect juga untuk perubahan tanda selebar sama
  dan negatif signed ke unsigned lebih lebar; pelebaran dalam rentang
  tidak dicek. Bilangan float mengikuti IEEE 754 dan tidak panic;
  konversi float ke integer saturasi dengan NaN menjadi 0.
- Compiler membuang cek yang terbukti tidak perlu; hari ini elisi itu
  hanya lewat optimizer LLVM, belum ada representasi proven-safe di
  MIR/LIR, dan biaya cek di release belum diukur.

Status: `G2-PRD-22-OVERFLOW` **[diterima compiler]** di backend default
termasuk `--release`. Konversi aman `x.to[T]()` terimplementasi
21 Des 2026: integer ke integer (11 tipe) mengembalikan `Maybe[T]`
must-use, `None` di luar rentang di semua mode; `to[Char]()` ditolak
bernama menunjuk `Char.from`, receiver/target float ditolak bernama
karena konversi float mempertahankan perilaku `as` yang diputuskan.
Receiver `ref T` untuk method eksplisit ditolak sema. Bukti: suite
`compiler/claw_tests/codegen/native/run_overflow_tests.py`, fixture
[`revise_overflow_checked_methods.cat`](../../compiler/claw_tests/semantic/fixtures/revise_overflow_checked_methods.cat)
dan
[`scalar_final/revise_overflow_methods.cat`](../../compiler/claw_tests/semantic/fixtures/scalar_final/revise_overflow_methods.cat).

## 14. Revisi Arena: `Pool[T, N]` dan `static` `take()`

Kontrak normatif rinci `Arena[T]`/`Id[T]`/`Pool[T, N]` ada di
[`spec/memory_model/arena.md`](../memory_model/arena.md); butir ini
menetapkan semantik yang mengikatnya.

- Dua tipe memakai API identik — `alloc`, `try_alloc`, `get`, `get_mut`,
  `try_get`, `try_get_mut`, `reset` (ditambah `len`): `Arena[T]` adalah
  heap homogen yang tumbuh, dan `Pool[T, N]` adalah penyimpanan inline
  sebanyak `N` slot tanpa heap dengan `N` konstanta compile-time positif
  bagian dari tipe. Tidak ada arena/pool campur tipe, tidak ada `free` per
  slot, tidak ada indexing `arena[id]`, dan tidak ada iterasi `scan` atas
  arena/pool.
- `alloc` (receiver `ref mut`) memindahkan payload masuk dan
  mengembalikan pegangan polos `Id[T]` (indeks + generasi + tag), bukan
  `ref`; OOM — termasuk pool penuh — adalah abort. `try_alloc`
  mengembalikan `Maybe[Id[T]]` must-use, `None` saat OOM/pool penuh, dan
  payload owned yang sudah dipindahkan di-drop tepat sekali pada `None`.
- `get`/`get_mut` meminjam arena/pool dan mengembalikan borrow langsung
  `ref T`/`ref mut T`, bukan `Maybe`. Keduanya mensyaratkan `id` valid
  dari arena/pool penerima sejak `reset` terakhir: `id` basi atau asing
  adalah bug logika — debug memeriksa tag+generasi lalu panic, release
  hanya bounds check, tidak pernah `None` dan tidak pernah memory-unsafe.
  `try_get`/`try_get_mut` tidak pernah panic: keduanya mengembalikan
  `Result[ref T, ArenaError]` / `Result[ref mut T, ArenaError]` dengan cek
  generasi+tag di semua mode, dan sebab kegagalan (`StaleId`/`ForeignId`/
  `OutOfBounds`) didiskriminasi `pick` exhaustive atas `choice` bawaan
  tanpa payload `ArenaError`. `try_get_mut` ada ditegaskan dalam keputusan desain
  19 Des 2026 19:13 WIB sebagai cermin `try_get`.
- Keamanan `reset` dibuktikan aturan borrow yang ada: selama borrow hasil
  `get`/`get_mut` hidup, `alloc`/`try_alloc`/`reset`/`get_mut` atas
  arena/pool yang sama ditolak. Self-reference lewat `Id[T]`, bukan ref:
  menyimpan `Id[T]` di dalam payload tidak membuat arena meminjam dirinya
  sendiri, dan tidak ada ref yang disimpan di dalam arena atau pool.
  Payload owned di-drop tepat sekali urutan terbalik alokasi saat `reset`
  dan akhir scope, termasuk rekursif; payload borrowed ditolak
  bernama dan payload `Anchor` bersarang tetap ditolak bernama di sema,
  sedangkan payload `Unit`/zero-size sah dan native exact
  (`Arena[Unit]`/`Pool[Unit, N]`, butir 12 dan 16).
  Alamat stabil tidak dijanjikan untuk `Arena[T]`.
- `static` Pool dan `take()` (keputusan desain teratifikasi, 21 Des 2026):
  `static pool: Pool[Node, 64] = Pool[Node, 64].new()` diterima hanya bila
  payload `T` tidak butuh drop — kebutuhan drop `Pool[T, N]` mengikuti `T`
  dan klasifikasinya mengikuti API, jadi `Pool[Node, 64]` dengan Node
  polos lolos sedangkan `Pool[String, 64]` di `static` ditolak karena
  `static` tidak pernah di-drop. Aturan lama tetap: `static` tidak boleh
  punya efek drop.
- Akses eksklusif ke `static` hanya lewat `var taken = pool.take()`:
  `take()` adalah aturan umum untuk semua `static` yang tipenya punya
  method pengubah, bukan pengecualian Pool. Ia mengambil akses eksklusif
  sekali untuk seluruh program memakai satu flag atomik per static,
  panggilan kedua panic di semua mode, dan sesudahnya pool biasa tanpa
  biaya tambahan per panggilan. Penggunaan langsung static pool (method,
  borrow, atau nilai) ditolak bernama dengan hint `take()`; static
  skalar/teks dibaca langsung dan tidak punya `take()`. Tipe static yang
  diterima tetap whitelist skalar/teks ditambah `Pool[T, N]` payload tanpa
  drop; `static` `Vec`/`shape` tidak ikut diterima.

Status: atom `G2-PRD-22-POOL` **[diputuskan]**; irisan
`G2-ARENA-FINAL`, `G2-POOL-FRONTEND`, `G2-POOL-NATIVE`, dan
`G2-STATIC-TAKE` **[diterima compiler]**, termasuk lowering native inline
Pool dan `static` `take()` di backend default. Ini bukan bukti
thread-safety di luar flag atomik `take()`. Bukti: fixture
[`revise_arena_final_basic.cat`](../../compiler/claw_tests/semantic/fixtures/arena_final/revise_arena_final_basic.cat),
native
[`revise_pool_native.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_pool_native.cat)
dan
[`revise_pool_static_take.cat`](../../compiler/claw_tests/codegen/native/fixtures/revise_pool_static_take.cat).

## 15. `Set`/`Map`/`Queue`: `Hash` + `Equal`, urutan insertion (24 Des 2026)

Keputusan desain teratifikasi 24 Desember 2026, dicatat normatif di bagian akhir
[`docs/design/prd/PRD.md`](../../docs/design/prd/PRD.md). Butir ini
menyalin semantik bekunya; bila ada beda redaksi, PRD yang menang.

- **Kontrak kunci.** `Hash` builtin: `fn hash(self: ref) -> UInt64`.
  `Equal` builtin: `fn equal(self: ref, other: ref Self) -> Bool`.
  Keduanya kontrak terpisah (bukan satu kontrak gabungan), bebas kapital
  seperti builtin lain, dan sah sebagai bound `with K: Hash, K: Equal`.
  Implementasi builtin: semua lebar integer, `USize`, `Bool`, `Char`,
  `String` (atas byte UTF-8), dan `Unit` (keputusan desain teratifikasi 24 Des
  2026: hash satu konstanta tetap untuk semua nilai `Unit`, equality
  selalu `true`, tanpa membaca memori elemen zero-size; jadi
  `Set[Unit]` paling banyak satu elemen, `Map[Unit, V]` tepat satu
  kunci yang insert-nya mengganti value, dan field `Unit` ikut
  `@derive(Hash, Equal)` menyumbang konstanta/`true` itu). `Str` `Hash`/`Equal` sebagai nilai
  pinjaman, tetapi elemen borrowed tidak disimpan, jadi kunci teks
  tersimpan adalah `String` dan `Set[Str]`/`Map[Str, V]` ditolak.
  `Float32`/`Float64`/`Float128` tidak punya `Hash`/`Equal` builtin dan
  bukan kunci: `Set[Float64]`/`Map[Float64, V]` ditolak di check
  bertutor kunci integer/teks atau bungkus bit pattern eksplisit.
- **Derive dan manual.** Shape mendapat keduanya lewat
  `@derive(Hash, Equal)` (boleh sendiri-sendiri): setiap field dicek
  punya kontraknya, hash digabung menurut urutan deklarasi field,
  kesamaan per field; shape generik kondisional pada parameternya.
  Derive `choice` tidak diputuskan dan staged bernama; choice kunci
  menulis `implements ... with Hash`/`with Equal` manual. Manual tunduk
  orphan rule dan larangan overlap butir 2; derive + manual untuk
  pasangan (tipe, kontrak) yang sama ditolak sebagai overlap.
- **Invariant.** `a.equal(ref b)` benar mewajibkan
  `a.hash() == b.hash()`. Compiler tidak membuktikannya untuk kode
  manual; pelanggaran adalah bug logika (kunci tidak ketemu), tidak
  pernah memory-unsafe, karena identitas diputuskan `Equal` dan hash
  hanya memilih ember. Nilai hash builtin bukan kontrak antar versi
  compiler. `Set`/`Map`/`Queue`/`Vec` sendiri tidak `Hash`/`Equal`/
  `Show` menurut keputusan ini; kontainer sebagai kunci ditolak bernama.
- **Urutan dan duplikat.** Iterasi = urutan insertion pertama,
  deterministik, bebas dari hash/collision/kapasitas/rehash. Duplikat
  mempertahankan kunci dan posisi pertama: insert `Set` duplikat tidak
  mengubah apa pun; insert `Map` duplikat mengganti value dan
  mengembalikan value lama; literal adalah insert berurutan kiri ke
  kanan (`map{1: 10, 1: 20}` satu entri, posisi pertama, value `20`,
  value lama di-drop tepat sekali). `remove` menghapus posisi; insert
  ulang sesudahnya masuk di akhir.
- **`Set[T]`** (syarat `T: Hash`, `T: Equal`; elemen borrowed/
  `Float128` ditolak bernama; `Unit` sah lewat `Hash`+`Equal`
  builtin-nya dan set-nya paling banyak satu elemen): konstruksi
  hanya literal `set(...)`, `set()` butuh konteks `Set[T]`, atau kosong lewat
  `Set[T].default()` (kontrak `Default` kontainer); tanpa
  konstruktor `new`/`from`.
  `insert(value: T) -> Bool` receiver `ref mut` (`true` baru masuk,
  `false` duplikat dan argumennya di-drop tepat sekali, OOM abort,
  tanpa `try_insert`); `contains(value: ref T) -> Bool` receiver `ref`;
  `remove(value: ref T) -> Bool` receiver `ref mut` (elemen tersimpan
  di-drop tepat sekali bila ada); `len() -> USize`,
  `is_empty() -> Bool` receiver `ref`; `scan item over set` meminjam
  set, elemen `ref T` (plain maupun owned).
- **`Map[K, V]`** (syarat `K: Hash`, `K: Equal`; `V` bebas termasuk
  drop; borrowed/`Float128` ditolak bernama; `Unit` sah sebagai
  kunci — satu kunci, insert mengganti value — dan sebagai value):
  konstruksi literal `map{k: v, ...}`, `map{}` butuh konteks
  `Map[K, V]`, atau kosong lewat `Map[K, V].default()`. `insert(key: K, value: V) -> Maybe[V]` receiver
  `ref mut`, must-use (`None` kunci baru; `Some(value_lama)` value
  diganti, kunci+posisi dipertahankan, argumen kunci baru di-drop tepat
  sekali, value lama berpindah ke pemanggil; OOM abort).
  `get(key: ref K) -> Maybe[ref V]` receiver `ref`, must-use, tidak
  pernah panic dan tidak memasukkan apa pun; lookup persis `ref K`
  (kunci `String` dicari dengan `Str` pinjaman tidak diputuskan, bukan
  overload diam-diam; argumen kunci `ref mut` ditolak bernama karena
  kunci read-only). `get_mut(key: ref K) -> Maybe[ref mut V]` receiver
  `ref mut` (keputusan desain teratifikasi 26 Des 2026) cermin persis `get`: absent
  `None` must-use tanpa insert/panic, borrow value eksklusif terikat
  owner (insert/remove/move/reassign dan get/get_mut lain selama hidup
  ditolak `CAT0202`), urutan insertion dan kunci/hash tersimpan tidak
  berubah, tulis lewat binding `Some(cell)` mengganti value di tempat
  (lama di-drop tepat sekali) dan terlihat get/scan sesudah borrow
  berakhir; assignment langsung `get_mut(...) = value` keputusan
  tertunda terpisah, ditolak bernama bertutor pick/binding. `Set`
  tetap tanpa `get_mut` (elemen adalah kunci; mutasi merusak hash
  tersimpan), ditolak bernama bertutor remove+insert.
  `contains(key: ref K) -> Bool` receiver `ref`.
  `remove(key: ref K) -> Maybe[V]` receiver `ref mut`, must-use (value
  berpindah keluar, kunci tersimpan di-drop tepat sekali).
  `len()`/`is_empty()` receiver `ref`. `scan entry over map` meminjam
  map, `entry: ref (K, V)` — kunci hanya terbaca lewat pinjaman,
  tidak pernah bisa diubah di dalam map.
- **`Queue[T]`** (tanpa syarat hash; elemen bebas termasuk drop,
  borrowed/`Float128` ditolak bernama; `Queue[Unit]` sah, native
  slot dummy seperti `Vec[Unit]`): konstruksi
  `Queue[T].default()` + `push`; literal `Queue` staged ditolak bernama
  bertutor bentuk itu, `Queue.new()` bukan bentuk Cat.
  `push(value: T)` receiver `ref mut` (belakang, OOM abort),
  `try_push(value: T) -> Maybe[T]` cermin `Vec` (`None` tersimpan,
  `Some(value)` gagal alokasi, must-use), `pop() -> Maybe[T]` receiver
  `ref mut` (depan keluar, FIFO persis urutan push, `None` kosong,
  tidak pernah panic, must-use), `len()`/`is_empty()` receiver `ref`,
  `scan item over queue` meminjam dan mengunjungi depan ke belakang
  tanpa mengeluarkan (`ref T`, plain maupun owned).
- **Borrow, drop, permukaan tertutup.** Pinjaman `get`/`scan` yang hidup
  memblokir method pengubah (`insert`/`remove`/`push`/`try_push`/`pop`)
  lewat aturan borrow eksklusif biasa; pinjaman `get_mut` yang hidup
  memblokir semua akses lain ke owner (insert/remove/move/reassign,
  get/get_mut lain) `CAT0202`. Drop kontainer men-drop sisa
  elemen/entri tepat sekali urutan terbalik scan; nilai yang berpindah
  keluar tidak di-drop di dalam; nilai yang ditolak masuk di-drop tepat
  sekali oleh operasinya. Di luar permukaan ini — `capacity`/
  `reserve`/`clear`/`truncate` dan sejenisnya, indeks `map[k]`,
  operator `in`, assignment langsung lewat hasil call
  (`get_mut(...) = value`), `Show` kontainer ini — tidak diputuskan
  dan ditolak bernama bertutor permukaan di atas.

Status: atom `G2-PRD-2-SET`, `G2-PRD-2-MAP`, `G2-PRD-2-QUEUE`,
`G2-PRD-2-HASH-EQUALITY`, `G2-PRD-2-EQUALITY`
**[diterima compiler]** — literal, method, `scan`, dan storage
buffer urutan-insertion ketiganya native exact debug+release
(`revise_set_map_queue_native.cat`) + fault-injection OOM pada
gate integrasi 24 Des 2026; `Map.get_mut` ditambah keputusan
keputusan desain teratifikasi 26 Des 2026 dalam cakupan label yang sama
(`revise_map_get_mut_native.cat` + workspace exact
debug+release, changelog `2026-12-26-map-get-mut`); literal
Queue, indeks, dan `Show` kontainer ini tetap ditolak bernama.

## 16. Zero-size di semua kontainer dan generik (25 Des 2026)

Keputusan desain teratifikasi 25 Desember 2026 — "Tetap dummy dulu, buktikan
semantik, optimasi tanpa alokasi menyusul" — dicatat normatif di
bagian akhir [`docs/design/prd/PRD.md`](../../docs/design/prd/PRD.md).
Butir ini menyalin semantiknya; bila ada beda redaksi, PRD yang
menang.

- **Tipe zero-size.** Shape kosong (`shape Empty {}`) dan shape
  yang semua field-nya zero-size (mis. `shape OnlyUnit { u: Unit }`,
  bersarang, termasuk shape generik terinstansiasi zero-size
  seperti `Wrap[Empty]`) berukuran tipe 0 dengan alignment 1.
  Sah sebagai elemen/payload `Vec`/`Array`/`Span`/`Set`/`Map`
  (kunci dan value)/`Queue`/`Arena`/`Pool`, field shape, dan
  argumen tipe generik fn/metode/shape — satu aturan, tanpa
  pengecualian per kontainer. Asimetri lama (`Arena[Empty]`
  jalan, kontainer lain ditolak bernama di admission) ditutup
  keputusan ini. Drop nilai zero-size adalah no-op.
- **Hash/Equal.** `@derive(Hash, Equal)` pada tipe zero-size:
  hash satu konstanta tetap, equality selalu `true`, tanpa
  membaca memori elemen — sejajar `Unit` (butir 15). Maka
  `Set[Empty]` paling banyak satu elemen (insert kedua
  duplikat biasa, argumen di-drop tepat sekali) dan
  `Map[Empty, V]` tepat satu kunci (insert mengganti value,
  value lama kembali `Maybe[V]` must-use, remove lalu insert
  lagi seperti kunci lain); field zero-size ikut derive shape
  lain menyumbang konstanta/`true` itu. Implementasi manual
  `Hash`/`Equal` tetap menang atas derive seperti biasa.
- **Alamat unik bukan janji.** Program tidak boleh bergantung
  pada alamat elemen zero-size yang berbeda; tidak ada operasi
  alamat atau kapasitas byte di permukaan. Pinjaman elemen
  zero-size (`scan`/`get`/indeks) tunduk aturan borrow biasa:
  mutasi owner selama pinjaman hidup tetap `CAT0202`.
- **Representasi awal.** Slot dummy berstride 1 byte internal,
  satu sumber kebenaran untuk semua kontainer
  (`direct_slot_stride` backend, cermin frontend
  `storedSlotStrideBytes` untuk layout inline Array/Pool).
  Biaya jujur: 1 byte/elemen + alokasi buffer kontainer;
  growth/OOM persis elemen 1 byte (`push`/`insert` abort
  bernama, `try_push` mengembalikan elemen tepat sekali).
  Byte dummy tidak pernah dibaca/ditulis sebagai nilai
  (load/store nilai mengakses 0 byte, hash/equality tidak
  menyentuh slot, drop no-op; growth boleh menyalin slot
  bitwise tetapi isinya tidak ditafsirkan). Stride dummy
  bukan layout bahasa dan bukan ABI.
- **Pekerjaan masa depan bernama: representasi zero-size
  advance count-only/tanpa alokasi.** Ditegaskan dalam keputusan desain
  25 Des 2026: "jangan lupa dicatat ya karna di titik
  tertentu nanti akan diimplementasikan versi yang lebih
  advance tanpa alokasi". Representasi count-only tanpa
  alokasi ala Rust ZST menggantikan slot dummy di titik
  tertentu nanti — bukan sekarang, dan tidak boleh mengubah
  semantik program Cat di atas (dummy bukan ukuran
  tipe/layout/ABI permanen, alamat unik tetap bukan janji).
  Syarat pembuktiannya sebelum dummy boleh diganti: borrow
  provenance elemen zero-size tetap terikat owner (mutasi
  owner di bawah `scan`/`get` hidup tetap ditolak), drop
  tepat sekali (no-op tanpa double-drop/leak pada semua
  jalur keluar), perilaku OOM/`try_push` diputuskan
  eksplisit karena tanpa alokasi kegagalan growth bisa
  hilang terlihat program, `scan`/`remove`/urutan insertion
  dan duplikat Set/Map exact seperti representasi dummy,
  dan sanitizer (ASan/UBSan/LSan) bersih pada fixture
  zero-size yang sama debug+release.
- **Batas tetap.** `foreign c` tidak dibuka untuk zero-size:
  signature-nya ditolak bernama di deklarasi (`CAT0115`)
  seperti agregat lain, karena dummy internal bukan layout C
  (struct kosong C adalah ekstensi GNU tak portabel).
  Tangkapan closure zero-size tetap staged bernama (batas
  closure lama, butir 10). Piagamnya: pinjam mekanisme
  Rust (count-only sebagai target) dan keberanian Zig
  `void`/zero-bit menjadikan zero-size warga kelas satu,
  tolak biaya permukaannya — tanpa konsep alamat/stride yang
  harus dipelajari pemakai (Simple), semantik terbukti dulu
  di semua kontainer (Safe), dummy 1 byte tanpa cabang khusus
  per operasi untuk sekarang (Fast).

Status: irisan ini diterima compiler di bawah label yang sudah
ada `G2-PRD-22-COLLECTION-ELEMENTS` **[diterima compiler]**
(tanpa label baru). Bukti: fixture native
`revise_zero_size_containers.cat` exact debug+release,
fault-injection OOM `Vec`/`Queue[Empty]` `try_push` +
`push`/`Set`/`Map` insert abort, penolakan `foreign c` dan
mutasi owner saat scan terpin, changelog
`2026-12-25-zero-size-containers.md`.

## Konflik terbuka

Butir di bawah tercatat sebagai konflik atau keputusan terbuka apa adanya.
Dokumen ini tidak menyelesaikannya, tidak mengarang semantik pengganti, dan
tidak membacanya sebagai ratifikasi; penyelesaiannya keputusan desain teratifikasi.
Inventaris permukaan yang melacaknya:
[`docs/compiler/frontend-syntax-inventory.md`](../../docs/compiler/frontend-syntax-inventory.md).

1. **[conflict] `span()` dua cara.** Butir 4 memutuskan
   `x.span(a, b)`/`x.try_span(a, b)` sebagai satu cara membuat `Span`,
   tetapi bentuk lama `span()` tanpa argumen atas seluruh koleksi tetap ada
   dan ter-lowering. Dua cara untuk hal yang sama bertentangan dengan
   Simple; penghapusan `span()` adalah irisan tersendiri bila diputuskan kemudian
   satu cara mutlak. Terkait: trap diam `span(a, b)` di luar rentang adalah
   pilihan implementasi yang belum diratifikasi terpisah.
2. **[conflict] Ejaan `with` ganda pada `implements` generik.**
   `implements Box[T] with Show with T: Show` adalah pin implementasi
   19 Des 2026 yang menunggu ratifikasi desain; semantik butir 2 yang
   diputuskan, bukan ejaan contohnya. Bila ejaannya berubah, fixture dan
   dokumen ini mengikuti.
3. **[conflict] Assignment lewat hasil `get_mut`.** Tercatat sebagai
   divergensi `a.get_mut(x).value = ...` default-menolak vs legacy-jalan.
   Keadaan kini: bentuk Arena/Pool `pool.get_mut(id).value = ...` jalan di
   backend default dan terpin fixture native, sedangkan store lewat ref
   bersama tetap ditolak. Assignment langsung ke hasil
   `arena.get_mut(id) = nilai` (termasuk payload skalar dan bentuk
   compound) juga ditolak `CAT0112` di `check` dan `build`, dengan tutor
   bentuk sah hari ini: bind carrier dulu (`val cell = arena.get_mut(id)`
   lalu `cell = nilai` mengganti payload utuh di slot owner untuk
   payload skalar maupun owned -- `Maybe`/choice/`Map`/`String`/shape,
   payload lama di-drop tepat sekali; payload `Map` juga dimutasi lewat
   `cell.insert(kunci, nilai)` yang mengganti value dan mengembalikan
   yang lama), store field/index lewat `get_mut(...)`, dan `pick`
   langsung atas `try_get(...)`/`try_get_mut(...)` (payload `Ok` adalah
   carrier borrow, termasuk payload choice). Binding pola atas payload
   borrowed dan binding `Map.get` (`Maybe[ref V]`) read-only tanpa
   ejaan `var`/`ref mut`; diagnostiknya menutor bentuk owner di atas,
   bukan deklarasi yang tidak bisa ditulis. `Map`/`Set` tidak punya
   `get_mut` (permukaan baru, keputusan desain teratifikasi tertunda). Aturan umum assignment lewat hasil `get_mut` di
   luar bentuk itu belum dinyatakan normatif di PRD bagian 22, jadi
   dokumen ini tidak menggeneralisasikannya.
4. **[conflict] `@inline` vs daftar annotation tertutup.** PRD bagian 22
   butir 7 menyebut `@inline`, tetapi daftar tertutup yang terimplementasi
   (`@constructor`/`@test`/`@deprecated`/`@derive(Show, Default)`)
   menolaknya sebagai annotation tak dikenal. Sampai diratifikasi,
   `@inline` bukan bagian permukaan bahasa dan tidak punya semantik di
   dokumen ini.
5. **[conflict] Aritmetika `Char`.** Butir 12 menetapkan `Char` sebagai
   Unicode scalar dan menolak indeks bilangan atas teks, tetapi tidak
   memutuskan aritmetika `Char` (tambah/kurang, selisih scalar, dan
   sebagainya). Tetap terbuka; tidak ada operasi yang dikarang di sini.
6. **[selesai 24 Des 2026] Kontrak hash/kesamaan `Set`/`Map`.** Dulu
   konflik terbuka: butir 5 membebaskan tipe elemen tanpa menetapkan
   kontrak hash/kesamaan, urutan iterasi, atau kebijakan collision.
   Keputusan desain teratifikasi 24 Des 2026 (butir 15) menutupnya: kontrak builtin
   `Hash` + `Equal`, urutan insertion deterministik, identitas selalu
   diputuskan `Equal` (hash hanya memilih ember, jadi collision dan
   implementasi `Hash` manual yang buruk adalah bug logika, tidak pernah
   memory-unsafe). Storage/literal/method `Set`/`Map`/`Queue` diterima
   native pada gate integrasi 24 Des 2026 dan kelima labelnya naik
   [diterima compiler]; sisa konflik posisi `Unit` ditutup
   keputusan desain teratifikasi 24 Des 2026 (`Unit` `Hash`+`Equal` builtin,
   butir 11 selesai).
7. **[conflict] Bentuk permukaan `of`.** Generic `of` excepted by ratified design decision
   20 Des 2026: boleh dipakai dengan penyesuaian desain saat ini, tetapi
   bentuk penyesuaiannya keputusan desain yang masih terbuka. Ia tidak dipin ditolak
   dan bentuknya tidak dikarang di sini; render MIR `Result of T, E`
   adalah representasi internal, bukan permukaan.
8. **[conflict] Permukaan byte dan iterasi `Char`.** Yang diputuskan:
   `scan byte over text`, view range byte `Str`, dan ketiadaan method
   posisi byte di teks (butir 12). Yang belum diputuskan: permukaan iterasi scalar
   yang menghasilkan `Char`, dan apakah view byte eksplisit tersendiri
   masih diperlukan di samping range byte `Str`. Method tak dikenal
   di `Span`/`Str` adalah error umum bertutor `span`/`try_span`
   dari owner, scan, dan range view.
9. **[conflict] Katalog tipe raw/foreign.** Nama katalog seperti `Addr`,
   `RawPtr`, `RawMut`, dan `OwnedCStr` muncul di inventaris/PRD bagian 15
   tanpa semantik normatif di PRD bagian 22; satu-satunya tipe raw yang
   disebut signature `foreign c` hari ini adalah `raw CStr`: arah
   parameter pinjaman dari `as_c_str()` ->
   `Result[raw CStr, CStrError]` diputuskan 26 Des 2026 dan
   native terkurung raw/foreign, sedangkan return `raw CStr` dan
   `OwnedCStr` tetap ditolak bernama (kepemilikan/nullability hasil
   asing belum diputuskan). `Fn`/`Tuple`/`Self` sudah
   disegel di balik bentuk tertulisnya (`fn(A) -> R`, `(A, B)`, konteks
   contract/`implements`) pada 21 Des 2026 dan bukan nama tipe yang bisa
   ditulis pemakai.
10. **[conflict] Builtin hidup yang belum diratifikasi tertulis.**
    `starts_with`/`ends_with`/`contains`/`is_empty` atas teks dan
    `print`/`println` hidup dan teruji di irisan dispatch hari ini, tetapi
    PRD tidak punya inventaris method yang meratifikasi nama dan
    semantiknya; audit implementasinya ada di
    [`docs/compiler/builtin-methods.md`](../../docs/compiler/builtin-methods.md),
    yang secara eksplisit bukan bukti ratifikasi. Method terdaftar lain
    tanpa kontrak ratifikasi (misalnya `Vec.truncate`/`clear`/`reserve`)
    tetap staged dan ditolak bernama. Dokumen ini tidak menaikkan builtin
    mana pun menjadi semantik normatif.
11. **[selesai 24 Des 2026] `Unit` di `Set`/`Map`/`Queue`.** Dulu
    konflik terbuka: teks keputusan 24 Des 2026 (butir 15; PRD bagian
    akhir) menyatakan elemen `Unit` `Set` ditolak bernama dan `Unit`
    di `Map`/`Queue` staged, sedangkan compiler menjalankan
    `Queue[Unit]`/value `Map[K, Unit]` native dan menolak
    `Set[Unit]`/kunci `Map[Unit, V]` hanya lewat gerbang
    `Hash`/`Equal`. penulis menutupnya 24 Des 2026 dengan opsi (c):
    `Unit` mendapat `Hash`+`Equal` builtin — hash satu konstanta
    tetap untuk semua nilai `Unit`, equality selalu `true`, tanpa
    membaca memori elemen zero-size. Maka `Set[Unit]` sah (paling
    banyak satu elemen; insert kedua duplikat biasa), `Map[Unit, V]`
    sah (tepat satu kunci; insert mengganti value, value lama kembali
    `Maybe[V]` must-use; remove lalu insert lagi seperti kunci lain),
    `@derive(Hash, Equal)` pada shape berfield `Unit` sah (field itu
    menyumbang konstanta hash dan equality `true`), bound generik
    `with T: Hash`/`T: Equal` terinstansiasi `Unit` sah, dan
    `Queue[Unit]`/value `Map[K, Unit]` tetap native apa adanya.
    `Float` tetap bukan kunci. Bukti: fixture
    `revise_smq_unit_hash_equal.cat` exact debug+release di samping
    `revise_smq_unit_elements.cat`, changelog
    `2026-12-24-unit-hash-equal.md`.
12. **[selesai 25 Des 2026] Elemen zero-size non-`Unit` di
    koleksi.** Dulu batas staged: `Arena[Empty]` (dan
    `Anchor`/`Maybe[Empty]`) jalan native, sedangkan
    `Vec`/`Array`/`Span`/`Set`/`Map`/`Queue`/`Pool[Empty]`
    ditolak bernama di admission karena layout elemen
    zero-size belum diratifikasi (changelog
    `2026-12-24-queue-zero-size-element-staged.md`, opsi
    (a)/(b)/(c) untuk maintainer). penulis menutupnya 25 Des 2026
    memilih opsi (a) yang disempurnakan — "Tetap dummy dulu,
    buktikan semantik, optimasi tanpa alokasi menyusul":
    tipe zero-size ukuran 0/alignment 1 sah di semua
    kontainer dan generik, `@derive(Hash, Equal)` konstanta
    tetap/`true` sejajar `Unit`, slot dummy internal 1 byte
    satu sumber stride (bukan layout/ABI, alamat unik bukan
    janji), optimasi count-only tanpa alokasi menyusul tanpa
    ubah semantik, `foreign c` tetap tertutup (butir 16).
    Bukti: fixture `revise_zero_size_containers.cat` exact
    debug+release + fault-injection OOM, changelog
    `2026-12-25-zero-size-containers.md`.
