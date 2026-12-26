# Inferensi bare case scrutinee `pick` dari pattern dan operand `try` — 25 Des 2026

Irisan batch integrasi 26 di atas basis main `6efc857` (batch integrasi 25): residual
bare-case collection sibling — scrutinee `pick` bare case
(`pick green { green { ... } red { ... } blue { ... } }`)
tetap butuh anotasi dan ditolak bertutor `CAT0116`, padahal
pattern cabangnya sudah menentukan choice-nya persis seperti
sibling branch, argumen generik, dan elemen koleksi
menentukan expected type di posisi lain.

## Probe sebelum (binary basis `6efc857`)

64 probe + 1 workspace lintas modul di binary basis:
semua bentuk scrutinee/try bare case ditolak `CAT0116`
(basic expr/stmt, payload, ambigu yang sebenarnya dipilih
pattern lain, wildcard di samping pattern penentu, pick
bersarang, scrutinee `if`, call generik, choice generik,
`Some(green)`, `try Ok(...)`, choice `share` lintas modul),
bentuk bersarang/`if`/payload generik cascade 2–4
`CAT0116`. Yang sudah lolos di basis dan tidak berubah:
shadow variabel lokal se-nama case (termasuk tipe lain) dan
call generik eksplisit `identity[Color](green)`. `pick none
{ None ... Some(v) ... }` di basis `CAT0116` ambigu
Shape/Signal tanpa menamai ejaan `None`; pattern konflik
dan mismatch scrutinee tertutup `CAT0116` scrutinee;
scrutinee `vec[green]` dengan pattern Color cascade
`CAT0116` + 5 `CAT0108`; pattern salah kapital cascade
unreachable bahkan pada scrutinee konkret. Sesudah slice:
26/64 probe lolos (semua bentuk yang pattern-nya
menentukan unik), sisanya tepat satu error bernama sesuai
taksonomi kecuali bentuk yang memang residual ownership/
borrowed di bawah; ronde adversarial kedua 22 probe
(collection payload `box(vec[1, 2])`, choice dua parameter,
`try identity(Ok(5))`, alias impor `Hue as Shade`, outer
`vec`/`map`/`Anchor`, nested pattern konflik) mengonfirmasi
satu error akar per program, tanpa cascade.

## Aturan

Satu aturan expected-type yang sama: bare case dikonstruksi
di tempat tipe yang diharapkan sudah ditentukan. Untuk
scrutinee `pick`, penentunya adalah pattern cabang: tepat
satu choice terlihat yang mendeklarasikan semua pattern
varian dan case scrutinee menentukan expected type
scrutinee, lalu scrutinee dianalisis sekali melawan tipe
itu — jalur konstruksi expected-type biasa, tanpa perubahan
parser/HIR/MIR/LIR/backend. Nama ambigu dipilih pattern
lain (`pick none { none ... other ... }` adalah `Shape`,
dengan `level(v)` adalah `Signal`); scrutinee payload
menentukan choice ambigu dari pattern-nya (`pick level(1)
{ none ... _ ... }` adalah `Signal`). Argumen tipe choice
generik diikat dari pattern bersarang (`on(red)` mengikat
`Flag[Color]`), payload bare case dari owner uniknya
(`on(green)`, `Some(green)`), dan payload konkret dari
tipenya (`on(7)` adalah `Flag[Int32]`, `on(value)` di badan
generik `Flag[T]`). Scrutinee bersarang `if`/`pick`/call
generik menerima expected type yang sama di tail/argumennya;
choice `share` lintas modul ditentukan pattern-nya dengan
identitas nominalnya. Operand `try` adalah bentuk terkait:
`try` sendiri menentukan `Result`, argumen tipenya dari
tipe binding terdeklarasi, tipe failure yang dipropagasi,
dan payload `Ok`/`Fail`.

