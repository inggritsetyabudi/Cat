# Fase 3 — pensiun runtime C dan legacy clang (dokumentasi) — 20 Des 2026

Slice dokumentasi Fase 3: seluruh dokumen hidup kini menyatakan keadaan
sesudah pensiun, bukan deprekasi.

## Fakta yang didokumentasikan

- Runtime C dan jalur legacy `--native-backend=clang` **pensiun
  20 Des 2026 (Fase 3)**. Memilih flag itu ditolak
  `error[CAT0302]`, diagnostik berkode tutor yang menunjuk backend
  default `llvm-direct-lld` (tanpa `clang` eksternal). Tidak ada rerun
  legacy dan tidak ada fallback diam-diam.
- Varian tanpa LLVM (`-DCLAW_WITHOUT_LLVM=ON`) adalah **frontend-only**:
  `check`/`fmt`/`doc`/`mir-check` dan inspeksi IR jalan; `build`/`run`
  native ditolak jujur dengan petunjuk rebuild memakai SDK LLVM tepat
  23.1.3.
- Jalur transisi `llvm-object`/`llvm-direct` dan emitter teks **tetap**
  sampai Fase 4 terpisah dan masih me-link lewat `clang` eksternal;
  klaim tanpa-clang hanya milik backend default.
- Windows belum punya backend native sampai backend produk Windows ada;
  CI Windows parkir nonaktif. Target terbukti hanya GNU/Linux x86_64.
- Label G2 **tidak naik** dan hitungan tidak berubah:
  74 `[diterima compiler]` / 297 `[diputuskan]` / 124 `[diusulkan]`,
  495 ID.

## Dokumen yang diperbarui

README (bullet legacy, varian CI, kedua-backend, pohon runtime), SPEC
(kedua-backend → backend default), ARCHITECTURE (bagian runtime ditulis
ulang sebagai runtime IR + diagram), AGENTS (paragraf build, layout,
highlight), CONTRIBUTING, `compiler/README.md`, BUILDING (packaging
runtime dan troubleshooting legacy dihapus, Windows jujur
frontend-only), CLI (daftar backend + diagnostik pensiun `CAT0302`),
STATUS (bagian deprekasi ditutup sebagai pensiun, kedua-backend, probe
Fase 0 sebagai catatan historis tertutup), TESTING, penutupan
`native-llvm-migration`, matriks penerimaan, `builtin-methods`,
`spec/memory_model/arena`, inventaris sintaks frontend (konflik 16
tertutup + redaksi kedua-backend), inventaris bentuk sintaks,
FEATURE-STATUS (prosa bukti; atom sempit bersandar eksplisit pada direct
sweep, sanitizer Arena dibatasi jujur sebagai companion historis
legacy), dua teks assertion `docs/design/feature-status-atoms.json`
dipertahankan tanpa flag legacy agar cocok dengan runner native backend
default, README runtime allocator/Windows, banner Fase 3 pada dua
rencana bertanggal, dan satu baris PRD (`PRD.md:816`, kedua backend →
backend default, tanpa menggeser nomor baris).

Changelog historis, `docs/archive`, dan `docs/design/archive` tidak diubah;
sebutan legacy di sana adalah catatan bertanggal.

## Batas

Entri ini slice dokumentasi saja; penghapusan kode driver/runtime dan
konversi suite tes adalah slice Fase 3 lain pada worktree yang sama.
Validator dokumen dapat gagal sampai slice tes mendarat (teks assertion
atoms kini menunjuk runner tanpa flag). Indeks `docs/changelog/README.md`
tidak digenerate ulang di irisan ini.
