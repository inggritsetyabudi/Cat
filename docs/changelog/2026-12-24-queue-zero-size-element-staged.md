# Elemen zero-size non-`Unit` di koleksi: penolakan bernama dirapikan, layout belum diratifikasi — 24 Des 2026

Irisan batch integrasi 22 di atas main `d7e21e1` (PR #127). Pertanyaannya:
apakah `Queue[Empty]` (`shape Empty {}`) boleh dibuka admission-nya
karena semantik layout zero-size sudah teratifikasi? Jawabannya
belum, jadi irisan ini **tidak** mengimplementasikan semantik baru.
Yang dikerjakan: probe semua koleksi, lalu merapikan penolakan
admission yang sebelumnya generik dan menyesatkan menjadi
penolakan bernama bertutor, dipin fixture.

## Ratifikasi layout: tidak ditemukan

- PRD §22 butir 5 (L875) meratifikasi elemen koleksi tidak
  dibatasi termasuk tipe dengan drop, dan permukaan `Queue[T]`
  (L1003) elemen bebas termasuk drop. Tidak ada teks PRD/SPEC
  yang memutuskan ukuran/alignment/stride/drop shape kosong atau
  shape berfield hanya `Unit`.
- Slot dummy satu byte `max(size, 1)` tercatat sebagai
  **implementasi** 21 Des 2026 khusus `Unit`
  (spec/semantics/README.md L420–422), dan baris berikutnya
  (L427–428) menyatakan elemen zero-size non-`Unit` ditolak
  bernama di admission — batas keadaan saat ini, bukan ratifikasi
  layout untuk shape kosong.
- Konflik `Unit` di Set/Map/Queue (PRD L1009, spec/semantics
  konflik terbuka 11) tidak disentuh irisan ini.

## Probe sebelum (binary basis `d7e21e1`)

Semua lolos `claw check`; yang membedakan admission build:

| Bentuk | Hasil |
|---|---|
| `Queue[Empty]` default/push/try_push/pop/scan/len | ditolak admission, pesan generik "element/key/value type does not resolve" + hint "use a shape" — menyesatkan, `Empty` adalah shape dan ter-resolve sebagai nilai |
| `Vec[Empty]`, `Array[Empty, 3]` (+`span()`), `Set[Empty]` (`@derive(Hash, Equal)`), `Map[Empty, Int32]`, `Map[Int32, Empty]` | ditolak admission pesan generik yang sama |
| `Pool[Empty, 4]` | ditolak admission, pesan generik Pool ("payload does not resolve") |
| `Queue[OnlyUnit]` (`shape OnlyUnit { u: Unit }`) | ditolak admission pesan generik yang sama |
| `Arena[Empty]` | **native exact debug+release**: 202 `alloc`, `try_get` Ok, `reset` len 0, id basi `Fail`, `try_alloc` Some — admission Arena tidak mengecek ukuran payload (`admission_types.cpp` Arena vs Pool) |
| `Anchor[Empty]`, `Maybe[Empty]`, `Queue[Maybe[Empty]]` | native exact (debug) |
| `Queue[Sigil]` choice payload-less | native exact debug+release (tag 4 byte, bukan zero-size) |
| `Empty`/`OnlyUnit` binding, parameter, field shape | native exact (debug) |

Jadi koleksi lain **tidak** membuktikan pola yang sama: semua
buffer koleksi + Pool menolak lewat batas yang sama
(`resolve_collection_element`, `admission_types.cpp:633`;
Pool L894), hanya Arena yang menerima — asimetri yang belum
diratifikasi, bukan pola untuk diperluas diam-diam ke Queue saja
(itu membuat Queue vs Vec asimetris dan mendahului keputusan
the author).

## Perubahan

`require_admitted_type` (`admission_helpers.cpp`) kini mendeteksi
tipe tersimpan zero-size non-`Unit` di dalam
`Vec/Set/Queue/Map/Array/Span/Pool` (termasuk bersarang dan di
field shape/payload choice) dan menolak bernama:

```text
zero-size stored type 'Empty' is staged: a stored element needs
a decided layout -- size, alignment, stride, and drop -- and
only Unit itself has the proven one-byte dummy-slot storage in
collections today; the type itself resolves, so this is not an
unresolved or borrowed element. Hint: give 'Empty' a stored
field (for example `tag: Int32`) so each element has a layout
today, or store a plain Int32/Bool element instead
```

Tidak ada perubahan admission/semantik: yang kemarin ditolak
tetap ditolak, yang kemarin jalan (`Arena[Empty]` dll.) tetap
jalan. Fixture penolakan baru dipin di runner direct:
`revise_queue_zero_size_element_rejected.cat`,
`revise_pool_zero_size_payload_rejected.cat`,
`revise_shape_field_zero_size_queue_rejected.cat`.
Lampiran sintaks tidak berubah (status tidak berubah).

## Keputusan desain yang masih dibutuhkan (decision-ready)

Layout elemen zero-size non-`Unit` di koleksi:

- **(a) Ratifikasi slot dummy generik** — elemen zero-size apa
  pun memakai stride `max(size, 1)` seperti `Unit` hari ini
  (alamat berbeda per elemen, alokasi `cap` byte, drop no-op
  karena tidak ada field owned yang bisa hidup di tipe
  zero-size), dibuka serentak untuk
  Vec/Array/Span/Set/Map/Queue/Pool agar satu aturan (Simple),
  menyelaraskan Arena yang sudah jalan. Fast: 1 byte/elemen,
  tanpa cabang khusus per operasi. Safe: pola yang sama sudah
  terbukti untuk `Unit` dan `Arena[Empty]`; yang perlu dibuktikan
  ulang hanya hash/equality `Empty` untuk Set/Map dan pasangan
  Map. Rekomendasi irisan ini.
- **(b) Ratifikasi stride 0 sejati** — buffer tidak mengalokasi
  byte elemen, semua elemen beralamat sama. Fastest di memori,
  tetapi `ref Empty` hasil scan/get tidak bisa membedakan elemen,
  growth/OOM/`try_push` kehilangan makna alokasi, dan alamat
  elemen tidak unik — menyimpang dari pola `Unit`/Arena dan
  berisiko Safe. Tidak direkomendasikan.
- **(c) Tetap staged** — penolakan bernama di atas dipertahankan,
  dan asimetri `Arena[Empty]` diputuskan terpisah (tutup agar
  konsisten, atau catat sebagai pengecualian).

Sampai dipilih, perilaku dipin apa adanya; fixture hanya memin
penolakan bernama, bukan ratifikasi.

## Slice gate

Build produk (SDK LLVM 23.1.3 clang++ + ninja lokal) rc=0,
0 warning, sebelum dan sesudah perubahan. Probe sesudah:
`Queue/Vec/Array/Set/Map/Pool[Empty]`, `Map[Int32, Empty]`, dan
`Queue[OnlyUnit]` semuanya menolak dengan pesan zero-size
bernama di atas (rc=1, tanpa artefak); tiga fixture penolakan
baru cocok substring pin runner. Regresi: `Queue[Int32]` FIFO
dan `Queue[Unit]` tetap jalan (output `3`/`1`),
`Vec[Float128]` tetap pesan Float128, `Queue[Str]` tetap
`CAT0114` borrowed di check, `Arena[Empty]` tetap exact
debug+release (`2/ok/ok/202/0/fail/some/1`). ctest
`diagnostic-quality` + `syntax-form-inventory` 2/2 hijau.
Suite direct penuh tidak dijalankan di irisan ini (runner tanpa
filter, CPU dibagi parallel work); maintainer menjalankan gate
integrasi penuh.
