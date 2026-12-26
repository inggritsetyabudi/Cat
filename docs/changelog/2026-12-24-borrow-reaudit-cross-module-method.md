# Audit borrow ulang: hasil borrow metode lintas modul terikat owner — 24 Des 2026

Di atas main `cec4b64` (PR #115), persetujuan eksplisit maintainer
untuk build dan menjalankan clone `cat-borrowreaudit-wt`.

## Audit

157 probe baru (123 berbahaya, 34 sah/konservatif): payload
`choice` borrowed, carrier generik (`Box[T]`, `Wrap[T]`,
identity, Array/Vec/tuple/Maybe/Result berisi `Span`/`Str`/
`ref`), invalidasi owner (push/pop/reassign/move/swap, alias,
merge cabang, loop, scan, pick), escape closure/view-shape/
`ref`, aliasing `ref mut` (termasuk field vs whole), Anchor
dalam dan bersarang, Arena/Pool reset/alloc/get_mut alias,
static `take()` dua handle, move ganda, kontrak, dan
multi-modul (share fn, generic shape, choice, kontrak,
metode inherent/generik, callback closure).

88/89 probe berbahaya satu berkas ditolak di `check`;
satu-satunya yang jalan adalah `Arena.get` Id basi sesudah
reset, berakhir panic terkendali debug dan release sesuai
kontrak (release sesudah realloc membaca slot baru: bug
logika yang diizinkan kontrak bounds-only, bukan akses tak
sah). Program sah pasangan jalan exact debug+release kecuali
permukaan staged yang ditolak bernama (capture `Span` di
closure native, tuple owned, return `Maybe[Span]`/
`Maybe[Str]`/`Result[ref]` dari metode).

## Bug yang ditemukan dan diperbaiki

Hasil borrow dari metode yang didefinisikan di modul lain
tidak terikat ke owner-nya di pemanggil. `val sp = h.view()`
lalu `h.values.push(...)` sampai realloc dan `sp[0]` membaca
sampah (debug dan release); `val r = h.get()` lalu
`h = make_holder()` membaca dangling; `Str` hasil metode
mengembalikan byte UTF-8 invalid sesudah owner diganti;
metode generik sama. Metode lokal dan `share fn` lintas
modul sudah benar ditolak CAT0201/CAT0202.

Akar: ringkasan ekspor signature
(`compiler/claw_driver/workspace/workspace_exports.cpp`)
dibangun dari AST modul pendefinisi sebelum badannya
dianalisis, jadi `viewReturnSourceParam` yang dibuktikan
analisis lokal tidak ikut menyeberang; ownership checker lalu
tidak punya kandidat owner untuk hasil metode (receiver bukan
argumen).

Perbaikan dua lapis:

1. Ringkasan ekspor menurunkan sumber borrow konservatif dari
   signature: metode ber-receiver borrow bersumber receiver
   (0), fungsi bebas bersumber parameter borrow tunggalnya.
2. Ownership checker mengumpulkan semua kandidat owner
   (receiver + argumen carrier) untuk hasil panggilan
   eksternal/closure yang sumbernya tidak terbukti lokal,
   termasuk jalur binding dan assignment, supaya hasil
   argument-sourced dari metode lintas modul tetap mengikat
   owner argumennya. Metode builtin dengan sumber
   receiver/argumen eksak (`span`, `as_str`, Arena/Pool
   `get`) tidak berubah, termasuk bukti Span mutabel dari
   `ref mut`.

Harga konservatif: metode lintas modul yang mengembalikan
view statis atau bersumber argumen tetap mengikat receiver
sampai pemakaian terakhir view. Pemakaian sebelum mutasi
owner dan rebind sesudahnya tetap sah.

Fixture regresi frontend:
`revise_bad_cross_module_method_span_push`,
`revise_bad_cross_module_method_ref_reassign`,
`revise_bad_cross_module_method_arg_source`, pasangan sah
`revise_cross_module_method_borrow`.

## Vonis teorema

Counterexample yang diketahui (choice-`Span` PR #101 dan
metode lintas modul irisan ini) sudah ditutup; audit ulang
bersih pada korpusnya. Bukti formal mekanis tetap belum ada,
jadi teorema invariant belum boleh diklaim tanpa syarat —
lihat `docs/design/memory-safety-invariants.md` §1.3.
