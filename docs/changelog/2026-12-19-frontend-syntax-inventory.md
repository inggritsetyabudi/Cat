# Inventaris bentuk sintaks frontend — 19 Desember 2026 (lokal)

Arahan desain teratifikasi 19 Des 2026: frontend dulu — sema, error/diagnostik,
`dead_code`, dan semua aturan tertulis dalam bentuk sema/HIR/MIR/LIR
mencakup semua bentuk sintaks; lowering sesudah penerimaan sintaks +
alur benar; runtime C/legacy pensiun; kejujuran absolut.

- Baru: `docs/compiler/frontend-syntax-inventory.md` — inventaris 110
  baris bentuk (F-LEX 12, F-TYPE 20, F-DECL 22, F-STMT 16, F-EXPR 22,
  F-PAT 9, F-BUILTIN 9) dengan status per lapisan
  parser/sema+ownership/HIR/MIR→LIR/dead code/diagnostik, 16 butir
  `[conflict]` bersumber persis (PRD vs kode/SPEC/keputusan chat;
  keputusan desain teratifikasi lebih baru menang, konflik tidak dikarang selesai),
  dan penilaian kesiapan lowering: **belum siap** — tiga deklarasi
  hilang diam-diam di HIR, body contract hilang di semua lapisan,
  fallback diam MIR, bentuk PRD v1 belum terparse (foreign c,
  annotation, generic fn + `with`, orphan, payload choice tanpa nama,
  bitwise/`is`, closure), diagnostik per-stage bukan per-aturan,
  dead code menyisakan kelas bentuk tak dilaporkan, divergensi
  teks-vs-direct belum terenumerasi.
- Baru: `compiler/claw_tests/semantic/audit_frontend_inventory.py` — cross-check
  mekanis dari tree (51 AST struct, 78 TokenKind/37 keyword,
  MirInst 21/LirInst 25, 12 kode CAT, dispatch per lapisan, 521
  fixture semantik); gagal bila AST struct/TokenKind/kode
  CAT/MirInst/LirInst tidak disebut inventaris atau fixture yang
  dikutip (123 kutipan) tidak ada. Bukan bagian gate frontend.
- Probe nyata 12 bentuk pada basis `4f413f4` (build tanpa-LLVM):
  celah terbukti lolos check — `Self` di luar receiver, fn Unit tanpa
  body (MIR badan kosong), body contract rusak, `share
  implements`/`share contract` dibuang diam-diam, literal shape
  lintas modul (PRD §1 tidak ditegakkan), cast `as ref Int32`.
  Frontend suite pada binary yang sama: 569 counted cases lolos.
- `SPEC.md`: kalimat basi soal `as` diluruskan (cast numerik
  terimplementasi; bitwise/`is`/postfix `!` tetap belum).
- Indeks `docs/README.md` + `docs/compiler/README.md` menunjuk
  inventaris. Label G2 tidak berubah; perilaku compiler tidak berubah.
