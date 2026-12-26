# Inferensi bare case dari sibling branch dan argumen generik — 25 Des 2026

Irisan batch integrasi 23 di atas basis `d1d8089` (tree main
`49d353d`, PR #128): residual
`2026-12-24-choice-payloadless-variants.md` — bare case
(`green`) di cabang sibling (`val c = if flag { make() }
else { green }`, cabang `pick` sejenis) dan sebagai argumen
generik (`identity(green)`) tetap butuh anotasi dan ditolak
bertutor `CAT0116`; propagasi sibling disebut keputusan
inferensi tersendiri.

## Probe di basis `d1d8089`

54 program probe (sibling `if` dua urutan, `pick` bare
pertama/tengah, nama ambigu dipilih sibling, dua sibling
beda choice, nested `else if`, inner dua-duanya bare dan cerminnya
(inner sibling menentukan cabang bare di sebelahnya),
blok cabang dengan lokal, shadow variabel, choice generik
`Flag[Int32]`, `None`/`Some(...)` sibling, payload
`level(...)`/`none`, assign beranotasi implisit, elemen
`vec[...]` sibling, cabang `Never`, sibling salah choice;
generik `identity` sendiri/beranotasi return, `pair` dua
urutan, dua-duanya bare, eksplisit `identity[Color]`,
`wrap` dengan return `Vec[Color]`, pengikat `Int32`, nested
`identity`, argumen cabang `if`, argumen konkret,
sibling berisi `identity(green)`, cermin argumen cabang
`if`, sibling `vec[...]` melawan bare case, payload case
berargumen bare case, nama ambigu diikat
sibling/return; shadow beranotasi, `green.show()`, parameter
konkret di fn generik, sibling `ref`, statement `if`,
`green == red`, assign bare, argumen `ref Color`, metode
impl generik):

- Semua bentuk sibling/generic di atas ditolak `CAT0116`
  di basis, termasuk yang expected type-nya sudah pasti
  dari sibling/pengikat lain/return context. Argumen
  generik menambah cascade `CAT0117` konflik inferensi
  (`T` diinfer `green` dan `Color`) dan `wrap` menambah
  mismatch `Vec[green]`; bentuk eksplisit
  `identity[Color](green)`, argumen fn konkret, assign ke
  variabel bertipe, argumen `ref Color`, dan metode impl
  generik (receiver menentukan `T`) sudah jalan.
- Shadow tidak konsisten di basis: `val green: Color =
  red` lalu sibling `green` membaca variabel (`red`),
  tetapi `val c: Color = green` mengonstruksi case
  (`green`) mengabaikan variabel — berlawanan dengan
  aturan operand perbandingan (variabel lokal menang) dan
  dead-code bahkan melaporkan varian `green` tidak pernah
  dikonstruksi pada program yang mengonstruksinya.
- Parameter konkret di dalam fn generik
  (`mixed[T](c: Color, x: T)`, `mixed(green, 1)`) juga
  ditolak `CAT0116` di basis, padahal parameter konkret fn
  biasa menerima bare case.

## Aturan yang diterapkan

Satu aturan, sama dengan anotasi/return/argumen
konkret/operand perbandingan yang sudah ada: **bare case
dikonstruksi di tempat expected type-nya sudah ditentukan**.
Dua sumber penentu baru, keduanya tak bergantung urutan:

- **Sibling branch**: tail cabang `if`/`pick` bernilai yang
  memuat bare case di posisi propagasi expected (tail itu
  sendiri, tail nested `if`/`pick`, elemen koleksi,
  argumen payload, argumen generik, payload `Anchor`)
  dianalisis sekali sesudah cabang-cabang sibling, melawan
  satu-satunya tipe sibling berbeda yang mendeklarasikan
  semua bare case di dalamnya. Nama ambigu (`none` milik
  `Shape` dan `Signal`) dipilih sibling-nya; dua sibling
  yang sama-sama mendeklarasikan case tetap ambigu
  `CAT0116`; dua-duanya bare tetap `CAT0116`; sibling
  tunggal yang tidak mendeklarasikan case adalah mismatch
  `CAT0101` yang menamai kedua sisi (`green` case `Color`,
  sibling menghasilkan `Shape`, beserta daftar case
  `Shape`). Cabang `Never` tidak menentukan apa pun.
- **Argumen generik**: argumen yang pola parameternya masih
  menyebut parameter tipe belum terikat dan memuat bare
  case di posisi propagasi expected didefer sampai binding
  dari argumen lain dan/atau expected return diketahui,
  lalu dianalisis melawan tipe parameter tersubstitusi
  bila binding itu menentukan case-nya. Tanpa pengikat
  lain tetap satu `CAT0116` (cascade `CAT0117`
  cannot-infer ditekan); pengikat beda tipe adalah
  mismatch `CAT0101` menamai kedua sisi; pola parameter
  konkret di fn generik sekarang menerima expected type
  seperti fn biasa. Parameter yang hanya bisa diikat case
  itu sendiri (`only_maybe(None)`, pola `Maybe[T]`) tidak
  mengikat dirinya: tetap `CAT0116`.

Mekanisme deferral menganalisis ekspresi tepat sekali, di
scope/depth asalnya (lokal cabang dan binding `pick`
terlihat payload case), jadi tidak ada analisis ganda dan
tidak ada tebakan: kandidat penentu harus unik dan cocok
bentuk luar konstruksinya (`Vec[Color]` sibling tidak
mengonstruksi cabang bare `green`, itu mismatch menamai
kedua sisi). Resolusi berjalan urutan penentuan, bukan
urutan sumber: konstruksi yang sibling dalamnya sendiri
menentukan tipenya (`if flag { make() } else { green }`
sebagai cabang/argumen) menyelesaikan dulu lalu tipenya
menentukan bare case di sebelahnya, dua arah cermin sama.
Probe adversarial tambahan: sibling `Flag[T]` di badan
generik, `only_maybe[T](None)` eksplisit di badan generik,
bound `Show` pada pengikat generik, binding `pick`
bernama sama dengan case (binding menang, mismatch
`Int32` vs `Color`), payload owned dari lokal cabang, dan
`share choice` lintas modul sibling+generik — semua sesuai
aturan di atas. Variabel
lokal bernama sama dengan case selalu menang di semua
posisi expected (sibling, generik, anotasi, payload call),
menyamakan anotasi dengan aturan operand perbandingan;
shadow beranotasi di basis yang mengonstruksi case
berubah membaca variabel.

Yang sengaja tidak diinferensi (tetap `CAT0116` bertutor,
bukan ditebak): bare case sebagai elemen literal koleksi
dari elemen sibling (`vec[make(), green]` tanpa anotasi),
receiver method (`green.show()`), scrutinee `pick`,
isi closure, dan statement `if`/`pick` yang tail-nya
dibuang. Tuple berisi choice memang ditolak `CAT0111`
sejak basis, jadi posisi tuple tidak ada.

Penilaian Fast/Safe/Simple: Simple — satu aturan expected
type untuk semua posisi, bukan aturan urutan cabang/
argumen (hasil identik dibalik urutannya, terprobe);
Safe — konstruksi hanya bila tipe penentu unik
mendeklarasikan case, ambigu/tanpa pengikat tetap error
bertutor, tidak ada nilai yang ditebak dan shadow variabel
tidak pernah dibajak; Fast — deferral hanya di sema,
konstruksi dan lowering persis jalur expected type yang
sudah ada, nol biaya runtime.

## Bukti

Fixture native `revise_bare_case_sibling_generic_native.cat`
exact debug+release (24 baris) lewat
`run_llvm_direct_tests.py`: sibling dua urutan, `pick`
bare pertama/tengah, nama ambigu dipilih sibling, nested
`else if` dan inner bare, payload dengan lokal cabang,
`Some(...)` sibling, choice generik, tail `vec[...]`,
generik dua urutan/return/`Vec` return/parameter
konkret/ambigu/argumen cabang/argumen `vec`/choice
generik/di dalam cabang sibling, shadow variabel di
sibling dan anotasi. Fixture frontend: satu pass
sibling/generic dan enam bad (dua cabang bare, dua sibling
mendeklarasikan case yang sama, mismatch sibling, generik
tanpa pengikat, mismatch generik, dua argumen bare). Dua
kasus diagnostic-quality baru (mismatch sibling `CAT0101`
tanpa cascade undefined; generik tanpa pengikat tanpa
cascade `CAT0117`). Probe ulang 49 program: bentuk yang
ditentukan sibling/pengikat sekarang lolos, sisanya tetap
error yang sama atau lebih tepat (mismatch menamai kedua
sisi, cascade hilang).

Gate: build produk 0 warning compiler (clang SDK LLVM
23.1.3 + ninja `~/workspace/tools`), frontend 1163 counted
cases, diagnostic-quality 37 kasus, ctest relevan 4/4
(mir-analysis, syntax-form-inventory,
frontend-inventory-audit, diagnostic-quality), fixture
native exact debug+release lewat `claw run` dan
`claw run --release` (diff kosong terhadap 24 baris
terpin di runner).

## Residual

- Elemen literal koleksi dari elemen sibling
  (`vec[make(), green]`), receiver method bare case,
  scrutinee `pick`, dan isi closure tetap butuh anotasi/
  posisi expected; ketiganya posisi inferensi tersendiri
  di luar aturan sibling/argumen generik irisan ini.
- Diagnostik ekspresi yang didefer dilaporkan sesudah
  diagnostik cabang sibling-nya (urutan analisis), bukan
  urutan sumber; isi dan kode diagnostik tidak berubah.
