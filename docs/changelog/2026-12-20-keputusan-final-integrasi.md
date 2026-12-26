# Integrasi keputusan final poin 1-13 — 20 Des 2026

Lima irisan frontend di atas basis keputusan-final digabung menjadi satu
branch integrasi: generik/`implements`/Show-Default-derive/Send-Sync
(poin 1-3), `span(a, b)`/`try_span`/elemen koleksi bebas/`replace`
(poin 4-5), `foreign c` + deprekasi signature legacy `claw.toml`
`warning[CAT0303]` (poin 6), closure/f-string (poin 10-11), dan
Char/String/Unit + overflow panic semua mode dengan
`checked_*`/`wrapping_*`/`saturating_*` (poin 12-13). Poin 7-9
(annotation, payload posisional, bitwise/`is`) dan Pool frontend
(poin 14) sudah ada di basis; teks statusnya yang basi direkonsiliasi
di PRD §22, SPEC, STATUS, README, builtin-methods, inventaris
frontend, dan ledger FEATURE-STATUS (495 ID: 74 diterima compiler,
297 diputuskan, 124 diusulkan sesudah rekonsiliasi ke main).

## Interaksi antar-irisan yang ditemukan gate integrasi

- Fixture f-string tidak lagi mendeklarasikan ulang kontrak `Show`
  (kontrak builtin poin 3 menolak redeclaration).
- Elemen koleksi `Unit` tetap staged bernama di `check` (poin 5/12)
  sesudah Unit menjadi nilai tersimpan; `Arena[Unit]`/`Pool[Unit]`/
  `Maybe[Unit]` tetap sah.
- Guard cast backend direct men-sign-extend batas maksimum tujuan
  unsigned (UInt8 255 menjadi -1) sehingga cast penyempitan
  bertanda-ke-tak-bertanda selalu panic; diperbaiki ke zero-extend,
  dengan kasus cast dalam-rentang di program sukses overflow.
- Fixture cast literal dan indeks `Str` diperbarui ke semantik
  poin 12/13; diagnostik array heterogen adalah penolakan elemen
  borrowed tanpa mismatch duplikat.

## Gate lokal

- Build product (LLVM 23.1.3 SDK) dan no-LLVM: 0 warning.
- Frontend: 706 counted cases lolos (product dan no-LLVM).
- FEATURE-STATUS validator: PASS (495 ID: 74/297/124); doc tests
  97 OK.
- ctest product 12/12 (termasuk `composition-default` dan
  `native-overflow`); ctest no-LLVM 3/3.
- Overflow exact: 3 success runs, 64 defect traps (legacy +
  default, debug + `--release`). Suite divisi: 786 success, 424
  zero traps exact (sanitizer dilewati, runtime ASan clang tidak
  tersedia).

## Tersisa (jujur, lowering staged bernama)

Monomorfisasi generik dan Show/Default builtin/derive, span terbatas/
`replace`/drop glue elemen umum/Set-Map storage, lowering+penautan
`foreign c`, closure, f-string, Pool inline + `static` Pool, Unit
tersimpan, dan checker borrow dataflow penuh belum ada; semuanya
ditolak bernama di admission, bukan diam-diam salah compile.
Konflik permukaan yang menunggu keputusan desain dicatat di laporan
integrasi: `span()` 0-arg lama vs `span(a, b)`, pin ejaan
`implements Box[T] with Show with T: Show`, divergensi
`a.get_mut(x).value = ...` default-menolak vs legacy-jalan, dan
`static` Pool ditolak padahal PRD menjanjikan alamat tetap lewat
`static`.

## Rekonsiliasi ke main 971cf61 (20 Des 2026)

Sepuluh commit integrasi di-cherry-pick di atas main baru (PR #52
basis keputusan-final, PR #53 README logo/status, PR #54 overflow
poin 13). Overflow poin 13 didedupe: implementasi PR #54 menjadi
kanonik (termasuk guard cast roundtrip dan semantik ratifikasi
`MIN % -1` = 0, `checked_rem(MIN, -1)` = `Some(0)`), pesan fatal
tutor dari irisan scalar menjadi pesan kanonik kedua runtime, dan
guard cast sumber `Char` serta kesetaraan `Unit` ditambahkan ke
kedua backend. Logo/status README PR #53 dipertahankan; hanya
paragraf status incomplete yang diperbarui. Record ratifikasi
keputusan overflow teratifikasi (19 Des 2026 23:54 WIB) ikut masuk.
