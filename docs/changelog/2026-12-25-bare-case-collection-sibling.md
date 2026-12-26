# Inferensi bare case dari elemen sibling literal koleksi — 25 Des 2026

Slice di atas head PR #129 (`2739906`, batch integrasi 23): residual
`2026-12-25-bare-case-sibling-generic-inference.md` — elemen
literal koleksi dari elemen sibling (`vec[make(), green]`)
tetap butuh anotasi dan ditolak bertutor `CAT0116`, padahal
tipe elemennya sudah ditentukan sibling yang sama persis
seperti branch tail dan argumen generik.

## Probe sebelum (binary `2739906`)

`vec[make(), green]`, `vec[green, make()]`,
`[make(), green]`, `set(make(), green)`, dan
`map{1: make(), 2: green}` semuanya `CAT0116`. Posisi yang
sudah jalan dan tidak berubah: assignment (`c = green`),
index assignment, field assignment, `v.push(green)`, dan
literal di bawah expected type (`return vec[green]` dari
`Vec[Color]`). Posisi tanpa sumber expected type tetap
`CAT0116`: receiver method (`green.show()`), scrutinee
`pick`, isi closure (`|| green`).

## Aturan

Satu aturan expected-type yang sama: bare case dikonstruksi
di tempat tipe yang diharapkan sudah ditentukan. Elemen
literal `vec[...]`/`[...]`/`set(...)` tanpa expected type
dari konteks mendaftarkan deferral bare-case yang sama
dengan branch tail/argumen generik, lalu pool elemennya
diresolusi terhadap tipe elemen sibling non-deferred —
tepat satu kandidat berbeda yang mendeklarasikan case
menentukan, urutan elemen tidak mengubah hasil. Kunci dan
nilai `map{...}` adalah pool terpisah: sibling nilai tidak
menentukan kunci bare dan sebaliknya. Semua elemen bare
tetap `CAT0116`; sibling yang menentukan choice lain adalah
mismatch `CAT0101` yang menamai kedua sisi ("the other
elements produce `Shape`"); variabel lokal se-nama case
tetap menang atas konstruksi case. Elemen yang tidak
teresolusi tetap unknown bagi inferensi tipe elemen (error
akarnya sudah dilaporkan), tidak menjadi `Never` seperti
branch tail, jadi tidak ada mismatch kedua. Elemen generik
(`vec[make(), identity(green)]`) dan elemen `if` yang
sibling internalnya menentukan (`vec[if flag { make() }
else { green }, blue]` dan cerminnya) ikut teresolusi lewat
urutan penentuan yang sama.

Implementasi: registrasi + resolusi pool di tiga situs
literal `sema_expressions.cpp` (set/map, vec, array),
konteks `"collection"` pada `resolveDeferredBranchTails`
untuk wording tutor dan perilaku unknown di atas. Tanpa
perubahan parser/HIR/MIR/LIR/backend: elemen teresolusi
masuk jalur expected-type biasa.

## Bukti

- Fixture frontend `revise_bare_case_collection_sibling.cat`
  (vec/array/set dua urutan, nilai dan kunci Map, literal
  bersarang, payload case, nama ambigu dipilih sibling,
  shadow variabel) dan tiga bad: both-bare `CAT0116`,
  mismatch `CAT0101` "the other elements produce `Shape`",
  kunci Map tidak ditentukan pool nilai `CAT0116`.
- Fixture native `revise_bare_case_collection_native.cat`
  exact stdout debug+release (scan, index, set
  len/contains, map get nilai dan kunci, bersarang,
  payload, ambigu, shadow).
- Probe tepi sesudah: elemen generik dua urutan dan elemen
  `if` self-determining dua urutan lolos; sibling numerik
  `vec[1, green]` mismatch `CAT0101` menamai `Color` vs
  `Int32`; elemen tunggal bare, receiver, dan isi closure
  tetap `CAT0116`; dua sibling beda choice tetap mismatch
  elemen biasa.
- Gate: build produk clang SDK LLVM 23.1.3 rc 0, 0 warning;
  frontend 1180 counted cases (1176 + 4 baru); appendix
  checker ok 191 entri (121N/6C/62R/2?, tanpa entri baru);
  ctest produk 15/15 dan no-LLVM 6/6 (build no-LLVM rc 0,
  0 warning).
  Toolchain lokal: ninja sistem dan `libzstd.a` hilang
  (drift VM), memakai ninja portabel
  `~/workspace/tools/ninja-1.12.1` dan `libzstd.a` dari
  `~/workspace/tools/zstd-dev/root`; CI runner bersih bukti
  clang 18.

## Residual

Receiver method bare case (`green.show()`), scrutinee
`pick` bare case, dan isi closure (`|| green`) tetap butuh
anotasi/posisi expected dan ditolak `CAT0116` bertutor;
ketiganya tidak punya sumber expected type dari sibling —
scrutinee bisa mengambilnya dari nama case pattern-nya,
receiver/closure hanya dari keunikan nama, jadi itu
keputusan inferensi tersendiri, bukan kelanjutan mekanis
aturan sibling ini. Elemen tuple bare case mengikuti batas
tuple yang sudah ada (field choice bukan field tuple yang
didukung, `CAT0111`).
