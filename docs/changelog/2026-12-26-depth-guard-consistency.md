# Depth-guard consistency — 26 Des 2026

Integration batch 33 depth-guard slice. Basis batch integrasi 32 `7c05a054`.

## Masalah terbukti (probe RED, no-LLVM Debug -O0)

Guard parser yang ada (nesting 256, rantai binary/postfix
512) tidak konsisten antar build mode: program sah di
dalam guard segfault stack-overflow di -O0 dan lolos di
Release. Rantai minus 100, binary 100 operator, call
bersarang 64, postfix/field/method/index 64–256, generik
bersarang 100, if 64, else-if 100, f-string 100, closure
100, cast/borrow 100, kombinasi unary+postfix total ±92 —
semua crash `rc=-11`, termasuk property fuzz
mutate-7/117/228 (minus 128). Akar: frame monolitik -O0
`analyzeExpr` 98.808 byte dan MIR `lowerExpr` 81.112 byte
(semua locals semua branch dalam satu frame); guard 256
× frame itu jauh melampaui stack default 8 MB.

Temuan audit lain di kelas yang sama:

- Rantai import 400 modul crash (loader rekursif tanpa
  guard); 300 lolos.
- Loop bersarang eksponensial: depth 16 ±0,6 dtk, 20
  ±5–8 dtk, 24 timeout — two-pass claim/provenance tanpa
  syarat mengalikan kerja 2^depth.
- Scan must-enter bersarang superlinear di MIR borrow
  check: depth 40 ±10 dtk, 64 timeout.

## Perbaikan

- **Frame dipecah per node-kind** (mekanis, body verbatim):
  `analyzeExpr` → helper tuple/array/shape/ident/index/
  borrow/unary/binary/member, binary dipecah lagi
  range/in/operand/result/bare, member result terpisah;
  MIR `lowerExpr` → 13 helper + binary is/logic/operator;
  ownership `checkExpr` → if/pick/closure/binary. Satu
  level rekursi kini hanya membawa locals kind-nya.
- **Stack compiler terprovisi eksplisit**
  (`compiler/claw_frontend/diagnostics/compiler_stack.h`):
  driver dan fuzz harness berjalan di thread stack
  512 MiB virtual (commit on demand). Ini bukan pengganti
  guard — guard membuat kedalaman finite dan penolakan
  bernama; stack terprovisi membuat penerimaan di dalam
  guard identik di Debug/Release/no-LLVM/ASan. Envelope
  penerimaan yang sudah ada (256/512) dipertahankan,
  program sah yang Release terima tidak ditolak.
- **Rantai import dibatasi bernama**: kedalaman rantai
  >512 ditolak `CAT0003` bertutor flatten; jumlah modul
  tidak dibatasi.
- **Two-pass loop/scan hanya bila perlu**: pass kedua
  claim (ownership) dan provenance (workspace) berjalan
  hanya bila pass pertama mengubah entry yang ada sebelum
  loop — hanya entry itu yang bisa dibaca berbeda di
  iterasi berikutnya. Loop bersarang 128 kini ±0,02 dtk.
- **MIR borrow check worklist + state slot**: liveness
  dan forward provenance chaotic-iteration worklist
  (persamaan fixpoint sama, termasuk must-enter
  first-arrival), transfer memindahkan state (snapshot
  tetap resolve pre-instruction), state per slot kunci
  dengan nilai shared immutable. Scan must-enter 100:
  timeout → ±0,8 dtk; 200: >60 dtk → ±5,3 dtk (Debug).

## Gate

- Robustness: 44 kasus (18 baru: rantai legal di dalam
  guard, over-limit bernama, loop/scan/pick bersarang,
  decl-chain, import chain 100 lolos/600 bernama).
- ctest no-LLVM Debug 7/7 termasuk property-fuzz-gate
  (mutate replay bersih).
- Build produk Release LLVM 23.1.3: 0 warning; frontend
  1505 kasus; robustness 44/44 juga di produk; ctest
  relevan 8/8 + native-direct-integration 1/1.
- Program dalam guard exact di produk: unary 200 `run`
  exit 7, binary 400 exit 144 (400 mod 256), scan/loop
  bersarang 32 exit 1.

Ledger G2 dan lampiran sintaks tidak berubah: ini
hardening penerimaan yang sudah ada, bukan bentuk baru.

## Residual

- Scan must-enter bersarang masih superlinear (200 ±5,3
  dtk Debug); di dalam guard dan selesai, belum linear.
- Loop bersarang yang setiap levelnya mengubah binding
  sebelum-loop masih bisa mengalikan pass kedua;
  bentuk umum (tanpa perubahan baseline) linear.
- Stack Windows terprovisi belum terkompilasi di VM ini
  (workflow Windows nonaktif sesuai keputusan desain teratifikasi).
