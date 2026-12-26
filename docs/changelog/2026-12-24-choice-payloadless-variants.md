# Varian payload-less choice pengguna: audit + expected type perbandingan — 24 Des 2026

Irisan batch integrasi 22 di atas main `d7e21e1` (PR #127): `choice`
buatan pengguna dengan varian tanpa payload di luar
`Maybe`/`Result` bawaan, semua payload-less maupun campuran
payload/payload-less.

## Probe di basis `d7e21e1`

168 program probe (deklarasi semua-less/campuran/generik/
300 varian/tunggal/kosong, konstruksi di binding beranotasi,
parameter, return, field shape, elemen `Vec`/`Array`/`Map`/
`Set`/`Queue`/`Arena`/`Pool`/`Anchor`, literal bersarang,
`Some(...)`/`Fail(...)`, argumen generik eksplisit; `pick`
exhaustive/wildcard/nested-pattern/ekspresi/ref-scrutinee/
tempat field-index-temporary, `is`, kesamaan, derive `Show`
termasuk generik dan di dalam shape/`Vec`/`Maybe`/`Result`,
derive `Default`/`Equal`/`Hash`, `Hash`+`Equal` tulisan
tangan sebagai kunci `Set`/`Map`, rebind payload owned ke
varian payload-less di binding/field/elemen `Vec`/`Map`/
`Arena` reset/loop/cabang kondisional, carrier borrow lewat
payload langsung/generik `W[Span]`/`W[Str]`/`W[ref T]`/
bersarang/shape-field/`Vec`/`Array`/parameter/return/
`Maybe[W[Span]]`, closure tangkap borrow/`move`, lintas
modul `share choice`, `fmt`): inti payload-less sudah native
exact debug+release di semua posisi expected-type itu,
`pick` non-exhaustive/duplikat/unreachable ditolak bernama,
payload borrow ditolak `CAT0114` di semua jalur carrier
(varian payload-less tidak menyembunyikan borrow/drop:
rebind ke payload-less men-drop payload owned tepat sekali,
pasangan berbahaya tetap ditolak), derive `Default`/`Equal`/
`Hash` choice tetap ditolak bernama by design.

Tiga celah terbukti:

1. Operand perbandingan tidak menerima expected type dari
   operand choice lain: `color == green` dan `green == color`
   dengan `Equal` tulisan tangan ditolak
   `CAT0102 Undefined variable: green` walau expected type
   diketahui persis dari operand sebelahnya — posisi yang
   sama sahnya dengan binding beranotasi.
2. Nama case telanjang tanpa expected type (`val c = green`,
   `val e = some(1)`, `identity(green)`, `vec[red, green]`
   tanpa anotasi, `Anchor.new(green)`) dilaporkan
   `CAT0102 Undefined variable`, menyembunyikan bahwa nama
   itu case terdeklarasi dan perbaikan satu-satunya adalah
   anotasi/posisi expected. Ambigu dua choice dan salah
   kapital (`none` untuk `None`) juga tidak dinamai.
3. Cascade sesudah penolakan carrier: `W[Span[Int32]]`
   ditolak `CAT0114` di anotasi, lalu konstruksi
   `some(...)`/`none` sesudahnya menambah
   `CAT0102 Undefined variable` (5 error untuk satu akar),
   termasuk lewat `Vec`/`Array`/`Maybe` bersarang dan
   parameter/return. Varian payload bare dengan expected
   type (`val e: E = some`) juga cascade `CAT0104` +
   `CAT0103 unknown variant`.

## Perubahan

- `sema_expressions`: operand perbandingan yang berupa nama
  case telanjang (tanpa binding sendiri) mengambil expected
  type dari operand choice sebelahnya, dua arah
  (`color == green`, `green == color`, termasuk case
  berpayload); variabel lokal bernama sama tetap berarti
  variabel. Tanpa `Equal` tulisan tangan perbandingan choice
  tetap ditolak `CAT0101` — sekarang tanpa cascade undefined.
- `sema_bare_names`: `rejectBareVariantValue` — nama case
  terdeklarasi tanpa expected type ditolak `CAT0116` bernama
  choice pemiliknya (generik dieja dengan argumen contoh,
  case berpayload dieja `some(...)`) + tutor anotasi/pass ke
  posisi expected; dua choice pemilik dinamai keduanya;
  salah kapital dinamai ejaan persisnya. Nama yang bukan
  case tetap `CAT0102` generik.
- Expected choice type yang sudah ditolak (`W[Span[Int32]]`
  kategori Unknown) tetap mengidentifikasi case-nya untuk
  konstruksi ident/call/literal koleksi, jadi tidak ada
  cascade undefined sesudah `CAT0114` akar; argumen konstruksi
  tetap dianalisis dengan tipe payload-nya. Case payload bare
  berhenti di `CAT0104` saja.

Semantik tidak berubah: konstruksi case tetap butuh expected
type, payload choice tetap wajib owned, derive
`Default`/`Equal`/`Hash` choice tetap ditolak bernama,
`==` choice tetap lewat `Equal` tulisan tangan.

## Bukti

Fixture native `revise_choice_payloadless_native.cat` exact
debug+release (31 baris, diff kosong) lewat
`run_llvm_direct_tests.py`; empat fixture bad frontend
(bare case tanpa expected, ambigu dua choice, salah kapital,
carrier generik `Span`); empat kasus diagnostic-quality baru
dengan forbidden `Undefined variable` (span/caret/help
dipin). Probe ulang 168 program: perubahan hanya pada celah
di atas, sisanya identik sebelum/sesudah.

Gate: build produk 0 warning compiler (clang SDK LLVM
23.1.3 + ninja `~/workspace/tools`), frontend 1146 counted
cases, diagnostic-quality 35 kasus, direct native suite
lolos (787 invokasi tercatat), ctest relevan 4/4
(mir-analysis, syntax-form-inventory,
frontend-inventory-audit, diagnostic-quality), guard
lampiran sintaks hijau (191 entri, N=121 C=6 R=62 ?=2,
status entri choice tidak berubah), guard kode diagnostik
hijau.

## Residual / keputusan terbuka

- Inferensi case dari cabang sibling (`val c = if flag {
  make() } else { green }`, cabang `pick` sejenis) dan dari
  argumen generik (`identity(green)`) tetap butuh anotasi;
  sekarang ditolak bertutor `CAT0116`, bukan ditebak —
  propagasi sibling adalah keputusan inferensi tersendiri.
- Choice kosong (`choice Never {}`) diterima sebagai tipe
  tak berpenghuni (`pick _`, `Maybe[Never]`, `Vec[Never]`
  native); belum teratifikasi eksplisit, tidak diubah.
- Agregat tetap move-only termasuk choice semua payload-less
  (`val b = a` memindah `a`, sama seperti shape berisi
  `Int32`); `pick`/`is` atas choice semua-less tidak
  mengonsumsi dan bisa diulang. Copy semantics tipe trivial
  adalah keputusan desain, tidak dikarang di irisan ini.
- `static` choice payload-less ditolak bernama `CAT0111`
  (daftar tipe static), tuple berisi choice ditolak bernama
  `CAT0111`, closure return choice staged bernama di backend
  admission — ketiganya batas umum di luar irisan ini.
- Duplikat `CAT0114` "stores a borrowed view" per statement
  carrier sesudah akar anotasi tetap ada (binding + assign
  masing-masing satu); cascade undefined-nya yang hilang.
