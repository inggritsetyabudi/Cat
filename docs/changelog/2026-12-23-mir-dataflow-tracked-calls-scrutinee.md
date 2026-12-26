# MIR dataflow: argumen builtin/foreign + scrutinee terlacak — 23 Desember 2026 (lokal)

Slice MIR ketiga sesudah gate move/borrow (19 Des): kelas yang
sebelumnya dihitung untracked di `claw mir-check` kini benar-benar
ditandai saat lowering dan divalidasi dataflow move/borrow di
batas MIR -> LIR. Tanpa perubahan semantik bahasa; checker AST
tetap yang utama dengan diagnostik tutor, temuan definite di MIR
tetap bug compiler.

## Yang sekarang dicek di MIR

- Argumen call dan receiver builtin mengikuti kategori parameter
  yang di-stamp lowering dari signature teresolusi
  (`MirCallInst::argParamKinds` / `receiverParamKind`): parameter
  owned mem-move (`names.push(s)`, `Anchor.new(t)`, elemen
  `vec[s, t]`, argumen closure owned), parameter `ref`/`ref mut`
  meminjam (termasuk pinjaman implisit argumen owned dan receiver
  builtin seperti `s.len()`/`arena.alloc(...)`), parameter carrier
  meminjam bersama, dan parameter plain hanya membaca
  (`println(s)`, interpolasi f-string — keduanya sah selagi borrow
  `ref mut` pemilik hidup). Ini berlaku untuk callee builtin,
  foreign, closure, print, dan user; substitusi generik dari
  instansiasi call ikut di-stamp. Kategori yang tidak bisa
  di-stamp tetap dibaca dan dihitung `untracked-call-args` /
  `untracked-receivers`.
- Scrutinee `pick` yang mengonsumsi (choice dengan payload owned,
  persis aturan konsumsi AST; pick payload plain dan uji `is`
  tidak mengonsumsi) dan scrutinee `try` mem-move tempat owned-nya
  di MIR (`consumesScrutinee`); binding payload yang memiliki data
  sesudahnya. Drop pembuangan scrutinee di daun wildcard adalah
  drop tepat-sekali (`MirDropInst::afterConsume`), bukan
  drop-after-move.
- `scan` atas iterable Vec/Array/Span/Str meminjam pemiliknya
  bersama selama body, dengan binding item sebagai carrier;
  root di balik view inline (`scan byte over text.as_str()`,
  `scan x over holder.values`, `values.span()`) di-stamp beserta
  path field-nya. Liveness item mati di header scan, jadi mutasi
  pemilik sesudah scan (termasuk di iterasi loop berikutnya)
  tidak konflik palsu.
- Presisi path field di borrow check MIR: borrow mencatat path
  dari root (`holder.values`, `rows.*`), konflik hanya pada path
  yang tumpang tindih, jadi mutasi field lain (`holder.other`)
  selagi scan/borrow field hidup tetap sah, dan mutasi field yang
  sama tetap konflik definite. Provenance borrow proyeksi
  (`ref holder.values`, `ref mut local.db.port`) kini diikuti
  lewat temporary proyeksi ke root + path-nya; langkah proyeksi
  perantara tidak dihitung borrow yang dipegang siapa pun.
- Laporan `claw mir-check` menambah `untracked-receivers`,
  `scrutinee-consumes`, dan `scan-borrows` supaya cakupan baru
  ini terukur, bukan diklaim.

## Batas jujur (bukan ownership MIR penuh)

- Checker lexical AST tetap lebih ketat dan utama; gate MIR
  membuktikan properti level-liveness.
- Provenance yang masih untracked: borrow hasil call tanpa stamp
  sumber (mis. closure yang mengembalikan borrow), cabang yang
  menggabung pemilik berbeda, token warisan pick/try, dan borrow
  proyeksi dari temporary tanpa root bernama. Scan atas iterable
  literal/temporary/parameter tanpa identitas binding tidak
  dihitung `scan-borrows` (item hanya terlacak liveness-nya).
- Partial move tidak ada di level MIR; move whole-binding saja.
  Path indeks adalah wildcard (`*`), bukan indeks persis.
- Lifetime analysis tetap staged; tidak ada label G2 yang naik
  dari irisan ini dan tidak ada perubahan sintaks (lampiran
  sintaks tidak berubah).

## Bukti

- Unit test hand-built MIR (`ctest mir-analysis`): argumen builtin
  stamped owned/plain/ref, receiver stamped ref/owned, pick/try
  mengonsumsi vs plain, drop pembuangan wildcard, konflik scan
  borrow, dan presisi path field disjoint vs sama — ditulis
  merah dulu (9 + 1 kegagalan) sebelum klasifikasi diimplementasi.
- Fixture nyata `compiler/claw_tests/ir/fixtures/mir-dataflow-tracked.cat`
  di `run_mir_check_tests.sh`: `moves=5`,
  `untracked-call-args=0`, `untracked-receivers=0`,
  `scrutinee-consumes=2`, `scan-borrows=2`,
  `untracked-borrow-bindings=0`, dan lolos gate MIR -> LIR.
- Sweep korpus `claw mir-check` atas 1.188 file `.cat` di
  `compiler/claw_tests/` + `src/examples/`: 448 mencapai MIR,
  definite = 0. Dibanding basis sebelum slice (447 file mencapai
  MIR): move terinfer 99 -> 156, argumen call untracked 64 -> 0,
  receiver untracked 0, scrutinee mengonsumsi 43, scan borrow
  ber-root bernama 70, borrow terlacak 135 -> 192, binding borrow
  untracked 110 -> 103. Sweep yang sama menangkap dan menutup
  tiga bentuk false-definite selama pengembangan (liveness item
  scan bocor melewati scan, mutasi field disjoint, langkah
  proyeksi perantara) sebelum slice selesai.
- Gate: build produk (LLVM 23.1.3, clang SDK) dan no-LLVM nol
  warning; ctest produk 12/12, ctest no-LLVM 4/4; frontend 938
  kasus; `run_mir_check_tests.sh` hijau di kedua varian.
