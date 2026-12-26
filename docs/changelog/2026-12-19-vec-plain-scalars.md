# Vec/Span plain scalar elements — 19 Desember 2026 (lokal)

Slice koleksi berikutnya yang kontraknya sudah diratifikasi PRD §2
(`Vec[T]` generik, literal homogen, representasi `{ptr, len, cap}`):
elemen `Vec`/`Span` diperluas dari `Int32`/`UInt8` ke semua plain
scalar — Bool, Char, Int8/16/32/64/128, UInt8/16/32/64/128, USize,
Float32, Float64. Tidak ada API growth baru: `push`/`pop`/`truncate`/
`clear`/`reserve`/`shrink_to_fit` tetap ditolak bernama karena kontrak
kapasitas dan destruksi elemen belum diratifikasi desain. Set/Map/Queue
tetap staged (kontrak hash/equality belum ratifikasi).

## Yang sekarang jalan

- `vec[...]` dengan elemen plain scalar mana pun, termasuk inferensi
  `vec[1.5, 2.5]` → `Vec[Float64]`, `vec[true, false]` → `Vec[Bool]`,
  `vec['a', 'b']` → `Vec[Char]`; literal integer tetap beradaptasi ke
  tipe elemen dari konteks dan divalidasi range (mis. `Vec[Int64]`,
  `Vec[UInt64]` maksimum, `Vec[Int128]` maksimum).
- `vec[]` kosong dengan konteks `Vec[T]` plain scalar mana pun.
- `len()`/`is_empty()`/`capacity()`/`span()`, indexing bounds-checked,
  indexed store + compound, dan `scan` atas `Vec[T]` maupun `Span[T]`
  hasil `span()` — di backend default (LLVM direct + LLD) dan legacy
  clang. Layout elemen memakai ukuran/alignment scalar yang sudah ada;
  drop tetap free buffer tepat sekali (elemen plain tidak butuh drop
  glue), termasuk lewat field shape, `Maybe[Vec[T]]`, `Anchor[Vec[T]]`.
- Satu helper batas elemen bersama di sema
  (`isPlainScalarElementType`) dan admission direct
  (`is_direct_plain_scalar_type`) agar check, admission, dan legacy
  tidak drift.

## Penolakan staged yang diperketat

- Elemen owned/borrowed/generic/agregat/nested `Vec` dan `Float128`
  ditolak di `check` bernama untuk `Vec` maupun `Span` (sebelumnya
  `Span[Float64]` lolos check, ditolak admission default, dan diam-diam
  jalan di legacy; sekarang `Span` plain scalar sah di kedua backend
  dan `Span[String]` ditolak di check).

## Bukti

- Fixture `compiler/claw_tests/codegen/native/fixtures/revise_vec_plain_scalars.cat`
  terdaftar di direct, direct-LLD, dan native legacy dengan stdout
  eksak yang sama; frontend suite mencakup check-pass fixture itu plus
  penolakan elemen `Str`, `Float128`, `Span[String]`, nested `Vec`,
  dan `Anchor[Int32]`.
- Slice gate: build product + no-LLVM hijau; frontend 544 kasus;
  ctest product 9/9, ctest no-LLVM 2/2, `compiler/claw_tests/run_all_tests.sh`
  (product) hijau penuh. Atom `G2-PRD-2-VEC` tetap
  `[diputuskan]` karena ini bukan penerimaan Vec secara luas.

## Sisa / blocker desain

- Growth Vec menunggu design ratification (kapasitas teramati, pop
  kosong, destruksi elemen).
- Elemen owned/borrowed/generic menunggu element drop glue.
- Set/Map menunggu kontrak hash + equality; Queue menunggu bentuk
  literal. Array tetap `Int32`/`UInt8` (slice terpisah).
