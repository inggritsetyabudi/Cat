# Paritas check/build: signature/tangkapan closure native, gabung teks, pick temporary — 26 Des 2026

Irisan batch integrasi 29 di atas basis `ecb1fe60` (main batch integrasi 28,
PR #134). Probe dulu, lalu fix akar: bentuk teratifikasi yang
lolos `check` tetapi ditolak admission `build` dibuka native
exact; bentuk staged sungguhan ditolak bernama bertutor di
`check`. Tidak ada semantik konkatenasi `Str` baru yang
dikarang, dan keputusan terbuka (CStr, Char, generic `of`,
visibilitas field view, `get_mut(...) = nilai`, Show
Set/Map/Queue, JIT) tidak diputuskan sepihak.

## Signature dan tangkapan closure native

Sebelumnya `fn(A) -> R` hanya admitted untuk parameter
scalar/`Str` dan return scalar/`Str`/`Unit`; signature
owned/agregat/borrowed/fn bersarang lolos `check` lalu
ditolak admission. Akar kedua: ejaan tipe berisi generik
(`fn(Vec[Int32]) -> USize`) gagal parse di admission karena
jalur bracket generik didahulukan.

Sekarang signature admitted tepat bila tiap parameter/return
teresolusi native: owned (`String`, `Vec[T]`), agregat
(shape, `Maybe[T]`, choice, `Array[T, N]`), borrowed
(`ref`/`ref mut`, `Span`, `Str`, return `ref Array`), `Unit`,
fn bersarang, dan instansiasi generik konkret. ABI thunk
closure mencerminkan ABI fn bernama dan diturunkan dari
ejaan `fn(A) -> R` saja, karena call site tidak tahu badan
outlined konkret: return indirect lewat slot hasil pemanggil,
parameter alamat mencapai storage owner (mutasi `ref mut`
terlihat pemanggil), return `ref Array` membawa alamat
owner. Tipe yang tidak teresolusi native (`Float128`, raw)
tetap staged bernama.

Tangkapan admitted bila tipe dalamnya teresolusi native,
termasuk borrowed-storage: `Span`, view `Str`, `ref Str`,
`Maybe[Span[T]]`, carrier `ref T`, agregat berisi borrowed
storage, dan tangkapan zero-size yang benar-benar dipakai
(slot dummy 1 byte). Guard frontend anti-escape/mutasi
owner tetap yang membuktikan keamanannya; bentuk berbahaya
(return/store/mutasi owner) tetap ditolak di `check`.
Mutasi tangkapan `ref mut` untuk Tuple/`Id`/`Range`/`Span`/
`Str` kini melewatkan alamat slot environment, jadi
assignment bertahan antar-panggilan. Closure di field tuple
tetap ditolak `CAT0111` di `check` (field tuple hanya plain
konkret/`Anchor`), dan tangkapan mutasi bersarang (outer
`move` menangkap inner `move` yang memutasi tangkapannya)
exact debug+release.

Salinan closure borrow/static/non-capturing kini exact:
admission ownership-state membawa provenans copyable hanya
untuk identitas yang terbukti berasal dari `Closure.create`
(diteruskan lewat store lokal, join must-analysis AND).
`create_move`, parameter, payload kontainer, dan rebind dari
sumber tak terbukti tetap move; copy lalu pakai original
untuk move-capture tetap ditolak frontend.

`Vec[T].default()` adalah kontainer kosong dan tidak
mengkonstruksi elemen, jadi tidak lagi menuntut `Default`
elemen: `Vec[fn() -> Int32]`, `Vec[Arena[T]]`,
`Vec[Pool[T, N]]` exact, sejajar `Set`/`Map`/`Queue` kosong.
`Array[T, N].default()` elementwise tetap menuntut `Default`
elemen.

## Klaim static Pool lewat tangkapan closure (audit P2-3)

Closure yang menangkap static `Pool` lalu memanggil
`pool.take()` lolos `check` tetapi ditolak admission dengan
hint mustahil untuk static (menyuruh `var` + `move`).
Frontend sudah menolak `take()` pada pool lokal, jadi static
yang teresolusi di admission adalah receiver yang terbukti.
Bentuk ini kini exact: klaim sekali jalan, klaim kedua panic
`static value was already taken; take() may be called only
once`. Salinan bit static di environment tidak di-drop
(static tidak pernah di-drop, dan drop salinan bisa
men-drop payload yang masih dimiliki static).

## Gabung teks: `a + b` bukan konkatenasi

`return a + b` dari fn `-> Str` sebelumnya menghasilkan dua
error: `CAT0101` generik plus `CAT0114` provenans return.
Hasil gabungan adalah storage baru, jadi tidak bisa jadi
view `Str` dari satu dari dua sumber, dan tidak ada
semantik `Str + Str`/`String + String` yang teratifikasi.
Kini tepat satu error akar `CAT0101` yang menutor f-string
`f"{first}{second}"` (mengalokasi `String` owned, deklarasikan
hasil/return `String`), view satu sumber (operand atau
span-nya), dan `view.to_string()` untuk salinan owned satu
view. Operator aritmetika lain pada teks menamai
operator/tipe dan menutor `==`/`!=`, `len()`, f-string.
Pasangan sah exact: return operand, return span, f-string
ke `String`, `to_string()`.

## Helper param-escape

Inventarisasi probe antarprosedur: helper yang menyimpan
parameter closure/carrier (langsung, rekursif, generik,
forwarding generik, mutual recursion, return parameter,
Queue push, Anchor return, `share` rekursif/generik lintas
modul) semuanya sudah ditolak `CAT0202` di `check` oleh
ringkasan param-escape whole-program; pasangan sah
(call-only, rekursif call-only, store hanya di cabang
konstan-mati) exact. Fixture bad rekursif dan pasangan sah
rekursif call-only kini terpin. Store staged lokal
(Maybe/Array/Vec/choice/Result/shape/Arena/Pool/Queue/Set/
Map) juga sudah ditolak di `check` sebelum irisan ini; yang
tersisa memang signature/tangkapan di atas.

## Pick temporary dan `llvm --release` library (audit P2-4, P3)

`pick` atas temporary/proyeksi berpayload owned
(`pick make()`, `pick table.remove(...)`, `pick run()`
Result) ditolak `CAT0201` yang sama di check/validate/build
dengan tutor memindahkan choice ke variabel lokal dulu.
Batas staged ini kini tercatat di lampiran sintaks dan
terpin dua fixture bad; pasangan sah (bind lokal dulu,
scrutinee borrowed `ref payload`) exact.

`claw llvm --release` pada library tanpa `fn main` kini
`CAT0004` (entry wajib), bukan pesan admission menyesatkan.
`claw llvm` polos tetap menginspeksi library tanpa main.

## Gate

- Build produk: rc0, 0 warning (Unix Makefiles, clang++
  SDK LLVM 23.1.3, `-j2`).
- Frontend: `[frontend/pass] 1360 counted cases`.
- CTest subset relevan: 5/5 (`syntax-form-inventory`,
  `frontend-inventory-audit`, `diagnostic-quality`,
  `native-direct-integration`, `native-direct-sweep`).
- Sweep paritas korpus fixture pass-named (check vs build):
  total 1213 berkas, 389 pass-named, 359 both-pass,
  19 check-fail (fixture negatif yang namanya tidak
  mengandung bad/rejected), 11 divergensi check0/build1:
  9 tanpa `fn main` (`CAT0004`, by-design: check library,
  build menuntut entry), 1 `Float128` staged v0.4, 1
  `Array[Int64, 2305843009213693951]` di batas admission.
  Baseline slice: 344 both-pass / 21 divergensi.
- Lampiran sintaks: 193 entri (N=122 C=6 R=63 ?=2), basis
  `ecb1fe60`, checker lolos.
- Fixture signature/tangkapan/gabung-teks exact debug dan
  `--release` di native runner; matriks probe signature
  29 kasus x debug/release exact sesudah koreksi sintaks
  probe sendiri.

## Residual jujur

- 9 divergensi no-main adalah perbedaan check-library vs
  build-entry yang disengaja, bukan lubang paritas bentuk.
- `Float128` tetap staged v0.4 bernama; Array raksasa tetap
  di batas admission bernama.
- Signature/tangkapan bertipe tak teresolusi native tetap
  staged bernama.
- Bukti irisan ini probe + fixture + suite, bukan bukti
  formal; sanitizer khusus fixture signature baru tidak
  dijalankan di irisan ini.
- Indeks `docs/changelog/README.md` tidak diedit tangan
  (digenerate ulang terpisah).
