# Borrow hasil call closure + framing view-method — 23 Desember 2026 (lokal)

Dua residual dari laporan batch integrasi 10 ditutup:

- Borrow yang dikembalikan pemanggilan closure sebelumnya
  dihitung `untracked-borrow-bindings` di dataflow MIR, jadi
  konflik sesudahnya lolos gerbang: `val part =
  ident(text.as_str()); text = String.from("x"); println(part)`
  lolos `claw check` dan build, lalu mencetak sampah
  (use-after-free). Lowering kini men-stamp
  `MirCallInst::borrowFromClosureInputs` untuk hasil closure
  call yang membawa borrowed storage; provenance-nya may-set
  dari receiver closure (capture-nya, diikuti lewat binding
  closure) dan setiap argumen bertipe borrow/carrier, karena
  tipe `fn(A) -> R` tidak menyebut sumbernya. Argumen
  owned/plain tidak pernah jadi sumber borrow hasil. Konsekuensi
  konservatif yang disengaja: closure yang mengembalikan teks
  statis tetap dianggap mungkin meminjam argumennya, jadi
  mutasi owner argumen selagi hasilnya hidup ditolak gerbang
  MIR; presisi per-literal adalah pekerjaan lanjutan, bukan
  lubang diam.
- View hasil method pengguna (`box.view() -> ref Array[T, N]`,
  juga view dari argumen eksplisit) kini ditolak checker AST
  ownership dengan diagnostik pengguna `CAT0202` ("still
  borrowed"), bukan lolos check lalu definite MIR berframing
  internal error. Indeks sumber view-return method menghitung
  `self` sebagai parameter 0: sumber 0 = receiver, sumber
  k > 0 = argumen eksplisit k - 1, `SIZE_MAX` = return statis
  yang tidak meminjam owner mana pun.
- Return statis fn/method (`fn greeting() -> Str { return
  "static" }`) di-stamp `borrowStaticResult`: provenance statis,
  bukan borrow receiver konservatif yang sebelumnya memberi
  definite palsu saat receiver dimutasi selagi view statis
  hidup, dan bukan untracked.
- Definite konflik borrow yang masih sampai gerbang MIR
  (`mutate/move/drop-while-borrowed`, `conflicting-borrows`)
  kini diagnostik pengguna ownership `CAT0202` dengan tutor
  help, bukan "internal error / compiler bug". Definite
  struktural/move/drop tetap internal error. Drop+redefine
  pada span yang sama (penggantian owner) adalah satu konflik,
  bukan dua diagnostik.

Residual jujur: `claw check` masih menerima konflik borrow
hasil call closure (token AST satu root tidak bisa menyebut
may-set); penolakannya di gerbang MIR saat `lir`/`build`/`run`
dengan `CAT0202`. Proyeksi temporary anonim dan scan
literal/temporary tanpa root bernama tetap untracked.

Bukti: fixture frontend
`revise_bad_method_view_mutate_owner.cat` dan
`revise_bad_method_view_arg_mutate_owner.cat` (check-fail
"still borrowed"), fixture MIR
`mir-closure-call-borrow.cat` (valid, untracked 0) dan
`mir-closure-call-borrow-conflict.cat` (definite 1, gate
`CAT0202` tanpa internal error), unit test
`testClosureCallProvenance` + framing di `testEnforceGate`.
Sweep korpus `compiler/claw_tests/**/*.cat` (1.223 file, 465
mencapai MIR): `untracked-borrow-bindings` 0, borrow terlacak
830, definite hanya pada fixture konflik yang disengaja dan
escape closure yang sudah diketahui.
