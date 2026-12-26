# Lampiran kanonik sintaks masuk repo (22 Des 2026)

Lampiran sintaks yang sebelumnya draft interim di luar repo kini
file repo kanonik: [`docs/language/syntax-appendix.md`](../language/syntax-appendix.md),
basis commit `f774670` (tree main remote `411d1ed`, PR #84).
Isinya 181 entri per batas bentuk dalam 10 kelompok dengan status
N native terbukti (99), C check staged (10), R ditolak bernama
(69), dan ? belum terverifikasi (3: visibilitas field `view shape`
lintas modul, generic `of`, dead code
shape/choice/static/method — ketiganya tetap terbuka, tidak
dikarang). Hitungan per kelompok diverifikasi mekanis terhadap
entri dan kini dijaga `compiler/claw_tests/docs/check_syntax_appendix.py`
di doc tests (entri vs tabel hitungan, basis commit, link lokal),
agar lampiran tidak membusuk diam-diam. Ditautkan dari
`docs/README.md`, `docs/language/README.md`, dan
`docs/compiler/README.md`.

Bersamaan, baris inventaris yang terbukti basi terhadap
STATUS/changelog 22 Des diselaraskan: FFI F-LEX-09, F-TYPE-10,
F-TYPE-12, F-TYPE-16, F-TYPE-18, F-EXPR-22 (native
Array/Vec/Span elemen ter-resolve, Pool inline, f-string Show
builtin, closure tangkapan pinjam plain + `move` owned/agregat);
SFI baris Array/Vec/Span, `span(a, b)`/`replace`, dan f-string;
SPEC baris backend (Fase 4 selesai, token transisi ditolak
`CAT0302`) dan closure/f-string (bukan lagi frontend-tracked
only). Batas penolakan yang masih berlaku tetap disebut di tiap
baris.

Tidak disentuh irisan ini (tercatat di lampiran): SFI baris stored
`Unit` dan catatan konflik seeding SFI, serta README root yang
masih menyebut closure/f-string frontend-tracked. Indeks
`docs/changelog/README.md` tidak diedit manual (instruksinya:
digenerate ulang) dan generatornya tidak ditemukan di repo.
Perubahan murni dokumen + guard Python; build compiler tidak
dijalankan.
