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

Batas jujur irisan ini: checker AST di `compiler/claw_ownership`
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
korpus tree gabungan integration batch 10 + provenance:
`untracked-borrow-bindings` 0, borrow terlacak 837 atas 468 file
mencapai MIR dari 1.224 file korpus, definite 1 = true positive
escape closure yang diketahui); borrow hasil call closure
dilacak sejak 23 Des 2026 sebagai may-set capture receiver +
argumen bertipe borrow (tipe fn tidak menyebut sumbernya, jadi
closure pengembali teks statis tetap konservatif), return
statis fn/method di-stamp statis bukan borrow receiver, dan
definite konflik borrow di gerbang ini adalah diagnostik
pengguna `CAT0202` bertutor, bukan internal error (view hasil
method pengguna juga ditolak checker AST lebih dulu). Proyeksi
temporary anonim dan scan literal/temporary tanpa root
bernama dilacak sejak 25 Des 2026: borrow-nya ber-root slot
temporary itu sendiri (`$anon:%tN`, unik per fungsi), scan
atas iterable literal/temporary selalu membuat borrow item
(terhitung `scan-borrows`, termasuk proyeksi temporary dan
proyeksi hasil call ref yang root bernama + path-nya
di-stamp nilai iterable), dan drop/move/mutasi slot atau
borrow `ref mut` kedua atas slot yang sama selagi borrow
hidup adalah konflik definite seperti root bernama. Root
slot bukan owner bernama yang bisa dipertahankan program:
menyimpan borrow-nya melampaui statement/konstruk pembuatnya
tetap `temporary-borrow-escape` definite (item scan yang
di-assign ke binding luar kini tertangkap di gerbang ini
juga, sebelumnya item ber-root dirinya sendiri dan lolos
diam-diam). Sumber provenance yang di-stamp sejak 25 Des
2026 (slice stamp provenance): hasil operator borrow
(`a + b -> Str/Span/Maybe[Span]/Result[ref T, ArenaError]`
adalah call method implisit — sumber eksak operand terbukti,
statis terbukti, atau may-set kandidat kedua operand
bertipe borrow; sebelumnya tanpa stamp sama sekali, mutasi
owner sumber di bawah hasil operator lolos `check` dan
rebind dari hasil operator mempertahankan owner lama),
proyeksi field/index yang hasilnya membawa borrow (field
view-shape `ref[s] Str`, carrier field, elemen carrier —
sebelumnya hanya ejaan `ref `/`ref mut ` yang dikenali),
varian payload-less carrier scoped (`None` dari
`Maybe[Name[s]]`, statis lewat stamp lowering, bukan
ejaan), capture carrier closure `move` (capture owned
adalah environment closure sendiri, tanpa root luar;
closure tanpa capture tercatat ber-provenance statis), dan
place kind carrier rekursif (`Maybe[ref T]` semua T,
`Box[Name[s]]`, `Maybe[Name[s]]`; kontainer/cell owned
tetap owned). Predikat `typeCarriesBorrow` rekursif yang
sama memutuskan stamp kandidat call/operator. Frontend
cerminnya: `borrowCandidateSet` mengenal BinaryExpr
operator, jadi merge/binding/argumen by-value/scrutinee
hasil operator mengikat token kandidat yang sama di
`check`. Yang masih dihitung untracked hanya sumber yang
benar-benar tidak bisa diikuti (hasil call borrow tanpa
stamp sumber; foreign hanya skalar sehingga carrier borrow
tidak bisa lahir darinya, builtin borrow-return ber-stamp
receiver eksak/statis/`Default`), dan root yang diketahui
dari provenance parsial tetap dicek konflik; rebind carrier
dari nilai tak dikenal ber-root slot temporary tidak
membersihkan root sebelumnya (union konservatif).
Environment closure dilacak sejak 25 Des 2026 (slice
provenance closure/foreign): capture `move` atas storage
owned (String/Vec/shape/closure bersarang) adalah root
environment anonim yang berpindah ke place pengadopsi
(binding Fn/Maybe[Fn]/Vec[Fn]/field/payload), hasil call
closure ber-root place receiver di samping root capture dan
argumen borrow, dan root place itu ditekan hanya bila
creation receiver terbukti tanpa environment owned (capture
borrow/statis/plain/carrier saja — rebind slotnya tetap sah
di bawah hasil yang hidup). Receiver tak dikenal (parameter,
copy parameter, field/index, payload choice, hasil
Arena/Pool `get`) ber-root slotnya konservatif dengan
presisi path field. Memindahkan nilai Fn/kontainer Fn ke
binding baru (`var owned = fs` dari parameter `Vec[fn(..)]`,
`var g = f`, assign ke binding lama, slot hasil cabang)
adalah transfer kepemilikan, bukan borrow slot sumber:
root provenance sumber diwarisi target, root environment
di slot sumber berpindah ke slot target (parameter tak
dikenal ber-root slot target), root capture carrier tetap
mengikat owner-nya sampai target di-rebind, dan root
borrow temporary anonim tetap di belakang parent link
sumber agar escape scoped carrier tidak hilang. Event
`Move` hanya konflik dengan borrow yang ber-root di place
yang dipindah itu sendiri, bukan owner yang hanya
di-capture/di-borrow place tersebut; rebind/drop/mutasi
slot target selagi hasil carrier hidup tetap konflik,
sedangkan pop lalu push kontainer tetap sah karena
environment elemen berpindah keluar bersama hasil pop.
Literal `move` immediate yang hasilnya diikat binding
adalah `temporary-borrow-escape`; pemakaian
transient menunda drop environment temporary sampai
konsumen hasil selesai. Capture campuran owned+carrier
mencatat kedua root. Move-out elemen builtin (`Vec.pop`/
`try_push`/`replace`, `Array.replace`, `Queue.pop`/
`try_push`, `Map.insert`/`remove`) men-stamp environment
hasil yang berpindah keluar kontainer — bukan root
kontainer, jadi push sesudah pop tetap sah — dan
`Default` pembawa Fn (`Maybe[fn(..)].default()` adalah
`None`, kontainer Fn kosong) tercatat statis, jadi rebind
dari keduanya melepas owner sebelumnya. Frontend cerminnya:
pengetahuan environment per binding (terbukti tanpa
environment / mungkin owned / tak dikenal) menambah token
slot receiver pada hasil call closure, dan capture `move`
atas carrier/view/Fn memindahkan token borrow-nya ke
carrier closure (rebind melepas owner capture; closure
yang di-return dengan capture carrier ditolak escape).
Foreign tetap batas eksplisit: deklarasi hanya menerima
skalar/Unit (`Maybe`/`fn`/`Str`/`String`/`raw CStr`/
callback ditolak `CAT0115`), jadi hasil foreign tidak bisa
melahirkan carrier borrow dan tidak di-stamp provenance
carrier; call skalar foreign di bawah borrow hidup sah.
Residual jujur: root capture elemen builtin tidak dinamai
lapisan MIR (token frontend yang menjaga owner capture
elemen pop/remove/replace), closure statis di
field/parameter/kontainer tetap ber-root slot konservatif
karena call site tidak tahu environment-nya, dan capture
`move` atas borrowed storage masih staged di backend
native (soundness check/MIR bukan lowering selesai). Sweep
ulang slice closure-call: 1.223 file korpus, 465 mencapai MIR,
untracked 0, terlacak 830, definite hanya fixture konflik
yang disengaja + escape closure yang diketahui.
Scan atas `Array[T, N]` N > 0 must-enter: rebind carrier di body
membunuh borrow lama sebelum bacaan sesudah scan, termasuk rebind
bersarang di kedua cabang `if`, semua cabang `pick`, loop/scan
dalam, dan cabang stop/skip/return sesudah rebind. Liveness header
dipisah per kedatangan: pendahulu entry hanya melihat kebutuhan
body (edge exit tak pernah diambil pada kedatangan pertama),
sedangkan back-edge dari dalam body melihat liveness header biasa
termasuk bacaan sesudah scan, jadi jalur skip/stop yang mencapai
bacaan itu tanpa rebind tetap konflik definite. Presisi path field dilacak
sejak 23 Des 2026: borrow mencatat path dari root-nya
(`holder.values`, indeks `*`), konflik hanya pada path yang
tumpang tindih, jadi mutasi field disjoint selagi borrow/scan
field lain hidup tetap sah; provenance proyeksi
(`ref holder.values`, `ref mut local.db.port`) diikuti lewat
temporary-nya, dan scan atas view inline mencatat root + path
iterable-nya.
Borrow temporary anonim yang disimpan melampaui statement
pembuatnya adalah error pengguna definite
`temporary-borrow-escape` (`CAT0202` bertutor di gerbang,
sejak 23 Des 2026): binding/rebind yang mengadopsinya
(`val part = make().view()` — method pengguna atas receiver
temporary, termasuk literal/proyeksi/elemen temporary, merge
cabang, rantai carrier `get`/`Some`), store ke agregat yang
dideklarasikan lebih dulu, payload pick/try atas scrutinee
temporary yang di-assign ke binding luar, dan return borrow
temporary (literal closure `|| make().view()`). Sebelumnya
bentuk ini hanya terhitung untracked dan lolos build dengan
view atas temporary yang sudah hancur (owner temporary-nya
tidak pernah di-drop). Pemakaian transient di dalam
statement/pick/scan pembuatnya tetap sah; closure yang
menangkap payload pick temporary lalu hasilnya di-assign ke
binding luar juga tertangkap sebagai rebind carrier tak
terlacak. `claw check` menjalankan gerbang MIR yang sama
sejak 24 Des 2026, jadi konflik/escape definite ini adalah
error pengguna `CAT0202` di `check`; presisi provenance
closure per-literal untuk receiver tak dikenal tetap
may-set konservatif (root slot).

