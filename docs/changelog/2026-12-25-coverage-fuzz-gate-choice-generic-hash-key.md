# Fuzz coverage-guided deterministik (libFuzzer) + kunci choice/generik hash-konstan — 25 Des 2026

Di atas `d291d89` (batch integrasi 26). Lokal di branch
branch kerja; saat catatan ditulis belum di-push/PR/merge
(integrasi oleh maintainer). Dua residual fuzz ditutup: gate belum
coverage-guided, dan kunci choice/generik hash-konstan Set/Map
belum jadi generator model (residual irisan kunci shape
hash-konstan). Compiler tidak disentuh; yang berubah generator,
harness fuzz baru, opsi CMake opt-in, dan dokumen. Satu temuan
bahasa dicatat sebagai blocker di bawah, tidak diakali diam-diam
oleh generator.

## Coverage-guided gate

- `compiler/claw_tests/fuzz/fuzz_check.cpp`: harness libFuzzer
  satu input = satu sumber Cat single-file lewat pipeline yang
  sama dengan `claw check` satu unit plus lowering LIR
  (lex → parse → sema → ownership → MIR build + gerbang MIR
  check → LIR), ASan/UBSan no-recover + SanitizerCoverage.
  Satu-satunya penolakan yang diharapkan `DiagnosticError`
  berkode; exception lain/sanitizer/hang adalah temuan dan
  libFuzzer menyimpan artefaknya. Codegen native di luar cakupan
  (keadaan proses LLVM/LLD); sisi itu tetap ditutup build mutan
  diterima gate properti + suite native.
- Build hanya opt-in di direktori khusus:
  `-DCLAW_WITHOUT_LLVM=ON -DCLAW_BUILD_FUZZ_HARNESS=ON`
  (`build-fuzz`), yang menginstrumentasi `claw_frontend` di build
  itu saja; build produk/no-LLVM tidak berubah dan tidak
  mengompilasi harness. libFuzzer ikut Clang yang sudah jadi
  toolchain wajib — tidak ada dependensi baru. Opsi menolak
  non-Clang dengan pesan bernama. Registrasi ctest
  `coverage-fuzz-gate` hanya di build harness;
  `run_all_tests.sh` menjalankannya bila `CLAW_FUZZ_EXE` diisi
  dan mencetak skip bersuara bila tidak.
- `run_coverage_fuzz_gate.py` memaku kampanye agar layak gate:
  seed tetap 20261225 tercatat di ringkasan, runs tetap 6000,
  timeout per input + cap RSS, korpus seed digenerate
  deterministik dari sumber sah single-file gate properti pada
  seed tetapnya (163 seed terdedup, cap ukuran, dikirim sebagai
  daftar terurut eksplisit `-seed_inputs`, direktori korpus
  tumbuh di temp bukan repo).
- Determinisme diukur, bukan diasumsikan: seed/runs identik pada
  binary yang sama **drift** cov/ft/korpus di bawah ASLR
  (urutan iterasi hash-pointer di dalam compiler mengubah umpan
  balik coverage; fase seed sendiri eksak cov 18947/ft 58732
  tiga kali), dan **replay eksak** dengan ASLR mati. Driver
  memprobe `setarch -R` dan memakainya bila tersedia, mencatat
  `aslr=off/on` di ringkasan agar jaminan yang lebih lemah tidak
  pernah senyap di platform tanpa personality. Build harness
  juga mematikan trace-cmp/indirect-calls agar operand kamus
  turunan pointer tidak masuk kampanye (tradeoff: kamus
  perbandingan libFuzzer hilang; crossover dari korpus seed
  tetap memasok token — kampanye eksplorasi panjang yang mau
  kamus itu bisa melepas flag `-fno-` di build-nya sendiri dan
  menerima evolusi tak ter-replay). Reproduksi kanonis temuan
  tetap artefak standalone (`claw-fuzz-check <artefak>`), tidak
  bergantung replay kampanye.

## Generator kunci choice/generik hash-konstan

