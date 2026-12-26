# Setter field lewat borrow + copy-out plain — 25 Des 2026

Slice fieldcopy integration batch 28 (basis main `01a7556`). Dua
false-reject setter/copy-out diperbaiki tuntas tanpa
membuka copy-out owned.

## F2: assign field owned lewat `ref mut` owner

`h.s = "...".to_string()`, `h.v = vec[...]`, dan
`h.f = |x| ...` lewat parameter `ref mut Holder` maupun
method `ref mut self` ditolak `CAT0101` "expected
`ref mut String`": tipe baca field lewat owner pinjaman
memang teradaptasi jadi view (`ref mut String`, benar
untuk baca/borrow field), tetapi nilai yang disimpan
dicek terhadap tipe view itu, bukan tipe field
terdeklarasi. Field plain dan store pada owner lokal
`var` lolos karena tipenya tidak teradaptasi.

Perbaikan: assignment member mengecek RHS terhadap
`declaredFieldType` (tipe field terdeklarasi
terinstansiasi generik, tanpa adaptasi view) bila target
teradaptasi `ref mut`; RHS juga dianalisis dengan
expected type itu, jadi literal closure/vec/shape
mendapat konteks field yang sebenarnya. Field yang tipe
terdeklarasinya sendiri view (view shape) tetap memakai
tipe teradaptasi, jadi menyimpan nilai owned ke storage
pinjaman tetap ditolak. Store lewat owner `ref` bersama
tetap ditolak mutability-nya saja (`CAT0112`), tanpa
diagnostik mismatch `expected ref String` tambahan.
Assignment field bersarang tetap ditolak bernama yang
sama seperti owner lokal. Backend sudah
men-drop nilai field lama tepat sekali di alamat field
dan memindah RHS masuk; konflik borrow field yang masih
hidup tetap `CAT0202`, tipe salah tetap tutor `CAT0101`
menyebut tipe terdeklarasi.

## F3: copy-out plain bukan carrier borrow

`val tmp: Int32 = a` dari `a: ref Int32` lalu mutasi
owner lalu baca `tmp` ditolak `CAT0202`, padahal
`a + 0` sah: event MIR untuk initializer binding
mengklasifikasi nilai `ref`/`ref mut` sebagai pembuatan
borrow carrier ke binding tujuan, tanpa melihat tipe
tujuan plain. Salinan plain ikut mengawal owner.

Perbaikan destination-driven di tiga lapis:

- Sema: `isPlainCopyType` (scalar semua lebar, Bool,
  Char, Unit, Id/ArenaError, dan agregat
  shape/choice/Array/Tuple/Maybe/Result/Range yang
  seluruh bagiannya plain; generik, Fn, String/Vec/Map/
  Set/Queue/Arena/Pool/Anchor/Span/Str/view shape bukan
  plain) dan `canCopyOutPlain` (sumber `ref`/`ref mut`
  tak berscope, tujuan plain persis tipe terkelupasnya).
  Dipakai di inisialisasi binding/`try`, assignment
  ident/field/index, return eksplisit/implisit/closure,
  argumen (termasuk payload choice/Anchor), field
  literal shape, elemen literal koleksi/tuple, dan
  cabang if/pick ber-expected plain. Copy-out owned dan
  agregat owned lewat borrow tetap `CAT0101`.
- MIR lowering menstempel `plainCopyOut` pada binding,
  store ident, store field/elemen konstruksi dan
  assignment, payload choice, dan return yang tipe
  terdeklarasinya plain persis; binding hasil
  destrukturisasi pick plain juga distempel.
- MIR uses/borrow-check: tujuan plain membaca lewat
  borrow (`Read`, bukan pembuatan carrier), tidak
  mengadopsi provenance temp initializer, tidak mencatat
  provenance payload/field plain ke agregat pemiliknya,
  dan return plain bukan escape. Carrier sejati
  (Span/Str/`ref T`/Maybe[ref T]/closure capture) tidak
  berubah.

Swap dua `ref mut` sekarang tertulis wajar
(`val tmp: Int32 = a; a = b; b = tmp`, juga plain shape),
dan salinan plain dibaca sesudah owner dimutasi.