Yang tetap ditolak, tidak ditebak: tanpa pattern penentu
(`pick green { _ { ... } }`, binding catch-all) dan ambigu
dua choice tetap `CAT0116` bernama choice-nya + tutor
anotasi — keunikan nama case saja tidak pernah menentukan,
sama seperti receiver method dan isi closure yang tetap
residual. Argumen tipe yang tidak diikat apa pun (`pick
None { Some(v) ... None ... }`, `pick off { on(v) ... off
... }`, `try Ok(5) else ...` tanpa tipe failure) tetap
`CAT0116` menamai argumen tipenya + tutor anotasi. Salah
kapital scrutinee melawan pattern (`pick none { None ...
Some(v) ... }`) `CAT0116` menamai ejaan persisnya.
Scrutinee case choice lain dari pattern-nya mismatch
`CAT0101` menamai kedua sisi; pattern yang tidak sepakat
pada satu choice tetap `CAT0108` unknown variant terhadap
choice jangkar, kini menamai choice pemilik pattern yang
konflik (dan ejaan persisnya bila salah kapital). Payload
borrowed yang tipe ejaannya ditolak (`Flag[Str]`) ditolak
`CAT0114` yang sama pada tipe inferensi, kecuali carrier
tercatat `Maybe[ref T]`/`Maybe[Span[T]]`/`Result[ref T,
ArenaError]`. Variabel lokal se-nama case tetap menang di
semua bentuk, termasuk scrutinee konkret non-choice dengan
branch binding.

Penilaian Fast/Safe/Simple: Simple — satu aturan expected
type, pattern adalah penentunya seperti sibling di posisi
lain, hasil tidak bergantung urutan cabang; Safe —
konstruksi hanya bila kandidat unik dan konsisten, ambigu/
tanpa penentu/argumen tak terikat tetap error bertutor,
tidak ada nilai ditebak dan shadow variabel tidak dibajak;
Fast — inferensi hanya di sema, konstruksi dan lowering
persis jalur expected type yang sudah ada, nol biaya
runtime, scrutinee dianalisis tepat sekali.

## Bukti

Fixture frontend `revise_bare_case_scrutinee.cat` (basic
expr/stmt, payload, ambigu Shape/Signal, wildcard unik,
pick/`if`/call generik bersarang, choice generik payload +
pattern bersarang, `Some(green)`, `try` propagasi + Fail
payload bare, shadow variabel) dan sepuluh bad (ambigu,
tanpa pattern, salah kapital, mismatch `CAT0101`, konflik
pattern `CAT0108`, dua argumen tipe tak terikat, borrowed
payload `CAT0114`, dua `try`), terdaftar di runner
frontend. Native workspace
`revise_bare_case_scrutinee_workspace` (termasuk choice
`share` lintas modul dan alias impor) exact stdout
debug+release. Gate: build produk Release (clang 18.1.3 + LLVM SDK 23.1.3) selesai 0 warning teramati; frontend suite 1198 counted cases lolos (+11 kasus irisan ini); ctest produk `mir-analysis`, `syntax-form-inventory`, `frontend-inventory-audit`, `diagnostic-quality`, `property-fuzz-gate` (778 kasus) dan `native-direct-integration` lolos; workspace native exact 19 baris stdout identik debug dan release. Catatan: fuzz gate pada build frontend Debug lokal segfault di mutate-117 (rantai unary minus 128, di bawah limit nesting 256) karena frame -O0; binary produk Release lolos kasus yang sama dan seluruh 778, jalur unary/parser tidak disentuh irisan ini.

## Residual

Receiver method bare case (`green.show()`) dan isi closure
(`|| green`) tetap butuh anotasi/posisi expected dan
ditolak `CAT0116` bertutor; keduanya tidak punya penentu
selain keunikan nama, jadi keputusan inferensi tersendiri.
Scrutinee `is` (`green is green`) sama, di luar irisan ini.
Binding payload owned dari scrutinee temporary tetap
`CAT0201` aturan ownership lama untuk konstruktor bare
maupun call (`pick on("x".to_string()) { on(v) ... }`,
`pick on(value) ...` di badan generik, bahkan pattern
wildcard): inferensi choice-nya berhasil, bind ke lokal
beranotasi dulu untuk memakai payload-nya; anotasi lokal
dengan parameter tipe fungsi (`val flag: Flag[T]`) masih
`CAT0102` residual terpisah. Scrutinee outer `map` dengan
key choice tanpa `Hash`/`Equal` melaporkan `CAT0101`
mismatch utama plus `CAT0109` key yang sama-sama benar.
