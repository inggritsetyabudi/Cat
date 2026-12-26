# Merge carrier call tak terbukti dengan sisi payload-less: kandidat tunggal — 25 Des 2026

Menutup residual batch integrasi 20/22 di atas basis `d1d8089`
(tree main `49d353d`, PR #128): merge carrier hasil call
yang provenance-nya tidak ter-stamp dengan `None` dalam
satu ekspresi (`if flag { make_view() } else { None }`,
`pick` sejenis, `Ok(call)`/`Fail(...)`) ditolak frontend
penjaga merge multi-owner, walau sisi payload-less tidak
membawa borrow dan kandidat owner call-nya tunggal.

## Probe di basis `d1d8089`

45 program probe + 10 adversarial. Bentuk sah yang ditolak
merge `CAT0202` "Cannot merge borrowed views from
different branch owners" di basis: return/binding/assign
merge `if` dua arah dan `pick` dari metode kontrak lewat
generic bound yang receiver-nya satu-satunya input borrow
(`Maybe[Span]`, `Some(span_call)`, `Maybe[Str]`,
`Result[ref, ArenaError]`), call lokal dua parameter
sumber yang kedua argumen borrow-nya owner yang sama
(`inner2(ref v, ref v)`, termasuk auto-ref dan receiver
owned dengan dua argumen sama), `Some(call Span)`/`None`,
`Ok(call ref)`/`Fail(...)`, `Some(call Str)`/
`Some("static")`, `Str` call/statis, merge bersarang,
merge di return, dan merge yang kandidatnya field path
atau argumen carrier. Sudah sah di basis dan tetap sah:
merge dua call ambigu yang token resolusinya sama,
carrier ident multi-kandidat di-merge `None` (mutasi
kandidat kedua ditolak gerbang MIR), dan merge call
kandidat tunggal dengan `Some(view)` owner yang sama.
Pasangan berbahaya di basis tertutup merge error yang sama
sehingga tidak terbedakan dari bentuk sah: mutasi kandidat
selagi carrier merge hidup, dua kandidat berbeda
(receiver + argumen kontrak, dua argumen berbeda), dua
owner di `pick` dengan cabang `None`, dan kandidat owner
lokal cabang. Call tanpa input borrow yang derivasi
signature-nya membuktikan statis juga ditolak merge di
basis. Closure pengembali carrier ditolak sema `CAT0114`
di definisinya (capture maupun argumen borrow), jadi
bentuk closure-call tidak terjangkau di irisan ini.

## Argumen keamanan dan perubahan

Sisi payload-less (`None`, `Fail(...)`, `Some("static")`,
`Str` statis, merge bersarang yang semua cabangnya
payload-less) terbukti tidak meminjam owner mana pun, jadi
provenance merge persis provenance sisi call. Provenance
sisi call tak terbukti adalah may-set kandidatnya: body
aman hanya boleh mengembalikan borrow dari
parameter/receiver bertipe borrow atau nilai statis —
mengembalikan view dari receiver/argumen owned ditolak
sema `CAT0114` di body pendefinisi — jadi hasil call hanya
mungkin meminjam input bertipe borrow-nya, persis himpunan
yang di-stamp gerbang MIR sejak batch integrasi 22. Bila himpunan
itu menamai satu owner berbeda (identitas binding + access
path; owner yang sama lewat dua input adalah satu
kandidat, dua field satu owner tetap dua), merge sah dan
carrier hasil merge terikat kandidat itu: mutasi/move
kandidat selagi carrier hidup ditolak `CAT0202`, mutasi
owner di luar himpunan sah. Himpunan yang lebih lebar atau
tidak terbukti tetap ditolak konservatif di merge; merge
yang sudah sah sebelumnya dengan may-set lebih lebar
mempertahankan token legacy-nya dan gerbang MIR tetap
menjaga himpunan penuhnya.

- `ownership.h`/`ownership_borrows.cpp`:
  `borrowCandidateSet` menghitung may-set terbukti sebuah
  ekspresi carrier — kosong untuk payload-less/statis
  (termasuk call yang derivasi signature-nya membuktikan
  statis), satu owner untuk binding/place, konstruktor
  carrier di atas payload terbukti, dan call
  builtin/body-proven, union cabang untuk `if`/`pick`, dan
  untuk call tak terbukti: receiver hanya bila bertipe
  borrow (receiver owned bukan kandidat) plus tiap argumen
  bertipe borrow/`fn`, direkursi lewat argumen carrier,
  field path, dan token tertag binding carrier
  multi-kandidat/capture closure. Hasil foreign, builtin
  tanpa sumber eksak, closure tanpa token capture tertag,
  dan call tak terbukti tanpa input borrow sama sekali
  tetap tidak dikenal. `BorrowProvenance` kini membawa
  may-set itu; provenance tail cabang direkam selagi state
  cabang hidup. `branchLocalViewEscapes` membaca may-set,
  jadi kandidat lokal cabang lolos sebagai escape walau
  token resolusi legacy menamai owner luar.
- `ownership_expressions.cpp`: merge `if`/`pick` sah bila
  union kandidat cabang yang mengalir terbukti paling
  banyak satu owner, di atas aturan legacy yang tidak
  berubah; token yang diikat binding penerima adalah
  kandidat tunggal itu. Cabang mati literal tetap hanya
  menyumbang cabang yang mengalir.
- Gerbang MIR tidak berubah: provenance temp hasil merge
  adalah union stamp kandidat call dan sisi statis, jadi
  `check` dan `build` menolak pasangan berbahaya yang
  sama dan menerima mutasi owner bukan kandidat.

## Bukti

Fixture `revise_borrow_carrier_merge_call_candidate`
(frontend check + native exact debug dan release lewat
`run_llvm_direct_tests.py` dan `run_native_tests.sh`:
return merge generic-bound `if`/`pick`/`Some(call)`/
`Maybe[Str]`/`Result`, argumen sama dua kali, pick tiga
cabang, `Ok(call)`/`Fail`, `Some(call Str)`/statis, `Str`
statis, merge bersarang, assign merge auto-ref, return
merge, receiver owned; keluaran persis 18 baris
`4 9 2 3 cat 42 16 4 18 9 43 cat static 10 17 5 8 14`)
dan empat `revise_bad_borrow_carrier_merge_call_*`
(mutasi kandidat, dua kandidat berbeda, mutasi kandidat
`Ok(call)`/`Fail`, kandidat lokal cabang) ditolak `check`
dan `build` `CAT0202`; fixture ambigu lama
`revise_bad_borrow_carrier_merge_unproven` (receiver +
argumen, dua kandidat) tetap ditolak merge. Probe ulang
sesudah fix: semua bentuk sah di atas lolos `check`,
pasangan berbahayanya ditolak `CAT0202` konflik owner
(bukan lagi merge error), bentuk ambigu tetap merge
error, dan adversarial field-path/argumen-carrier/copy/
kondisional/rebind-`None`/loop/argumen temporer sesuai
harapan.

Gate: build produk 0 warning compiler (clang SDK LLVM
23.1.3 + ninja dari `~/workspace/tools`; link memakai
libxml2/libzstd dari `~/workspace/tools` karena paket apt
hilang sesudah VM reset), frontend 1161 counted cases,
`run_mir_check_tests.sh` lolos, ctest relevan 4/4
(mir-analysis, syntax-form-inventory,
frontend-inventory-audit, diagnostic-quality), fixture sah
exact debug + release (diff kosong), empat fixture
berbahaya ditolak `check` dan `build`.

## Residual

Merge call dengan kandidat ambigu (dua owner berbeda)
tetap ditolak konservatif walau gerbang MIR bisa melacak
may-set-nya, sesuai batas irisan ini; begitu pula hasil
foreign, builtin tanpa sumber eksak, closure-call (sema
menolak closure pengembali carrier `CAT0114` di definisi),
dan call tak terbukti tanpa input borrow yang derivasi
signature-nya tidak membuktikan statis. Merge sebagai
scrutinee `pick` tanpa expected type tetap ditolak sema
kasus choice tak dikenal (`CAT0116`), sama seperti merge
eksak sebelumnya; bentuk binding-nya sah. Varian
payload-less choice buatan user di luar `Maybe`/`Result`
carrier tetap konservatif seperti residual sebelumnya.
