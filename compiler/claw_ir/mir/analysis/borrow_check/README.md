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

Batas jujur slice ini: checker AST di `compiler/claw_ownership` bersifat
lexical dan lebih ketat (menolak borrow kedua selagi yang pertama
masih dalam scope, walau tidak dipakai lagi); cek MIR ini membuktikan
properti level-liveness dan tidak menggantikan aturan lexical atau
diagnostik tutornya. Provenance yang tidak bisa diikuti (call yang
mengembalikan borrow, cabang yang menggabung pemilik berbeda)
dihitung untracked. Presisi path field tidak dilacak: borrow field
berbeda dari pemilik yang sama berbagi root di sini, sedangkan
checker AST melacak access path.
