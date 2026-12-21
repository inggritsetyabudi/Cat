# Pensiun legacy Fase 1 — divergensi bernama Span/Vec parameter + field bersarang borrowed — 19 Desember 2026 (lokal)

Dua divergensi backend yang disebut STATUS sejak pematangan
15 Desember 2026 — indeks `Span[Float64]` dan `Vec.len` pada
parameter, yang di-lowering jalur teks/legacy tetapi ditolak
admission default — ditutup dan dipin, bersama delapan divergensi
eksak dari probe Fase 0 (field bersarang lewat agregat borrowed,
bagian bawah). Tidak ada perubahan sintaks atau semantik, dan tidak
ada label G2 yang naik: ini bukan slice yang dapat dites secara
independen baru, melainkan penutupan admission/builder untuk bentuk
yang sudah diratifikasi (`Span[T]` view tanpa kepemilikan dan
`Vec[T]` PRD §2, elemen plain scalar; proyeksi field borrowed).

## Temuan jujur: RED tidak tereproduksi di main 4f413f4

Probe reproduksi dijalankan lebih dulu dengan `claw build` default
(tanpa flag) lawan `--native-backend=clang`, untuk semua bentuk
parameter yang masuk akal: `Span[Float64]` parameter diindeks literal
dan variabel, `ref Span[Float64]` parameter, span temporer hasil
`span()`, span hasil return yang langsung diindeks, mutasi elemen
lewat span dari `ref mut Vec[Float64]`, serta `Vec.len` pada
parameter owned, `ref`, `ref mut`, proyeksi field dari parameter
`ref Bag`, dan `Vec` kosong. Semuanya sudah diterima default dengan
stdout persis sama dengan legacy. Artinya divergensi itu sudah
tertutup oleh slice elemen plain scalar `Vec`/`Span` (19 Desember
2026, `2026-12-19-vec-plain-scalars.md`); yang basi adalah kalimat
STATUS yang masih menyatakannya sebagai divergensi yang diketahui,
dan belum ada fixture yang memin bentuk parameternya secara khusus.
Pass ini memperbaiki keduanya, bukan mengarang perubahan admission
yang tidak dibutuhkan.

Bentuk tetangga yang tetap ditolak sema di kedua jalur (bukan
divergensi): mutasi elemen lewat span bersama hasil `span()` dari
`Vec` lokal dan membuat `ref mut` dari span yang masih meminjam
pemiliknya ditolak `CAT0202` ber-span sumber; helper tak terpakai
yang memakai indeks `Span[Float64]`/`Vec.len` parameter adalah dead
code biasa `CAT0301` (warning di check/debug, error di `--release`),
bukan penolakan admission.

## Bukti frontend-first

- Sema: fixture `revise_span_float64_vec_len_param.cat` lolos
  `claw check`; fixture `revise_dead_span_vec_param.cat` memin
  interaksi dead-code di atas.
- HIR: `hir.fn span_first_two(values: Span[Float64])` dengan
  `values[0 : USize]`, dan `hir.fn vec_len_ref(values: ref Vec[Int32])`.
- MIR: `index values[0] : Float64` dan `index values[index] : Float64`;
  `claw mir-check` atas fixture melaporkan `definite=0`.
  Catatan jujur: `tracked-borrows=0` pada fixture ini — provenance
  borrow parameter `Span`/`ref Vec` tidak dilacak analisis borrow
  MIR, dan drop parameter `Span` terhitung untracked; gate MIR
  adalah cek kedua, bukan bukti borrow penuh.
- LIR: indeks yang sama plus `hook builtin.Vec.len` dan
  `hook builtin.Vec.span`; lowering lewat gate MIR→LIR lolos.
  Assertion HIR/MIR/LIR ini dipin di `compiler/claw_tests/ir/run_mir_check_tests.sh`,
  bukan hanya exit code.
- Backend: stdout eksak yang sama di direct, direct-LLD (default,
  PATH spy kosong), dan legacy clang; indeks di luar batas lewat
  parameter `Span[Float64]` (`revise_span_float64_param_oob.cat`)
  trap di kedua jalur sebagai defect batas. Fixture positif masuk
  baris S4 matriks default; sweep direct tetap REJECTED=0.

