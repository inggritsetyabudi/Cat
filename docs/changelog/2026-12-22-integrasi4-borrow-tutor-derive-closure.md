# Integrasi 4 irisan: borrow last-use, tutor, derive Default, closure owned (22 Des 2026)

Empat slice paralel digabung ke basis main `e0976aa` (basis lokal
ekuivalen `cff0d22`) sebagai empat commit berurutan, tanpa sintaks
baru di luar yang masing-masing irisan putuskan:

- **Dataflow borrow** (`3f016f4`): borrow leksikal berakhir di
  pemakaian terakhir carrier-nya, bukan di akhir scope; mutasi
  owner, borrow kedua, atau `Vec.push` sesudah view terakhir
  dibaca kini lolos check dan jalan. Carrier yang disebut di
  closure, carrier luar loop/scan, dan token warisan pick/try
  tidak pernah lepas dini.
- **Tutor share/import/qualified/generic** (`a34cbf6`): pesan
  penolakan membedakan sebab (privat, tidak ada, beda kapital,
  `static`, re-export), qualified type ditolak bernama dengan
  tutor impor per nama, dan konstruktor generik menamai jalan
  konstruktor konkret yang jalan hari ini. Semantik tidak berubah.
- **`@derive(Default)` + container Default native** (`be7ba7c`,
  basis tua `47f3112` di-cherry-pick): `Type.default()` membangun
  shape `@derive(Default)` per field (termasuk shape generik pada
  argumen konkret) plus `Vec` kosong, `Array` per elemen, dan
  `None` `Maybe` di backend default. Derived `Show`, derived
  choice `Default`, `T.default()` generik, dan field
  hand-written `Default` tetap ditolak bernama. Ledger G2 naik
  satu baris `G2-DERIVE-DEFAULT-NATIVE`: 501 ID, 86
  [diterima compiler], 291 [diputuskan], 124 [diusulkan].
- **Closure owned/aggregate `move` captures native** (`552b0a2`,
  2 fixture penolakan dihapus): tangkapan `move` owned/agregat
  (`String`, shape owned, `Array`/`Vec` owned, `Anchor`/`Arena`/
  `Pool`, closure lain) jalan di backend default, drop tepat
  sekali urutan terbalik, mutasi tangkapan move persisten lewat
  slot environment. Borrow capture nilai owned tetap ditolak
  bernama (tipe `fn(A) -> R` belum membedakan borrow dari move);
  mutasi borrow capture lewat field/method/`ref mut` lend kini
  error frontend.

Konflik integrasi hanya di dokumen dan runner bersama
(`STATUS.md`, `TESTING.md`, `run_default_matrix_tests.py`):
baris/kalimat tiap irisan digabung, dan hitungan matrix dihitung
ulang dari runner gabungan, bukan dijumlah dari klaim irisan.

Gate lokal gabungan (Linux x86_64, LLVM SDK 23.1.3, clang 18):
build product dan no-LLVM rc=0 tanpa warning; frontend 909
counted cases (881 basis + 4 borrow + 21 tutor + 3 closure);
ctest product 12/12; ctest no-LLVM 4/4; `run_all_tests.sh`
lulus penuh; default matrix 28 rows, 102 no-flag exact runs,
18 defect traps, 34 pinned rejections, 21 target-sanitizer
runs, spy log kosong. Build sanitizer compiler (ASan/UBSan/LSan)
tidak dijalankan lokal; itu bukti job CI sanitizer.
