# Presisi dataflow MIR: rebind carrier payload-less — 24 Des 2026

Menutup residual batch integrasi 20 di atas main `6faad5f` (PR #126):
provenance gerbang MIR flow-insensitive per binding, jadi
carrier yang di-rebind ke nilai payload-less (`c = None`,
`r = Fail(...)`) tetap mengikat owner lamanya di titik
mutasi walau checker ownership sudah presisi.

## Probe di basis `6faad5f`

40 program probe (rebind `None` lurus/kedua cabang/nested/
pick, mutasi di cabang `None` dengan assign `Some(view)` di
cabang lain, loop/scan rebind `None` sebelum mutasi, scan
must-enter rebind di body lalu mutasi sesudah scan,
`Result[ref]` rebind `Fail` + mutasi di cabang `Fail`,
`Maybe[ref]`, `Maybe[Str]`, rebind merge `None`/`None`,
return sesudah rebind `None` + mutasi, carrier kedua yang
sudah selesai dipakai): 18 bentuk sah ditolak `check`
`CAT0202` gaya gerbang MIR ("'v' is changed while 'c' still
borrows it"), sisanya sah sudah lolos (rebind `Some(view
lain)` lalu mutasi owner lama, `Str`/`Some("static")`
rebind, uninit kedua cabang `None`, rebind dari copy
`None`, mutasi owner tak terkait sesudah join). Pasangan
berbahaya di basis sudah ditolak `check`: mutasi sesudah
join assign `Some(view)` satu sisi, mutasi di cabang yang
mempertahankan `Some(view)`, mutasi owner baru sesudah
rebind `Some(view lain)`, copy carrier yang masih hidup
sesudah original rebind `None`, mutasi sesudah scan yang
assign `Some(view)`, rebind `None` kondisional lalu mutasi.
Dua probe yang semula diduga berbahaya ternyata sah dan
tetap sah: mutasi di loop sesudah pick carrier lalu rebind
`Some(view)` (view lama tidak dibaca lagi sesudah mutasi),
dan mutasi owner lama sesudah join `Some(view lain)`/`None`
(kedua cabang me-rebind). `Maybe[ref mut T]` bukan permukaan
carrier (ditolak sema `CAT0114`), tidak diubah.

## Perubahan

- `mir_uses`: varian carrier tanpa payload borrow (`None`,
  `Fail(...)`, `Some("static")` tak ter-stamp) mencatat
  provenance statis ke temp hasilnya, jadi rebind
  payload-less adalah nilai diketahui tak meminjam owner,
  bukan tak dikenal seperti hasil call tak ter-stamp.
- `mir_borrow_check`: provenance kini flow-sensitive per
  titik program — dataflow maju may-analysis di atas CFG
  (union di join, fixpoint loop, snapshot edge `try` di
  tengah blok, exit scan must-enter dari back-edge saja
  mirror split liveness first-arrival). Rebind yang
  diketahui mengganti state carrier (payload-less = root
  statis; `Some(view lain)` = root owner baru saja, join
  satu sisi tetap union kedua kemungkinan), copy carrier
  men-snapshot provenance saat copy, dan rebind tak dikenal
  mempertahankan root lama sebagai unresolved — tidak ada
  jalur yang membersihkan root yang mungkin masih dipegang.
  Conflict scan membaca root/mut/parent dari state di titik
  instruksi, fallback provenance flow-insensitive bila state
  tidak ada. Drop/rebind carrier sendiri tidak pernah
  menghancurkan owner (sebelumnya hanya carrier ter-track
  provenance yang dikecualikan).
- Checker ownership/frontend tidak diubah: probe membuktikan
  penolakan sah semuanya dari gerbang MIR, dan pasangan
  berbahaya tetap ditolak `check` (frontend) maupun di level
  MIR (unit test).

## Bukti

Fixture `revise_borrow_carrier_rebind_payloadless` (frontend
check + native exact debug dan release lewat
`run_llvm_direct_tests.py`) dan enam
`revise_bad_borrow_carrier_rebind_*` (join satu sisi,
cabang lain mempertahankan `Some`, copy masih hidup, scan
assign `Some`, rebind `None` kondisional, mutasi owner
baru). Unit MIR `testCarrierRebindPayloadlessFlow` memaku
di level MIR: rebind `None`/`Fail` lurus sah dan rebind
balik `Some(view)` berbahaya, mutasi cabang `None` sah vs
mutasi sesudah join berbahaya, kedua cabang `None` sah,
retarget cabang mengikat kedua owner vs retarget lurus
melepas owner lama, back-edge loop `Some(view)` berbahaya
vs rebind `None` tiap iterasi sah, dan copy snapshot tetap
mengikat owner sesudah original rebind `None`.

Gate: build produk penuh 0 warning compiler (clang SDK LLVM
23.1.3; VM reset di tengah slice menghapus ninja/libzstd apt,
build dilanjutkan dengan ninja + libzstd.a dari
`~/workspace/tools`), frontend 1126 counted cases,
`run_mir_check_tests.sh` lolos, ctest relevan 4/4
(mir-analysis, syntax-form-inventory,
frontend-inventory-audit, diagnostic-quality), unit
mir-analysis lolos termasuk test baru, fixture sah exact
debug + release (22 baris, diff kosong), enam fixture
berbahaya ditolak `check` dan `build`. Probe ulang sesudah
fix: 21 bentuk sah lolos `check`, 8 pasangan berbahaya
tetap ditolak; adversarial tambahan: rebind dari call
kontrak tak-terbukti, escape temporary lewat merge
`Some(make().view())`/`None`, dan mutasi selagi carrier
`ref mut` hidup tetap ditolak, move owner sesudah rebind
`None` dan di cabang `None` sah exact, rebind carrier yang
ditangkap closure tetap ditolak frontend (`CAT0201`,
konservatif lama, di luar irisan ini).

## Residual

Provenance hasil call carrier tak ter-stamp sumbernya tetap
konservatif (rebind dari call yang selalu mengembalikan
`None` tanpa stamp statis/sumber mempertahankan root lama
sebagai unresolved; frontend tetap penjaga multi-kandidat).
Varian payload-less choice buatan user di luar
`Maybe`/`Result` carrier juga tetap konservatif. Presisi
lain di luar keluarga ini (mis. payload pick di loop yang
scrutinee-nya berganti owner antar iterasi) tidak disentuh
irisan ini.