Provenance kini flow-sensitive per titik program (24 Des 2026,
menutup residual merge carrier `Some(view)`/`None`): dataflow
maju may-analysis di atas CFG mencatat root yang mungkin
dipegang nilai carrier saat ini — rebind yang diketahui
mengganti state (payload-less `c = None`/`r = Fail(...)`/
`s = "static"` adalah root statis, jadi mutasi owner sesudah
rebind di semua jalur, mutasi di cabang tempat carrier
`None`, dan mutasi sesudah join yang semua cabangnya
payload-less tidak lagi konflik walau carrier masih dipakai
sesudahnya), join meng-union (assign `Some(view)` satu sisi
tetap mengikat owner sesudah join dan di cabang lain yang
mempertahankan `Some(view)`), loop iterasi fixpoint (back
edge `Some(view)` mencapai mutasi di awal iterasi berikut;
rebind `None` sebelum mutasi di tiap iterasi melepasnya),
copy carrier men-snapshot provenance saat copy (rebind
original ke `None` tidak melepas copy), dan rebind tak
dikenal mempertahankan root lama sebagai unresolved, tidak
pernah membersihkannya. Rebind dari call yang sumber
borrow-nya tidak terbukti dari body (method kontrak/generic
bound, ringkasan ekspor tak terbukti, sumber turunan yang
tidak dibuktikan body) bukan tak dikenal: lowering men-stamp
may-set kandidat (input bertipe borrow: receiver bertipe
borrow + argumen ref/carrier/Fn, cermin penjaga
multi-kandidat frontend), jadi rebind memegang persis root
kandidat itu dan melepas owner di luar himpunan, sedangkan
owner kandidat sendiri tetap terikat; hasil tanpa stamp itu
(foreign skalar, atau tanpa input kandidat sama sekali —
yang terakhir tercatat statis) tetap tak dikenal dan
konservatif. Stamp statis call hanya untuk return statis
terbukti body; statis turunan derivasi tanpa bukti jatuh ke
may-set kandidat, jadi input `Fn` yang capture-nya tak
terlihat derivasi tetap terikat. Fixture
`revise_borrow_carrier_rebind_call_candidates` (frontend +
native exact debug/release) dan empat
`revise_bad_borrow_carrier_rebind_call_*`; unit MIR
`testCarrierRebindCandidateCallFlow` memaku pasangan
sah/berbahaya di level MIR (kandidat bukan owner, kandidat
adalah owner, kondisional, copy snapshot, unknown tetap
konservatif, sumber turunan tak terbukti, argumen carrier
dan Fn). Exit scan must-enter mengambil state
back-edge saja (mirror split liveness first-arrival), jadi
rebind `None` di body scan literal non-kosong melepas owner
untuk mutasi sesudah scan; scan maybe-empty mempertahankan
state pra-scan di exit. Edge `try` membawa snapshot state
tepat sesudah instruksi try ke blok fail. Fixture
`revise_borrow_carrier_rebind_payloadless` (frontend + native
exact debug/release) dan enam
`revise_bad_borrow_carrier_rebind_*`; unit MIR
`testCarrierRebindPayloadlessFlow` memaku pasangan
sah/berbahaya di level MIR (join, cabang lain, loop
back-edge, copy snapshot, Result `Fail`).
