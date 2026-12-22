# compiler/claw_ir/mir/analysis/borrow_check

Borrow check berbasis liveness di atas CFG MIR (`mir_borrow_check.{h,cpp}`,
19 Des 2026): binding borrow (`ref`/`ref mut`, reborrow, proyeksi
`ref mut` field/index) mencatat pemilik root dan borrow induknya;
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
diagnostik tutor checker AST. Provenance yang tidak bisa diikuti (call yang
mengembalikan borrow, cabang yang menggabung pemilik berbeda)
dihitung untracked. Presisi path field tidak dilacak: borrow field
berbeda dari pemilik yang sama berbagi root di sini, sedangkan
checker AST melacak access path.