- 850 → 922 kasus (scale 1, +72). 850 kasus pertama
  byte-identik untuk seed yang sama: hash stream
  (id/kind/file/stdout/expect) sebelum dan sesudah sama persis
  (`62f68284…`); keluarga baru dari stream berseed sendiri yang
  ditambahkan sesudahnya, deterministik (dua kali `build_cases`
  identik).
- `choice-hash-key-valid` 12 + kembaran `--release` exact untuk
  tiap kasus (12): Set/Map atas kunci choice
  `alpha(Int32, Int32)`/`beta(Int32)`/`gamma` ber-`Hash` manual
  konstan dan `Equal` manual membedakan varian lalu id — kode
  tag alpha di luar `Equal`, jadi `alpha(k, tag)` dan `beta(k)`
  hidup berdampingan di collision total dan duplikat alpha
  membuktikan kode tag tersimpan dipertahankan. Urutan operasi
  acak insert/contains/remove/get melawan model Python, scan
  penutup memaku urutan insertion; growth 24–36 pasang id
  alpha/beta + singleton gamma dengan remove/reinsert alpha
  massal. Subkeluarga keempat bentuk payload owned
  `alpha(String)`: `Equal` varian-saja via `is` (satu-satunya
  bentuk yang bisa ditulis hari ini, lihat blocker) dengan scan
  `Show` turunan memaku payload owned mana yang dipertahankan
  duplikat dan mana yang di-drop.
- `generic-hash-key-valid` 12 + kembaran `--release` (12):
  Set/Map atas kunci `Wrap[T]` ber-impl generik `Hash`/`Equal`
  tak bersyarat atas `T` (tanpa bound `T: Hash`; hanya id yang
  membedakan) — `Wrap[String]`, `Wrap[Int32]`, zero-size
  `Wrap[Empty]` (id berbeda hidup berdampingan), bersarang
  owned `Wrap[Vec[String]]` dan `Wrap[Wrap[String]]`, helper
  generik `probe_contains[T]` dispatch lewat impl yang sama.
  Dicek per operasi melawan model Python seperti kunci shape.
- `trap-choice-generic-hash-key` 6 + kembaran `--release` 6:
  `Hash`/`Equal` manual menjebak pada kunci choice/generik —
  overflow cabang alpha `Hash` choice dan `Hash` generik,
  bagi-nol `Equal` yang hanya dicapai perbandingan
  sevarian/se-id, saat insert dan probe contains/get — wajib
  berhenti di trap `fatal:` bernama yang sama di kedua mode.
- `mutate-choice-generic-hash-key` 12: mutasi berseed atas
  sumber sah baru, properti check yang sama, mutan diterima
  sampel terkap 3 di-build saja, tidak pernah dieksekusi.
- README gate, docstring runner, dan
  `docs/design/memory-safety-invariants.md` §6 diperbarui ke
  hitungan, cakupan, dan bentuk gate coverage-guided baru.

## Blocker tercatat: pick choice payload owned lewat `ref`

`Equal` yang membedakan payload owned kunci choice **tidak bisa
ditulis hari ini**: `pick` atas `ref Key` ditolak `CAT0201`
bahkan bila hanya payload copy yang diikat dan payload owned
di-wildcard, padahal tidak ada yang dipindah:

```cat
choice Key {
    alpha(Int32, String)
    beta(Int32)
    gamma
}
fn key_id(key: ref Key) -> Int32 {
    pick key {
        alpha(id, _) { return id }
        beta(id) { return id }
        gamma { return -1 }
    }
}
```

