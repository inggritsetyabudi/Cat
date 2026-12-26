# Annotation, payload choice posisional, bitwise, dan `is` — 19 Des 2026

Irisan frontend keputusan desain final teratifikasi 19 Des 2026 poin 7–9, di atas
`3832979` (merge PR #51). Label: **G2-PRD-6-KEPUTUSAN-FE1**
[diterima compiler]. Dikerjakan lokal; saat catatan ditulis belum di-push.

## Yang berubah

- **Annotation (poin 7).** Lexer mengenal `@`. Daftar tertutup PRD §15:
  `@constructor`, `@test`, `@deprecated`. Annotation tak dikenal
  (termasuk `@derive` dan `@inline`, yang belum diratifikasi sebagai
  annotation compiler) adalah error berkode `CAT0002` dengan daftar
  yang dikenal; nama annotation tanpa `@` ditolak dengan petunjuk.
  `@constructor` pada shape non-generik membangkitkan
  `implements Name { fn new(...) }` di modul yang sama; shape generik
  atau view ditolak bernama. `@test` menjadikan fungsi root dead-code
  (belum ada runner test). `@deprecated` pada fn/method memberi
  `warning[CAT0006]` di call site. Annotation berargumen, duplikat,
  dan target salah ditolak bernama.
- **Payload choice posisional (poin 8).** Deklarasi, pattern, dan
  konstruksi hanya posisional: `circle(Float64)`, `circle(r)`,
  `circle(1.0)`. Payload bernama di ketiga posisi ditolak `CAT0002`
  dengan hint membungkus dalam shape (`circle(Circle)`). Argumen
  bernama pada panggilan biasa juga ditolak bernama. Seluruh fixture,
  contoh, dan dokumen di repo dimigrasi ke bentuk posisional.
- **Bitwise (poin 9).** `& | ^ ~ << >>` dan compound `&= |= ^= <<=
  >>=` untuk integer saja, kedua operan tipe sama; Char/Bool/float/
  lebar campuran ditolak `CAT0006` dengan hint `as`. Presedensi PRD
  §6: shift di bawah tambah, `&` > `^` > `|`, semua di atas
  perbandingan. Jumlah geser negatif atau sama/melebihi lebar tipe
  adalah defect runtime di semua mode pada kedua backend
  (`fatal: shift count is negative or at least the integer width...`);
  `>>` aritmetik untuk signed, logika untuk unsigned.
- **`is` (poin 9).** `value is variant` hanya menguji varian choice
  (termasuk `Result`/`Maybe`/`ArenaError` dan `ref` choice),
  menghasilkan `Bool`, tidak mengikat payload dan tidak mengonsumsi
  nilai. Arti lama PRD §6 (identitas `ref`) digantikan keputusan ini;
  teks PRD §4/§6/§15 diperbarui. Bentuk binding `is circle(radius)`
  ditolak dengan hint `pick`; operan non-choice dan varian tak dikenal
  ditolak berkode. MIR menurunkan `is` ke switch varian yang sama
  dengan `pick`, sehingga kedua backend berbagi jalur.

## Bukti (log mentah sesi ini)

- Build produk: rc=0, 0 warning.
- Frontend: `[frontend/pass] 590 counted cases` (18 kasus baru poin
  7–9: 5 lolos, 13 penolakan berkode).
- Fixture native `revise_bitwise_is_annotation.cat`: stdout exact
  `8 14 6 -13 48 3 -4 134217728 1 16 true false false 6` pada backend
  default dan legacy.
- `run_shift_defect_tests.py`: 2 run valid + 12 trap overshift
  (sama-lebar, melebihi, negatif, lebar Int8, UInt64, compound) pada
  kedua backend.
- ctest produk: 9/11 lolos pertama; 2 gagal (oracle pattern masih
  membangkitkan payload bernama; probe divergensi belum mendaftarkan
  ejaan `is`) diperbaiki, rerun keduanya 100% lolos. Suite native
  penuh (`run_native_tests.sh`) tidak dijalankan utuh di irisan ini.
- Sanitizer subset: fixture native direlink ASan/UBSan/LSan
  (clang-18; runtime sanitizer clang-23 tidak ada di VM) — stdout
  exact, stderr kosong, rc=0.
- PATH-spy: build default fixture dengan clang/cc/gcc palsu di PATH —
  log spy kosong, tidak ada compiler eksternal dipanggil.

## Batas jujur

- `@derive`/`@inline` tetap error sampai desainnya diratifikasi;
  dokumen keputusan poin 3 menyebut `@derive(Show, Default)` sebagai
  arah, PRD §15 menutup daftar untuk v1 — konflik ini menunggu
  keputusan desain teratifikasi, bukan diputuskan diam-diam di sini.
- `@constructor` belum untuk shape generik/view; `@deprecated` hanya
  fn/method; `@test` belum punya runner.
- Admission direct kini menerima switch tanpa binding (uji tag saja),
  yang juga menutup divergensi cabang `pick` yang mengabaikan payload.
