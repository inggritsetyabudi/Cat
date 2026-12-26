# Closure ref-pointee, provenance generik, field tuple — 26 Des 2026

Irisan batch integrasi 31 closure/provenance residual di atas basis
`305074c7`. Empat butir residual integration batch 30 plus temuan P1
audit adversarial batch integrasi 31; butir provenance `fn` lintas frame tetap keputusan
penulis (bukti + opsi di bawah, tidak dikarang).

## P1: move capture `ref T` berpointee owned double-free

Repro audit: `val v = ref text; val f = move || v.len()` lolos
check/build, run debug mencetak `5/5` lalu abort double-free.
Akar: builder environment meng-strip `ref` dari ejaan tangkapan
sebelum mengklasifikasi slot, sehingga `ref String` menjadi slot
owned `String` — snapshot header pointee ikut di-drop environment
dan owner. Klasifikasi drop kini dari ejaan tangkapan asli:
slot carrier (`ref String`, `ref mut Maybe[String]`,
`Maybe[ref String]`) tidak pernah men-drop pointee; hanya
tangkapan mutated (slot memiliki `T`) dan tangkapan owned biasa
yang men-drop. Flag `mutatedCapture` diteruskan MIR→LIR→outlined
param, dan admission/monomorphize membaca flag itu, bukan awalan
`ref mut` — carrier `ref mut T` baca-saja tidak lagi disangka
slot mutated.

Keluarga exact debug+release
(`revise_closure_ref_owned_pointee_native.cat`): `ref String`
lokal, parameter `ref String`, generik `ref T`, `Maybe[ref
String]`, binding pola `Map.get`, `Pool.try_get`/`try_get_mut`,
item scan, dan bentuk tersimpan `Vec[fn]`/`Maybe[fn]`/field/
`Queue[fn]` yang menjaga owner sampai kontainer drop, sesudahnya
owner bebas berubah.

Guard store pick: `releaseBorrowToken` melepas token leksikal
(`borrowId != 0`) persis per id; sebelumnya equality yang
mengabaikan id bisa menghapus clone guard closure tersimpan
saat binding pick keluar scope. Simpan closure tangkapan
`Map.get` lalu `insert`, dan tangkapan `try_get_mut` lalu
`pool.reset()`, kini `CAT0202` di check
(`revise_bad_borrow_closure_pick_store_mutate.cat`,
`revise_bad_borrow_closure_pool_store_reset.cat`).

Temuan 6: assign lewat tangkapan carrier `ref mut` di dalam
closure (`cell = None`) tidak bisa mencapai owner — slot
environment snapshot bit pointee. Ditolak `CAT0114` di check
bertutor (assign di luar, tangkap owning value, atau return
nilai baru), bukan lagi penolakan admission build
`ref mut ref mut Maybe[String]`. Metode mutasi pada tangkapan
carrier sama `CAT0114`; membaca carrier tetap sah.

## Capture generik/view-shape forward helper

False-accept view-shape ditutup: tangkapan `move` tipe yang
membawa borrow (`Parser[borrow]`) kini mentransfer guard token
owner — mutasi owner selagi closure hidup `CAT0201`, termasuk
sesudah store ke kontainer luar scope. Literal view-shape
meminjam union owner field pembawa borrow-nya. Forward generik
`T = Str` dan view-shape ke helper penyimpan tetap `CAT0202`
terpin fixture; forward call-only dan tangkapan owned tetap
exact.

## Return carrier generik exact

Return yang hanya mungkin membawa borrow (`T`, `Maybe[T]`)
mencatat persamaan provenance yang sama dengan carrier pasti:
`first[T](left, _) -> T { return left }` membuktikan sumber
{0} persis — mutasi non-sumber sah exact (langsung, terbungkus
`Some(left)`, dan forward lewat helper generik), mutasi sumber
tetap `CAT0201`. Ringkasan konservatif tidak di-seed untuk
return may-carry (itu menjaga instansiasi owned seperti
`collect("a".to_string(), ...) -> Set[String]` tetap bebas);
persamaan terbukti yang mempersempit, dan term call tanpa
ringkasan tetap menyebut identitas callee dengan fallback
konservatif semua input may-carry.
`revise_borrow_generic_return_exact_native.cat` exact
debug+release.

## Field tuple closure owned

Closure owned (`move`-capture) sebagai field tuple native
exact: fat pointer, environment drop tepat sekali bersama
tuple, tangkapan mutasi persisten, return tuple closure dan
destructure exact debug+release
(`revise_closure_tuple_field_native.cat`). Batas bernama tetap:
closure borrow-capture di tuple `CAT0111`, move-out lewat
proyeksi `pair.0` `CAT0201` (destructure), tuple closure
disematkan ke tipe lain `CAT0113`, field owned lain tetap
aturan field plain `CAT0111`. Lampiran: entri ini R→N
(kelompok 8), total 124N/6C/63R/2? dari 195.

## Residual: provenance `fn` lintas frame (keputusan desain teratifikasi)

Bukti: closure tangkapan carrier parameter sah lokal exact
(simpan `Vec[fn]` lokal, call, owner berubah sesudahnya),
tetapi return closure itu dari fn ditolak `CAT0202` — tipe
`fn() -> Int32` tidak membawa provenance, jadi caller tidak
bisa menjaga owner parameter sumber. Menyatakan return itu
sah butuh keputusan semantik material. Opsi:

1. Tetap tolak return closure carrier `CAT0202`, tutor tangkap
   owning value (`move` nilai owned/`to_string()`) — tanpa
   perubahan permukaan; bentuk sah yang ada sudah exact.
2. Tipe fungsi ter-scope/provenance eksplisit di permukaan
   (ejaan pilihan desain teratifikasi) — caller menjaga owner sampai
   last-use closure; biaya sintaks baru di tipe `fn`.
3. Provenance implisit dari parameter sumber pada signature
   return — tanpa ejaan baru, tetapi hubungan return↔parameter
   tidak terlihat di permukaan (melawan bentuk menunjukkan
   efeknya).
4. Clone/owned capture eksplisit sebagai satu-satunya jalan
   return — sama dengan opsi 1 sebagai kebijakan, didokumentasikan
   sebagai bentuk kanonik.

Belum diratifikasi; irisan ini tidak mengimplementasikan satu pun.