## Divergensi eksak Fase 0: field bersarang lewat agregat borrowed

Probe Fase 0 (branch terpisah) mengenumerasi divergensi teks-vs-direct
secara mekanis dan menemukan delapan bentuk tersisa dengan satu akar:
baca field bersarang lewat agregat borrowed (`value.inner.left`
dengan `value: ref Outer`/`ref mut Outer`, binding `ref` lokal,
tiga tingkat, `String.clone`/`as_str`, indeks `Vec`, dan fixture
`owned_shape/ref_view_nested.cat`) ditolak admission direct dengan
"field access object ... is a borrowed aggregate without a supported
address", sedangkan kedua jalur teks me-lowering-nya benar. RED
tereproduksi persis di main 4f413f4 sebelum perbaikan: `claw build`
default gagal admission, `--native-backend=clang` mencetak `left`.

Akarnya di LIR: proyeksi pertama bertipe `ref Pair`
(`%t0 = field value.inner : ref Pair`), tetapi admission mencatat
hasil field sebagai SSA tanpa alamat dan builder memuat salinan
agregatnya, sehingga baca berikutnya (`%t0.left`) tidak punya alamat
pemilik yang didukung. Perbaikannya di admission+builder direct saja,
tanpa perubahan sema/sintaks/semantik: hasil field bertipe `ref`/
`ref mut` adalah proyeksi borrowed yang identitasnya membawa alamat
field sebenarnya di dalam pemilik (sama seperti place-address yang
sudah ada), sehingga baca bersarang mengalamati storage pemilik,
bukan salinan lepas. Konsekuensi yang ikut benar dan terverifikasi:
`value.bag.items.push(...)` lewat `ref mut Outer` mencapai `Vec`
pemilik, dan `pair_total(ref value.inner)` meneruskan alamat inner
sebenarnya. Assignment field bersarang tetap penolakan sema
`CAT0006` ber-tutor di kedua jalur; store lewat proyeksi SSA tetap
ditolak admission.

Bukti: fixture `revise_borrowed_nested_field.cat` mencakup kedelapan
bentuk probe plus `Vec.len`/`push` bersarang dan meneruskan
`ref value.inner`; stdout eksak sama di direct, direct-LLD default
(PATH spy kosong), dan legacy clang, masuk baris S9 matriks default,
dan fixture asli `ref_view_nested.cat` dipin di suite direct.
Frontend-first: `claw check` lolos, HIR memuat
`return value.inner.left : Int32`, MIR/LIR memuat proyeksi
`field value.inner : ref ...::Pair` lalu `field %t0.left`, dan
`claw mir-check` definite=0 (assertion dipin di
`compiler/claw_tests/ir/run_mir_check_tests.sh`).

## Sisa / batas

Sesudah penutupan ini tidak ada divergensi bernama dari probe Fase 0
yang tersisa. Kalimat generik di SPEC soal divergensi dipertahankan
karena ia juga mencakup bentuk di luar subset yang ditolak bernama;
ia tidak lagi punya contoh bernama yang hidup.

## Gate

Build produk (LLVM SDK 23.1.3, clang 18.1.3) dan build no-LLVM
nol warning; frontend 572 kasus terhitung; `mir-check` suite lolos;
ctest produk 10/10 (sweep MATCH=115 REJECTED=0 REF-FAIL=11
MISMATCH=0 total=126; matriks default 26 baris, 73 run exact tanpa
flag, 12 defect trap, 23 penolakan terpin, 8 run sanitizer target,
spy PATH kosong); ctest no-LLVM 3/3; `compiler/claw_tests/run_all_tests.sh` pada
compiler produk lolos penuh. Satu kegagalan ctest di tengah jalan
adalah path fixture yang salah tulis di registrasi direct
(`fixtures/owned_shape` seharusnya `owned_shape`), diperbaiki dan
suite direct dijalankan ulang hijau; bukan regresi compiler.
