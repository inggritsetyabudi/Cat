# `String.from` staged untuk sumber non-`Str` (23 Des 2026)

Keputusan desain teratifikasi 23 Des 2026 menyelesaikan konflik tumpang
tindih `String.from` vs `Str.to_string()` yang dicatat di
[changelog pasangan konversi](./2026-12-23-str-string-conversion.md):
`String.from` diperluas ke sumber selain `Str` saja, dan
`Str` ke `String` satu cara lewat `value.to_string()`.

Probe sebelum (binary basis `ee56e2f`, tree setara main
`4fad7a2` PR #95): `String.from("hi")` dan
`String.from(view)` lolos `check`; `String.from('a')`
(Char), `String.from(b)` (`UInt8`),
`String.from(xs.span(0, 2))` (`Span[UInt8]`), dan
`String.from(owner)` (`String`) semuanya ditolak
`error[CAT0006]: String.from(view) requires Str, got ...`.
Tidak ada sumber non-`Str` yang sudah diratifikasi di
PRD/SPEC/kode/fixture: `Char` ke `String` tidak disebut,
byte/`Span[UInt8]` butuh semantik validasi UTF-8 dan bentuk
kegagalan yang belum diputuskan, dan salinan `String` sudah
punya satu cara `clone()`. Jadi tidak ada sumber baru yang
dikarang; `String.from` staged bernama sampai sumber
non-`Str` pertama diratifikasi.

- **Sema.** `String.from(...)` selalu ditolak `CAT0006`
  (English, bertutor): argumen `Str` termasuk literal dan
  ejaan huruf kecil `string.from` menyebut
  `` `String.from` does not take a `Str` source `` + tutor
  `value.to_string()`; argumen `String` bertutor `clone()`
  (atau `value.as_str().to_string()`); argumen lain
  (`Char`, `UInt8`, `Span[UInt8]`, `Int32`, generik) dan
  aritas salah menyebut status staged — belum ada sumber
  non-`Str` yang diratifikasi, tidak diterima diam-diam.
  Bentuk bare `String.from` sebagai nilai menyebut status
  staged yang sama. Semua hint compiler yang dulu menunjuk
  `String.from(view)` kini menunjuk `view.to_string()`.
- **Migrasi internal.** 686 pemakaian `String.from(EXPR)`
  (literal/view) di fixture, example, script tes, dan
  contoh docs dimigrasi mekanis ke `EXPR.to_string()`
  (257 berkas; changelog historis tidak diubah). Tag MIR
  `String.from` serta jalur admission/builder-nya dihapus —
  `Str.to_string()` satu-satunya jalur alloc+copy
  `Str`-ke-owned yang mencapai backend, dan tag asing yang
  entah bagaimana tiba tetap ditolak admission bernama.
- **Fixture.** Baru: `revise_bad_string_from_str_literal`,
  `revise_bad_string_from_str_view`,
  `revise_bad_string_from_lowercase`,
  `revise_bad_string_from_char`,
  `revise_bad_string_from_byte_span`,
  `revise_bad_string_from_string`,
  `revise_bad_string_from_arity`; `revise_bad_string_from_non_str`
  kini menguji penolakan staged literal integer. Golden MIR
  diregenerasi dari sumber hasil migrasi
  (`[builtin=Str.to_string]`).
- **Dokumen/ledger.** Tanda konflik dihapus dari PRD
  §12/§14, SPEC, STATUS, `builtin-methods.md`, inventaris
  FFI F-BUILTIN-02/04 dan SFI; keputusan dicatat di
  semuanya. Lampiran sintaks: entri `String.from/...`
  dipecah jadi N `String.as_str/clone/len/is_empty/capacity`
  dan R `String.from(...)` staged — total 193 entri
  (117 N / 8 C / 66 R / 2 ?), dihitung ulang mekanis.
  Ledger: baris `G2-PRD-12-STRING-FROM` ditulis ulang
  sesuai keputusan dan naik `[diterima compiler]` dengan
  fixture/assertion di atoms; baris pasangan konversi dan
  `G2-PRD-14-NO-STR-FROM`/`NO-TO-OWNED` diselaraskan —
  509 ID: 96 diterima / 289 diputuskan / 124 diusulkan.

Sisa keputusan desain teratifikasi: sumber non-`Str` pertama untuk
`String.from` (mis. `Char`, byte, `Span[UInt8]`) beserta
semantik validasi UTF-8 dan bentuk kegagalannya; sampai
itu diratifikasi, `String.from` tidak menerima apa pun.

Gate (clang 23.1.3 dari SDK LLVM 23.1.3
`~/workspace/tools/LLVM-23.1.3-Linux-X64`, llvm-config
23.1.3): build produk 0 warning, build no-LLVM 0 warning,
frontend 986 counted cases (979 + 7 fixture penolakan
baru), doc tests rc=0 (83 tests OK + 14 PRD-summary,
lampiran 193 = 117N/8C/66R/2, ledger 509 ID / 96
diterima), ctest produk 12/12, ctest no-LLVM 4/4.
