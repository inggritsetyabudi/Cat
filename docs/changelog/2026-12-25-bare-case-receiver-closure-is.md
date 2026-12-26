# Inferensi bare case receiver method, isi/return closure, operand `is`, dan posisi konteks lain — 25 Des 2026

Irisan batch integrasi 27 di atas basis `d291d89` (batch integrasi 26): residual
bare-case sesudah sibling/generic, elemen koleksi, dan
scrutinee `pick`/`try` — receiver method (`green.show()`),
isi/return closure (`|| green`), dan operand kiri `is`
(`green is green`) tetap butuh anotasi dan ditolak
`CAT0116`, padahal konteksnya sendiri sering membuktikan
tipe yang diharapkan persis seperti posisi expected-type
lain. Probe yang sama menemukan posisi residual terkait:
kedua operand perbandingan/operator, posisi `Show`,
kondisi/`not`/unary, index/member/borrow/scan/range/`in`,
binding tanpa anotasi untuk konstruk bare-case, dan
expected type yang tidak diteruskan lewat index/call
closure. Satu lubang terkait tertutup sekalian: return
closure konkret yang tidak sepakat (`return 1` di samping
`return "x"`) sebelumnya lolos `check`.

## Probe sebelum/sesudah

89 probe satu program per kasus (receiver, `is`, closure,
perbandingan/operator, `Show`, kondisi/unary/index/member/
borrow/scan/range/`in`, binding, tuple) di binary slice
batch integrasi 26 sebagai pembanding basis: 25/89 sesuai harapan
(bentuk yang memang sudah lolos dan penolakan yang sudah
tepat); sisanya `CAT0116` pada bentuk yang konteksnya
menentukan unik, cascade dua `CAT0116` pada
perbandingan/`is`/receiver ambigu, mismatch yang tertutup
`CAT0116`, dan return closure konkret tidak sepakat yang
lolos. Sesudah slice: 89/89 probe sesuai harapan (bentuk
berpenentu unik lolos, ambigu satu akar `CAT0116`,
mismatch `CAT0101`, metode/tag tak dikenal `CAT0103`,
return closure tidak sepakat `CAT0101`), ditambah ronde
adversarial kedua 40/40 (receiver koleksi/Anchor yang
mengikat elemen vs `pop` temporary, bound generik tanpa
binder, capture shadow, parameter closure tanpa binder,
generik `Flag[T]` diikat argumen/expected result, return
vs `Unit`).

## Aturan

Satu aturan expected-type yang sama di semua posisi: bare
case dikonstruksi hanya bila konteks membuktikan tepat
satu tipe yang sepenuhnya ditentukan; keunikan nama case
saja tidak pernah menentukan. Kandidat tipe konstruk
dienumerasi murni (choice pemilik case, argumen tipe
generik diikat payload/subekspresi konkret), konteks
memfilternya, dan ekspresi dianalisis tepat sekali melawan
tipe terpilih lewat jalur konstruksi expected-type biasa —
tanpa perubahan parser/HIR/MIR/LIR/backend.

- Receiver method dipilih keberadaan metode, arity, tipe
  argumen, bound, mutability receiver, dan expected result:
  `none.code()` adalah `Shape`, `none.code(5)` dan
  `none.label()` adalah `Signal`, `none.show()` adalah
  `Shape` (hanya ia yang `Show`), `none.equal(other)` vs
  `none.equal(level(1))` dipilih argumennya, payload dan
  generik mengikat argumen tipe (`level(3).label()`,
  `on(7).show()`, `off.at(green)`), `Some(green).show()`,
  rantai dan call generik/`if` sebagai receiver ikut.
  Elemen literal koleksi hanya ditentukan bila metode
  benar-benar mengikat elemen (`vec[green].show()` ya;
  `vec[green].len()` tetap `CAT0116`). Kandidat tunggal
  tanpa metode memberi diagnostik biasa yang menamai tipe
  itu (`green.bogus()` `CAT0103`, tanpa `Show` `CAT0109`);
  arity/argumen/bound/mutability yang tidak sepakat memberi
  diagnostik call biasa (`green.bump()` mutability
  temporary); ambigu dan argumen tipe tak terikat
  (`none.equal(none)`, `off.show()`, `None.show()`) satu
  akar `CAT0116` menamai kandidat/argumennya.
- Operand kiri `is` dipilih bersama tag-nya: `none is
  other` `Shape`, `none is level` `Signal`, `on(7) is on`,
  `Some(green) is Some`; `none is none` ambigu satu
  `CAT0116`, tag choice lain mismatch `CAT0101` menamai
  kedua sisi, tag tak dikenal pada kandidat tunggal
  `CAT0103`, salah kapital `CAT0116` menamai ejaan persis,
  generik tak terikat (`off is on`, `None is Some`)
  `CAT0116`.
- Isi/return closure ditentukan expected `fn`, parameter
  `fn`, ikatan generik dua urutan dan expected result
  (`apply(|| green, make())`, `apply(|| make(), green)`,
  `val c: Color = apply_only(|| green)`), sibling closure
  branch/koleksi dua urutan, dan sibling return/tail
  konkret di dalam closure. Kedua sisi bare tanpa penentu
  independen tetap satu `CAT0116` (irisan owner yang sama
  tidak cukup); return yang tidak sepakat — bare vs
  konkret maupun konkret vs konkret — satu `CAT0101`;
  parameter tak beranotasi tanpa expected/sibling `fn`
  tetap `CAT0117`, tidak ditebak.
