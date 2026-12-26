# Matriks default sesudah Arena final — 19 Des 2026

Audit matriks penerimaan v0.1–v0.3, `docs/design/FEATURE-STATUS.md`, dan
`docs/compiler/STATUS.md` terhadap kode sesudah Arena final (keputusan
keputusan desain teratifikasi 19 Des 2026). Tidak ada fitur compiler baru dan tidak ada label
G2 yang naik; gate v0.1–v0.3 tetap belum lengkap, gate v0.4 belum lulus.

- Runner `native-default-matrix` kini menjalankan 8 fixture positif
  `arena_final` di backend default tanpa flag dengan stdout exact
  (alloc→`Id[T]`, graph self-reference, try_alloc, reset/generasi,
  wrong-arena, payload owned, try_get/try_get_mut `ArenaError`);
  owned-payload dan try_get juga di subset target-sanitizer.
  Fixture debug-panic Id basi/asing sengaja bukan run default karena
  release bounds-only by design.
- Slice yang sudah jalan tapi belum terpetakan kini masuk barisnya:
  `arena`, nested pick pattern, Vec Span param/return, cast literal,
  propagasi scoped generic.
- Penolakan terpin baru dengan sentinel artefak utuh: lowering
  `Float128` (staged v0.4), interpolasi f-string (ditunda), dan
  Arena pool/bump (reserved v1.x).
- Angka basi diperbaiki: 26 baris, 68 run baris matriks (70 termasuk
  2 kasus khusus sanitizer), 11 defect trap, 23 penolakan terpin,
  7 run target-sanitizer. Angka lama 53/54 run dan 24 penolakan di
  dokumen adalah basi. Paragraf Arena di STATUS yang masih
  menjelaskan profil heap payload-polos diganti kontrak Arena final;
  bukti frontend di FEATURE-STATUS diperbarui 539 → 541.
