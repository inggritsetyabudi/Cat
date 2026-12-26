# Audit adversarial Set/Map/Queue sesudah PR #125: empat bug diperbaiki — 24 Des 2026

Audit probe adversarial atas `Set`/`Map`/`Queue` native
(main `3658d9a`, PR #125): collision Hash manual konstan,
`Equal` tak konsisten, duplikat/drop tepat sekali,
remove/reinsert urutan, borrow `get`/`scan` lewat alias,
helper generik dan lintas modul, kunci `String`/shape
derive, elemen closure/Arena/Pool/Vec bersarang, Queue
FIFO/`try_push` OOM, kosong, pertumbuhan ribuan elemen,
false-reject bentuk sah, dan false-accept berbahaya
(self-insert, temporary owner, escape borrow). Empat bug
terbukti diperbaiki, masing-masing dengan fixture regresi:

- **Literal `Map` duplikat menyimpan value lama.**
  `map{1: 10, 2: 20, 1: 99}` menghasilkan value `10`,
  padahal literal adalah insert berurutan: kunci dan posisi
  pertama dipertahankan, value baru (`99`) menang, value
  lama dan kunci masuk masing-masing di-drop tepat sekali.
  Builder literal kini mengganti value di tempat untuk
  pasangan duplikat (sebelumnya pasangan masuk dibuang
  utuh, seperti elemen `Set`). Ekspektasi fixture native
  lama yang mengunci perilaku salah (`10`) dikoreksi ke
  `99`; `revise_smq_audit_native.cat` mengunci bentuk
  skalar dan owned-`String`.
- **`Map.get` atas value kontainer bersarang tidak bisa
  di-`pick`.** `Maybe[ref Vec[String]]` (juga
  `Queue`/`Set`/`Map`/`Array`/`Anchor`/`Arena`/`Pool`
  sebagai `V`) ditolak `CAT0201` "'m' is moved while 'v'
  still borrows it" di `pick`, karena
  `pickTypeContainsOwned` (salinan MIR dan ownership)
  berekursi ke parameter di bawah `ref` dan mengira data
  owner sebagai milik carrier. View (`ref T`/`Str`/`Span`)
  kini own-nothing di kedua salinan, sama seperti handle
  `Id`; payload owned sungguhan tetap mengonsumsi
  scrutinee.
- **`Hash`/`Equal` manual tidak menyeberang modul.**
  Shape `share` dengan `implements ... with Hash`/`Equal`
  di modul pendefinisi ditolak sebagai kunci di modul
  pengimpor (derive menyeberang, manual `Show`/kontrak user
  menyeberang), karena daftar kontrak builtin yang boleh
  diekspor di `workspace_exports` hanya menyebut
  `Show`/`Default`. `Hash`/`Equal` kini diekspor dengan
  identitas `builtin::Hash`/`builtin::Equal`;
  `revise_smq_cross_module_manual_key` mengunci check dan
  eksekusi native-nya (Hash konstan, `Equal` per `id`).
- **`hash`/`equal` huruf kecil ditolak.** Kontrak builtin
  bebas kapital (keputusan 23 Des 2026, PRD menyebut
  `Hash`/`Equal` di posisi bound dan `@derive`), tetapi
  tabel nama builtin hanya memuat `show`/`default`/
  `send`/`sync`, jadi `@derive(hash, equal)` dan
  `with T: hash` gagal. Kedua nama ditambahkan ke tabel
  kanonik yang sama.

Yang terverifikasi sehat tanpa perubahan: collision total
300 kunci dan pertumbuhan 3000 entri urutan insertion
persis, `Equal` selalu-true mempertahankan kunci pertama,
invariant hash yang dilanggar hanya bug logika (tidak
crash), duplikat insert saat storage penuh sukses tanpa
alokasi (fault-injection `realloc` gagal: Set `false`,
Map mengganti value), drop owned tepat sekali terhitung
alloc/free report (12/12 buffer 13-byte lintas literal
duplikat, insert duplikat, remove, pop), mutasi owner saat
borrow `get`/`scan` hidup ditolak `CAT0202` lewat alias
`ref mut`, helper biasa/generik/lintas modul, closure, dan
field; self-insert lewat field shape, `get` atas temporary,
dan escape borrow scan/`get` ditolak; kunci batas
(`Int64` min, `UInt64`/`USize` max, `Int128`, `Bool`,
`Char` non-ASCII, `String` kosong/Unicode/NUL) ketemu lagi.

Residual yang dicatat, tidak diputuskan di irisan ini:
`Show` Set/Map/Queue lolos `check` lalu ditolak bernama di
admission build (bukan di `check`); elemen shape kosong
(zero-size) ditolak admission untuk semua kontainer
termasuk `Vec`; `Queue[Unit]` dan value `Map[_, Unit]`
jalan native padahal teks SMQ menyebut `Unit` staged
(komentar validasi elemen menyebut `Unit` admitted —
konflik dokumen); `pick` payload owned lewat `ref`
choice/`Maybe` ditolak, jadi `Hash`/`Equal` manual untuk
choice berpayload owned (mis. `String`) belum bisa ditulis
— pola binding-nya belum mengikat sebagai `ref` payload;
`get_mut`, indeks, `in`, literal Queue, dan `==` kontainer
tetap ditolak bernama sesuai permukaan minimal.

Gate: build produk 0 warning; fixture SMQ lama (73 baris),
audit baru (29 baris), dan cross-module manual (15 baris)
exact debug+release identik; frontend 1105 counted cases
hijau; native-direct-integration hijau (158 kasus admitted,
termasuk dua fixture baru); ctest mir-analysis,
syntax-form-inventory, frontend-inventory-audit,
diagnostic-quality, dan native-alloc-fault 5/5 hijau.
Pencarian tetap linear
terfilter hash atas urutan insertion — benchmark dan tabel
hash adalah irisan terpisah, tidak diubah di sini.
