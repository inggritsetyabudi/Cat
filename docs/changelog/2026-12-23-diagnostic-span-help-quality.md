# Kualitas span/help diagnostik — 23 Des 2026

Irisan dari audit diagnostik 23 Des (72 skenario; span sering di
keyword/receiver, hanya 37/93 diagnostik ber-`= help:`, `CAT0006`
ember umum 42/93). Semantik terima/tolak program tidak berubah:
setiap program yang ditolak/di-warn sebelumnya tetap ditolak/di-warn
dengan kode yang sama; yang berubah hanya span, caret, dan baris
tutor. Penolakan legacy (grup A) tidak disentuh — tutor generik
nama-tak-dikenal dan method-tak-dikenal secara eksplisit tidak
menyala untuk ejaan legacy (`hold`, `lift`, `byte_at`, dst.).
Kata "lifetime" tetap 0; semua diagnostik tetap English.

## Span ke token pelanggar

AST kini mencatat span token nama yang sebelumnya hilang:
`Decl::nameSpan` (fn/shape/choice/contract/static),
`BindingStmt/TryStmt/ScanStmt/ScopeStmt` name span,
`ImportItem` span/alias span, dan `MemberExpr::memberSpan`.
Konsumennya memakai `spanOr(precise, nodeSpan)` sehingga node
sintetik tanpa name span mempertahankan span node:

- Member tak dikenal/privat/opaque/tuple/generic dan method tak
  dikenal: caret di nama member, bukan receiver (`p.z` menunjuk
  `z`, `s.frobnicate()` menunjuk `frobnicate`).
- Mismatch tipe (initializer, return, assign, member/index assign,
  field literal shape, argumen call/closure/konstruktor/Anchor,
  branch if/pick, try): caret di nilai yang salah, bukan di
  `val`/`return`/target/keyword branch.
- Duplikat deklarasi, casing nama, dead-code (fn/shape/choice/
  contract/static/binding/try/scan/import): caret di nama, bukan
  keyword `fn`/`shape`/`val`/`import`.
- `@frobnicate`: caret menutupi `@frobnicate`, bukan `@` saja.
- Literal negatif di luar rentang: `-1` untuk `UInt32` (sebelumnya
  pesan menyebut `1` dan caret hanya di digit), caret menutupi
  minus dan digit.
- Argumen call jumlah salah: caret di callee; must-use: caret di
  ekspresi yang dibuang; operand biner tak kompatibel: caret di
  operand kanan.

## Help tutor cara sah

Helper bersama di sema (`mismatchHint`, `integerRangeHint`,
`memberListHint`, `argumentCountHint`, `undefinedNameHint`)
menambah `= help:` untuk kelas terbanyak: mismatch tipe (dua arah
perbaikan sah; tutor String/Str lama tetap menang), field/varian
tak dikenal (daftar field/varian yang ada), field hilang/duplikat
di literal shape, nama tak dikenal (did-you-mean edit-distance
≤2 atas nama terlihat, deterministik; selain itu cara nama jadi
terlihat), jumlah argumen (daftar tipe parameter), literal di luar
rentang (rentang persis tipe target), kondisi non-Bool, operand
biner/logika/modulo, casing nama (rename konkret), duplikat
deklarasi, must-use generik, dan konflik borrow (dua helper
ownership yang sebelumnya tanpa tutor).

## CAT0006: belum dipersempit, perlu keputusan

Skema kode saat ini per-stage (`CAT0001` lexer, `0002` parse,
`0003` module, `0004` entry, `0006` semantic, `0007` doc, `0008`
ringkasan release; sub-kode hanya keluarga ownership `02xx` dan
dead-code/retired `03xx`, dipilih dengan substring pesan).
Mempersempit `CAT0006` berarti taksonomi semantik baru — keputusan
penulis, bukan irisan ini. Usulan peta bila disetujui: keluarga
`01xx` semantik dengan field kode eksplisit di `Diagnostic`
(bukan substring): `CAT0101` mismatch tipe, `0102` nama tak
dikenal, `0103` field/method tak dikenal, `0104` call
arity/argumen, `0105` duplikat deklarasi, `0106` must-use,
`0107` literal di luar rentang, `0108` pick/pattern, `0109`
contract/bound, `0110` visibilitas/share; `CAT0006` tersisa untuk
semantik lain. Sampai keputusan itu, kode tidak berubah.

## Verifikasi

Probe basis yang sama sebelum/sesudah (27 kasus `claw check`,
termasuk noise dead-code yang memang muncul): 39 diagnostik di
kedua sisi dengan distribusi kode identik (`CAT0006` 22,
`CAT0301` 15, `CAT0201` 1, `CAT0002` 1 — kode memang belum
dipersempit), baris `= help:` naik 17/39 → 39/39, kata
"lifetime" 0 di kedua sisi.
Fixture exact baru `run_diagnostic_quality_tests.py` (ctest
`diagnostic-quality`): span line/column/caret + help per kelas,
termasuk guard legacy dan kontrol sah.
