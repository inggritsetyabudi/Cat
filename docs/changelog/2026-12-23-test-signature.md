# Validasi signature `@test` — 23 Des 2026

Di atas `08da101` (batch integrasi 7). Dikerjakan lokal; saat catatan ditulis belum di-push.

## Dasar dokumen

PRD §15 (`docs/design/prd/PRD.md`) dan `spec/SPEC.md` hanya
menetapkan `@test` pada `fn` tingkat atas sebagai penanda test
entry point / akar dead-code. Tidak ada kontrak signature dan
tidak ada runner: `docs/design/FEATURE-STATUS.md`
`G2-PRD-15-ANNOTATION-TEST` menyatakan eksplisit "PRD tidak
menentukan behavior test discovery/runner", dan
`G2-ROADMAP-2-TEST` (`claw test` dari `@test`) masih
[diusulkan]. Contoh arsip lama
(`docs/design/archive/cat-language-design-summary_all.md`)
menulis `@test fn test_add()` tanpa parameter dan tanpa return,
tapi arsip tidak mengoverride PRD.

Karena itu penolakan paling konservatif yang tidak mengarang
semantik runner: satu-satunya bentuk yang diterima adalah yang
bisa dipanggil runner kelak tanpa arti tambahan — tanpa
parameter, non-generik, return `Unit` (`-> Unit`, `-> ()`, atau
dihilangkan). Return `Bool` ditolak sama seperti nilai lain:
belum ada arti pass/fail yang diratifikasi, dan membiarkan
`return false` lolos diam-diam adalah celah audit 23 Des yang
ditutup irisan ini. Fixture lama yang menulis `@test fn ... ->
Bool` (bentuk karangan irisan annotation 19 Des, bukan
ratifikasi) dimigrasi ke bentuk `Unit`.

## Yang berubah

- Parser (`parser_declarations.cpp`, `validateTestSignature`)
  menolak berkode `CAT0002` bertutor English: parameter,
  return non-`Unit` (termasuk `Bool`), generik, dan `@test`
  pada `main` (entry point program, bukan test). Pesan menyebut
  bentuk benar `@test fn name() { ... }`.
- `@test` pada method dan duplikat `@test` sudah ditolak
  sebelumnya (`CAT0002`); tidak berubah.
- `@test` yang benar tetap akar dead-code (tidak dilaporkan
  unused); `@test` + `share` tetap diterima — belum ada dasar
  dokumen untuk menolaknya, keputusan desain bila mau ditutup.
- Tidak ada test runner baru dan tidak ada semantik pass/fail
  yang dikarang.

## Bukti

- Fixture frontend baru: `revise_test_signature_ok.cat` (lolos,
  termasuk `-> Unit` eksplisit) dan
  `revise_bad_test_signature_{param,return,bool,generic,main}.cat`
  (ditolak bernama), terdaftar di `run_frontend_tests.sh`.
- Build produk rc=0, 0 warning; frontend
  `[frontend/pass] 953 counted cases` (6 kasus baru); ctest
  produk 12/12.
