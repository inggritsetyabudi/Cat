# generics

Fungsi generik `fn f[T](...) with T: Contract` (PRD §22 butir 1):
badan diperiksa terhadap bound saat definisi, lalu
monomorphization membuat satu salinan per argumen tipe konkret.
Irisan native pertama menjalankan instansiasi argumen tipe
skalar konkret dengan bound builtin `Show`/`Default`/`Send`/`Sync`
di backend default; metode generik (`implements Box[T]` dipanggil
pada penerima konkret) dan argumen tipe owned/agregat/teks masih
staged dan ditolak bernama di admission, bukan jalan diam-diam.
`@derive(Show)` juga masih staged; `Default` bawaan/kontainer/
`@derive(Default)` shape sudah jalan native, termasuk shape
generik pada argumen konkret seperti `Box[String].default()`.

Compile+run dari root repo:
`claw build src/examples/generics/main.cat /tmp/generics.exe && /tmp/generics.exe`

Output diharapkan (dijaga exact oleh ctest `public-examples-default`):

```text
41
true
0
41
true
```

Lihat SPEC.md bagian Functions dan
`docs/changelog/2026-12-22-monomorph-scalar-native.md`; fixture
frontend-nya di `compiler/claw_tests/semantic/fixtures/generic_contracts/`,
fixture native-nya `revise_monomorph_scalar.cat`.
