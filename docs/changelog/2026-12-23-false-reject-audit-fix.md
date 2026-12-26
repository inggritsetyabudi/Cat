# Perbaikan false-reject audit (23 Des 2026)

Empat temuan audit program sah 23 Des 2026 (basis main
`80c39a6` / PR #94), semuanya ditutup tanpa sintaks atau
semantik baru; diintegrasikan di atas main `4065597`
(#101 choice-Span + #98 short-circuit definite assignment);
irisan ini sendiri tak mengubah lampiran sintaks
(193 entri, 117 N / 8 C / 66 R / 2 ?) maupun ledger G2
(95/509).

## 1. Parser: elemen literal `vec[...]` senama tipe builtin

`vec[arena.get(id).qty, 1].show()` ditolak `CAT0002`
qualified type `Arena.get`: parser menebak grup bracket
sebagai type arguments hanya dari token pertama, dan nama
builtin bebas kapital membuat variabel `arena` terlihat
seperti tipe `Arena`. Perbaikan di akar
(`parser_expressions.cpp`): grup bracket hanya type
arguments bila seluruh isinya scan sebagai tipe — untuk head
`vec` tepat satu tipe (arity `Vec`), jadi elemen method
call, dua variabel senama builtin (`vec[arena, pool].show()`),
elemen indeks/operator tetap elemen literal, sedangkan
`vec[int32].default()` dan `f[int32](x)` mempertahankan
bacaan tipenya dan ejaan qualified `api.Point` tetap
ditutor `CAT0002`. Jalur postfix generik/associated memakai
scan yang sama, jadi `string[arena.get(id).qty]` (indeks
variabel senama builtin) juga tak lagi salah baca.

## 2. Scan range literal must-enter

`scan i over 0..3 { text = ... }` tidak definite-assign dan
rebind carrier di dalamnya tidak membunuh borrow lama,
sedangkan scan `Array` keduanya bisa. Perbaikan: satu
predikat bersama `rangeLiteralIsNonEmpty`
(`claw_frontend/ast/range_literal.h`) — literal `start..end`
/ `start..=end` dengan batas literal (termasuk negatif dan
`Char`) yang terbukti tak-kosong — dipakai checker AST
(definite assignment + liveness rebind-kill) dan distempel
ke MIR (`MirScanInst.mustEnter`) untuk liveness header
kedatangan pertama di gate borrow dan diteruskan ke LIR
(`LirIterNextInst.mustEnter`) untuk join ownership-state
admission, jadi semua pass tak bisa berbeda pendapat. Range
mungkin-kosong (`0..0`) atau batas bukan literal tetap tak
membuktikan apa pun.

## 3. Borrow capture closure berakhir di last-use

Mutasi owner sesudah closure borrow-capture terakhir dipakai
ditolak `CAT0201`, padahal carrier `ref` biasa lolos pola
yang sama: token capture tak terikat binding mana pun.
Perbaikan: binding/assignment yang menerima closure men-tag
token capture-nya dengan binding key-nya, menjadikan binding
closure carrier borrow seperti `ref`/`Span` — release
dataflow last-use yang sama mengakhiri borrow capture.
Copy dan hasil call yang mungkin mengembalikan closure
(`val stored = stash(mul)`) mengadopsi clone token capture,
jadi guard berpindah ke binding pemegang. Guard aliasing
nyata tetap: mutasi sebelum panggilan terakhir, closure
yang escape (disimpan di `Maybe`/kontainer, dikembalikan,
dicapture closure lain, argumen method yang bisa menyimpan
seperti `fs.push(mul)`/`arena.alloc(mul)`, argumen call yang
hasilnya memuat closure tanpa binding pengadopsi) tetap
leksikal `CAT0201`. Argumen fungsi polos yang hasilnya tak
memuat closure dan tanpa argumen `ref mut` (`apply(mul, 14)`)
diperlakukan seperti argumen `ref`: borrow berakhir bersama
call.

## 4. Field menembus hasil call `ref T` native

`inner.peek().value` lolos check tapi build native menolak
dengan pesan internal bocor (`%t11` borrowed aggregate
without a supported address). Perbaikan native penuh di
admission: baca field tak butuh alamat nyata — temporary
agregat borrow adalah copy SSA yang di-spill builder ke slot
lalu field-nya di-load, dan mutasi menembus view bersama
sudah ditolak sebelum admission. Store field dan tempat
`ref mut` tetap wajib alamat nyata. Pesan admission field
yang tersisa tak lagi menyebut nama temporary internal,
melainkan tipe nilainya.

## Bukti

Fixture frontend baru: `revise_vec_literal_builtin_named_element`,
`revise_scan_range_must_enter`,
`revise_bad_scan_range_maybe_empty`,
`revise_closure_capture_last_use` (termasuk rebind closure:
environment lama drop tepat sekali),
`revise_closure_capture_returned_check`,
`revise_bad_closure_capture_live_use`,
`revise_bad_closure_capture_escape`,
`revise_ref_aggregate_field_temp`; empat yang positif juga
exact debug+release di suite direct
(`vec-literal-builtin-named-element`, `scan-range-must-enter`,
`closure-capture-last-use`, `ref-aggregate-field-temp`).
Unit MIR: scan range must-enter membunuh borrow lama, tanpa
stamp tetap definite. Probe audit yang direkonstruksi
p12/p19/p39/p45 lolos run debug+release exact; guard negatif
tetap menolak (`fs.push(mul)` lalu mutasi `CAT0201`, scan
batas variabel `CAT0200`, `vec[api.Point].default()` tutor
`CAT0002`).

Gate lokal tree gabungan di atas main `4065597` (Linux
x86_64, LLVM SDK 23.1.3, clang SDK): build produk +
no-LLVM 0 warning, frontend 996 kasus, ctest no-LLVM 4/4,
ctest produk 11/12 dalam satu run (satu-satunya gagal
timeout 240 dtk `native-direct-integration` di bawah beban
pekerjaan paralel; suite yang sama lolos rc=0 dijalankan
sendiri).

Residual jujur: batas range bukan literal (variabel,
aritmetika konstan) tetap mungkin-kosong; closure yang
escape tetap leksikal (bukan last-use melalui tempat
escape-nya); temporary closure tanpa binding pengadopsi
tetap leksikal; borrow closure yang dikembalikan dari call
lolos check dengan guard adopsi, tapi lowering native-nya
tetap staged bernama di admission.
