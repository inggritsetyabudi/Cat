# `Unit` `Hash`+`Equal` builtin: konflik Set/Map/Queue ditutup — 24 Des 2026

Disetujui dalam keputusan desain rekomendasi `Unit` pada 24 Des 2026 ("Oke
lanjutkan") sesudah penjelasan Fast/Safe/Simple, memilih opsi
(c) dari konflik yang tercatat di
[`2026-12-24-smq-unit-elements-conflict.md`](./2026-12-24-smq-unit-elements-conflict.md):
`Unit` mendapat `Hash`+`Equal` builtin. Hash-nya satu konstanta
tetap untuk semua nilai `Unit`, equality-nya selalu `true`, dan
lowering-nya tidak membaca memori elemen zero-size. Tidak ada
kasus khusus di permukaan: semantik Set/Map umum berlaku apa
adanya.

## Semantik yang kini sah

- `Set[Unit]` berisi paling banyak satu elemen; insert kedua
  adalah duplikat biasa (`insert` mengembalikan `false`,
  argumen di-drop tepat sekali, literal `set((), ())` satu
  elemen).
- `Map[Unit, V]` punya tepat satu kunci; insert mengganti
  value, mengembalikan value lama `Maybe[V]` must-use, kunci
  dan posisi dipertahankan; `remove` lalu insert lagi seperti
  kunci lain.
- `@derive(Hash, Equal)` pada shape berfield `Unit` sah; field
  itu menyumbang konstanta hash dan equality `true` ke gabungan
  field lain.
- `().hash()`/`u.equal(ref v)` langsung dan bound generik
  `with T: Hash` / `T: Equal` terinstansiasi `Unit` adalah
  builtin yang sama.
- `Queue[Unit]` dan value `Map[K, Unit]` tidak berubah (slot
  dummy satu byte seperti `Vec[Unit]`). `Float` tetap bukan
  kunci.

## Probe sebelum (binary basis `d7e21e1`)

Semua ditolak `check` dengan `CAT0109` dan tutor yang sama
("builtin `Unit` has no `Hash`/`Equal` of its own"): `set((),
())` ("Type 'Unit' cannot be used as a Set element"),
`map{(): 1, (): 2}` ("cannot be used as a Map key"),
`@derive(Hash, Equal)` shape berfield `Unit` (ditolak per
field untuk kedua kontrak), `u.hash()`/`u.equal(ref v)`
("does not implement contract"), dan bound `with T: Hash` /
`T: Equal` pada `Unit`. `Queue[Unit]`/`Vec[Unit]` sudah check
+ native (2/3) sebelum dan sesudah.

Akar penolakannya satu daftar di sema
(`isBuiltinHashEqualType`, `sema_contracts.cpp`) yang tidak
memuat `Unit`, ditambah cerminnya di admission
(`is_builtin_hash_equal_type`, `admission_hash_equal.cpp`) dan
lowering `emit_hash_value`/`emit_equal_values`
(`builder_smq.cpp`) yang belum punya kasus `Unit`.

## Perubahan

- Sema: `Unit` masuk daftar builtin `Hash`/`Equal`; tutor
  `hashEqualTutorHint` tidak lagi menyebut `Unit` sebagai
  builtin tanpa kontrak. Gerbang kunci Set/Map, derive per
  field, method langsung, dan bound generik semuanya mengalir
  lewat `satisfiesContract`, jadi tidak ada jalur khusus baru.
- Admission: `Unit` diterima sebagai tipe `Hash`/`Equal`
  builtin; pesan staged menyebut `.../Str/String/Unit`.
  Storage tidak berubah: slot Set/Map tetap dummy satu byte +
  hash tersimpan trailing (stride hashed 16 untuk `Set[Unit]`),
  pasangan `Tuple[Unit, V]` apa adanya.
- Lowering: `emit_hash_value` mengembalikan konstanta
  `0x9e3779b97f4a7c15` tanpa load; `emit_equal_values`
  mengembalikan `true` tanpa load kedua operand. Derive shape
  berfield `Unit` memakai kedua kasus itu per field.
- Fixture native baru `revise_smq_unit_hash_equal.cat` exact
  debug+release (terdaftar `smq-unit-hash-equal`): direct
  hash/equal, bound generik, `collect[T]` pada `Unit`,
  literal/insert duplikat/contains/scan/remove/reinsert
  `Set[Unit]`, literal duplikat/get/insert ganti value/scan/
  remove/reinsert `Map[Unit, Int32]`, value owned
  `Map[Unit, String]`, derive shape berfield `Unit` + `String`
  (dedupe, contains, remove/reinsert urutan scan), shape
  hanya-`Unit` direct hash/equal, field `Holder`, bersarang
  `Map[Unit, Set[Unit]]`, dan loop churn insert/remove 200x +
  insert ganti value 100x. Header
  `revise_smq_unit_elements.cat` disamakan (manual
  `implements` tetap companion bentuk manual); negatif
  frontend `revise_smq_bad_unit_set.cat` /
  `revise_smq_bad_unit_map_key.cat` dihapus karena bentuknya
  kini sah, diganti check-pass fixture baru (counted frontend
  -1 bersih: dua negatif keluar, satu positif masuk).
- Rekonsiliasi dokumen: tanda **[conflict]** `Unit` dihapus
  dan teks staged/ditolak diperbaiki di PRD (§22 butir 5/12,
  permukaan Set/Map/Queue, paragraf konflik menjadi paragraf
  keputusan, daftar implementasi builtin), `spec/SPEC.md`
  (paragraf `Unit` nilai, bullet kunci, ekor bullet
  drop/permukaan tertutup), `spec/semantics/README.md`
  (status butir 12, butir 15 kontrak/Set/Map/Queue, konflik 6,
  konflik 11 menjadi **[selesai 24 Des 2026]**), lampiran
  sintaks (baris Set/Map + Queue, delta baru; hitungan tetap
  121/6/62/2 dari 191), `docs/compiler/STATUS.md`, dan ledger
  G2 (teks `G2-PRD-2-HASH-EQUALITY`/`G2-PRD-2-EQUALITY` +
  celah `G2-PRD-22-CHAR-STRING-UNIT`; tanpa baris/label baru,
  509 ID 101/284/124 tetap). Changelog konflik lama tetap
  sebagai catatan historis hari yang sama.

## Batas jujur

- Shape yang field-nya hanya `Unit` (zero-size non-`Unit`)
  tetap ditolak admission sebagai elemen koleksi seperti
  sebelumnya; derive + direct `hash()`/`equal()`-nya sah dan
  terpin di fixture. Itu batas zero-size umum, bukan keputusan
  `Unit` ini.
- Nilai konstanta hash `Unit` bukan kontrak antar versi
  compiler, sama seperti hash builtin lain.
- `Queue[Unit]`/`Vec[Unit]` tidak disentuh irisan ini; perilakunya
  dipin apa adanya oleh fixture lama dan probe di atas.

## Gate

- Build produk basis `d7e21e1` (LLVM SDK 23.1.3, ninja
  `~/workspace/tools/ninja-1.12.1`): 135/135, 0 warning;
  rebuild inkremental sesudah perubahan: rc 0, 0 warning.
- Probe sebelum/sesudah (binary yang sama sebelum edit kode,
  lalu sesudah): enam bentuk di atas berbalik dari `CAT0109`
  menjadi check lolos + native debug+release exact
  (`Set[Unit]` len 1, `Map[Unit, V]` len 1, derive len 1,
  direct `true/true`, bound `true/true`, `Queue[Unit]`/
  `Vec[Unit]` 2/3 apa adanya). Probe tambahan: `Set[Float64]`
  tetap ditolak bertutor NaN; `implements Unit with Hash`
  manual ditolak orphan `CAT0109`; shape hanya-`Unit` sebagai
  elemen Set check lolos tetapi admission menolak bernama
  (batas zero-size umum); `u.hash()` mencetak konstanta
  11400714819323198485; `Map[Unit, Unit]` len 1,
  `Vec[Set[Unit]]`, dan derive generik `Wrap[Int32]` berfield
  `Unit` dedupe/contains/insert duplikat exact debug+release.
- Native relevan exact debug+release (stdout persis, stderr
  kosong): `smq-unit-hash-equal`, `smq-unit-elements`,
  `set-map-queue-native`, `smq-audit-native`,
  `smq-hash-slot-native`, `smq-cross-module-manual-key`,
  `unit-collections`, `pool-unit-payload`, `unit-value`
  (9 fixture x 2 mode; suite native penuh tidak dijalankan).
- Frontend `run_frontend_tests.sh`: 1141 counted cases lolos.
- Doc tests `run_doc_tests.sh`: rc 0 (83 unittest OK, appendix
  guard 191 entri N=121 C=6 R=62 ?=2, diagnostic codes, PRD
  fences 22 classified / 4 executable checked).

