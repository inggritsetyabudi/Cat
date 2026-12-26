# Paritas check/build: store cabang mati + claim static Pool — 25 Des 2026

Menutup dua gap paritas yang terbukti di basis `01a75566`
(batch integrasi 27) dan mem-pin tiga residual lama yang ternyata
sudah tertutup slice sebelumnya.

## Gap 1: store parameter di cabang konstan-mati

Helper yang menyimpan parameter closure di cabang yang
tidak pernah dieksekusi lolos `check` tetapi ditolak
`build` `CAT0202`:

```cat
fn stash(f: fn() -> USize) -> Vec[fn() -> USize] {
    var fs: Vec[fn() -> USize] = vec[]
    if false { fs.push(f) }
    return fs
}
```

Akar: CFG MIR memangkas edge branch literal (`true`/
`false`/`not` literal), jadi ringkasan param-escape tidak
menilai block mati; admission closure di backend menilai
kedua edge. Admission kini memangkas edge literal yang
sama — di walk escape maupun walk owner-drop — sehingga
`check` dan `build` sepakat store mati bukan escape.
Bentuk `if true { ... } else { store }` dan
`if not true { store }` sama. Pasangan berbahaya tetap
ditolak `CAT0202` di `check`: store kondisional hidup
(`if flag`, termasuk dipanggil dengan `false`) dan store
helper ke parameter `ref mut Vec[fn]` — bentuk residual
asli 23 Des, kini terpin fixture. Fixture cabang mati
frontend-only: warning cabang tak terjangkau `CAT0301`
tetap dipromosikan jadi error release `CAT0008` sesuai
desain; build debug exact.

## Gap 2: claim static Pool yang didowngrade tidak root-tracked

`share fn claim() -> ref Pool[Int32, 4]` yang mengambil
`pool.take()` lalu mengembalikan `ref handle` lolos
`check` dan `build` dua kali selagi keduanya hidup, lalu
panic runtime `static value was already taken`. Sama
untuk bentuk lokal, forwarding wrapper, dan claim lalu
`take()` langsung. Akar: ringkasan return borrow hanya
membawa sumber parameter; static diperlakukan proven
tanpa owner, dan frontend hanya men-seed static Pool
modul sendiri.

Perbaikan: persamaan return kini membawa **static claim**
— akar `module::name` yang diklaim eksklusif oleh nilai
return — di samping sumber parameter. Claim diisi sema
lokal (ident static Pool, `pool.take()`, binding handle),
walk provenans ekspor workspace (share fn/method,
forwarding sibling/impor), dan evaluasi persamaan
(generik, method, dispatch bound per instansiasi).
Ownership caller mengikat token `ref mut` pada akar
sintetis beridentitas `static:<module>::<name>` selama
view hidup, walau view-nya sendiri shared `ref`:
downgrade tidak menghapus eksklusivitas claim. Akar
lokal di-seed per fungsi dengan identitas yang sama,
jadi claim dan `take()` langsung satu akar konflik;
dua modul dengan static bernama sama tetap akar berbeda.
Claim kedua selagi claim pertama hidup kini ditolak
`CAT0202` di `check` dengan pesan yang sama seperti
`take()` kedua. Satu claim (lokal, forwarding, impor)
tetap sah exact debug+release; claim sesudah last-use
claim pertama tetap lolos `check` dan panic runtime
adalah semantik `take()` sekali yang terdokumentasi.
Terbukti juga: copy claim, merge cabang claim, dua claim
temporer dalam satu call, method claim, forwarding
generik `ref T`, dan dispatch kontrak bound yang impl
terpilihnya mengklaim — semuanya `CAT0202` di `check`.

## Residual lama yang sudah tertutup (terpin fixture)

- Local staged store: bentuk store langsung (tuple,
  field shape, push/insert/replace/alloc koleksi, literal
  tanpa anotasi, assign field/index, return tuple) sudah
  ditolak `CAT0114`/`CAT0111`/`CAT0202` di `check`;
  assign ke binding lokal sesama scope dan merge `if`
  closure borrow sah exact debug+release.
- Direct temporary carrier sebagai argumen by-value
  (`Some(text.as_str())`, span owner temporer, lewat
  generik identity) sah exact debug+release; pasangan
  `ref mut` alias owner carrier tetap `CAT0202`.
- Contract borrow sources: dispatch konkret dan bound
  per instansiasi sudah presisi (mutasi non-sumber sah,
  mutasi sumber `CAT0202`); residual yang tersisa hanya
  admission native signature `fn` borrowed yang staged
  bernama, bukan konservatisme sumber di `check`.

## Gate

Build produk SDK LLVM 23.1.3 rc=0, 0 warning. Frontend
1299 counted cases pass. Fixture baru: 10 registrasi
frontend (4 pass legal, 5 fail `CAT0202`, 1 pass impor)
dan 4 native exact debug+release (`static-claim-legal`,
`static-claim-imported`, `borrow-carrier-temporary-argument`,
`closure-local-assign-merge-pairs`).
