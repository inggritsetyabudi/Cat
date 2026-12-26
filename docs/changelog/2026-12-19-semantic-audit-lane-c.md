# Semantic audit irisan C — 19 Desember 2026 (lokal)

Audit adversarial permukaan yang sudah diterima (ownership/move/borrow,
cast/operator, pick/try payload, modul/share, CLI strict) dengan probe
nyata di backend default + legacy. Tiga temuan terkonfirmasi diperbaiki;
tidak ada sintaks/desain baru.

## 1. Leak: owned temporary sebagai tail blok statement

`if true { String.from("hi") }` lolos `check` dan jalan di kedua
backend, tetapi tidak ada drop yang dijadwalkan untuk nilai tail blok
statement — LeakSanitizer membuktikan leak (juga `else`, cabang `pick`,
body `loop`/`scan`, `vec[...]`, shape literal, hasil call owned, dan
`Anchor.new(...)` sebagai tail; per iterasi loop leak berlipat).
Bare statement yang sama sudah ditolak sejak lama; tail blok lolos
karena `analyzeBlock` hanya memeriksa statement non-tail.

Sekarang tail blok statement-context ditolak dengan diagnostic yang
sama ("Cannot discard owned temporary of type `...` as the final
expression of a block whose value is discarded", hint `val _ = ...`).
Tail body fungsi tetap nilai implicit return; tail `if`/`pick` sebagai
nilai tetap sah; tail place-expression (`if true { s }`) tetap sah;
tail plain tetap tanpa warning. `Anchor` ikut ditolak sebagai tail
(bare-statement Anchor tetap hanya warning karena cleanup schedule
men-drop-nya; sebagai tail tidak ada yang men-drop).

Fixture: `revise_bad_discarded_owned_if_tail`,
`revise_bad_discarded_owned_loop_tail`,
`revise_bad_discarded_owned_pick_tail`,
`revise_bad_discarded_anchor_if_tail` (frontend runner).

## 2. CLI: output menimpa source sendiri

`claw build main.cat main.cat` (juga `./main.cat` dan `claw run`)
sukses exit 0 dan mengganti file source dengan ELF. Sekarang
`buildNativeExecutable` menolak output yang file-nya sama dengan unit
source mana pun yang dimuat (perbandingan `equivalent` +
`weakly_canonical`, jadi `./`, symlink, dan hard link ikut tertolak)
sebelum artefak apa pun ditulis, dengan pesan yang menyebut kedua path.
Regresi di blok strict-args `compiler/claw_tests/cli/run_cli_status_tests.sh`.

## 3. Silent wrap: literal negatif ke tipe unsigned

`val x: UInt8 = -1` lolos dan mencetak 255, padahal `256` ditolak:
cek literal ternegasi hanya memeriksa magnitudo terhadap range
unsigned. Berlaku di semua konteks bertipe (argumen, return, field,
elemen `vec`/array/tuple, `static`, range, suffix `-1_UInt8`, `USize`).
Sekarang literal ternegasi ke `UInt*`/`USize` hanya fit untuk `-0`;
`-128` sebagai `Int8`, `-1` konteks `Float64`, dan cast eksplisit
`-1 as UInt8` (wrap disengaja) tidak berubah. Catatan jujur: `--1`
dalam konteks `UInt8` kini ikut ditolak karena literal dalam
ternegasi diperiksa terhadap target yang sama.

Fixture: `revise_bad_negative_unsigned_literal`,
`revise_bad_negative_usize_literal` (frontend runner).

## Probe bersih (tanpa perubahan)

Double-move/borrow-alias dalam satu call, move di branch/loop/
short-circuit, reinit sesudah move, pick/try reuse, definite-init
branch/loop, reassign/move saat borrowed, `as_str` sesudah reassign,
return ref field lokal / Span lokal, cast Bool/String ditolak,
`MIN / -1` wrap dan `MIN % -1` = 0 di kedua backend, div-by-zero
fatal, NaN cast = 0, inf cast saturasi, perbandingan NaN IEEE,
must-use Result/Maybe (statement/tuple/underscore), discard
String/Vec/shape bare statement, rekursi shape/choice, duplikat
field/fn, arity konstruktor/builtin, private member modul, dan CLI
strict (opsi asing, `--release` ganda, argumen ekstra) semuanya sudah
benar. Residual yang diketahui dan tidak diubah di irisan ini: akses
field privat lintas modul dan literal shape lintas modul (sudah
dieskalasi sebelumnya), `Anchor` bare statement hanya warning
(di-drop cleanup, bukan leak), dan SPEC baris Arena yang masih
menyebut Arena final belum terimplementasi (wilayah irisan Arena).
