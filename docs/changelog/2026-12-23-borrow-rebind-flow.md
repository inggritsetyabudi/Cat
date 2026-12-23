# Rebind carrier di semua jalur membunuh borrow lama (23 Des 2026)

False-reject residual sesudah slice reassign-kill 22 Des:
rebind di kedua cabang `if`/`else` tetap ditolak konservatif
`CAT0202`, padahal tak ada jalur yang membaca view lama
sesudah `push`:

```cat
var view: Span[Int32] = data.span()
println(view[0])
data.push(4)
if data[0] == 1 {
    view = data.span()
} else {
    view = data.span()
}
println(view[3])
```

Probe bentuk sekelas (binary basis `01bbd87`, ownership sama
dengan parent-nya) menunjukkan pola yang sama ditolak:
`ref` skalar kedua cabang, satu cabang rebind + cabang lain
`return`, satu cabang rebind + cabang lain carrier mati,
semua cabang `pick` rebind (statement dan ekspresi), `if`
ekspresi kedua cabang, rebind di badan loop/scan dengan
carrier mati sesudahnya, loop tak-kondisional dan scan
`Array` dengan bacaan sesudahnya, carrier lokal loop,
bentuk swapped-branch (mutasi dan bacaan terakhir di cabang
berlainan), dan operand kanan `true and ...` yang selalu
dievaluasi. Mutasi di dalam cabang sebelum rebind cabang
itu sendiri sudah lolos sebelumnya.

## Yang berubah

- `compiler/claw_ownership/ownership_liveness.cpp`: walker
  kini mencatat event use/kill per nama, event exit
  (`return`/`stop`/`skip`), dan konteks terstruktur tiap
  event — cabang `if`/`pick` (statement dan ekspresi, cabang
  `else` yang hilang tercatat sebagai cabang kosong), badan
  loop/scan (kondisional, tak-kondisional, `loop false`,
  scan `Array` selalu masuk), blok fail `try`, operand kanan
  short-circuit `and`/`or` (literal kiri menentukan selalu/
  tak pernah dievaluasi), dan closure. Release sebelum
  statement adalah bukti may-live terstruktur atas event
  itu: mulai dari borrow lama hidup di statement, adakah
  jalur yang membaca carrier lagi tanpa melewati kill
  binding yang persis sama? Grup cabang mengevaluasi semua
  cabang (kondisi `if` literal hanya cabang yang bisa
  jalan, batas yang sama dengan definite assignment; `pick`
  exhaustive). Badan loop/scan dievaluasi sekali dengan
  borrow hidup — bit may-live tak bisa tumbuh melewati
  hidup, jadi iterasi berikutnya tercakup; loop kondisional
  atau scan yang mungkin kosong menjaga borrow tetap hidup
  sesudahnya, loop tak-kondisional hanya keluar lewat
  `stop`/`return`. Exit dilacak sampai menyeberangi repeat
  tujuannya, jadi cabang return/stop tanpa rebind tak
  menjaga borrow di join, tapi jalur stop yang masih
  memegang view lama menjaganya sesudah loop. Definisi
  binding carrier adalah kill binding itu (carrier lokal
  loop lahir ulang tiap iterasi); define/rebind nama sama
  yang di-shadow kuncinya beda dan tak membunuh carrier
  luar. Bacaan di sisi kanan rebind tercatat sebelum kill,
  dan write-through `ref mut` skalar tetap bacaan, bukan
  kill. Token borrow kini membawa kunci binding carrier
  yang mengakuisisinya: join cabang/loop bisa membawa token
  aktif melewati titik token leksikal carrier hilang di
  merge atau diganti token jalur lain (mis. rebind
  kondisional ke owner lain, lalu push + rebind kedua
  cabang; atau carrier lokal loop di iterasi berikutnya),
  dan release menemukan token persis carrier itu tanpa
  menyentuh token alias yang setara.
- Lampiran sintaks: baris rebind semua jalur N baru,
  swapped-branch keluar dari residual R, hitungan
  103/9/68/2 dari 182 entri.

## Guard yang tetap menolak

Fixture negatif baru memin: bacaan cabang sebelum
rebind-nya, RHS cabang membaca view lama, closure menangkap
carrier walau kedua cabang rebind, cabang `pick` yang
melewatkan rebind, bacaan swapped-branch sesudah join,
bacaan loop sebelum rebind, alias hidup walau kedua cabang
rebind, loop kondisional dengan bacaan sesudahnya (nol
iterasi mungkin), cabang non-rebind membaca view lama
sebelum `return`, rebind di operand kanan `and` yang
mungkin tak dievaluasi, dan alias hidup pada carrier yang
tokennya hilang di merge. Guard lama tetap: rebind
kondisional satu cabang lalu pakai, carrier luar loop,
token warisan pick/try, shadowed rebind. Residual jujur:
carrier disebut closure, carrier didefinisikan di luar
loop/scan tempat release diminta, dan shadowed carrier. `loop false` dengan
bacaan view lama di badannya kini lolos check borrow tapi
tetap warning dead-code `CAT0301` (error di release), jadi
bentuk itu tidak masuk fixture exact.

## Bukti

Fixture positif `revise_borrow_rebind_flow.cat` (kedua
cabang Span/`ref`, cabang bersarang, cabang return/mati,
`pick` statement+ekspresi, `if` ekspresi, `if true`,
swapped-branch, `true and ...`) dan
`revise_borrow_rebind_loop_flow.cat` (loop kondisional
carrier mati sesudahnya, loop tak-kondisional, cabang
stop, scan Vec/Array, carrier lokal loop) lolos check dan
jalan exact di backend default debug dan release
(`borrow-rebind-flow`, `borrow-rebind-loop-flow` di suite
direct). Ledger G2 tidak dipromosikan: ini slice teruji
berikutnya dari `G2-PRD-9-DATAFLOW`/`G2-PLAN-M07` yang tetap
`[diputuskan]`, bukan checker dataflow CFG yang selesai;
gate MIR tetap gerbang kedua.

Gate lokal (Linux x86_64, LLVM SDK 23.1.3, clang SDK karena
drift apt clang di VM): build produk rc=0 tanpa warning;
frontend 938 counted cases (925 basis + 2 positif + 11
guard); ctest produk 12/12; doc tests rc=0 (lampiran
182 entri N=103/C=9/R=68/?=2); `mir-check` kedua fixture
positif definite=0.
