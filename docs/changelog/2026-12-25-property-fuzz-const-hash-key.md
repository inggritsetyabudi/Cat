# Property/fuzz gate: kunci shape hash-konstan (collision total) Set/Map — 25 Des 2026

Di atas `6efc857` (batch integrasi 25, fuzz 778). Lokal di branch
branch kerja; saat catatan ditulis belum di-push/PR/merge
(integrasi oleh maintainer). Menutup residual yang dicatat
perluasan fuzz 25 Des 2026 sebelumnya: Set/Map kunci shape
manual dengan hash konstan (collision total) hanya punya
fixture native audit (`revise_smq_hash_slot_native`), belum
jadi generator model — model `coll-model-valid` kuncinya
`Int32`/`String` ber-hash normal. Compiler tidak disentuh;
ini murni generator + dokumen.

## Yang berubah

- 778 → 850 kasus (scale 1, +72). 778 kasus pertama
  byte-identik untuk seed yang sama: hash stream
  (id/kind/file/stdout/expect) sebelum dan sesudah perubahan
  sama persis (`1db95bd5…`); keluarga baru dari stream
  berseed sendiri yang ditambahkan sesudahnya, deterministik
  (dua kali `build_cases` identik).
- `const-hash-key-valid` 24 + kembaran `--release` exact
  stdout untuk tiap kasus (24): Set/Map atas kunci shape yang
  `Hash` manualnya mengembalikan konstanta (0/7/42/`UInt64`
  maksimum, dipilih RNG) sehingga semua kunci bertabrakan
  total dan hanya `Equal` manual yang membedakan — pada
  sebagian field saja, jadi insert duplikat membawa payload
  owned berbeda dari kunci tersimpan dan scan penutup
  membuktikan kunci/payload pertama dipertahankan, duplikat
  masuk di-drop, replacement Map mempertahankan kunci dan
  posisi, remove menggeser, reinsert menempel di akhir,
  urutan scan adalah urutan insertion. Urutan operasi acak
  insert/contains/remove/get/len domain id kecil (duplikat,
  remove absen, reinsert sering) dicek per operasi melawan
  model Python. Enam subkeluarga: Set[Key] dan
  Map[Key, String] (`Equal` id saja, tag `String` membedakan
  payload), `Pair` dua-field `Equal` dengan field zero-size
  `Unit`+`Empty`, kunci zero-size `OnlyUnit` ber-impl manual
  di Set+Map, payload bersarang `Vec[String]` di dalam kunci
  (drop saat duplikat/remove/replace), dan growth 36–60 kunci
  bertabrakan (permutasi aritmetika `(step*stride)%prime`
  dihitung loop tergenerate dan model Python secara identik,
  remove massal separuh, reinsert urutan terbalik ber-tag
  kedua; Map loop 30–50 entri remove/reinsert genap).
  Berbeda dari sampel release keluarga valid sebelumnya, di
  sini tiap kasus jalan debug dan release: properti yang
  diuji memang kesamaan semantik collision di kedua mode.
- `trap-const-hash-key` 6 + kembaran `--release` 6:
  `Hash`/`Equal` manual yang menjebak wajib memunculkan trap
  bernama yang sama di kedua mode — overflow `UInt64` di
  `Hash` saat insert dan saat probe contains/remove/get,
  bagi-nol di `Equal` saat insert duplikat membandingkan id
  sama di bawah collision total (`fatal: integer overflow` /
  `fatal: integer division or remainder by zero` terpaku per
  kasus), bukan crash senyap atau jawaban salah.
- `mutate-const-hash-key` 12: mutasi berseed atas sumber sah
  baru, properti check yang sama, mutan diterima sampel
  terkap 3 di-build saja, tidak pernah dieksekusi.
- README gate, docstring runner, dan
  `docs/design/memory-safety-invariants.md` §6 diperbarui ke
  hitungan dan cakupan baru.

## Bukti

- Gate produk penuh binary sendiri (build dari tree ini,
  clang++ SDK LLVM 23.1.3): 850/850 lolos 131,0 dtk jobs=4
  di bawah load VM parallel work (budget gate 540 dtk, timeout
  ctest 600 dtk tidak terancam); `--check-only` binary yang
  sama 850/850 27,8 dtk; ctest `property-fuzz-gate` di build
  yang sama hijau 150,4 dtk. Keluarga baru saja 72/72 pada
  jalan pertama sesudah template diperbaiki.
- Berburu bug di luar seed gate (binary sibling
  worktree integrasi yang sumber compilernya identik
  dengan basis, selagi build sendiri antre di VM penuh):
  keluarga baru seed 777 dan 20261225, scale 2 (144 kasus
  per seed): 288/288 lolos; gate penuh 850/850 juga lolos
  dengan binary itu (245,4 dtk di bawah load). Bug compiler
  ditemukan: nol. Kegagalan awal semuanya template generator
  (`&&` bukan operator Cat — `and`; field zero-size tak
  pernah dibaca adalah error dead-code release — kini dibaca
  `Equal`; main unrolled 60 insert terlalu lambat di-build
  `--release` mendekati timeout gate 30 dtk — growth kini
  loop permutasi, sumber kecil), bukan bug compiler.

## Residual coverage

- Tetap bukan coverage-guided; mutan diterima hanya di-build.
- `Equal` yang tidak konsisten dengan `Hash` (kunci equal
  ber-hash beda) tidak digenerate: itu pelanggaran kontrak
  pengguna, perilaku kontainernya tidak diratifikasi sebagai
  semantik yang dipaku generator.
- Kunci choice manual hash-konstan dan kunci generik
  `Wrap[T]` hash-konstan belum jadi subkeluarga; bentuk
  manual choice ada di fixture semantik, generik zero-size
  di keluarga zero-size.
- Jumlah panggilan `Hash`/`Equal` per operasi tidak dipaku:
  itu detail implementasi slot-hash tersimpan, bukan semantik
  bahasa; yang dipaku hasil dan urutan yang teramati program.
