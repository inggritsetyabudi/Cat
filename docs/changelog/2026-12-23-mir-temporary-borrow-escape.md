# Escape borrow temporary anonim ditolak gerbang MIR — 23 Desember 2026 (lokal)

Probe residual "proyeksi temporary anonim untracked" menemukan
lubang soundness, bukan sekadar hitungan untracked: borrow
hasil method pengguna atas receiver temporary yang disimpan
ke binding bernama lolos `claw check`, `mir-check` (hanya
`untracked-borrow-bindings=1`), dan build:

```cat
val part = make().view()  // view meminjam Box temporary
println(part)
```

Bentuk builtin-nya (`"...".to_string().as_str()`, `ref
make().text`, argumen fn implisit) sudah ditolak checker AST
sebagai view atas temporary, tetapi receiver method implisit
tidak punya root bernama untuk ditokenkan, dan owner
temporary-nya tidak pernah di-drop di MIR (bocor, view-nya
hidup melampaui statement pembuatnya). Varian yang sama:
receiver literal/proyeksi/elemen temporary, `Span` hasil
method, rebind, merge cabang, rantai carrier
(`make().view().get(..)`, `Some(make().view())`), argumen
closure (`ident(make().view())`), method generik, payload
pick atas scrutinee temporary yang di-assign ke binding luar
(termasuk lewat closure penangkapnya), dan literal closure
yang mengembalikan `make().view()`.

Perbaikan di gerbang MIR (`compiler/claw_ir/mir`): borrow
check mencatat setiap tempat borrow disimpan melampaui
statement pembuatnya (binding baru, rebind/store ke binding
atau agregat yang dideklarasikan lebih dulu, return).
Sumber tanpa kunci yang namanya bukan identifier adalah
temporary anonim; menyimpannya di tempat-tempat itu adalah
error pengguna definite `temporary-borrow-escape`,
diframe `CAT0202` bertutor ("keep the owner in its own
variable first, then borrow from that variable"), bukan
internal error dan tanpa istilah lifetime. Payload pick/try
dan item scan adalah carrier berscope: pemakaian transient
di dalam statement/pick/scan pembuatnya tetap sah, begitu
juga salinan ke binding baru di dalam pick; assign ke
binding luar atau return yang escape. Root bernama tanpa
kunci (parameter `return ref xs`, proyeksi `return ref
xs[0]`, static `return ref version`) bukan temporary dan
tetap sah. Provenance payload choice/store-field kini juga
mengikuti tipe borrow bila place kind tidak di-stamp
(`Some(make().view())`), kecuali store lewat borrow
(`tail_node.next = Some(head)`), yang tidak membangun
agregat.

Residual jujur: `claw check` belum menjalankan gerbang MIR,
jadi escape ini dan konflik borrow hasil call closure baru
ditolak saat `lir`/`build`/`run`; presisi provenance closure
per-literal masih may-set konservatif; scan atas
literal/temporary tanpa root bernama tetap untracked
(transient sah). Binding yang mengadopsi borrow temporary
lalu langsung di-rebind ke view sah sebelum dipakai tetap
ditolak, konsisten dengan penolakan binding temporary di
checker AST.

Bukti: unit `testTemporaryBorrowEscape` (binding/return/
assign-outer definite; transient, payload pick berscope,
return parameter/proyeksi parameter bersih), fixture MIR
`mir-temporary-borrow-escape.cat` (definite 1, gate
`CAT0202`) dan `mir-temporary-borrow-transient.cat`
(definite 0) di `run_mir_check_tests.sh`. Sweep korpus
1.242 file `.cat` (479 mencapai MIR): `untracked-borrow-
bindings` total 2, keduanya fixture baru di atas; definite
hanya fixture escape baru, fixture konflik closure-call
yang disengaja, dan escape closure yang sudah diketahui.
