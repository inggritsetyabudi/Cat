# Rebind carrier membunuh borrow lama (22 Des 2026)

False-reject terbukti sesudah slice last-use release: carrier
yang dibaca, owner-nya di-`push`, lalu carrier di-reassign
tetap ditolak `CAT0202`, padahal pemakaian sesudah reassign
membaca view baru, bukan view lama:

```cat
var view: Span[Int32] = data.span()
println(view[0])
data.push(4)
view = data.span()
println(view[3])
```

Liveness checker AST hanya mencatat pemakaian terakhir per
nama, jadi `println(view[3])` sesudah reassign ikut menjaga
borrow lama tetap hidup melewati `push`. Pola skalar `ref`
yang sama (`x = 2` sebelum `r = ref x`) juga ditolak
`CAT0201` di check, dan sesudah check diperbaiki gate MIR
menolaknya sebagai internal error karena liveness MIR juga
belum memperlakukan store rebind sebagai kill.

## Yang berubah

- `compiler/claw_ownership/ownership_liveness.cpp`: walker
  mencatat urutan event per nama — pemakaian dan kill rebind
  carrier (`view = data.span()`), dengan konteks
  kondisional/pengulangan yang melingkupinya (cabang
  `if`/`pick`/`try`, badan `loop`/`scan`, closure; blok biasa
  dan `scope` transparan). Borrow lepas sebelum statement
  yang konflik bila event berikutnya adalah kill binding yang
  persis sama (kunci binding, jadi rebind nama sama yang
  di-shadow tidak membunuh carrier luar) dalam konteks yang
  persis sama, tanpa pemakaian di antaranya. Pemakaian di
  sisi kanan rebind dicatat sebelum kill, jadi `view = view`
  sesudah `push` tetap konflik. Write-through `ref mut`
  skalar (`cell = 5`) adalah pemakaian, bukan kill, sama
  seperti di `ownership_statements.cpp`.
- `compiler/claw_ir/mir/analysis/borrow_check/`: liveness
  mundur MIR memperlakukan `Define` (termasuk store rebind
  carrier) sebagai kill, dengan event intra-instruksi
  dibalik agar pemakaian sisi kanan tetap hidup sebelum
  store; write-through adalah event mutasi dan menjaga
  carrier tetap hidup. Redefine carrier bukan lagi destroy
  owner — event borrow di sebelahnya yang membawa konflik
  dengan borrow lain yang masih hidup. Unit test MIR baru
  (`testBorrowRebindKill`) memin rebind lolos, rebind
  kondisional konflik, dan write-through tidak membunuh;
  file test MIR dipecah (`mir_borrow_analysis_tests.cpp` +
  helper bersama) agar tetap di bawah batas modular.
- Wording tutor literal generik: baris pertama tidak lagi
  menyuruh `Box[SomeType]` yang bertabrakan dengan help-nya
  sendiri. Tiga sebab kini masing-masing bernama di baris
  pertama selaras help: type arguments di literal
  (`Box[Int32]`), konstruksi di dalam fungsi/`implements`
  generik, dan tidak ada tipe konkret untuk type arguments.
  Pin fixture diperbarui dan headline ketiga sebab dipin.

## Guard yang tetap menolak

Fixture negatif baru memin: view lama dibaca sesudah `push`
sebelum rebind, rebind kondisional (branch join), carrier
luar loop di-rebind di dalam loop, carrier yang disebut
closure, borrow `pick` yang masih hidup, token warisan
`try`, alias view yang masih hidup, rebind nama sama yang
di-shadow, dan rebind yang sisi kanannya membaca view lama.
Rebind di kedua cabang juga tetap ditolak konservatif
(checker AST belum membuktikan kill di semua jalur; gate MIR
yang berbasis CFG sebenarnya menerimanya).

## Bukti

Fixture positif `revise_borrow_reassign_kill.cat` (Span
`push`+rebind, ganti owner, `ref` skalar, `push` di cabang
lalu rebind sesudahnya, carrier lokal loop) lolos check dan
jalan exact di backend default debug dan release
(`borrow-reassign-kill` di suite direct), `mir-check`
definite=0. Ledger G2 tidak dipromosikan: ini satu slice
teruji dari `G2-PRD-9-DATAFLOW`/`G2-PLAN-M07` yang tetap
`[diputuskan]`, bukan checker dataflow CFG yang selesai.

Gate lokal (Linux x86_64, LLVM SDK 23.1.3, clang SDK karena
drift apt clang di VM): build produk rc=0 tanpa warning;
frontend 922 counted cases (909 basis + 1 positif + 9 guard
+ 3 pin headline generik); ctest produk 12/12.
