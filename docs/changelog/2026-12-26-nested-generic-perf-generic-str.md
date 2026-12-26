# Perf generik bersarang + identitas generik `Str` — 26 Des 2026

Menutup dua temuan P2 audit adversarial integration batch 30 di basis
integration batch 29 lokal `3d1db962`, divalidasi mandiri RED dulu.

## `check` eksponensial pada generik bersarang

`val w: Wrap[Wrap[...[Int32]]]` + literal bersarang:
kedalaman 10 0,12 dtk, 14 4,38 dtk, 16 28,7 dtk di mesin
terbebani slice lain (audit: 17+ timeout 25 dtk), sumber
~1 KB. Akar utama bukan layout (sudah termemoisasi):
klasifikasi place MIR mengevaluasi panggilan rekursifnya
tiga kali per parameter tipe — sekali per perbandingan
`Ref`/`RefMut`/`Carrier` — jadi `Wrap` bersarang berharga
3^kedalaman. Kini tiap parameter diklasifikasi sekali.

Keluarga walk tipe yang sama diperbaiki sekalian, karena
masing-masing tetap 2^kedalaman pada kedalaman 24/32:
kontainment `fn` dalam (ownership + liveness) dan scan
payload owned `pick` memeriksa visited *sesudah* walk
parameter, padahal subterm yang sama tiba lewat argumen
tipe dan field/payload hasil substitusi; kini visited
depth-aware diperiksa sebelum walk parameter. Klasifikasi
plain-copy, kebutuhan drop, kepuasan kontrak
(`Show`/`Default`/`Hash`/`Equal`, `Send`/`Sync`), dan
pencarian tutor Show terblokir kini termemoisasi per query
— hasil yang bergantung guard cycle/budget ditandai
tainted dan tidak pernah dimemoisasi, dan memo kontrak
persis per kedalaman karena cap kedalamannya membuat
jawaban bergantung kedalaman. Semantik tidak berubah:
instansiasi finite sah tetap sah, generik mengembang tetap
ditolak bernama `CAT0111` layout cycle bertutor
indirection, dan kedalaman ekstrem tetap ditolak bernama
cepat oleh batas nesting sumber yang sudah ada
(`CAT0002`, limit 256).

Sesudah: anotasi+literal kedalaman 10 0,009 dtk, 16
0,007 dtk, 24 0,008 dtk, 32 0,010 dtk; deklarasi
`Wrap` kedalaman 240 0,087 dtk; `Pair` dua-field
kedalaman 32 (copy/Show/Send/static Pool), choice
bersarang kedalaman 32 di `pick`, dan `Wrap[String]`
kedalaman 32 semuanya di bawah 0,01 dtk. Kasus-kasus itu
terpin di robustness suite (26 kasus, timeout 10 dtk per
kasus), termasuk penolakan bernama kedalaman 1000.

## Fn generik identitas `Str` false-reject

`fn identity[T](value: T) -> T` dipanggil
`identity("s")` ditolak `CAT0101 expected Str, got Str`
di `check` dan `build`; bentuk eksplisit
`identity[Str]("s")` ditolak `CAT0117` konflik
`Str`/`Str`. Akar: inferensi argumen tipe generik
mengupas `ref` dari tipe argumen sebelum mengikat `T`,
padahal `ref` pada `Str` intrinsik pada tipenya, bukan
pembungkus borrow — hasilnya `Str` owned yang tidak
pernah cocok dengan argumen `Str` asli. Kini `Str`
diikat persis (`T = Str`) di bawah `T` polos maupun
`ref T` (keduanya tipe yang sama), termasuk scope
`ref[s] Str`; borrow eksplisit `ref mut Str` atas slot
`Str` tetap dikupas seperti borrow lain, dan pengikatan
receiver metode generik untuk ringkasan return-view
mengikuti aturan yang sama. Carrier sekeluarga diaudit:
`Span`, `Maybe[Str]`, dan `ref Int32` lewat identitas
generik tetap exact, mutasi/reassign owner sesudah
identitas generik tetap ditolak `CAT0202`/`CAT0201`, dan
mismatch asli (`identity[String]("s")`) tetap ditolak
`CAT0101 expected String, got Str`.

Exact debug+release: identitas `Str` terinferensi/
eksplisit/beranotasi/dua argumen/nested, `Maybe[Str]`,
`Span`, dan `ref Int32` terpin fixture native baru
`generic-str-identity-native`; fixture frontend
`generic_str_identity` + `bad_generic_str_mismatch`
terdaftar di runner frontend.

## Gate

Build produk LLVM 23.1.3 rc=0, 0 warning compiler.
Frontend 1388 counted cases lolos (2 registrasi baru),
robustness 26/26, ctest relevan 5/5 (`mir-analysis`,
`syntax-form-inventory`, `frontend-inventory-audit`,
`diagnostic-quality`, `native-direct-integration`).
Lampiran sintaks tidak berubah status (194 baris): bentuk
generik bersarang dan fn generik atas teks sudah `N`.
Residual jujur: mengembalikan carrier lewat identitas
generik dari parameter (`fn pass(x: Str) -> Str { return
identity(x) }`, sama untuk `Span`) tetap ditolak
konservatif `CAT0114` seperti di basis — provenans
return generik atas carrier belum diringkas per
instansiasi; bentuk `ref T -> ref T` tetap sah. Mismatch
eksplisit generik tetap melaporkan `CAT0117` + `CAT0101`
seperti pasangan non-`Str` di basis.
