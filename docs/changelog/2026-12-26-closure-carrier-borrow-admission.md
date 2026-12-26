# Closure carrier transient, signature owned, Span[fn] writable, static di closure, setter field lewat index — 26 Des 2026

Slice integration batch 29 (basis main `ecb1fe60`, PR #134) menutup
false-reject closure/carrier/borrow dan tiga temuan audit
adversarial P2, tanpa keputusan semantik baru dan tanpa
penyederhanaan bentuk sah menjadi bentuk trivial.

## Closure transient carrier

Probe basis: closure literal immediate/argumen/method dan
closure bernama yang borrow-capture carrier
(`Span`/`Str`/`ref`/`Maybe[Span]`, campuran dua carrier,
mixed borrow) ditolak `CAT0202`/`CAT0201` walau owner baru
dimutasi sesudah call terakhir; bentuk yang sama di field
shape, `Vec[fn]`, payload `Maybe[fn]`, hasil carrier yang
diikat, dan call di satu branch juga false-reject.

Akarnya: token carrier asal adalah satu-satunya guard pada
owner, jadi last-use carrier tidak pernah rilis selama
closure yang men-capture-nya disebut. Perbaikan meng-clone
guard ke ultimate owner saat borrow capture (shared,
nested di bawah token sumber), menandai clone dengan
carrier yang mengadopsi closure (binding, assignment,
kontainer, payload pick/try, item scan), dan merilis clone
transient hanya bila callee terbukti tidak bisa menyimpan
closure dan hasilnya tidak membawa carrier/`fn`. Token
carrier asal rilis di direct last-use-nya; clone menjaga
owner persis selama closure/kontainer/payload hidup.
Payload `Maybe[fn]` bernama kini menamai key scrutinee-nya
sendiri (sebelumnya key sintetis tanpa token, jadi mutasi
owner di branch atau sesudah payload disimpan keluar
lolos `check`).

Pasangan berbahaya tetap ditolak berkode: mutasi sebelum/
di antara call, copy closure masih hidup, mutasi di loop
sebelum call berikutnya, mutasi kondisional sebelum call
sesudah join, store lewat parameter `ref mut`, hasil `Str`
dimutasi sebelum dipakai, payload pick/scan disimpan
keluar lalu owner dimutasi, dan mutasi lewat alias
`ref mut` selagi closure capture carrier hidup
(`CAT0202`/`CAT0201`/`CAT0114`).

Carrier temporer by-value yang sudah exact diperluas
buktinya: `Result[ref T, ArenaError]` dan `Maybe[ref T]`
temporer, carrier argumen kedua, dan carrier argumen
method; alias `ref mut` owner yang sama dalam satu call
tetap `CAT0202`. Sumber kontrak per instansiasi yang sudah
exact (`pair.inner`) tetap; field-disjoint dari
`self.values` belum dibuka (persamaan sumber belum membawa
path field implementasi) dan tetap konservatif, pasangan
berbahayanya tetap `CAT0202`.

## Admission closure

Signature owned/agregat dibuka exact: `fn(String) ->
String`, parameter/return `Vec`/shape/`Maybe[String]`,
field signature, dan generik `maker[String]()`. ABI
closure kini sama dengan `fn` bernama untuk parameter
indirect dan return indirect (slot hasil diteruskan ke
outlined body), jadi drop parameter/return tepat sekali.
Borrow capture borrowed-bits dibuka: `Str`, `ref T`,
`ref mut T` baca-saja, `Maybe[Str]`/`Maybe[Span[T]]`/
`Maybe[ref T]`, `Result[ref T, ArenaError]`, termasuk
capture `ref T` generik. Snapshot pointee/header di slot
environment exact karena guard frontend menahan mutasi
owner selagi closure hidup; menulis lewat borrow capture
tetap ditolak frontend dan admission.

Tetap staged bernama jujur: tangkapan `move` borrowed
storage (environment heap bisa escape owner), borrowed
storage tersembunyi di kontainer owned, signature
borrowed (`fn(Span[T]) -> ...`, `fn() -> Maybe[Str]`),
signature `fn` bersarang, dan tangkapan zero-size.

## Audit P2

- P2-1 writable `Span[fn(...)]`: carrier Fn-deep mengambil
  jalur token kandidat dan reset kind-nya ke shared,
  membuang bukti mutabel yang `Span[String]` pertahankan.
  Token kandidat yang menamai place owner span kini
  memulihkan `ref mut` dari bukti span tunggalnya; guard
  capture owner lain tetap shared dan span shared tidak
  naik kelas. Replace elemen lewat `r.span()`, salinan,
  parameter `ref mut Span[fn]`, dan loop 100x exact;
  push owner di bawah span hidup tetap `CAT0202`, replace
  lewat span shared/plain tetap `CAT0202`/`CAT0112`.
- P2-3 closure capture static Pool `take()`: static tidak
  lagi ditangkap; badan outlined menyebut static modul
  langsung seperti `fn` bernama, jadi `pool.take()` di
  closure mengklaim static sekali dan panggilan kedua
  panic `static value was already taken` (debug dan
  release sama). Binding lokal se-nama static tetap
  tangkapan normal; assignment ke static di closure tetap
  ditolak bernama.
- P2-2 assignment field lewat index: `hs[0].s = ...` dan
  `view[0].s = ...` kini exact (sebelumnya `CAT0112`
  bertutor salah menyuruh `var` padahal owner sudah `var`).
  Mutability sema menelusuri place lewat member/index,
  MIR melower object sebagai place address, admission
  menerima alamat elemen mutabel `Vec`, dan compound
  assignment menghitung ulang place sesudah RHS dengan
  index yang dievaluasi sekali (RHS yang menumbuhkan Vec
  tidak menulis lewat pointer basi). Root `val`/shared/
  Span read-only tetap `CAT0112`/`CAT0202` bertutor benar;
  field bersarang `outer.inner.x = ...` tetap ditolak
  bernama.

## Bukti

Fixture exact debug+release terdaftar di direct suite:
transient carrier, signature owned + binding/field/
monomorph, writable `Span[fn]`, setter field lewat index,
static `take()` di closure, dan carrier temporer yang
diperluas. Bentuk kontainer move-capture dan pick
expression check-exact di frontend suite; pasangan
berbahaya terdaftar sebagai fixture bad berkode; tiga
residual staged terpin sentinel admission dan sweep.
Angka gate mentah dicatat di laporan slice integration batch 29.