`claw check` menolak `CAT0201: Cannot pick an owned payload out
of a borrowed ref Key value...`. Akarnya cek ownership
type-level (`pickTypeContainsOwned` + scrutinee view → tolak,
tanpa melihat binding pola), dan memperbaikinya bukan sekadar
melonggarkan cek: lowering MIR mengikat wildcard flat ke slot
switch dan menjadwalkan drop-nya di akhir cabang, jadi pick
lewat view wajib tidak men-drop payload tak terikat/wildcard —
slice frontend+MIR tersendiri, di luar irisan fuzz ini. Generator
tidak menyederhanakan diam-diam: subkeluarga payload owned
tetap ada dengan `Equal` varian-saja yang jujur bisa ditulis +
scan `Show` memaku payload tersimpan, dan batasnya dicatat di
sini, README gate, dan komentar generator. Perbaikan akar
(binding-aware ownership + lowering pick-view tanpa drop
wildcard) adalah pekerjaan irisan frontend berikutnya; sesudahnya
subkeluarga ini bisa naik ke `Equal` membedakan id dengan tag
owned di luar `Equal` seperti bentuk copy-nya.

## Bukti

- Gate properti produk penuh binary sendiri: 922/922 lolos
  34,2 dtk jobs=4 (budget 540 dtk). `--check-only` binary
  no-LLVM terinstrumentasi build-fuzz sendiri: 922/922 50,3 dtk
  (`ASAN_OPTIONS=detect_leaks=0`; LSan di VM ini fatal karena
  ptrace_scope, bukan temuan compiler).
- Keluarga baru saja 72/72; berburu bug di luar seed gate:
  keluarga baru seed 777 dan 20261225 scale 2 (144 kasus per
  seed) menemukan satu cacat template — `probe_contains` tak
  terpakai bila operasi acak family generik bersarang tak pernah
  menarik cabang contains (error dead-code release) — diperbaiki
  dengan pemakaian deterministik sebelum loop, family itu
  48/48 di tiga seed scale 2 sesudahnya. Bug compiler: nol
  selain blocker `CAT0201` di atas.
- Coverage gate: ctest `coverage-fuzz-gate` di build-fuzz hijau
  60,3 dtk (6000 input, seeds 163, korpus tumbuh 719,
  cov 20548, ft 66049, aslr=off, di bawah load parallel work;
  3000 input ~11 dtk tanpa load). Replay deterministik terukur:
  dua jalan driver 3000 input identik persis (cov 20285,
  ft 64652, korpus tumbuh 511, 11,1/11,2 dtk). Kampanye panjang
  berburu bug seed 777, 60000 input: tanpa temuan, cov 21839,
  ft 73974, 154,2 dtk; seed 20261226 60000 input: tanpa temuan,
  cov 21784, ft 72991, 346,9 dtk di bawah load parallel work.
  Total kampanye coverage irisan ini >140 ribu input, temuan
  crash/sanitizer/hang: nol.
- Build produk + build-fuzz (harness, claw, mir-tests) dari tree
  ini rc 0 dengan clang++ SDK LLVM 23.1.3 + ninja portabel
  sesudah VM reset menghapus ninja apt dan `libzstd.a`/
  `libxml2.so` dev (dipulihkan dari cache `~/workspace/tools`).

## Residual coverage

- Job CI untuk `build-fuzz` belum ditambah (file workflow;
  keputusan implementasi/desain teratifikasi saat integrasi) — gate sudah
  terdaftar ctest di build harness dan di `run_all_tests.sh`
  via `CLAW_FUZZ_EXE`, tapi belum jalan otomatis di CI.
- Harness tidak mencakup codegen native, workspace multi-modul,
  dan driver (dead-code, diagnostik terformat): satu unit
  single-file lex→LIR saja. Mutan diterima gate properti tetap
  hanya di-build.
- Replay eksak kampanye butuh `setarch -R`; di platform tanpa
  personality driver mencatat `aslr=on` dan evolusi bisa drift
  ±1% cov antar jalan (artefak temuan tetap reproduksi eksak
  standalone).
- `Equal` membedakan payload owned kunci choice terblokir
  `CAT0201` di atas. `Equal` tak konsisten dengan `Hash` tetap
  tidak digenerate (pelanggaran kontrak pengguna). Jumlah
  panggilan `Hash`/`Equal` per operasi tidak dipaku (detail
  implementasi slot-hash tersimpan).
- Indeks `docs/changelog/README.md` tidak diedit tangan
  (digenerate); regenerasi saat integrasi.
