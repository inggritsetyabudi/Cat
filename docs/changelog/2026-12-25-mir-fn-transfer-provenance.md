# Provenance transfer Fn/kontainer Fn — 25 Des 2026

Regresi integration batch 27: fixture lama
`revise_closure_collection_native.cat` ditolak gerbang MIR
`CAT0201: 'fs' is moved while 'owned' still borrows it` pada
`var owned = fs` di `take_pop(fs: Vec[fn(Int32) -> Int32])`,
sehingga `native-direct-integration`,
`native-default-matrix`, dan `native-direct-sweep` gagal
satu akar. Programnya sah dan fixture tidak diubah.

## Akar

Slice provenance environment closure (4ff0b47) memperluas
adopsi copy carrier ke semua define bertipe Fn
(`fnCarrier`: ejaan tipe mengandung `fn(`, termasuk
`Vec[fn(..)]`/`Maybe[fn(..)]`/`Array[fn(..), N]`/
`Result[fn(..), E]`). Define dari binding bernama selalu
dicatat sebagai borrow melalui slot sumber. Untuk sumber
lokal yang creation-nya diketahui, parent link itu
menyelesaikan root capture/statis yang benar; untuk sumber
parameter/tak dikenal, root-nya menjadi slot sumber itu
sendiri, jadi event `Move` transfer bertabrakan dengan
binding target yang masih hidup. Bentuk yang sama menolak
`var g = f` dari parameter closure dan transfer closure
capture-carrier lokal (`'a' is moved while 'g' still
borrows it`).

## Perbaikan

- Define `fnCarrier` dengan init `Move` adalah transfer
  kepemilikan, bukan borrow slot sumber, di ketiga tempat
  provenance dibangun: creation collection (binding baru,
  assign ke binding lama, slot hasil cabang/temp) dan
  snapshot flow-sensitive. Target mewarisi root provenance
  sumber; root environment di slot sumber dan root
  environment anonim berpindah ke slot target; sumber
  parameter/tak dikenal ber-root slot target konservatif;
  `envKind` (terbukti tanpa environment / environment
  owned / tak dikenal) ikut berpindah, jadi copy closure
  statis tetap sah di-rebind di bawah hasil hidup.
- Root borrow temporary anonim tidak ikut disalin: ia tetap
  di belakang parent link sumber, jadi menyimpan scoped
  carrier (payload pick/try atas temporary) melampaui
  construct-nya tetap `temporary-borrow-escape`.
- Copy carrier borrow (`val s2 = s`, `val r = ref f`, init
  `Borrow`/`Read`) tidak berubah: target tetap borrow
  melalui binding sumber yang hidup berdampingan.
- Event `Move` hanya konflik dengan borrow yang ber-root
  di place yang dipindah itu sendiri (atau slot temporary
  anonimnya), bukan owner yang hanya di-capture/di-borrow
  place tersebut. Memindahkan closure capture-`Span` tidak
  menghancurkan owner capture; memindahkan owner selagi
  closure capture-nya hidup tetap konflik karena root
  closure adalah owner itu.

Pasangan berbahaya tetap ditolak: rebind/drop/move slot
target selagi hasil call carrier hidup, mutasi kontainer
selagi view elemen hidup, mutasi owner capture selagi
closure hasil transfer hidup. Pasangan sah tetap sah:
pop lalu push/rebind kontainer selagi elemen hasil pop
hidup, rebind slot sumber lokal sesudah transfer, rebind
target sesudah hasil terakhir dipakai, rebind target
melepas owner capture-carrier.

## Bukti

- Fixture frontend baru
  `revise_borrow_closure_env_param_transfer.cat` (parameter
  `Vec[fn]` pop+push, parameter closure, `Maybe`/`Array`/
  `Result` Fn, assign ke binding lama + rebind sumber,
  transfer capture-carrier + release) dan pasangan
  berbahaya `revise_bad_borrow_closure_env_transfer_rebind.cat`.
- Unit MIR `testStampedProvenanceSources`: transfer
  kontainer parameter + pop + push bersih dan terlacak,
  rebind/move slot hasil transfer di bawah hasil hidup
  konflik tanpa `move-while-borrowed` pada transfernya,
  root capture-carrier berpindah dan owner bebas sesudah
  pemakaian terakhir. Empat ekspektasi unit ini gagal pada
  kode sebelum perbaikan.
- Fixture native exact debug+release (65 baris stdout
  terdaftar), frontend 1289 kasus, ctest
  `native-direct-integration` + `native-default-matrix` +
  `native-direct-sweep` hijau, `mir-analysis` dan
  `run_mir_check_tests.sh` hijau.

Residual jujur: transfer lewat merge `if` atas closure
capture-carrier lalu rebind target masih ditolak token
frontend (`CAT0202`) walau bentuk transfer langsungnya
sah — false-reject frontend yang sudah ada sebelum slice
ini, bukan gerbang MIR. `Span[fn(..)]` atas `Vec[fn(..)]`
yang di-push selagi span hidup juga lolos `check` sebelum
irisan ini (span `Vec[Int32]` ditolak); tidak diubah di
sini dan perlu slice audit tersendiri.
