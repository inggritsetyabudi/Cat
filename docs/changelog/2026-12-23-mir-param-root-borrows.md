# MIR dataflow: root parameter terlacak — 23 Desember 2026 (lokal)

Slice MIR paralel sesudah argumen builtin/foreign + scrutinee
terlacak (23 Des), digabung dengan slice provenance borrow
(`2026-12-23-mir-borrow-provenance.md`) dan batch integrasi 10: borrow
yang root-nya parameter fungsi kini terlacak gate MIR. Tanpa perubahan semantik bahasa; checker AST
tetap yang utama dengan diagnostik tutor, temuan definite di MIR
tetap bug compiler.

## Masalahnya

Parameter fungsi biasa tidak membawa `backendBindingKey`
(identitasnya nama, lihat `MirParam`), jadi event parameter
tiba di analisis MIR tanpa key dan dilewati. Akibatnya subkelas
yang dicatat STATUS sebagai untracked — "scan items over
literal/temporary/parameter iterables without a named root" —
sebenarnya mencakup bentuk yang sangat biasa: `scan item over
values` dengan `values: ref Vec[Int32]` / `Span[Int32]` /
`holder.values` dari `holder: ref Holder`, dan reborrow
`val view = ref values` dari parameter `ref`. Probe basis
(binary batch integrasi 9) atas fixture baru: `scan-borrows=0`,
`tracked-borrows=0`, `untracked-borrow-bindings=1`.

## Yang sekarang dicek di MIR

- Lowering scan men-stamp root tanpa key sebagai
  `"$place.<name>"` (`iterableRootKey`), bukan mengosongkannya.
- Borrow check memetakan event tanpa key yang menamai parameter
  fungsi (atau root scan `"$place.<name>"`) ke identitas yang
  sama, jadi provenance item scan/reborrow ber-root parameter
  tersambung ke event mutasi parameter itu sendiri: `push`
  lewat parameter `ref mut` di dalam body scan selagi item
  masih dipakai, dan mutasi parameter selagi reborrow-nya
  hidup, kini konflik definite di gate kedua. Mutasi sesudah
  scan selesai / sesudah pemakaian terakhir reborrow tetap sah
  (liveness, bukan scope).
- Lokal yang men-shadow parameter membawa binding key sendiri,
  jadi event-nya tidak pernah bertabrakan dengan identitas
  `"$place.<name>"` parameter.
- Di tree gabungan, event tanpa key lebih dulu mendapat
  identitas sintetis `"$name:<name>"` dari slice provenance;
  pemetaan root parameter menyatukan identitas itu ke
  `"$place.<name>"`, jadi root item scan dan mutasi lewat
  parameter itu sendiri tetap satu identitas (tanpa penyatuan
  ini konflik push-di-dalam-scan hilang).

## Batas jujur (bukan ownership MIR penuh)

- Checker lexical AST tetap lebih ketat dan utama; gate MIR
  membuktikan properti level-liveness.
- Provenance yang waktu irisan ini ditulis masih untracked —
  borrow hasil call yang belum diadopsi binding carrier, cabang
  yang menggabung pemilik berbeda, token warisan pick/try —
  ditutup slice provenance paralel di tree gabungan. Residual
  untracked gabungan: borrow hasil call closure (sumber argumen
  vs capture ambigu), proyeksi temporary anonim tanpa root
  bernama, dan scan atas iterable literal/temporary tanpa root
  bernama (item hanya terlacak liveness-nya).
- `tracked-borrows` kini ikut menghitung root parameter itu
  sendiri sebagai borrow terlacak (analog binding borrow
  lokal), jadi lonjakan hitungan sweep sebagian adalah root
  parameter yang sebelumnya tak terlihat, bukan hanya item
  scan baru.
- Temuan probe sampingan, TIDAK diubah irisan ini: rebinding
  carrier lokal di dalam scan (`var view = a.span(); scan item
  over view { view = b.span(); println(item) }`) diterima
  checker AST tetapi gate MIR basis melaporkan definite
  `mutate-while-borrowed` — false definite yang sudah ada
  sebelum irisan ini, perlu slice tersendiri.
- Lifetime analysis tetap staged; tidak ada label G2 yang naik
  dari irisan ini dan tidak ada perubahan sintaks (baris MIR
  gate di lampiran sintaks diselaraskan ke keadaan untracked
  terkini, status tetap C).

## Bukti

- Unit test hand-built MIR (`ctest mir-analysis`): push lewat
  root parameter scan konflik definite, push sesudah scan
  bersih, reborrow parameter terlacak dan mutasi parameter
  selagi reborrow hidup konflik — ditulis merah dulu
  (3 kegagalan) sebelum normalisasi diimplementasi.
- Fixture nyata
  `compiler/claw_tests/ir/fixtures/mir-dataflow-param-root.cat`
  di `run_mir_check_tests.sh`: `scan-borrows=3`,
  `tracked-borrows=8` di tree gabungan (7 sebelum gabungan;
  carrier parameter `Span` kini ikut terhitung provenance),
  `untracked-borrow-bindings=0` (sebelumnya 0/0/1), lolos gate
  MIR -> LIR.
- Sweep korpus `claw mir-check` tree gabungan atas 1.224 file
  `.cat` di `compiler/claw_tests/` + `src/examples/`: 468
  mencapai MIR, `scan-borrows` 94, `tracked-borrows` 837,
  binding borrow untracked 0, argumen call/receiver untracked
  0, move terinfer 182, scrutinee mengonsumsi 52, definite = 1
  (true positive escape closure dari slice provenance). Angka
  irisan ini sendiri sebelum gabungan: 463 mencapai MIR,
  `scan-borrows` 72 -> 92, terlacak 201 -> 552, untracked
  119 -> 114.
- Gate tree gabungan: build produk (LLVM 23.1.3, clang SDK) dan
  no-LLVM nol warning; ctest produk 12/12, no-LLVM 4/4;
  frontend 959 kasus; matrix 115 exact / 18 trap / 38 pinned /
  31 sanitizer; `run_mir_check_tests.sh` hijau.
