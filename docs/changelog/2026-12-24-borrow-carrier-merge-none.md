# Merge carrier satu sisi `Some(view)`/`None` — 24 Des 2026

Menutup residual false-reject merge carrier di atas main
`3658d9a`: carrier `Maybe[Span[T]]`/`Maybe[Str]`/
`Result[ref T, ArenaError]` hasil merge cabang `if`/`pick`
di mana satu sisi membawa view dan sisi lain payload-less
(`None`, `Fail(...)`, `Some("static")`) ditolak
`CAT0202` "Cannot merge borrowed views from different
branch owners", padahal sisi payload-less tidak meminjam
owner mana pun. Bentuk yang sama untuk `Str` statis
(`if flag { name.as_str() } else { "static" }`) ikut
tertutup oleh mekanisme yang sama.

## Presisi provenance

Checker ownership kini membedakan tiga kelas cabang merge:
membawa token borrow, terbukti tidak meminjam owner
(payload-less/statis, termasuk merge bersarang yang semua
cabangnya payload-less), dan provenance tak dikenal.
Merge token + payload-less diterima dengan provenance
persis token sisi view: owner itu tetap terikat sampai
pemakaian terakhir carrier, jadi mutasi/move owner selagi
carrier hasil merge hidup tetap ditolak `check`
(`CAT0202` untuk mutasi/push, kode move/assign yang sudah
ada untuk move/reassign owner), dan mutasi owner lain
yang tidak terkait tidak lagi ikut terblokir.

Syaratnya provenance sisi view harus eksak (binding/place,
konstruktor carrier di atas payload eksak, builtin seperti
`span()`/`try_span()`/`as_str()`, atau call yang sumbernya
terbukti dari badan). Call tak-terbukti — metode kontrak,
ringkasan ekspor lintas modul yang konservatif, closure —
yang di-merge dengan `None` tetap ditolak konservatif:
hasilnya bisa meminjam kandidat owner mana pun, dan
menciutkan provenance ke satu token hasil resolusi akan
melewati guard multi-kandidat di binding. Dua owner
berbeda (termasuk dengan cabang `None` ketiga), merge
dengan cabang provenance tak dikenal, dan owner lokal
cabang di sisi `Some(view)` juga tetap ditolak seperti
sebelumnya. Gerbang MIR tidak berubah; `check` dan
`build` menolak pasangan berbahaya yang sama.

## Bukti

Probe di basis `3658d9a`: 13 program sah merge
`Some(view)`/`None` (if dua arah, pick, return metode,
`Ok(ref)`/`Fail`, `Maybe[Str]`, `Some("static")`,
`try_span`, carrier ident/parameter, merge bersarang,
mutasi owner lain, `Str` statis) semuanya ditolak merge
error; sesudah fix semuanya lolos `check` dan jalan exact
debug + release. Pasangan berbahaya (push/move/reassign
owner sebelum pemakaian carrier, dua owner + `None`,
call kontrak tak-terbukti + `None`, owner lokal cabang +
`None`) tetap ditolak `check`. Fixture
`revise_borrow_carrier_merge_none` (frontend + native
exact) dan enam `revise_bad_borrow_carrier_merge_*`.
Frontend 1110 counted cases, suite native dan mir-check
lolos, ctest produk 15/15, build produk 0 warning
(clang SDK LLVM 23.1.3).

## Residual yang tidak disentuh irisan ini

Provenance MIR masih flow-insensitive per binding:
rebind carrier ke `None` di semua jalur lalu mutasi owner
lalu carrier dipakai lagi (`m = None; v.push(4); pick m`)
dan mutasi owner di cabang tempat carrier bernilai `None`
(assign `Some(view)` hanya di cabang lain) masih ditolak
gerbang MIR `CAT0202` walau checker ownership sudah
presisi. Itu presisi dataflow MIR (kill provenance saat
rebind payload-less + merge union per titik program),
bukan merge ekspresi; dicatat sebagai residual, bukan
dilonggarkan setengah.
