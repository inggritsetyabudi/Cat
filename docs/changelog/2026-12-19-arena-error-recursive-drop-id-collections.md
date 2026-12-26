# ArenaError cases, recursive arena drop, Id[T] in collections — 19 Desember 2026 (lokal)

Tiga celah Arena final ditutup dalam satu irisan. Kontrak normatif:
`spec/memory_model/arena.md` (diperbarui), keputusan PRD §21.

## ArenaError bisa didiskriminasi

Spec menyebut sebab kegagalan `try_get`/`try_get_mut`
(`StaleId`/`ForeignId`/`OutOfBounds`) tetapi tidak menetapkan sintaks
permukaan untuk membedakannya, dan compiler memang belum bisa:
`ArenaError` adalah tipe plain buram tanpa `ChoiceInfo`, jadi
`pick error { StaleId { ... } }` ditolak. Sekarang `ArenaError` adalah
`choice` bawaan tanpa payload dengan tepat tiga kasus itu, di-inject
seperti `Maybe`/`Result`, dan satu-satunya cara mendiskriminasi sebab
adalah `pick` biasa — langsung pada nilai `ArenaError`, sebagai pola
bersarang `Fail(StaleId)`, atau sesudah diteruskan ke fungsi
berparameter `ArenaError`. `pick` wajib exhaustive (kasus hilang
disebut), varian tak dikenal ditolak, nama tidak bisa dideklarasikan
ulang. Nilai kasus boleh dikonstruksi dengan tipe yang diharapkan
(`val e: ArenaError = StaleId`), sama seperti `None`; ia nilai polos
biasa, bukan handle.

Jujur soal `OutOfBounds`: pemeriksaan berjalan tag → generasi →
batas, jadi sebab itu tidak terjangkau lewat permukaan aman (tag dan
generasi cocok berarti slot diterbitkan arena ini sejak `reset`
terakhir; sesudah `reset` sebabnya `StaleId`). Kasusnya tetap ada
agar `pick` exhaustive menyebut semua sebab kontraktual, dan
pemeriksaan batas tetap jalan di semua profil. Tidak ada cara yang
dikarang untuk memicunya.

## Drop rekursif Arena[Node]

Kedua backend sebelumnya melempar error backend untuk payload yang
mengandung arena setipenya (`shape Node { text: String, children:
Arena[Node] }`): ekspansi drop inline menemui siklus dan menyerah.
Sekarang glue drop `Arena[T]` dan `Anchor[T]` adalah fungsi outlined
per tipe payload di kedua backend (`claw.drop.arena.<n>` /
`claw.drop.anchor.<n>`), jadi rekursi menyeberangi batas panggilan.
`reset` dan drop arena men-drop payload tepat sekali, urutan terbalik
per arena, di setiap tingkat. Payload `Anchor` yang mengandung
`Anchor` lain tetap ditolak bernama di semantik (batas lama dengan
fixture negatifnya sendiri); irisan ini tidak memaksanya.
Bukti tepat-sekali adalah relink sanitizer (ASan/UBSan/LSan) di suite
native legacy, bukan hanya stdout.

## Id[T] di Array / Vec / Span

Elemen koleksi yang lowering hari ini (`Int32`/`UInt8`) ditambah
`Id[T]`, pegangan polos 24 byte tanpa drop per elemen:
`Array[Id[T], N]`, `Vec[Id[T]]`, dan `Span[Id[T]]` mendukung literal
(teranotasi dan terinferensi, termasuk `vec[]` kosong teranotasi),
index baca/tulis, `scan` (Array juga berindeks), `span()`, field
`shape`, move ke fungsi, dan drop buffer tepat sekali. Satu helper
per lapisan menentukan elemen yang didukung (sema, admission direct,
emitter text); elemen lain tetap staged dan ditolak bernama dengan
pesan yang kini menyebut `Id[T]`. Iterasi arena tetap lewat koleksi
`Id[T]` milik pemakai, sesuai PRD §21 butir 3.

## Bukti

Fixture baru terdaftar di runner frontend dan ketiga jalur native
(direct, direct+LLD, legacy clang + sanitizer):

- `revise_arena_final_error_cases.cat` — output `10, 2, foreign-mut,
  stale, 1, 30`.
- `revise_arena_final_recursive_drop.cat` — output `grandchild,
  first, second, parent, sibling, 2, 0, fresh`.
- `revise_arena_final_id_collections.cat` — output persis di README
  fixture.
- Negatif: pick non-exhaustive, varian tak dikenal, redeclare
  `ArenaError`, `Vec` campuran `Id[Node]`/`Id[Edge]`.

Gate (Linux, LLVM SDK 23.1.3, `clang++-23`, Make):

- Build product (`build-product`, semua target): rc 0, 0 warning.
- Build no-LLVM (`build-ci`, `CLAW_WITHOUT_LLVM=ON`): rc 0, 0 warning;
  ctest no-LLVM 2/2.
- Frontend suite: 548 counted cases, pass (termasuk 3 fixture positif
  dan 4 negatif baru; 3 golden HIR diperbarui karena `ArenaError`
  kini choice bawaan yang ter-inject seperti `Maybe`/`Result`).
- ctest product: 9/9 (direct, direct+LLD, matrix, sweep, composition,
  examples, object API/integration, MIR).
- MIR golden suite: pass (30 golden diperbarui untuk blok
  `mir.choice ArenaError` per modul).
- Native legacy suite (`run_native_tests.sh`): rc 0, termasuk tiga
  fixture baru exact-output dan relink ASan/UBSan/LSan ketiganya.
- Validator ledger `validate_feature_status.py`: PASS.
- Belum jalan: CI remote (irisan lokal, belum di-push saat catatan ditulis), Windows/macOS
  (ditunda fokus Linux).

## Residual

Pool/bump tetap dicadangkan v1.x dan ditolak bernama. Growth `Vec`
(`push`/`pop`) tetap menunggu ratifikasi kontrak kapasitas/destruksi
penulis; irisan ini tidak mengarangnya. Elemen koleksi selain
`Int32`/`UInt8`/`Id[T]` tetap staged.
