# Nested pick patterns — 18 Desember 2026 (lokal)

Pattern `pick` sekarang rekursif sesuai grammar PRD §4
(`tag(Pattern, ...)`, tuple, `_`, binding), bukan lagi payload yang
hanya mengikat nama atau `_`.

## Yang sekarang jalan

- Varian bersarang: `Ok(Some(inner))`, `Ok(None)`, varian pengguna
  multi-payload seperti `pair(Ok(inner), extra)`, dan kedalaman
  berikutnya (`Ok(Some((left, right)))`).
- Tuple sebagai payload varian: `Ok((left, right))`.
- Nama telanjang di posisi choice yang merupakan varian tanpa payload
  dibaca sebagai varian (`Ok(None)`); nama huruf kecil lain di posisi
  payload tetap mengikat seluruh payload (`Ok(inner)`), seperti
  sebelumnya. Di cabang terluar atas choice, nama non-varian tetap
  error, bukan binding diam-diam.
- Exhaustiveness dan unreachable dihitung dengan matriks pola
  (spesialisasi per varian/tuple), untuk `pick` statement maupun
  expression. Diagnostik non-exhaustive menyebut kasus yang hilang,
  misalnya ``Missing case: `Ok(None)` ``, dengan hint cabang atau
  catch-all. Cabang yang sudah tertutup cabang sebelumnya ditolak
  sebagai unreachable dengan pola yang diformat; duplikat persis tetap
  `Duplicate pick branch: ...`.
- Ownership payload bersarang: payload owned yang terikat berpindah
  tepat sekali (`Ok(Some(text))` dengan `String`), payload owned yang
  dibuang lewat wildcard bersarang atau catch-all di-drop tepat
  sekali, dan mengambil payload owned bersarang dari scrutinee
  borrowed ditolak. Wildcard terluar atas scrutinee choice owned juga
  sekarang men-drop scrutinee (sebelumnya bocor).
- Lowering MIR memakai decision tree switch datar atas temporary
  payload; scrutinee dievaluasi sekali. Pola datar lama tetap memakai
  jalur switch tunggal yang sama (golden MIR tidak berubah).

## Batas yang tetap jujur

- Tidak ada guard dan tidak ada or-pattern di PRD; keduanya ditolak
  dengan diagnostik yang menyebut namanya dan hint, bukan sintaks
  baru.
- Field tuple belum bisa memuat nilai choice, jadi pola varian di
  dalam pola tuple (`(Ok(inner), extra)`) belum bisa ditulis sampai
  tipe field tuple diperluas; itu slice terpisah.
- Pola tuple tetap hanya field plain konkret non-view, termasuk
  sebagai payload varian; payload owned di dalam tuple pattern tetap
  ditolak dengan hint.
- Cabang tak terjangkau tetap error seperti perilaku compiler selama
  ini, walaupun PRD §4 menyebut peringatan; mengubahnya jadi warning
  adalah keputusan terpisah.

## Bukti

- Fixture native `revise_pick_nested_patterns.cat` di backend default
  dan legacy clang, stdout exact sama, plus companion
  ASan/UBSan/LSan di native runner untuk cleanup payload owned.
- Fixture negatif frontend untuk non-exhaustive bersarang,
  unreachable, varian tak dikenal, aritas, binding duplikat, pola
  varian/tuple di posisi plain, guard, or-pattern, dan payload owned
  bersarang dari borrowed.
- Pattern oracle diperluas dengan 30 kasus nested
  `Result[Maybe[Int32], Int32]` yang cakupannya dihitung independen.
