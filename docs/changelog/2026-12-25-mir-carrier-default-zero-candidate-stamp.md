# Stamp carrier builtin/foreign + kandidat nol-input di gerbang MIR — 25 Des 2026

Menutup residual batch integrasi 22 di atas basis `d1d8089` (tree
main `49d353d`, PR #128): hasil call foreign dan builtin
tanpa stamp sumber borrow tetap tak dikenal konservatif di
gerbang MIR, dan hasil tak terbukti tanpa input kandidat
sama sekali juga. Slice ini memprobe bentuk sah nyata untuk
keduanya; yang terbukti false-reject diperbaiki, yang
ternyata tidak bisa ditulis dipin sebagai bukti negatif.

## Probe di basis `d1d8089`

Sudah sah di basis (stamp eksak receiver/argumen bekerja):
rebind carrier dari `other.try_span(0, 2)`,
`values.get(ref key)` (`Maybe[ref V]`), `arena.try_get(id)`
(`Result[ref T, ArenaError]`), `other.as_str().get(0..2)`
(`Maybe[Str]`), `Some(other.as_str())`, dan
`Some(anchor.get())` — semuanya melepas owner lama dan
pasangan berbahayanya (mutasi owner sumber selagi carrier
hidup) ditolak `check` `CAT0202`.

Tidak bisa ditulis, jadi bukan bentuk sah yang hilang:
foreign `c` hanya mengembalikan skalar yang didukung
(`Int32`/`Int64`/`UInt32`/`UInt64`/`USize`/`Float32`/
`Float64`; parameter `ref` ditolak `CAT0115`, `raw CStr`
ditolak bernama), dan membungkus skalar foreign/builtin ke
carrier borrow mustahil karena `Result[Span[T], E]` /
`Result[Str, E]` ditolak `CAT0114` (payload borrow tidak
boleh disimpan) — `Fail(abs(...))` atas carrier seperti
itu tidak pernah lolos sema; skalar foreign dibungkus
`Maybe[Int32]` sah tetapi tidak meminjam owner mana pun.
Builtin pengembali elemen tersimpan (`Vec.pop`/`replace`/
`try_push`, `Map.remove`/`insert`, `Queue.pop` atas elemen
`Span`) juga mustahil: elemen/payload borrow di
Vec/Map/Queue/Array/tuple/choice/shape ditolak `CAT0114`.
`Span[T].default()` dan `Result[ref T, ArenaError].default()`
tidak ada (`CAT0109`), `Maybe.clone()` tidak ada
(`CAT0103`), dan method kontrak pengembali `Maybe[ref T]`
dari dua sumber ditolak di implementasinya (`CAT0114`
satu parameter sumber) sehingga tidak ada bentuk ambigu
`Maybe[ref T]` yang menunggu stamp kandidat.

Terbukti false-reject di basis (frontend menerima, gerbang
MIR menolak `CAT0202` gaya MIR "'local' is changed while
'c' still borrows it"):

- Rebind dari default carrier builtin:
  `c = Maybe[Span[Int32]].default()`,
  `text = Maybe[Str].default()`, dan
  `r = Maybe[ref Int32].default()` sesudah carrier memegang
  view owner lama, lalu owner dimutasi selagi carrier masih
  dipakai. `Str.default()` sudah ter-stamp statis, carrier
  `Maybe`-nya belum.
- Rebind dari call tak terbukti tanpa input kandidat sama
  sekali: `c = make[Maybe[Span[Int32]]]()` dengan
  `fn make[T]() -> T with T: Default`, varian
  `Maybe[Str]`, dan `make[Maybe[ref Int32]]()` (yang
  terakhir bahkan tidak kena stamp kandidat sama sekali:
  `typeCarriesBorrow` hanya mengakui `Maybe[ref Str]` dan
  `Maybe[Span[T]]`, padahal `Maybe[ref V]` adalah carrier
  borrow untuk semua `V` — `Map.get` mengembalikannya).
  Stamp kandidat integration batch 22 mencatat nol
  sumber untuk call seperti itu, jadi hasilnya terlihat tak
  dikenal dan root owner lama dipertahankan selamanya.

Pasangan berbahaya di basis sudah ditolak `check`
`CAT0202` dan tetap ditolak: rebind default/kandidat-nol
kondisional satu cabang (join dengan `Some(view)` lama),
copy carrier lama yang masih hidup, dan rebind balik ke
`Some(local.span())` sesudah default.

## Perubahan

Tiga perubahan kecil; dataflow MIR tidak berubah:

- Call ber-stamp kandidat (`borrowFromCandidateInputs`)
  yang tidak mencatat satu pun sumber kandidat dan tidak
  membawa sumber eksak turunan/statis kini mencatat
  provenance statis: may-set-nya kosong. Argumen keamanan:
  body aman hanya boleh mengembalikan borrow dari input
  bertipe borrow (receiver/argumen `ref`/`ref mut`/carrier,
  argumen `fn(...)` lewat capture-nya) atau statis/`None`
  — mengembalikan view dari receiver/parameter owned
  (`self.values.span()`, `arena.try_get(id)` atas arena
  owned, `anchor.get().span()` dari parameter owned)
  ditolak sema `CAT0114`, dan borrow tidak bisa disimpan
  di shape/tuple/choice/Vec/Map/Queue/Array (`CAT0114`)
  sehingga tidak ada input owned yang diam-diam membawa
  borrow orang lain; view-shape scoped tidak bisa jadi
  payload carrier (`Maybe[ref[s] Str]` ditolak `CAT0114`)
  dan return `ref` ambigu ditolak satu-sumber. Jadi hasil
  tanpa kandidat hanya mungkin statis/`None` dan tidak
  mengikat owner lokal mana pun; sumber eksak di samping
  stamp tetap mengikat root-nya (tidak dihapus record
  statis ini), dan call tanpa stamp (foreign/builtin tak
  dikenal) tetap konservatif mempertahankan root lama.
- `typeCarriesBorrow` (`types_core.cpp`) mengakui
  `Maybe[ref T]` untuk semua `T`, cermin predikat carrier
  ownership: hasil `Maybe[ref T]` tak terbukti kini kena
  stamp kandidat/derivasi konservatif/ringkasan ekspor
  yang sama seperti `Maybe[Span[T]]`, bukan tak dikenal.
- `Default.default` atas tipe carrier
  (`Maybe[Span[T]]`/`Maybe[Str]`/`Maybe[ref T]`, predikat
  `carrierChoiceType` yang sama dengan rebind payload-less)
  mencatat provenance statis seperti `Str.default()` yang
  sudah ada: default carrier adalah `None` builtin, dan
  orphan rule menolak implementasi `Default` user untuk
  `Maybe[...]` (`CAT0109`), jadi tag ini pada tipe carrier
  tidak pernah default tulisan tangan yang bisa
  mengembalikan borrow.

Tidak ada stamp baru untuk foreign: tidak ada bentuk sah
foreign pengembali/membungkus carrier borrow yang bisa
ditulis hari ini (probe di atas), jadi perilaku konservatif
hasil foreign tak ter-stamp dipin apa adanya, bukan
dikarang. Begitu pula builtin elemen tersimpan: bentuknya
ditolak sema sebelum MIR.

## Bukti

Fixture `revise_borrow_carrier_rebind_default_stamp`
(frontend check + native exact debug dan release,
terdaftar di `run_llvm_direct_tests.py` dan
`run_native_tests.sh`:
default `Maybe[Span]`/`Maybe[Str]`/`Maybe[ref Int32]`,
`make[T: Default]` atas
`Maybe[Span]`/`Maybe[Str]`/`Maybe[ref Int32]`,
rebind kedua cabang default/generik, dan pin stamp eksak
`try_span` + `Some(other.as_str())`; keluaran persis
`4 dog 7 30 fish 8 33 16 dog`) dan empat
`revise_bad_borrow_carrier_rebind_default_*` (kondisional,
copy masih hidup, kondisional generik, rebind balik
`Some(view)`) ditolak `check` `CAT0202`. Unit MIR
`testCarrierRebindCandidateCallFlow` ditambah: call
kandidat nol-input melepas owner lama dan ter-track, call
nol-input tanpa stamp tetap konservatif, sumber eksak di
samping may-set kosong tetap mengikat root-nya, dan
`Default.default` carrier melepas owner lama.

Gate: build produk 0 warning compiler (clang SDK LLVM
23.1.3 + ninja dari `~/workspace/tools`; link di VM ini
perlu `LIBRARY_PATH` ke xml2/zstd dev lokal), frontend
1161 counted cases, `run_mir_check_tests.sh` lolos, ctest
relevan 4/4 (mir-analysis, syntax-form-inventory,
frontend-inventory-audit, diagnostic-quality), unit
mir-analysis lolos termasuk kasus baru, fixture sah exact
debug + release (diff kosong) dan
`run_llvm_direct_tests.py` lolos penuh, empat fixture
berbahaya ditolak `check` `CAT0202`.
`run_native_tests.sh` berhenti di prasyarat sanitizer
runtime yang tidak ada di VM ini sebelum mencapai bagian
fixture ini (bukan kegagalan fixture); entri exact-nya
terdaftar di sana untuk CI. Probe ulang sesudah fix:
bentuk sah di atas lolos `check` dan build debug+release
dengan keluaran persis, pasangan berbahayanya tetap
ditolak `CAT0202`.

## Residual

Hasil call foreign dan builtin lain tanpa stamp tetap tak
dikenal dan konservatif (rebind-nya mempertahankan root
lama) — untuk foreign dan builtin elemen tersimpan tidak
ada bentuk sah yang bisa ditulis hari ini (probe negatif
di atas); bila suatu hari `raw CStr`/payload carrier
borrow diratifikasi, stamp-nya harus dirancang bersama
semantiknya, bukan ditambah diam-diam di sini. Hasil
kandidat yang meminjam statis/global diperlakukan statis
seperti argumen batch integrasi 22 (bukan owner lokal yang
dimutasi). Varian payload-less choice buatan user di luar
`Maybe`/`Result` carrier tetap konservatif seperti
residual sebelumnya.
