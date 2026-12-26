# Presisi dataflow MIR: rebind carrier dari call tak terbukti — 24 Des 2026

Menutup residual batch integrasi 21 di atas main `d7e21e1`
(PR #127): carrier hasil call yang provenance-nya tidak
ter-stamp (sumber borrow tidak terbukti dari body) dianggap
tak dikenal oleh gerbang MIR, jadi rebind dari call seperti
itu mempertahankan root owner lama selamanya walau owner
itu bukan input call-nya.

## Probe di basis `d7e21e1`

Bentuk tak ter-stamp yang terbukti false-reject: method
kontrak dengan receiver owned dan dua argumen `ref`
(`fn pick_view(self, a: ref Vec[Int32], b: ref Vec[Int32],
flag: Bool) -> Maybe[Span[Int32]]`, implementasi mengembalikan
`Some(a.span())`/`Some(b.span())` lewat carrier lokal)
dipanggil lewat generic bound, carrier yang sebelumnya
memegang `Some(local.span())` di-rebind dari call itu, lalu
`local.push(4)` selagi carrier masih dipakai sesudahnya.
Frontend menerima (kandidat owner call adalah `a`/`b`, bukan
`local`), tetapi `check`, `build`, dan `build --release`
menolak `CAT0202` gaya gerbang MIR ("'local' is changed
while 'c' still borrows it"). Bentuk yang sama ditolak di
basis: rebind di kedua cabang `if`, mutasi di cabang yang
me-rebind, dan argumen kandidat bertipe carrier
(`Some(a.span())`/`Some(b.span())`). Sudah sah di basis dan
tetap sah: carrier dari call tak ter-stamp lalu rebind
`None` sebelum mutasi owner kandidat, binding awal dari
call tak ter-stamp lalu mutasi owner bukan kandidat, rebind
dari closure yang menangkap owner lain, dan rebind dari
call forwarding generic-bound yang sumber turunannya owner
lain. Pasangan berbahaya di basis sudah ditolak `check`
`CAT0202`: call yang kandidatnya mencakup owner yang
dimutasi, rebind kondisional satu cabang, copy carrier lama
yang masih hidup, argumen carrier `Some(local.span())`, dan
closure yang menangkap owner yang dimutasi.

Akarnya berantai: derivasi konservatif signature
(`deriveConservativeViewReturnSource`,
`types/types_core.cpp`) ambigu untuk receiver owned + dua
input borrow sehingga `viewReturnSourceParam` kosong;
lowering (`mir_expressions.cpp`) lalu tidak men-stamp
`borrowSourceArg`/`borrowFromReceiver`/`borrowStaticResult`,
`mir_uses` tidak mencatat provenance hasil call, dan
dataflow MIR (`applySnapshot`) mempertahankan root lama
untuk nilai tak dikenal.

## Perubahan

- `mir.h`/`mir_expressions`: hasil call pembawa borrow
  (`typeCarriesBorrow`: `ref`/`Span`/`Str`/`Maybe[Span]`/
  `Maybe[ref Str]`/`Result[ref T, ArenaError]`) yang sumber
  tunggalnya tidak terbukti dari body — method
  kontrak/generic-bound, ringkasan ekspor tak terbukti, atau
  sumber turunan yang tidak dibuktikan body (termasuk
  forwarding dan fn lokal yang return-nya menggabung dua
  sumber parameter) — di-stamp `borrowFromCandidateInputs`.
  Sumber eksak terbukti, hasil statis, call closure (may-set
  capture-nya sendiri), builtin, dan foreign tidak membawa
  stamp ini.
- `mir_uses`: stamp kandidat mencatat satu sumber
  provenance per input bertipe borrow (receiver bertipe
  borrow, argumen `ref`/`ref mut`/carrier, nilai bertipe
  borrow yang tidak ter-stamp, argumen bertipe `fn(...)`
  yang capture-nya bisa dikembalikan callee), cermin
  penjaga multi-kandidat frontend. Predikat kandidat yang
  sama kini juga dipakai may-set call closure, jadi argumen
  `fn(...)` ke closure ikut menyumbang capture-nya.
- Dataflow MIR tidak berubah: snapshot rebind kini root
  kandidat persis, jadi mutasi owner di luar himpunan
  kandidat tidak konflik, mutasi owner kandidat tetap
  konflik, join satu sisi tetap meng-union root lama, dan
  copy tetap men-snapshot provenance lama. Hasil tanpa
  stamp kandidat (foreign/builtin, atau tanpa input
  kandidat sama sekali) tetap tak dikenal dan konservatif:
  rebind-nya mempertahankan root lama.

Argumen keamanan: body aman hanya boleh mengembalikan
borrow dari parameter/receiver bertipe borrow atau nilai
statis — mengembalikan view dari receiver/argumen owned
(`Some(self.values.span())`, `Some(values.span())`,
`arena.try_get(id)` atas arena owned) ditolak sema
`CAT0114`, dan forwarding hasil call kandidat yang
kandidatnya owner lokal implementasi ditolak di return
(`CAT0114`/`CAT0202` drop owner lokal). Jadi hasil call tak
terbukti hanya mungkin meminjam input bertipe borrow-nya
(atau statis/global, yang bukan owner lokal yang dimutasi);
owner di luar himpunan itu tidak mungkin dipegang hasil
call, dan setiap owner di dalam himpunan tetap diikat
sebagai root may-set. Tidak ada jalur yang membersihkan
root yang mungkin masih dipegang: kondisional, copy alias,
dan kandidat-owner semuanya tetap ditolak.

## Bukti

Fixture `revise_borrow_carrier_rebind_call_candidates`
(frontend check + native exact debug dan release lewat
`run_llvm_direct_tests.py` dan `run_native_tests.sh`:
rebind lurus, kedua cabang, mutasi di cabang rebind,
argumen carrier, call lalu `None`, binding awal, call
implementasi langsung bersumber turunan tak terbukti, dan
forwarding generic-bound; keluaran persis 8 baris
`11 15 47 24 4 34 54 65`) dan empat
`revise_bad_borrow_carrier_rebind_call_*` (kandidat adalah
owner yang dimutasi, rebind kondisional, copy masih hidup,
argumen carrier owner) ditolak `check` dan `build`
`CAT0202`. Unit MIR `testCarrierRebindCandidateCallFlow`
memaku di level MIR: rebind kandidat melepas owner lama dan
mengikat kedua kandidat, kandidat-owner konflik, call tak
ter-stamp tetap konservatif, sumber turunan tak terbukti
mengikat kandidat non-turunan, kondisional vs kedua cabang,
copy snapshot, argumen carrier, dan argumen `fn(...)`
menahan owner capture-nya.

Gate: build produk 0 warning compiler (clang SDK LLVM
23.1.3 + ninja dari `~/workspace/tools`), frontend 1147
counted cases, `run_mir_check_tests.sh` lolos, ctest
relevan 4/4 (mir-analysis, syntax-form-inventory,
frontend-inventory-audit, diagnostic-quality), unit
mir-analysis lolos termasuk test baru, fixture sah exact
debug + release (diff kosong), empat fixture berbahaya
ditolak `check` dan `build`. Probe ulang sesudah fix:
bentuk sah di atas lolos `check`/`build`/`build --release`
dengan keluaran persis, termasuk varian `Span` langsung,
`Maybe[Str]`, `Result[ref T, ArenaError]`, rebind di
loop/scan must-enter, dan fn ekspor lintas modul yang
sumbernya ambigu; pasangan berbahayanya tetap ditolak
(`CAT0202`, varian assignment `Maybe[Str]` `CAT0201` kode
frontend lama).

## Residual

Hasil call foreign dan builtin tanpa stamp sumber tetap
tak dikenal dan konservatif (rebind-nya mempertahankan root
lama), begitu pula hasil tak terbukti tanpa input kandidat
sama sekali; tidak ada bentuk sah yang terbukti untuk
keduanya di irisan ini. Merge carrier hasil call tak
terbukti dengan `None` dalam satu ekspresi tetap ditolak
frontend (penjaga merge multi-owner), tidak diubah.
Closure pengembali carrier tetap di luar subset native
(admission menolaknya bernama); bentuknya hanya terbukti di
`check` dan unit MIR. Varian payload-less choice buatan
user di luar `Maybe`/`Result` carrier tetap konservatif
seperti residual sebelumnya.
