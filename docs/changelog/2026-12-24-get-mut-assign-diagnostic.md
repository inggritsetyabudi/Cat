# Diagnostik assignment lewat `get_mut(...)` — 24 Des 2026

Di atas `81ed9e9` (main, PR #123). Residual yang ditangani:
`get_mut(...) = nilai` untuk payload skalar masih
`CAT0112 Unsupported assignment target` tanpa tutor.

## Status ratifikasi (dicek dulu, tidak dikarang)

Assignment langsung ke hasil `get_mut(...)` **belum teratifikasi**
sebagai semantik bahasa:

- `spec/semantics/README.md` bagian "Konflik terbuka" butir 3:
  bentuk field `pool.get_mut(id).value = ...` jalan dan terpin,
  tetapi "aturan umum assignment lewat hasil `get_mut` di luar
  bentuk itu belum dinyatakan normatif di PRD bagian 22".
- PRD §21/§22 butir 14 hanya menetapkan `get_mut` mengembalikan
  borrow `ref mut T` (dan `try_get_mut` mengembalikan
  `Result[ref mut T, ArenaError]`); tidak ada aturan assignment ke
  hasil panggilan itu. `spec/memory_model/arena.md` sama.
- Inventaris F-STMT-07: target assignment adalah ident/field/index.

Jadi irisan ini **tidak** mengimplementasikan semantik baru.
Penolakannya dipertahankan; yang diperbaiki hanya diagnostiknya.

## Probe sebelum

`check`, `build`, dan `build --release` konsisten menolak
(paritas penuh), tetapi semuanya dengan pesan telanjang yang sama
tanpa help, untuk: Arena/Pool skalar `=`, compound `+=`, `Bool`,
payload shape, payload `String`, `get(...) = nilai`,
`try_get_mut(...) = nilai`, tipe RHS salah, dan RHS yang membaca
arena yang sama. Dua inkonsistensi tutor terbukti:

- `arena.get(id).value = 5` (owner sudah `var`) ditutor "declare
  the owner with `var` instead of `val`" — arah yang salah; sebab
  sebenarnya view `get` read-only.
- `arena.try_get_mut(id).value = 5` menghasilkan dua error
  (`CAT0103` Result tidak punya field + `CAT0112` generik yang
  sama salah arahnya).

Bentuk sah yang sudah jalan native debug+release dan menjadi
basis tutor: carrier ter-bind (`val cell = arena.get_mut(id)`,
lalu `cell = nilai` / `cell += nilai`, termasuk carrier `Ok` dari
`try_get_mut`, Arena dan Pool), store field
`arena.get_mut(id).value = 5` (dan compound), dan store index
`arena.get_mut(id)[0] = 5` untuk payload `Array`. Sebaliknya
mengganti payload utuh lewat carrier ter-bind untuk shape/`String`
tetap ditolak, jadi tutor tidak boleh menyarankan bentuk itu.

## Yang berubah

Satu tempat: `compiler/claw_semantic/type_checking/sema/sema_statements.cpp`.

- Target `get_mut(...)`/`get(...)`/`try_get_mut(...)`/`try_get(...)`
  atas Arena/Pool ditolak `CAT0112` dengan sebab yang benar
  (hasil panggilan bukan target; `get` read-only; `try_*`
  mengembalikan `Result[... , ArenaError]`, bukan payload) dan
  tutor sesuai payload: skalar → bind carrier lalu tulis
  melaluinya (compound memakai operator yang ditulis); shape →
  store field; `Array` → store elemen; payload lain → bind dan
  mutasi payload melaluinya, dengan pernyataan jujur bahwa
  penggantian payload utuh tidak didukung. Bentuk `try_*` ditutor
  `pick ... { Ok(cell) { ... } Fail(_) { ... } }`.
- Store field lewat `get(...)`/`try_get(...)`/`try_get_mut(...)`
  ditolak `CAT0112` dengan sebab dan tutor yang sama benarnya
  (`get_mut(id).field = value` / `pick`), bukan lagi saran
  `var` vs `val`.
- Target hasil panggilan lain: `Cannot assign to a call result`
  bertutor ident `var`/field/index; target tak didukung lain
  mempertahankan pesan lama ditambah tutor yang sama.
- Fixture: lima negatif baru di `arena_final/`
  (`revise_bad_arena_get_mut_scalar_assign`,
  `revise_bad_pool_get_mut_scalar_compound_assign`,
  `revise_bad_arena_try_get_mut_scalar_assign`,
  `revise_bad_arena_get_mut_shape_assign`,
  `revise_bad_arena_get_field_assign`) terdaftar di frontend
  runner; satu fixture native positif
  `revise_arena_pool_scalar_carrier.cat` memin bentuk sah yang
  ditutor (Arena+Pool, `get_mut`+`try_get_mut`, `=`+`+=`, stdout
  exact debug+release) di `run_llvm_direct_tests.py`.
- `spec/semantics/README.md` konflik 3 dan inventaris F-STMT-07
  disamakan dengan keadaan diagnostik ini, tanpa
  menggeneralisasi semantiknya.

Sisa jujur: `arena.try_get_mut(id).value = 5` masih memunculkan
`CAT0103` dari analisis target sebelum `CAT0112` bertutornya;
keduanya benar, tetapi dua error untuk satu kesalahan.
Penggantian payload utuh (shape/`String`/owned) tetap tidak ada
bentuk sahnya hari ini, lewat carrier ter-bind sekalipun.

## Keputusan desain yang masih terbuka

Apakah assignment langsung ke hasil `get_mut(...)` menjadi place
yang sah? Pilihan:

1. **Place umum `ref mut`**: hasil `get_mut(...)` adalah place;
   `=`, compound, dan penggantian payload utuh sah, dengan drop
   payload lama tepat sekali untuk payload owned dan aturan
   urutan evaluasi RHS yang meminjam arena yang sama.
2. **Skalar saja**: cermin persis carrier ter-bind hari ini
   (numerik/`Bool`/`Char`, `=` dan compound); payload utuh
   non-skalar tetap ditolak bertutor field/index.
3. **Tetap ditolak**: bind carrier adalah satu-satunya cara;
   keadaan sesudah irisan ini adalah bentuk finalnya.

Rekomendasi: pilihan 2 sebagai irisan pertama bila diputuskan kemudian
bentuk langsungnya, karena menutup asimetri yang terasa (field
sah, skalar tidak) tanpa semantik drop baru; pilihan 1 hanya
dengan keputusan drop/urutan evaluasi yang eksplisit. Dinilai
bertiga: Fast — ketiganya tanpa biaya runtime tambahan (alamat
slot yang sama, cek `id` sekali untuk compound); Safe — pilihan
2 tidak menambah permukaan drop/borrow baru, pilihan 1 menambah
keduanya dan wajib bukti drop-tepat-sekali; Simple — pilihan 1
paling seragam sebagai aturan place, pilihan 2 seragam dengan
carrier ter-bind yang sudah ada, pilihan 3 satu cara tetapi
memaksa binding + scope sempit hanya untuk melepas borrow.

## Gate lokal

Toolchain drift: `libzstd.a` sistem hilang (hanya `.so.1`) dan
clang apt hilang; build produk memakai clang SDK LLVM 23.1.3 +
ninja portabel, symlink lokal `libzstd.a -> libzstd.so.1` di
`/tmp` yang ditunjuk dari `build.ninja` (di luar repo), dan SDK
di `PATH` untuk suite yang memanggil `clang++`.

- Build produk rc=0, tanpa warning pada rebuild irisan ini.
- Frontend `[frontend/pass] 1062 counted cases` (termasuk lima
  fixture negatif baru).
- `run_all_tests.sh` rc=0: "All C@ test suites passed
  successfully!" (percobaan pertama berhenti di suite Windows
  argv karena `clang++` apt hilang; diulang dengan clang SDK di
  `PATH` dan hijau penuh).
- `ctest` produk 15/15 (518,92 dtk), termasuk
  `native-direct-integration` yang menjalankan fixture carrier
  baru debug+release, `diagnostic-quality`, dan
  `property-fuzz-gate`.
- Probe sesudah: seluruh varian direct tetap ditolak `CAT0112`
  identik di `check`/`build`/`build --release` kini dengan help
  tutor; field/index/carrier ter-bind tetap jalan native
  debug+release dengan stdout exact yang sama seperti sebelum.