- Kedua operand perbandingan/operator saling menentukan
  lewat metode `equal`/`compare`/`add` dan parameternya
  (`green == red`, `none == other`, `green + red`, operand
  bertipe `color + green` meneruskan `ref Color` ke operand
  bare); mismatch antar-choice `CAT0101`, ambigu
  (`none == none`) satu `CAT0116`, tanpa metode operator
  mismatch biasa yang menamai tipenya. Posisi `Show`
  (`println(green)`, f-string) dipilih kontraknya; ambigu
  `Show` satu `CAT0116`, kandidat tunggal tanpa `Show`
  diagnostik print/f-string biasa. Expected type diteruskan
  lewat index dan call closure (`val c: Color =
  vec[green][0]`, `val c: Color = (|| green)()`), dan
  receiver koleksi yang metodenya mengikat elemen lewat
  expected result/rantai (`Anchor.new(green).get().show()`);
  `vec[green].pop()` tetap ditolak mutability temporary
  seperti Vec bertipe.
- Posisi yang menolak semua kandidat (kondisi, operand
  `and`/`or`, `not`, unary `-`/`~`/cast, index value,
  member tear-off yang dipilih keberadaan membernya,
  borrow target, scan iterable non-literal, batas range,
  operand `in`) menganalisis kandidat tunggal sebagai
  tipenya agar mismatch biasa menamainya, dan ambigu tetap
  satu akar `CAT0116` tanpa cascade; `scan vec[green]` dan
  `vec[green][0]` tanpa expected element tetap `CAT0116`
  karena scan/index saja tidak menentukan elemen. Binding
  tanpa anotasi untuk konstruk bare-case tanpa penentu
  internal (`Some(green)`, `Anchor.new(green)`,
  `vec[green]`, `has(green)`, `|| green`) satu akar
  `CAT0116` menamai anotasi yang menentukannya; konstruk
  berpenentu internal (`green.show()`, `green == red`,
  closure sibling konkret) tetap lolos tanpa anotasi.
  Variabel lokal, parameter closure, binding pattern/scan
  se-nama case selalu menang di semua posisi.

Penilaian Fast/Safe/Simple: Simple — satu aturan expected
type dan satu ejaan konstruksi case di semua posisi, tidak
ada bentuk qualified baru; Safe — konstruksi hanya pada
kandidat unik yang sepenuhnya ditentukan dan teranalisis
penuh (payload, bound, ownership, mutability tetap
diperiksa jalur biasa), ambigu/tak terikat tetap error
bertutor satu akar, shadow tidak dibajak, dan lubang
return closure tidak sepakat tertutup; Fast — inferensi
hanya di sema, kandidat murni tanpa analisis berulang,
konstruksi dan lowering persis jalur expected type yang
sudah ada, nol biaya runtime.

## Bukti

Fixture frontend `revise_bare_case_receiver_closure_is.cat`
(receiver arity/argumen/payload/generik/rantai, `is`,
closure expected/generik/sibling/return, perbandingan/
operator, `Show`, index/call expected, shadow) dan 19
fixture bad (receiver ambigu/tak terikat/metode tak
dikenal/`vec[green].len()`, `is` ambigu/mismatch/tag tak
dikenal, closure kedua sisi bare/sibling mismatch/return
mismatch/tanpa binder, perbandingan ambigu/mismatch,
print/kondisi/member/borrow ambigu, binding `Some(green)`,
scan `vec[green]`), terdaftar di runner frontend. Native
workspace `revise_bare_case_receiver_closure_is_workspace`
(choice `share` lintas modul di bawah alias impor,
generik) exact stdout debug+release. Gate: build produk Release selesai; frontend suite 1257
counted cases lolos; ctest `mir-analysis`,
`syntax-form-inventory`, `frontend-inventory-audit`,
`diagnostic-quality`, `property-fuzz-gate`, dan
`native-direct-integration` lolos; workspace native exact
34 baris stdout identik debug dan release; checker
lampiran sintaks (191 entri, 121/6/62/2) dan
diagnostic-codes lolos.
Lampiran sintaks: entri `choice` diperluas, delta baru,
total tetap 121/6/62/2 dari 191, basis dinaikkan ke
`d291d89`; baris `CAT0116` di diagnostic-codes disamakan.
Ledger G2 tanpa baris/label baru (label bare-case yang ada
tetap mewakili irisan ini).

## Residual

Tuple owned choice tetap `CAT0111`: anotasi tuple bukan
jalan keluar untuk bare case dan tutor tidak
menyarankannya. Capture shadow owned di closure tetap
aturan ownership lama (`CAT0201` untuk capture yang
dipindah di closure yang dapat dipanggil berkali-kali),
bukan kegagalan bare-case. Konstruk yang konteksnya tidak
membuktikan satu tipe — binding tanpa anotasi, elemen
koleksi yang metodenya tidak mengikat, argumen tipe
generik tak terikat, ambigu dua choice — tetap ditolak
satu akar `CAT0116` bertutor anotasi, sesuai aturan:
keunikan nama saja tidak menentukan tipe.
