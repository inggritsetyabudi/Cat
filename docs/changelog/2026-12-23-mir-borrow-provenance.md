# MIR borrow provenance: carrier, token warisan, capture — 23 Desember 2026 (lokal)

Slice MIR paralel sesudah gate move/borrow (19 Des) dan tracked
calls/scrutinee (23 Des), digabung dengan slice root parameter
(`2026-12-23-mir-param-root-borrows.md`) dan batch integrasi 10
(return `ref Array`, dispatch `Default` tulisan tangan):
provenance borrow yang sebelumnya dihitung
`untracked-borrow-bindings` kini diikuti sampai root pemiliknya.
Tanpa perubahan semantik bahasa; checker AST tetap yang utama
dengan diagnostik tutor.

## Yang sekarang dilacak di MIR

- Provenance multi-root (may-set): satu borrow boleh menunjuk
  beberapa root pemilik. Closure borrow-capture memegang root
  setiap capture-nya (`Closure.create` mencatat satu sumber
  provenance per capture), carrier hasil merge cabang memegang
  root kedua cabang (store ke result slot meng-union sumber),
  dan agregat view-shape/choice memegang root field/payload
  borrow-nya. Konflik dicek terhadap semua root; root yang
  diketahui dari provenance parsial tetap dicek walau sebagian
  sumber tidak bisa diikuti (dihitung untracked).
- Binding carrier (`Span`, `Maybe[ref Str]`, `Maybe[Span]`,
  Result Arena `Result[ref T, ArenaError]`, view shape) mengadopsi
  provenance temp hasil call-nya, dan copy carrier mewarisi root
  sumbernya. Drop carrier mengakhiri borrow-nya (bukan use yang
  menjaga liveness, bukan destroy root).
- Token warisan pick/try: payload `ref`/`ref mut`/carrier
  mewarisi provenance scrutinee (lowering men-stamp kategori
  payload di `MirPickCase::bindingPlaceKinds` dan
  `MirTryInst::ok/failPlaceKind`); payload owned tidak mewarisi
  apa pun. Ini menutup lubang lama di mana payload pick
  `arena.try_get(id)` tercatat sebagai root dirinya sendiri
  sehingga `arena.reset()` di dalam branch tidak terlihat MIR.
- Borrow turunan parameter/static: parameter dan static tidak
  membawa binding key di MIR, jadi identitasnya nama (event
  parameter dipetakan ke identitas `$place.<name>` yang sama
  dengan root scan slice root parameter, bukan identitas
  `$name:<name>` terpisah); proyeksi
  field/index selalu men-stamp root + path (`ref view[0]`,
  `ref cfg.db.port`, argumen proyeksi `borrow(ref cache.stored)`),
  dan hasil call borrow men-stamp root sumbernya untuk rantai
  berikutnya (`choose_view(outer.as_str())`).
- Teks statis bukan borrow pemilik: binding `Str` literal dan
  `Str.default()` ber-root statis, tidak dihitung untracked dan
  tidak pernah konflik.
- Borrow hasil method pengguna: return borrow dari receiver
  (`box.view() -> ref Array[T, N]`) maupun dari argumen eksplisit
  method kini ter-stamp sumbernya. Indeks sumber view-return
  menghitung `self` sebagai parameter 0, jadi sumber 0 adalah
  receiver dan argumen eksplisit i adalah parameter i + 1;
  receiver method pengguna naik di `args[0]`, bukan
  `builtinReceiver`. Mutasi pemilik selagi view hasil method
  hidup — yang masih lolos checker AST — tertangkap definite
  `mutate-while-borrowed` di gate MIR (true positive; lubang
  AST-nya residual dinyatakan, bukan ditutup diam-diam).
- Scan atas `Array[T, N]` dengan N > 0 must-enter: rebind
  carrier di body scan membunuh borrow lama sebelum bacaan
  sesudah scan (aturan must-enter AST yang sama), sedangkan
  scan Vec yang mungkin nol iterasi tetap menjaga borrow lama
  mungkin hidup.

## Batas jujur (bukan ownership MIR penuh)

- Checker lexical AST tetap lebih ketat dan utama; gate MIR
  membuktikan properti level-liveness. MIR belum checker utama:
  diagnostik tutor, aturan lexical (rebind kondisional,
  carrier disebut closure, shadow), dan definite assignment
  masih milik AST/sema.
- Residual untracked: borrow hasil call closure — sumbernya
  mungkin argumen atau capture dan tipe `fn` tidak membedakan,
  jadi tidak di-stamp (probe: closure mengembalikan
  `s.as_str()`, pemilik diubah, view dipakai sesudahnya masih
  lolos check dan MIR; ini lubang AST+MIR yang dinyatakan, bukan
  ditutup diam-diam) — dan proyeksi temporary anonim tanpa root
  bernama. Partial move tetap tidak ada di level MIR; indeks
  tetap wildcard `*`.
- Satu temuan definite baru di korpus adalah true positive:
  fixture escape `revise_closure_borrow_outer_assign_rejected`
  (closure borrow-capture di-assign ke variabel luar scope
  pemilik lalu dipanggil sesudah pemilik drop) kini tertangkap
  gate MIR `drop-while-borrowed` sebelum penolakan staged
  admission; sentinel native-nya diperbarui. Framing gate
  "internal error / compiler bug" untuk temuan definite tidak
  berubah di irisan ini.
- Tidak ada label G2 yang naik (G2-PRD-9-DATAFLOW tetap
  `[diputuskan]`) dan tidak ada perubahan sintaks; baris
  lampiran sintaks MIR gate diperbarui teksnya; hitungan
  lampiran tree gabungan 188 entri (N=114 C=8 R=64 ?=2, dua
  entri R->N dari irisan batch integrasi 10, bukan dari irisan ini) dan
  ledger G2 507 ID (92 diterima / 291 diputuskan / 124
  diusulkan).

## Bukti

- Unit test hand-built MIR (`ctest mir-analysis`): provenance
  carrier + copy, token warisan pick/try (payload owned bersih),
  capture closure dua root, merge cabang dua root, literal
  statis, borrow turunan parameter, rebind scan must-enter vs
  may-enter — ditulis merah dulu (10 kegagalan) sebelum
  provenance multi-root diimplementasi.
- Fixture nyata `compiler/claw_tests/ir/fixtures/mir-borrow-provenance.cat`
  di `run_mir_check_tests.sh`: `tracked-borrows=11`,
  `untracked-borrow-bindings=0`, lolos gate MIR -> LIR.
- Sweep korpus `claw mir-check` tree gabungan atas 1.224 file
  `.cat` di `compiler/claw_tests/` + `src/examples/`: 468
  mencapai MIR, borrow terlacak 837, binding borrow untracked
  0, argumen call/receiver untracked 0, `scan-borrows` 94,
  move terinfer 182, scrutinee mengonsumsi 52. Definite = 1,
  yaitu true positive fixture escape di atas; tidak ada
  penolakan baru atas fixture sah. (Angka irisan ini sendiri
  sebelum gabungan: 462 mencapai MIR, terlacak 782, untracked
  118 -> 0 dari basis f86c876.)
- Gate tree gabungan: build produk (LLVM 23.1.3, clang SDK) dan
  no-LLVM nol warning; frontend 959 counted cases; ctest produk
  12/12, ctest no-LLVM 4/4; matrix default 29 baris / 115 exact
  / 18 trap / 38 pinned / 31 sanitizer; mir-analysis +
  mir-check hijau (kedua fixture provenance dan root parameter
  untracked 0); doc tests + appendix guard hijau.
