# Fungsi generik, implements generik, Show/Default/@derive, Send/Sync — 19 Des 2026

Irisan frontend-first keputusan desain final teratifikasi 19 Des 2026 poin 1–3
(PRD §22), di atas `23bf8e4`. Label: **G2-PRD-22-GENERIC-FN**,
**G2-PRD-22-GENERIC-IMPLEMENTS**, **G2-PRD-22-BUILTIN-CONTRACTS**
[diterima compiler] untuk irisan frontend; lowering native masih
staged. Dikerjakan lokal; saat catatan ditulis belum di-push.

## Yang berubah

- **Fungsi generik (poin 1).** `fn show_it[T](value: ref T) -> String
  with T: Show { ... }`: parameter tipe kurung siku sesudah nama,
  klausa bound `with` sesudah parameter (sesudah tipe return bila
  ada). Badan dicek terhadap bound saat definisi — parameter generik
  hanya menawarkan metode/operator yang dideklarasikan bound-nya;
  akses field dan metode di luar bound adalah error tutor. Argumen
  tipe disimpulkan dari argumen dan tipe return yang diharapkan,
  atau ditulis eksplisit `show_it[Int32](n)`; konflik dan kegagalan
  inferensi ditolak bernama. Ejaan lama `[T with Show]` ditolak
  dengan petunjuk bentuk baru. Instansiasi per panggilan dicatat dan
  dilacak HIR/MIR/LIR (`Generic.call`); monomorphization adalah
  semantiknya, tanpa dispatch dinamis dan tanpa specialization.
  Metode generik sendiri ditolak bernama (parameter tipe di blok
  `implements` atau fungsi top-level); `main` generik ditolak.
- **Implements generik + orphan (poin 2).** Pin ejaan: `with` pertama
  menamai kontrak, `with` kedua klausa bound —
  `implements Box[T] with Show with T: Show { ... }`; blok inherent
  generik `implements Box[T] with T: Show { ... }`; target konkret
  `implements Box[Int32] with Show { ... }` juga sah. Orphan rule:
  implementasi sah hanya bila tipe atau kontrak didefinisikan di
  paket ini (tipe bawaan + kontrak lokal sah, tipe lokal + kontrak
  bawaan sah, asing + asing ditolak dengan hint shape pembungkus).
  Overlap pasangan (tipe, kontrak) ditolak saat definisi, termasuk
  generik melawan konkret dan derive melawan manual; tidak ada
  specialization.
- **Show/Default/@derive (poin 3).** Kontrak bawaan stdlib:
  `Show` = `fn show(self: ref) -> String`, `Default` =
  `fn default() -> Self` dipanggil `Type.default()` (termasuk
  `Box[Int32].default()` dan `T.default()` dengan bound `T: Default`).
  `@derive(Show, Default)` pada shape/choice memeriksa semua
  field/payload; derive generik kondisional pada parameter yang
  muncul di field/payload. Derive kontrak user, `@derive(Send/Sync)`,
  derive pada view shape, dan deklarasi ulang
  `Show`/`Default`/`Send`/`Sync` ditolak bernama.
- **Send/Sync otomatis (poin 3).** Diturunkan dari isi tipe, tidak
  pernah ditulis manual (`implements X with Send` ditolak bernama).
  `Id[T]` tanpa syarat; `Arena[T]`/`Pool[T, N]` mengikuti `T`;
  shape/choice/tuple/container mengikuti isi/elemen/payload.
  Fakta `send=`/`sync=` (termasuk bentuk kondisional `if T: Send`)
  dilacak HIR/MIR/LIR. Runtime threading tetap sesudah v1.
- **Pelacakan dan admission.** HIR mencetak parameter tipe, bound,
  implements/contract, `@derive(...)`, fakta derive/Send/Sync, dan
  instansiasi panggilan. MIR/LIR membawa template, bound, kontrak,
  fakta, argumen tipe instansiasi, dan tag `Generic.call`,
  `Generic.method`, `Show.show`, `Default.default`. Admission direct
  dan backend legacy menolak bernama: fungsi template generik,
  panggilan/metode generik, dan `Show`/`Default` bawaan/derive —
  lowering-nya staged, bukan setengah jalan diam-diam. Metode
  kontrak tulisan tangan pada tipe konkret tetap lowering biasa.

## Pin implementasi (belum ratifikasi desain eksplisit)

- Ejaan implements dua `with` di atas (PRD §22 poin 2 memang meminta
  ejaan dipin sebelum parser; pin ini yang dipilih).
- Signature `show`/`default` dan daftar bawaan `Show`/`Default`:
  skalar Bool/Char/integer/float/USize/Unit/ArenaError, `String`,
  `Str` keduanya; `Vec`/`Set`/`Queue`/`Map`/`Array`/tuple mengikuti
  elemen; `Maybe[T]` Default selalu dan Show bila `T: Show`;
  `Result[T, E]` Show bila keduanya Show, tanpa Default;
  `Span[T]`/`Range[T]` Show bila elemen Show, tanpa Default;
  `Id[T]`/`Arena[T]`/`Pool[T, N]`/`Anchor[T]` tanpa Show/Default
  bawaan (handle `Id` opaque, PRD §21).
- Aturan Send/Sync borrow/raw: `ref T` dan `Span[T]` mengikuti
  `Sync` referent/elemen; `ref mut T` Send bila `T: Send`, tidak
  Sync; `RawPtr`/`RawMut`/`Addr`/`Fn` tidak Send/Sync; parameter
  generik hanya Send/Sync bila bound menyatakannya.
- Beberapa bound ditulis koma dan parameter boleh diulang
  (`with T: Show, T: Default`); tidak ada ejaan `T: Show + Default`.

## Celah jujur

- Lowering native monomorphization generik dan `Show`/`Default`
  bawaan/derive belum ada; ditolak bernama di admission (dipin di
  default-matrix gate).
- Metode generik (`fn m[T](...)` di dalam implements/contract)
  belum didukung, ditolak bernama.
- Implementasi kontrak manual lintas modul/paket belum diekspor;
  tipe/kontrak imported diperlakukan asing untuk orphan rule.
  `share fn` generik dan `@derive` pada shape/choice shared sudah
  menyeberang modul.
- Runtime threading sesudah v1; yang dicek sekarang fakta bound.

## Gate

- Build product Release (clang 18.1.3 `/usr/bin`, LLVM SDK 23.1.3):
  0 warning. Build no-LLVM Release (`CLAW_WITHOUT_LLVM=ON`, clang
  18.1.3): 0 warning.
- Frontend tests (`CLAW_EXE=build-product/claw`): 638 counted cases
  lulus, termasuk 36 kasus baru `generic_contracts/` (6 positif,
  25 negatif, 5 assertion HIR/MIR/LIR).
- `ctest` product: 11/11 lulus (termasuk default-matrix dengan pin
  penolakan admission generik/derive/builtin). `ctest` no-LLVM:
  3/3 lulus.
- Catatan lingkungan: VM restart dua kali di tengah gate menghapus
  toolchain apt; build dilanjutkan sesudah restore (clang 18.1.3 +
  ninja) dan angka di atas dari log build resmi tersebut.
