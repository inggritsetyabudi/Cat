# borrowing

Pinjaman `ref` (baca) dan `ref mut` (tulis, tembus ke pemilik),
termasuk pinjaman field. Tidak ada sintaks lifetime yang ditulis
pemakai; compiler yang memeriksa pinjaman tidak hidup lebih lama
dari pemiliknya, dan pesan error tidak membahas lifetime.
Diadaptasi dari fixture native `revise_ref_scalar_borrow.cat` dan
`revise_ref_mut_scalar_write_through.cat`.

Compile+run dari root repo:
`claw build src/examples/borrowing/main.cat /tmp/borrowing.exe && /tmp/borrowing.exe`

Output diharapkan (dijaga exact oleh ctest `public-examples-default`):

```text
41
41
41
42
43
5
11
12
```
