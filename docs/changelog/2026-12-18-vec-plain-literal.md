# Vec plain literal — 18 Desember 2026 (lokal)

Slice koleksi terkecil yang kontraknya sudah cukup di PRD §2, dikerjakan
end-to-end: `vec[...]` untuk `Vec[Int32]` dan `Vec[UInt8]` saja, sejajar
batas elemen Array/Span yang sudah ada.

## Yang sekarang jalan

- `vec[1, 2, 3]` → `Vec[Int32]`; elemen `UInt8` bertipe atau konteks
  `Vec[UInt8]` → `Vec[UInt8]`. Elemen homogen, literal integer beradaptasi
  dan divalidasi range.
- `vec[]` hanya dengan konteks tipe (anotasi, parameter, return, argumen,
  assignment, field shape, branch if/pick bertipe); tanpa konteks ditolak
  dengan hint.
- Representasi `{ptr, len, cap}`, alokasi heap sekali sebesar jumlah
  elemen, `len == cap`. `vec[]` mengalokasi 1 byte agar pointer selalu
  bisa di-free; `len == cap == 0`.
- `len()`, `is_empty()`, `capacity()`, `span()`, index bounds-checked,
  indexed store (termasuk compound) pada storage mutable / `ref mut`, dan
  `scan` — di backend default (LLVM direct + LLD) dan legacy clang.
- Move/drop: buffer di-free tepat sekali, termasuk lewat field shape,
  `Maybe[Vec[...]]`, dan `Anchor[Vec[...]]`. Sebelum irisan ini drop Vec
  belum ada di kedua backend (bocor).
- Scan atas Vec meminjam owner selama body: reassign/mutasi owner di
  tengah scan ditolak (sebelumnya lolos dan membaca buffer yang sudah
  di-free).

## Penolakan staged yang diperketat

- Elemen Vec selain `Int32`/`UInt8` plain (termasuk owned/borrowed/
  generic, mis. `Vec[Float64]`, `Vec[Anchor[Int32]]`) ditolak di check,
  bukan lolos check lalu gagal backend atau bocor.
- Tipe `Set`/`Map`/`Queue` ditolak staged di check: belum ada storage/
  lowering, sebelumnya lolos check, gagal admission default, dan diam-diam
  jadi pointer mentah di legacy.
- `println` atas Vec/Span/Map/Set/Queue ditolak di check: sebelumnya
  legacy mencetak byte elemen mentah, default menolak di admission.
- `Vec.new/from` diarahkan ke literal `vec[...]`; `set(...)`/`map{...}`
  tetap staged.

## Bukti

- Fixture `compiler/claw_tests/codegen/native/fixtures/revise_vec_literal.cat`:
  stdout eksak sama di default, `llvm-object`, dan legacy clang;
  `revise_vec_literal_oob.cat` trap di index di luar batas.
- Frontend suite 494 kasus lolos; direct tests dan direct-LLD (28 exact
  runs, spy log kosong) lolos; native suite lolos termasuk relink
  ASan/UBSan/LSan fixture Vec; ctest produk 8/8 lolos.

## Sisa / blocker desain

- Set/Map: kontrak hash + equality, duplikat, urutan iterasi, dan
  collision belum diratifikasi cukup untuk implementasi.
- Queue: bentuk literal belum ditentukan PRD.
- Vec growth/mutation (`push`/`pop`/`clear`/`reserve`/`shrink_to_fit`/
  `truncate`): kontrak kapasitas dan destruksi elemen belum lengkap.
- Elemen Vec owned/borrowed/generic menunggu element drop glue.
- Pattern nested choice/tuple di payload tetap staged; atom
  `G2-PRD-2-VEC` tetap `[diputuskan]` karena irisan ini bukan penerimaan
  Vec secara luas.
