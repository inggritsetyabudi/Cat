# compiler/claw_ir/mir/analysis/borrow_check

Borrow check berbasis liveness di atas CFG MIR (`mir_borrow_check.{h,cpp}`,
19 Des 2026): binding borrow (`ref`/`ref mut`, reborrow, proyeksi
`ref mut` field/index, carrier Span/Maybe[ref Str]/Result Arena,
payload pick/try pewaris token scrutinee, closure borrow-capture)
mencatat himpunan pemilik root (may-set: closure memegang semua
capture, carrier hasil merge cabang mungkin meminjam pemilik
cabang mana pun) dan borrow induknya;
liveness mundur menentukan di mana borrow masih akan dipakai.
Konflik definite: pemilik diubah/di-move/di-drop/didefinisi ulang
selagi borrow hidup, borrow `ref mut` kedua atau borrow bersama
selagi `ref mut` hidup, dan dua hal itu dalam satu call. Mutasi
lewat borrow itu sendiri atau reborrow di bawahnya dikecualikan;
baca biasa pemilik selagi borrow hidup bukan konflik (bahasa
mengizinkannya). Berjalan sebagai gate pipeline di batas MIR -> LIR
dan mode internal `claw mir-check`. Error ke pemakai tanpa istilah
lifetime, tutor cara benar.

Batas jujur slice ini: checker AST di `compiler/claw_ownership`
melepas borrow lexical pada pemakaian terakhir carrier-nya
(last-use release, 22 Des 2026, `ownership_liveness.cpp`) dan
pada rebind carrier dalam konteks yang sama (`view =
data.span()` membunuh borrow lama, jadi `push` sebelum rebind
lolos; rebind kondisional, carrier yang disebut closure,
carrier luar loop, dan token warisan pick/try tidak pernah
lepas dini). Liveness MIR juga memperlakukan store rebind
sebagai kill, sedangkan write-through adalah mutasi yang
menjaga carrier tetap hidup. Checker AST masih lebih ketat
dari properti liveness penuh: bentuk cabang tertukar, rebind
di kedua cabang, carrier bernama sama yang di-shadow, dan
token yang sudah dibuang merge cabang tetap ditolak lexical.
Cek MIR
ini membuktikan properti level-liveness dan tidak menggantikan
diagnostik tutor checker AST. Provenance carrier, token warisan
pick/try, capture closure, merge cabang, borrow turunan
parameter/static, view-shape literal, root parameter
scan/reborrow (`$place.<name>`), dan borrow hasil method pengguna
dari receiver/argumen eksplisit dilacak sejak 23 Des 2026 (sweep
korpus tree gabungan integrasi10 + provenance:
`untracked-borrow-bindings` 0, borrow terlacak 837 atas 468 file
mencapai MIR dari 1.224 file korpus, definite 1 = true positive
escape closure yang diketahui); yang masih dihitung untracked
hanya borrow hasil call closure (sumbernya mungkin argumen atau
capture, tidak bisa dibuktikan dari tipe fn), proyeksi temporary
anonim, dan scan literal/temporary tanpa root bernama, dan
root yang diketahui dari provenance parsial tetap dicek konflik.
Scan atas `Array[T, N]` N > 0 must-enter: rebind carrier di body
membunuh borrow lama sebelum bacaan sesudah scan. Presisi path field dilacak
sejak 23 Des 2026: borrow mencatat path dari root-nya
(`holder.values`, indeks `*`), konflik hanya pada path yang
tumpang tindih, jadi mutasi field disjoint selagi borrow/scan
field lain hidup tetap sah; provenance proyeksi
(`ref holder.values`, `ref mut local.db.port`) diikuti lewat
temporary-nya, dan scan atas view inline mencatat root + path
iterable-nya.
