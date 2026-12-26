# Diagnostik batch integrasi 28: varian pick/is adalah pemakaian, tutor typo/println/sintaks, span presisi, anti-cascade — 25 Des 2026

Irisan dari laporan adversarial CLI batch integrasi 27
(`cat-adversarial-20261225/cli/REPORT.md`), basis main
`01a75566`. Setiap butir divalidasi ulang dengan probe minimal
sebelum diperbaiki; kode error tidak berubah (termasuk
CAT0110 vs CAT0103 untuk method impor yang masih keputusan
terbuka penulis — tidak disentuh), tidak ada kata "lifetime",
dan method byte yang sudah dihapus total tidak dihidupkan.

## Dead code: varian yang ditangani bukan dead code

Sebelumnya varian choice privat yang ditangani exhaustive di
`pick` tetapi belum dikonstruksi lokal kena
`warning[CAT0301] variant 'ready' ... is never constructed`,
dan `--release` menolak program yang benar. Sekarang
konstruksi, pattern `pick`, dan tes `is` semuanya pemakaian
(`variantUses` di `driver_dead_code_decls.cpp`); varian yang
tidak disebut di mana pun tetap `CAT0301` dengan pesan baru
`is never used`. `try` tidak punya permukaan tag varian
(binding kegagalan saja), jadi tidak ada bentuk ketiga.
Fixture `revise_dead_code_decls.cat` kini membuktikan
`right`/`up` pick-handled tidak dilaporkan dan `extra` yang
tak disebut tetap dilaporkan; SPEC dan STATUS diselaraskan.

## Tutor yang hilang/salah arah

- Typo method builtin ditutor sebagai typo sebelum kuliah
  permukaan generik: `text.lenght()` dan `owned.lenght()`
  kini `did you mean 'len()'?` (aturan prefix + edit distance,
  nama pendek ketat agar `values.get()` tidak disarankan
  `len()`). Method tak dikenal yang bukan typo (`byte_at`,
  `frobnicate`, `slice`) tetap tutor generik lama.
- `println` nilai tak tercetak kini menamai cara sahnya:
  derive/manual `Show` → `println(value.show())`, `Maybe` →
  `pick` Some/None, `Result` → `pick` Ok/Fail atau `try`,
  Vec/Array/Span/Set/Queue → `len()`/`scan`, Map →
  `len()`/`scan entry`, generik → bound `with T: Show`,
  shape/choice tanpa Show → `@derive(Show)`.
- Sintaks: `;` ditutor "Cat has no semicolons"; `case =>`
  di `pick` satu error bertutor bentuk branch Cat tanpa
  cascade `Unexpected token at top level`; `}` hilang di EOF
  ditutor blok tak tertutup dengan snippet token terakhir,
  bukan span lewat akhir file tanpa baris sumber.

## Span token pelanggar + did-you-mean

- Duplikat binding (`val`/`var`/`try`/scan) menunjuk nama,
  bukan keyword, plus help rename; duplikat parameter/closure/
  pick ikut help yang sama lewat `defineVariable`.
- Signature `main` salah menunjuk nama `main`, bukan `fn`;
  entry hilang tidak lagi menunjuk doc comment; `main` kedua
  ditunjuk yang kedua.
- Import: `ImportDecl` kini membawa `pathSpan`/`aliasSpan`;
  error modul menunjuk path (`src.maths`, caret penuh) dengan
  `did you mean 'import src.math'?` dari file modul tetangga,
  error item menunjuk item dengan `did you mean 'double'?`,
  segmen kapital menunjuk segmennya, alias menunjuk alias.
- Member modul typo menunjuk member (`doubl`, bukan seluruh
  path/call) dengan `did you mean 'math_ops.double(...)'?`;
  kode tetap CAT0110.

## Satu error akar, tanpa cascade

- `Map[Str, Int32]` (anotasi + `map{}` maupun
  `Map[Str, Int32].default()`) sebelumnya 2–3 CAT0114;
  sekarang tepat satu. Akar: tipe yang sudah ditolak katalog
  (Unknown) tidak dilaporkan ulang sebagai carrier di
  binding, dan diagnostik katalog identik tidak diulang
  untuk ejaan tipe yang sama (preseden payload Arena).
- Dead-code cascade ditekan sempit: warning yang disebabkan
  error akar itu sendiri (binding "unused" karena typo
  did-you-mean, field "never read" karena unknown field di
  shape yang sama, binding pertama yatim karena duplikat,
  binding yatim karena error initializer sebaris) tidak
  dicetak di atas errornya. Dead code asli di samping error
  tak berhubungan tetap tampil dengan urutan terpin lama
  (error akar, CAT0301, CAT0008 di release).
- `ref Str` internal tidak lagi bocor ke diagnostik:
  `describeDiagnostic()` membuang prefix `ref` redundan pada
  `Str`/`Span` yang sudah borrowed (`got Str`,
  `Map[Str, Int32]` seperti ditulis user). `describe()`
  tidak berubah — itu string protokol tipe MIR/LIR yang
  dicocokkan backend, dan golden HIR/MIR tetap `ref Str`.

## Penyelarasan external review round 2: parameter unused, `_other`, slot tulis-saja

- Parameter unused tetap `CAT0301` (warning check/debug,
  error release) sesuai aturan dead-code teratifikasi dan SPEC;
  yang salah adalah `docs/getting_started/CLI.md` yang
  mengklaim parameter dan binding pattern/scan/try tidak
  dilaporkan. CLI.md diselaraskan dengan perilaku/SPEC.
- Help `CAT0111` untuk `_other`/`_pid` menyuruh rename ke
  nama yang sama persis. Sekarang ditutor nama polosnya bila
  dipakai, atau tepat `_` bila sengaja tak dipakai
  (underscore-prefixed bukan Cat sah); hint dead-code
  per-kind juga menyebut tepat `_`, dan parameter ditutor
  hapus parameter + update caller, bukan "remove the
  binding".
- Slot tulis-saja lewat carrier `get_mut` (binding, salinan
  carrier), `Ok(cell)` dari `try_get_mut` di `pick`, dan
  binding `try` dari `try_get_mut` sebelumnya terhitung
  unused padahal tulisannya adalah pemakaiannya (help
  rename `_` bahkan merusak tulisan itu). Sekarang
  assignment lewat carrier adalah use; variabel polos
  tulis-saja tetap `CAT0301`.

## Gate

Lokal, SDK LLVM 23.1.3, Release/Ninja: build `claw` +
`claw-native-object-tests` 0 warning; diagnostic-quality
exact 63 kasus; frontend 1289 kasus; ctest 15/15; CLI
build-UX pass; negative composition 13 kasus/52 cek;
diagnostic-codes dan syntax-appendix (191 entri) pass.
Probe release: program varian pick-handled build `--release`
dan mencetak 42; slot `get_mut` tulis-saja build `--release`
dan mencetak 2; parameter unused tetap gagal `--release`
`CAT0301`+`CAT0008` sesuai aturan. Indeks changelog
digenerate integrator (tidak ada generator di repo).
