# Payload choice borrowed ditolak — 23 Des 2026

Di atas `8878aef` (isi main remote `80c39a6`, PR #94), lalu
terintegrasi di atas batch integrasi 12 (main `4fad7a2`, PR #95).

## Bug

Audit borrow 23 Des 2026 membuktikan use-after-free baca:
`Span[T]` di payload choice buatan pengguna tidak terlacak
borrow dari owner-nya. Reproduksi minimal lolos `claw check`
dan `claw run` mencetak sampah (harusnya `7`): choice berisi
`view(v.span())` di-return dari fungsi yang owner `Vec`-nya
sudah drop, lalu dibaca di `main`. Varian yang sama lolos:
owner dimutasi/dipush selama choice hidup, owner drop di scope
dalam, `Maybe[ChoiceSpan]`, dan payload kedua `Span`.

Kontras yang sudah benar sebelumnya: `Maybe[Span[T]]` lokal
terlacak (`CAT0202` saat owner dimutasi), field shape `Span`
ditolak, dan payload choice `ref`/`Str` ditolak `CAT0006`.

## Akar

`analyzeChoiceDecl`
(`compiler/claw_semantic/type_checking/sema/sema_declaration_analysis.cpp`)
hanya menolak payload yang view top-level
(`payloadType.isView()`), sedangkan `analyzeShapeDecl` menolak
semua borrowed storage lewat `typeContainsBorrowedStorage`
(termasuk `Span` dan yang bersarang). `Span[T]` bukan view
top-level, dan katalog tipe mengecualikan `Maybe[Span[T]]` /
`Maybe[Str]` / `Result[ref T, ArenaError]` sebagai carrier
terlacak — pengecualian yang sah untuk binding lokal, tapi
tidak untuk disimpan ke choice pengguna, karena pelacakan
borrow tidak mengikuti borrow masuk ke payload choice.

## Perbaikan

Payload choice memakai cek yang sama dengan field shape biasa:
`typeContainsBorrowedStorage(payloadType)` ditolak `CAT0006`
bertutor di deklarasi (simpan owned — koleksinya sendiri bukan
`Span`, `String` bukan `Str` — `Anchor[T]`, atau keep borrow
local). Ini menutup `Span[T]` langsung, `Maybe[Span[T]]`,
`Maybe[Str]`, `Result[ref T, ArenaError]`, dan payload kedua
borrowed dalam satu aturan; bentuk bersarang lain
(`Vec[Span]`, `Array[Span, N]`, `Result[Span, E]`, tuple,
instansiasi generik `C[Span]`) sudah ditolak katalog tipe
sebelumnya. Closure owned (`fn(...) -> ...`) tetap sah sebagai
payload; `Span` lokal dan `Maybe[Span[T]]` lokal tetap
terlacak seperti sebelumnya. Ledger G2 tidak berubah (tidak
ada label baru; ini penutupan lubang soundness pada aturan
owned-payload yang sudah ada).

## Bukti

- Fixture frontend baru (check-fail, terdaftar di
  `run_frontend_tests.sh`): `revise_bad_choice_span_payload.cat`
  (escape lewat return), `revise_bad_choice_maybe_span_payload.cat`,
  `revise_bad_choice_span_second_payload.cat`,
  `revise_bad_choice_maybe_str_payload.cat`.
- Probe audit sebelum/sesudah: `min_repro` + f01/f02/g02/g03/g04
  lolos check sebelum, ditolak `CAT0006` bernama sesudah;
  pasangan sah `Span` lokal lolos dan mutasi owner di bawah
  `Maybe[Span]` lokal tetap `CAT0202`.
- Lampiran sintaks: +1 entri R kelompok 2 (gabungan
  integration batch 12 193 entri, 117/8/66/2), guard hijau.
- Gate lokal (SDK clang 23.1.3 sesudah VM reset menghapus clang
  apt; CI Linux membuktikan clang 18): build produk rc=0
  0 warning, frontend 976 counted cases (983 sesudah batch integrasi 12), ctest produk 12/12
  (satu timeout kontensi `native-direct-integration` lolos
  rerun tunggal 218 dtk), build no-LLVM rc=0 0 warning, ctest
  no-LLVM 4/4, guard lampiran hijau.
