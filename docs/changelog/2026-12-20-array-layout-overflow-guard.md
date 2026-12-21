# Guard overflow ukuran layout Array[T, N] untuk semua T

Tanggal: 2026-12-20. Acuan: PRD §22 butir 5 (elemen koleksi tidak
dibatasi, termasuk tipe drop) dan audit celah layout Array.

## Celah

Guard byte-size `Array[T, N]` di katalog tipe hanya berjalan untuk
elemen `Int32`/`UInt8`/`Id[T]` dengan ukuran hardcoded (4/1/24).
Elemen lain lolos `claw check` walau ukuran inline-nya overflow
target 64-bit, misalnya `Array[String, 18446744073709551615]`
(stride nyata 24 byte) dan `Array[Int64, 2305843009213693952]`
(stride 8 byte, hasil tepat 2^64 byte). Elemen shape, Array
bersarang, dan `Maybe[Int64]` juga lolos.

## Perbaikan

- `types_layout` menyediakan `fixedArrayElementStrideBytes`:
  stride elemen dari layout nyata (ukuran dibulatkan ke alignment),
  dihitung dengan aritmetika checked dan tanpa cap materialisasi
  16 MiB, sehingga elemen besar-tapi-sah (mis. Array bersarang
  mendekati batas) tetap eksak dan ukuran layout tidak pernah
  wrap menjadi kecil. Aritmetika ukuran agregat/choice/Pool di
  `LayoutComputer` kini checked semua.
- Katalog tipe menjalankan guard untuk semua T memakai stride
  itu (analisis kosong: elemen builtin dan bersarang
  Array/Pool/Tuple/Range). Elemen shape/choice/Maybe/Result yang
  layoutnya butuh tabel deklarasi dicek lapisan sema
  (`validateArrayLayoutSizesInType`) terhadap analisis penuh, di
  setiap ejaan tipe dan sekali lagi untuk signature/field yang
  diresolusi sebelum shape elemennya terdaftar; tiap tipe Array
  yang overflow dilaporkan sekali.
- Diagnostik English berkode `error[CAT0006]` (stage semantic)
  dengan tutor: menyebut tipe, jumlah elemen, stride byte nyata,
  dan hint mengurangi panjang atau memakai `Vec[T]` di heap.
  Awalan pesan lama "Fixed Array byte size overflows the target
  size limit" dipertahankan.

## Bukti

Fixture negatif baru di `compiler/claw_tests/semantic/fixtures/` (String,
Int64, shape yang dideklarasikan sesudah fungsi, Array bersarang,
Maybe[Int64]) dan fixture positif batas sah terbesar
(`Array[Int64, 2305843009213693951]`,
`Array[String, 768614336404564650]`,
`Array[Pair, 1152921504606846975]`), terdaftar di runner frontend.
Gate lokal 2026-12-20: build no-LLVM clang SDK 23.1.3 rc=0,
ctest 2/2, MIR golden lolos, runner frontend 719 kasus terhitung
lolos (satu sub-test native `run_inline_value_errors.py` dilewati
karena binary no-LLVM; build produk terhalang `libzstd.a` hilang
di VM, CI Linux yang membuktikan suite penuh).

## Celah jujur

- `Pool[T, N]` kapasitas raksasa belum di-guard di check; lowering
  Pool masih staged bernama di admission, jadi belum ada jalur
  materialisasi yang bisa overflow.
- Instansiasi generik `Array[T, N]` dengan T konkret besar di call
  site belum dicek ulang sesudah substitusi; ejaan definisinya
  generik sehingga stride belum diketahui.
- Elemen yang layoutnya sendiri tidak teresolusi (siklus, kedalaman
  >128, ekspansi >200000, atau ukuran elemen sendiri overflow)
  tidak menghasilkan diagnostik overflow Array spesifik; deklarasi
  shape/choice-nya tetap ditolak validasi layout bernama.
