# Self-hosting staging: mulai 0.5, penuh menuju 1.0 (23 Des 2026)

Keputusan desain teratifikasi, 23 Des 2026, dicatat di dokumen kanonis. Ini keputusan
staging saja: tidak ada implementasi self-hosting yang dimulai, status
sintaks/lampiran/ledger tidak berubah, dan tidak ada tanggal target.

## Keputusan

- 0.1–0.3: pematangan bahasa dan lowering.
- 0.4: prasyarat self-hosting — stdlib ditulis dalam Cat (file I/O,
  string builder, `Vec`, `Set`/`Map`) dan akses `foreign` yang cukup
  untuk kebutuhan compiler.
- 0.5: self-hosting dimulai, lexer dan parser ditulis dalam Cat.
- Sesudah 0.5 menuju 1.0: lanjut sema/ownership, lalu backend, dalam
  Cat; stage1 self-compile dan stage2 setara terbukti sebelum 1.0.
- 1.0: self-hosted penuh.
- Definisi selesai: stage1 hasil bootstrap meng-compile dirinya
  menjadi stage2, stage2 membangun stage3 yang setara dengan stage2,
  dan gate penuh hijau.
- LLVM/LLD tetap library asing; yang ditulis dalam Cat adalah compiler
  Cat-nya. Claw C++ tetap bootstrap sampai stage2 terbukti dan tidak
  dihapus sebelum bukti itu ada.

## Yang superseded

- PRD §18 baris v1.x "self-hosting dimulai" dan prasyarat pustaka
  standar sebagai gerbang v1.
- Roadmap pasca-v1 v1.1 (pustaka standar/tooling sebagai prasyarat)
  dan v1.2 (bootstrap), §2–§3.
- Rumusan stdlib ditulis Cat sendiri "mendekati versi major"
  (18 Des 2026) di `docs/standard_library/README.md` dan README root.

`rewrite` (macro) tidak diubah dan tetap v1.x. Teks lama yang terpin
inventaris ledger (baris roadmap, kutipan verbatim atom) dipertahankan
apa adanya sebagai arsip dengan banner/catatan superseded, mengikuti
preseden Arena/Pool; atom ledger lama dan hitungannya tidak berubah —
penyesuaian atom ke staging baru adalah irisan ledger tersendiri.

## Lokasi catatan

- `docs/design/prd/PRD.md` — bagian keputusan self-hosting 23 Des 2026
  di akhir dokumen (acuan berlaku), Ringkas §18 dan catatan superseded
  §18 diselaraskan; `PRD-RINGKAS.md` digenerate ulang.
- `docs/design/roadmap/ROADMAP-v1-plus.md` — banner superseded.
- `docs/design/prd/PRD-CHANGES-v0.1-to-v1.0.md` — catatan superseded
  pada gerbang v1.0.
- `docs/design/FEATURE-STATUS.md` — catatan header; label/hitungan
  tidak berubah.
- `docs/design/README.md`, `docs/standard_library/README.md`,
  `README.md`, `docs/compiler/STATUS.md`, `AGENTS.md` — diselaraskan.

## Verifikasi

- Generator Ringkas PRD: regenerasi + `--check` sinkron.
- Validator ledger G2 PASS; unit test inventaris roadmap
  `test_source_header_remains_proposal_not_ratification` diperbarui
  memin banner superseded baru (frasa staging lama tidak lagi ada).
- Fence doc-test PRD tidak berubah (tidak ada fence baru); runner
  fence butuh biner `claw` yang tidak ada di worktree ini.
- Grep konsistensi staging lama di dokumen kanonis.
