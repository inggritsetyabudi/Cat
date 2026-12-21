# ownership

Kepemilikan `String`: satu pemilik, pindah saat diteruskan/dikembalikan,
`clone()` untuk salinan mandiri, `Str` sebagai view pinjaman.
Diadaptasi dari fixture native `revise_string_owner.cat`.

Compile+run dari root repo:
`claw build src/examples/ownership/main.cat /tmp/ownership.exe && /tmp/ownership.exe`

Output diharapkan (dijaga exact oleh ctest `public-examples-default`):

```text
static literal
static literal
static literal
static literal
owned return
owned return
é
```