Bentuk swap itu menuntut separuh lain yang sebelumnya
juga false-reject: assignment ke binding `ref mut T` itu
sendiri. Dulu hanya scalar yang write-through
(`r = 42`); `a = b` ditolak rebind `CAT0112`, `b = tmp`
plain shape ditolak immutable, dan `a = "...".to_string()`
pada `a: ref mut String` ditolak `expected ref mut
String`. Sekarang satu predicate bersama
`isRefMutWriteThrough` dipakai sema, ownership, dan MIR:
nilai `T` mengganti pointee utuh (String/Vec/fn/plain/
agregat owned, pointee lama di-drop tepat sekali di
alamat owner sesudah RHS dievaluasi, RHS owned dipindah
masuk), nilai `ref`/`ref mut` plain copy-in (swap), dan
yang tetap ditolak bernama: `a = ref mut y` eksplisit
(rebind/acquisition carrier deferred, bukan write),
pointee owned copy-out `a = b` (`CAT0101` cannot copy
owned out of a borrow), closure capture-borrow yang
ditulis lewat binding (`CAT0114`, sama seperti field
store; agregat berpayload closure diadopsi guard-nya di
ownership), dan write-through carrier deferred yang
belum diakuisisi (ownership `CAT0200`). Store index
elemen plain dari borrow ikut distempel `plainCopyOut`
di MIR seperti store field.

## Bukti

Fixture frontend `revise_field_setter_ref_mut.cat` dan
`revise_plain_copy_out.cat` lolos `check`; penolakan
`revise_bad_field_setter_ref_mut_type.cat` (`CAT0101`
expected String), `revise_bad_field_setter_borrow_conflict.cat`
(`CAT0202`), `revise_bad_copy_out_owned.cat`, dan
`revise_bad_copy_out_owned_aggregate.cat` (`CAT0101`),
`revise_bad_ref_mut_owned_copy.cat` (`CAT0101` cannot
copy owned), `revise_bad_ref_mut_borrow_closure.cat`
(`CAT0114`), dan `revise_bad_field_setter_ref.cat`
(`CAT0112` mutability saja).
Native exact debug+release `fieldcopy-native`
(`revise_fieldcopy_native.cat`): setter String/Vec/fn
lewat parameter `ref mut`, method `ref mut self`, generik
`Box[String]`, Arena/Pool `get_mut`, penggantian closure
bercapture owned dan String berulang (drop lama tepat
sekali), write-through ident String/Vec/fn/plain lewat
parameter `ref mut` dan carrier lokal, RHS ident
dipindah, swap scalar/plain shape,
dan salinan scalar/shape/Array dibaca sesudah mutasi
owner.

Slice gate: build produk LLVM SDK 23.1.3 0 warning
(135 langkah penuh sesudah restart runtime, lalu rebuild
inkremental tiap perubahan; compiler host irisan ini clang
23.1.8 karena apt terkunci irisan lain, jadi rebuild gate
resmi clang 18.1.3 tetap pekerjaan integrasi), frontend
counted 1298 kasus (1289 basis + 9 baru), ctest relevan
4/4 (mir-analysis, syntax-form-inventory,
frontend-inventory-audit, diagnostic-quality), native
exact debug+release `fieldcopy-native` 40 baris identik.
Probe tambahan di luar fixture, debug+release: setter
index owned lewat `ref mut Vec`/`Array`/field Vec,
setter generik `Box[T]` dan write-through generik
`ref mut T` terinstansiasi String/Int32, write-through
`Maybe[String]`/`Array[String, 2]`, slot copy-out
vec-literal/index/Anchor/return/Box plain dibaca sesudah
mutasi owner, dan loop 200x penggantian String+closure
lewat field dan ident tanpa crash (MIR: `drop a : String`
tepat sebelum `store_through a`). Gate penuh
(fuzz/sweep native/ctest 15) di integrasi.

Residual: assignment field bersarang
(`outer.inner.s = ...`) tetap ditolak bernama yang sama
seperti owner lokal (pinjam nilai dalam dulu); pointee
yang sendiri storage pinjaman (`ref mut Str`/`Span`,
view shape, `Maybe[ref T]`) tidak write-through karena
penggantiannya menuntut adopsi provenance borrow yang
belum ada di jalur ini; `ref mut` borrow dari `var` fn
lokal tetap ditolak bernama seperti sebelumnya (lewat
field fn sah); signature closure `fn(ref Point) ->
Point` tetap staged bernama di native; Float128 tetap
staged di native seperti sebelumnya.
