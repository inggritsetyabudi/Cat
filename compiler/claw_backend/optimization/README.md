# compiler/claw_backend/optimization

Inventaris dan roadmap optimasi LLVM Claw (25 Des 2026, arahan desain teratifikasi:
pakai fitur canggih LLVM seperti LTO, JIT, Polly, dan dead-code
elimination, tidak terbatas itu saja, tetapi tetap menyesuaikan
kebutuhan). Prinsipnya: fitur hanya diklaim aktif bila terbukti jalan
lewat IR/objek/simbol/benchmark exact, bukan karena flag disebut.
Versi tetap claw 0.3.0 development build.

## Pipeline saat ini (terbukti dari kode)

Sumber: `claw_backend/codegen/native_object.cpp`,
`claw_backend/codegen/llvm_direct.cpp`,
`claw_backend/linker/elf_linker.cpp`, `claw_driver/native_build.cpp`.

| Aspek | Debug | Release |
|---|---|---|
| Modul | program + runtime dua objek terpisah | **whole-program**: runtime dibangun di `LLVMContext` yang sama, di-`Linker::linkInModule` ke modul program, satu objek `.cat.o` |
| IR pipeline | tidak ada | internalize (preserve-list teraudit) → `GlobalDCEPass` → `PassBuilder::buildPerModuleDefaultPipeline(O2)` atas modul gabungan (inlining lintas program↔runtime, instcombine/simplifycfg/GVN, loop passes, vectorizer/SLP sebagai bagian pipeline standar O2) → `MergeFunctionsPass` (25 Des 2026, terukur di bawah) |
| CodeGenOptLevel | `None` | `Default` (`Aggressive` terukur byte-identik, di bawah) |
| Function/data sections | tidak | ya (25 Des 2026) |
| LLD `--gc-sections` | tidak | ya (25 Des 2026), lapisan kedua sesudah globaldce |
| RELRO | `-z relro -z now` (full RELRO, 25 Des 2026) | sama |
| Target CPU/fitur | `generic`, fitur kosong | sama |
| Reloc/code model | PIC, default | sama |
| Verifier | sebelum emit | program + runtime sebelum merge, sesudah merge, sesudah pipeline |
| Artefak `.ll` | IR program terverifikasi pra-optimasi | sama persis (pra-merge); merge adalah langkah codegen, bukan ejaan artefak baru |

Struktur modul menentukan bentuk LTO yang jujur:

- Program Cat adalah **satu modul LLVM**: semua unit multi-modul
  digabung di LIR, dimonomorphisasi. Inlining lintas file `.cat`
  sudah terjadi di dalam modul itu pada O2. ThinLTO antar-modul Cat
  karena itu tidak bermakna; mengklaimnya aktif akan jadi pura-pura.
  Bentuk LTO yang jujur di arsitektur ini adalah whole-program
  program+runtime di atas — dan itu yang aktif di release.
- Sebelum 25 Des 2026 tidak ada DCE lintas program↔runtime: 91
  simbol `claw.runtime.*` ikut tertaut di setiap executable,
  termasuk program hello. Tahap pertama hari itu (function/data
  sections + `--gc-sections`, dua objek) membuang yang tak
  terjangkau; tahap kedua (whole-program) juga meng-inline dan
  menspesialisasi helper runtime yang terjangkau lintas batas objek
  lama, dan tidak lagi menjalankan O2 atas modul runtime penuh
  terpisah di setiap build.
- Arsip `lto`/`dtlto` yang ter-link ke `claw` dibutuhkan
  `liblldELF`; itu bukan bukti LTO aktif. `linker`/`ipo` kini
  diminta eksplisit di `claw_cmake/NativeObject.cmake` karena
  dipakai langsung (`llvm::Linker`, internalize, globaldce); arsipnya
  sudah ikut transitif sebelumnya. Komponen Polly dan ORC/JIT tidak
  diminta, walau header dan `libPolly.a`/`libPollyISL.a` tersedia di
  SDK 23.1.3.

## Preserve-list whole-program (teraudit)

Internalize hanya mencabut visibilitas eksternal definisi; globaldce
hanya membuang yang tak dirujuk modul gabungan. Yang dipertahankan
eksternal/root (detail + alasan di `native_object.cpp`):

- `main` — dirujuk startup CRT di luar modul gabungan.
- `claw.runtime.stack_guard.install` + handler
  `claw.runtime.internal.stack_guard_handler` — alamat handler
  lolos ke kernel lewat `sigaction`, jalan di alternate signal
  stack. Keduanya boleh ter-inline ke `main`; yang dipaku test
  adalah perilaku (fatal stack overflow exit 101, SIGSEGV asing
  tetap mati SIGSEGV) dan pesan fatalnya, bukan nama simbolnya.
- Anggota `llvm.used`/`llvm.compiler.used` (dikumpulkan dari modul
  gabungan) dan global `llvm.*` — root milik compiler, termasuk
  daftar constructor, tidak pernah diinternalize.
- Deklarasi bukan definisi dan tidak disentuh internalize:
  simbol `foreign c` (admission sudah menolak nama linkage `main`,
  `claw*`, `llvm*` dan tabrakan dengan simbol Cat; definisi runtime
  semuanya `claw.runtime.*`, jadi nama foreign tidak bisa diam-diam
  mengikat ke definisi runtime), panggilan libc, `stdout`/`stderr`,
  `__libc_stack_end` tetap resolve di link LLD seperti sebelumnya.
- `share` adalah visibilitas antar-modul workspace, bukan ABI
  ekspor: simbolnya `module::name` dengan `ffiStable=false`, semua
  modul workspace sudah tergabung di LIR, dan produknya executable
  tanpa permukaan dynamic-loading/ekspor simbol Cat.
  Menginternalize definisi `share` karena itu tidak mengubah
  kontrak yang teramati; fungsi yang alamatnya diambil (thunk
  closure, drop/show) tetap hidup lewat pemakaiannya.

Bukti simbol: pada objek release fixture single-file, string-owner,
arena-heap dan foreign-c-scalar, satu-satunya simbol global
terdefinisi adalah `main` dan `claw.runtime.stack_guard.install`
(persis preserve-list), dan simbol foreign (`getauxval`, `rand`,
`srand`, …) tetap undefined. Dipaku `run_llvm_direct_lld_tests.py`
lewat `nm` bila tersedia. Ini DCE backend, berbeda lapisan dari
diagnostik dead-code Cat `CAT0301` (debug warning, release error),
yang tetap berjalan di frontend dan tidak ditelan DCE. Debug sengaja
tetap dua objek tanpa gc/internalize: layout setia, simbol runtime
penuh tetap ada.

## Benchmark whole-program lawan gc-sections dua objek

A/B lokal 25 Des 2026, basis `d291d89` (gc-sections) lawan
whole-program, program yang sama, output exact identik
debug+release di semua program (termasuk panic overflow
`fatal: integer overflow` exit 134 dan stack guard exit 101).
VM sedang berbagi beban dengan irisan lain (load ~3–8), jadi angka
waktu absolut kasar; ukuran deterministik, compile median 7 build
interleaved, run minimum 15 run interleaved.

| Program | Ukuran release | Compile median | Run minimum |
|---|---|---|---|
| hello | 8.128 → 7.864 B (−3,2%) | ~2,3–2,5 dtk → ~0,5–0,6 dtk | — |
| loop numerik 20 jt | 8.584 → 8.392 B (−2,2%) | ~1,2–2,0 dtk → ~0,3–0,4 dtk | 105,7 → 94,3 ms |
| koleksi Vec 200 rb | 9.880 → 9.152 B (−7,4%) | ~1,9–2,7 dtk → ~0,5 dtk | 9,4 → 8,0 ms |
| string/Show f-string 20 rb | 9.904 → 8.792 B (−11,2%) | ~1,2–1,9 dtk → ~0,4 dtk | 7,0 → 7,0 ms |
| foreign `labs` 2 jt | 8.584 → 8.392 B (−2,2%) | ~1,2–2,3 dtk → ~0,3–0,4 dtk | noise (~5–7 ms kedua sisi) |

Compile menang struktural, bukan cuma noise: jalur lama menjalankan
O2 atas modul runtime penuh (91 fungsi) terpisah di setiap build
release; jalur whole-program menjalankan globaldce dulu sehingga O2
hanya mengolah runtime yang terjangkau. Ukuran turun di semua
program; run loop/Vec membaik, Show/foreign setara dalam noise.
Karena benchmark menang dan exactness terbukti, whole-program aktif
sebagai jalur release; tidak ada flag permukaan baru.

Catatan sanitizer (diperbarui 25 Des 2026, batch integrasi 28): relink
lama ternyata lebih lemah dari yang tertulis sebelumnya. Relink
`clang -fsanitize=address,undefined,leak` atas IR program + IR
runtime terpisah **tidak menginstrumentasi akses memori apa pun**:
pass ASan clang hanya menginstrumentasi fungsi yang membawa
atribut `sanitize_address`, dan IR program/runtime Cat tidak
membawa atribut itu, jadi flag hanya menautkan runtime sanitizer
dan interceptornya (LSan, cek alokator). Probe penentu: heap
overflow sengaja lewat pointer yang lolos ke `printf`
(`malloc(argc)`, store/load di offset `argc+7`) exit 0 tanpa
laporan pada relink terpisah di O0/O1/O2, dan dilaporkan
`heap-buffer-overflow` begitu fungsi yang sama membawa
`sanitize_address`. Klaim lama "program dan runtime
terinstrumentasi" karena itu ditarik; yang terbukti dari relink
lama hanya perilaku alokator/leak lewat interceptor.

Jalur yang benar sekarang test-only, tanpa permukaan CLI/config
baru: `claw-runtime-ir --whole-program-sanitizer <program.ll>
<out.ll>` menjalankan transformasi whole-program yang persis sama
dengan release (kode bersama `applyWholeProgramTransform`:
link runtime ke program, verifier, internalize kecuali
preserve-list, globaldce + O2, verifier lagi), lalu menandai
setiap fungsi terdefinisi dengan `sanitize_address` kecuali
handler stack guard (konteks async-signal di alternate stack;
fault asing tetap di-chain ke handler sebelumnya, di bawah relink
sanitizer itu handler ASan sendiri). Relink clang SDK
`-fsanitize=address,undefined,leak -O0` atas satu modul gabungan
itu — `-O0` agar tidak ada pipeline optimasi kedua yang
mengeliminasi akses sebelum pass ASan melihatnya (eliminasi heap
di O1 terbukti menyembunyikan overflow probe di atas). Artefak
`.ll` produk tidak berubah; ini permukaan test, bukan flag user.

Bukti dipaku ctest `native-whole-program-sanitizer`
(`run_whole_program_sanitizer_tests.py`): IR gabungan dari build
`--release` (single-file, string-owner, vec-push-pop, arena-heap)
global terdefinisinya hanya dalam preserve-list, runtime tak
terjangkau hilang oleh globaldce, semua fungsi terdefinisi
kecuali handler membawa `sanitize_address`, objek tersanitasi
mereferensikan `__asan_report_*`, executable exact dengan
`detect_leaks=1`, stack overflow tetap fatal bernama exit 101 di
bawah ASan, fixture IR sengaja heap-overflow dan leak dilaporkan
ASan/LSan, dan kontrol negatif relink terpisah atas fixture yang
sama tidak melaporkan apa pun. Subset sanitizer
`native-default-matrix` dimigrasi ke jalur gabungan yang sama
(inputnya IR build default/debug, jadi cek debug Arena ikut
terinstrumentasi; transformasinya identik).

Segel UBSan, jujur: LLVM 23 tidak punya pass UBSan level-IR atau
atribut `sanitize_undefined` (daftar atribut SDK hanya
`sanitize_address`/`hwaddress`/`memory`/`memtag` dan kawan);
cek UBSan disisipkan frontend C dari semantik sumber, jadi
`-fsanitize=undefined` atas IR gabungan tidak menciptakan cek
apa pun — objek tersanitasi tidak punya simbol
`__ubsan_handle_*` (dipaku test; bila LLVM kelak menambahkannya,
test gagal dan catatan ini wajib ditinjau) dan fixture
signed-overflow IR (`mul nsw` argc=2) membungkus ke -2 tanpa
laporan. Flag dipertahankan demi paritas runtime/interceptor,
bukan sebagai klaim cakupan. Kelas UB yang dicek UBSan di C
ditangani permukaan Cat sendiri: overflow aritmetika panic semua
mode, shift berlebih panic, bagi nol panic, bounds panic, dan
tidak ada deref null di permukaan aman; yang tersisa untuk ASan
adalah bug backend/runtime sendiri, dan itu yang kini benar-benar
terinstrumentasi. Residual suite relink terpisah itu ditutup
26 Des 2026 (batch integrasi 29): native shell, composition, float,
fixed-alloca, dan owned-shape kini memakai helper whole-program
gabungan yang sama di `-O0` (set flag per situs dipertahankan),
dan division memakai bentuk library helper
(`--sanitizer-library`: modul gabungan ditandai sama, ekspor
`share` dipertahankan tanpa internalize/globaldce karena harness
C memanggilnya). Relink terpisah yang tersisa adalah verifikasi
optimizer O0/O2 dan oracle cleanup non-sanitizer, yang memang
tidak mengklaim instrumentasi.

## Terukur 25 Des 2026: O3 tidak menang, Polly tidak lolos ambang

Metode: enam program representatif (loop bersarang 700³, stencil
Vec 1 jt × 200 pass, Vec push/index 200 rb × 200 ronde,
string/Show f-string 2 jt, saxpy Float64 Vec 100 rb × 2000 pass,
rantai inline f1–f5 20 jt). Waktu yang dibandingkan adalah CPU-time
proses anak (rusage user+sys), bukan wall, karena VM berbagi dengan
pekerjaan paralel; urutan varian di-interleave, median 7× compile dan
9× run. Mesin Intel Xeon Platinum 8321HC (`cooperlake`). Output
semua varian exact sama; program panic bounds-check memberi pesan
dan exit 134 yang sama di semua varian.

**O3 vs O2** (pipeline release diganti
`buildPerModuleDefaultPipeline(O3)`, claw dibangun ulang, lalu
dikembalikan): executable hasil **byte-identik 6/6 program** (juga
program panic), ukuran identik, jadi selisih run adalah lantai
noise pengukuran (geomean rasio run CPU O3/O2 0,995, per program
0,97–1,05 pada binary yang sama). Compile CPU median per program
223–240 ms (O2) vs 226–238 ms (O3), geomean rasio 1,010. O3 tidak
menghasilkan kode berbeda pada bentuk program ini dan tidak lebih
murah compile; permukaan transformasi yang lebih agresif (unroll
penuh, inlining threshold lebih tinggi) hanya menambah risiko
ukuran/compile-time pada modul besar tanpa bukti menang. **Release
tetap O2.** Ukur ulang hanya bila bentuk program/modul berubah
material (mis. modul jauh lebih besar atau loop trip-count tetap
dominan); tidak ada permukaan CLI/config untuk level optimasi.

**Polly** (eksperimen eksternal atas `.ll`, bukan flag di claw):
IR program dari `claw llvm`, IR runtime dari tool test-only
`claw-runtime-ir`, `opt` SDK 23.1.3 `-O2` vs `-O2 -polly` (juga
`-O3 -polly` dan flag kuat `-polly-process-unprofitable
-polly-detect-full-functions`), `llc -O2` function/data sections
PIC generic, link clang+LLD `--gc-sections`. Pipeline eksternal
ini bukan replika persis PassBuilder+TargetMachine claw (ukuran
exe beda), jadi hanya perbandingan antar-varian eksternal yang
dipakai. Hasil modul program: **tidak ada SCoP yang diterima** —
remark Polly menolak karena "function call cannot be handled"
(panggilan panic bounds/overflow di dalam loop), "loop has
multiple exits", dan bounds loop non-afine; executable
**byte-identik 6/6**, rasio geomean run CPU loop
(nested/stencil/float) 1,016 adalah noise pada binary identik.
Bentuk terkuat, modul gabungan program+runtime (`llvm-link`) lalu
`-O2 -polly -polly-process-unprofitable`: 5/6 executable identik,
tetapi `float_vec` berubah (+32 B) dan **lebih lambat** — run CPU
median 299 vs 196 ms, terkonfirmasi ulang 331 vs 189 ms. Ambang
>10% geomean loop tidak tercapai (menang 0% di modul program,
negatif di modul gabungan). **Polly tidak di-link**: komponen
`polly` memang tidak diminta di query llvm-config
`claw_cmake/NativeObject.cmake`; arsip SDK `libPolly.a` 3,76 MB +
`libPollyISL.a` 5,62 MB adalah biaya ukuran/build yang tidak
terbayar. Syarat ukur ulang: cek bounds/overflow terbukti
ter-hoist/tereliminasi dari loop panas (tidak ada panggilan panic
di badan loop) dan bounds `scan` afine, lalu eksperimen `.ll`
yang sama harus menang >10% geomean loop tanpa regresi seperti
`float_vec` di atas.

**Target CPU `native`** (data lokal saja, `llc -mcpu=native` atas
IR eksternal yang sama, pipeline `opt` tetap generic): geomean
rasio run CPU 0,999 (6 program) / 0,998 (loop), per program campur
0,89–1,12. Tidak ada bukti menang di mesin ini; bentuk permukaan
config tetap keputusan desain teratifikasi, `generic` tetap default. JIT dan
PGO tidak dieksperimenkan: keduanya keputusan permukaan, bukan
pilihan pipeline internal.

## Terukur 25 Des 2026 (batch integrasi 28): MergeFunctions + full RELRO aktif, sisanya tidak

Metode: switch eksperimen sementara di `native_object.cpp`/
`elf_linker.cpp` (env, tidak di-commit) di atas basis `01a75566`,
enam program (hello, loop numerik 20 jt, Vec push/index
200 rb × 200 ronde, string/Show f-string 2 jt, 24 closure thunk
identik, rekursi ekor), CPU-time proses anak ter-interleave,
median 3× compile dan 5× run (minimum run dilaporkan; VM berbagi
parallel work jadi waktu absolut kasar, ukuran deterministik).
Output semua varian exact sama (stdout/stderr/exit) di semua
program. Hanya dua kandidat yang diaktifkan; sisanya dicatat
dengan angkanya supaya tidak diukur ulang tanpa hipotesis baru.

**Aktif: `MergeFunctionsPass`** sesudah pipeline O2 whole-program
release. Program 24 closure identik: 13.928 → 11.176 B (−19,8%),
compile CPU median 153 → 110 ms, run minimum 63,1 → 63,2 ms;
hello/loop/Vec/string executable **byte-identik** lawan basis.
Bukti identitas: 24 thunk closure tetap 24 simbol di alamat
berbeda (thunk tail-jump 8 B), jadi identitas function-pointer
terjaga — inilah bedanya dengan `--icf=all` di bawah. Badan
identik dari monomorphisasi/drop/show glue adalah bentuk yang
memang dihasilkan compiler ini, jadi pass ini bekerja pada
bentuk program nyata, bukan hanya fixture.

**Aktif: full RELRO (`-z now` menemani `-z relro` yang sudah
ada)**, debug dan release (link line yang sama). Biaya +16 B di
hello/loop/Vec/string (7.864 → 7.880 B dst.), startup/run CPU
tidak berubah dalam noise (hello run minimum 0,64 → 0,63 ms per
run batch 100), `BIND_NOW` + `FLAGS_1 NOW` terbukti di
`readelf -d`, GOT ikut read-only sesudah relokasi. Tidak ada
semantik lazy-binding yang hilang: simbol `foreign c` yang tidak
ada (`missing_symbol_xyz`, cabang terjangkau) sudah ditolak LLD
saat link di basis, jadi keberadaan simbol terbukti terhadap
libc yang ter-link sebelum program jalan.

**Tidak diaktifkan, dengan angka:**

- **Hot-cold splitting** (`HotColdSplittingPass` sesudah O2):
  ukuran naik Vec +152 B, string +80 B, closure-identik +384 B,
  hello/loop identik; run minimum tidak membaik (Vec 16,3 →
  16,1 ms, string 150,0 → 149,8 ms, dalam noise). Blok panic
  yang terbelah membayar overhead fungsi `.cold` tanpa bukti
  icache menang pada ukuran modul ini.
- **CodeGenOpt `Aggressive`** lawan `Default`: executable
  **byte-identik** hello/loop/closure-identik dan ukuran identik
  di semua program. Tidak ada kode berbeda yang dihasilkan;
  tetap `Default`.
- **LLD `--icf=safe`**: byte-identik di semua program — thunk
  closure alamatnya diambil, jadi mode safe memang tidak boleh
  melipatnya, dan tidak ada fungsi identik lain yang tersisa
  sesudah globaldce+gc-sections. **`--icf=all`**: closure-identik
  13.928 → 10.984 B (−21,1%, 192 B lebih kecil dari
  MergeFunctions), tetapi melipat alamat fungsi yang diambil
  alamatnya, mengubah identitas function-pointer yang bisa
  diamati program. Selisih 192 B tidak membayar risiko semantik
  itu; MergeFunctions mengambil hampir semua kemenangan dengan
  thunk beralamat sendiri.
- **`GuaranteedTailCallOpt`**: rekursi ekor run minimum
  4,32 → 4,34 ms, ukuran sama; string +16 B; loop/Vec berubah
  kode tanpa menang ukuran/run. Rekursi ekor diri dan mutual
  sederhana sudah jadi loop oleh O2 di basis (program tak hingga
  keduanya hang di basis maupun varian, bukan exit 101), jadi
  tidak ada kemenangan terukur dan interaksi stack-guard untuk
  bentuk mutual non-inline tidak terbukti aman. Tetap mati.
- **Tuning loop-vectorize/SLP**: mematikan salah satunya
  (`PipelineTuningOptions`) menghasilkan executable
  **byte-identik 4/4** (loop/Vec/string/rekursi ekor) — kedua
  vectorizer saat ini tidak menghasilkan apa-apa pada bentuk
  program representatif (panggilan panic bounds/overflow di
  badan loop, sama seperti temuan Polly). Tidak ada tuas tuning
  yang terbukti; default O2 dipertahankan supaya program masa
  depan yang ceknya ter-hoist tetap bisa ter-vektorisasi.
- **Omit frame pointer release**: sudah terjadi. Memaksa
  `frame-pointer=none` pada semua fungsi menghasilkan executable
  byte-identik; memaksa `frame-pointer=all` mengubah kode
  (Vec/string +16 B). Tidak ada yang perlu diaktifkan.
- **Stack protector** (`sspstrong` semua fungsi): biaya
  +304…+328 B (+3,5…4,2%) di hello/loop/Vec/string, run minimum
  sama dalam noise, `__stack_chk_fail` jadi undefined baru.
  Ini hardening dengan biaya ukuran nyata dan mode gagal baru
  (abort canary), bukan kemenangan performa; keputusannya
  keputusan permukaan keamanan yang masih terbuka, belum diaktifkan.
- **Function/data sections di debug**: executable ukuran sama
  persis, objek hello +264 B, 91 simbol `claw.runtime.*` tetap.
  Sections + `--gc-sections` di debug memang mengecilkan hello
  27.216 → 8.568 B tetapi membuang simbol runtime 91 → 2,
  menghancurkan kontrak debug layout setia/simbol penuh yang
  dipaku test. Debug tetap tanpa sections/gc; pengecilan adalah
  pekerjaan release yang sudah aktif.
- **Parallel codegen / ThinLTO cache**: satu modul gabungan,
  compile CPU median hanya 28–45 ms untuk program representatif
  (159 KB IR/51 fungsi untuk program closure terbesar, 153 ms).
  Memecah modul untuk codegen paralel paling banter menghemat
  sebagian kecil dari itu dengan biaya thread/determinisme, dan
  cache ThinLTO tidak punya unit backend berulang untuk
  di-cache. Tidak relevan pada arsitektur satu modul ini;
  ukur ulang hanya bila modul/compile-time tumbuh material.
- **JIT/PGO/target CPU**: tidak dieksperimenkan ulang; permukaan
  keputusan desain teratifikasi, data target-native sebelumnya geomean 0,999.

## Roadmap bersyarat (belum aktif, jangan diklaim)

- **Polly**: sudah dieksperimenkan eksternal 25 Des 2026 dan tidak
  lolos ambang >10% geomean loop (di atas): SCoP ditolak panggilan
  panic/bounds non-afine, dan satu-satunya transformasi yang
  terjadi (modul gabungan, `float_vec`) membuat program lebih
  lambat. Tidak di-link. Ukur ulang hanya sesudah cek
  bounds/overflow keluar dari loop panas dan bounds `scan` afine.
- **JIT (ORC)**: nilai hanya dev-loop `claw run`/`claw test`, bukan
  jalur produksi dan bukan fallback diam-diam. Biaya: komponen ORC
  baru, resolusi simbol foreign/libc, stack guard/signal, argv/env/
  exit-code, dan permukaan CLI/config kapan JIT vs AOT. Itu
  keputusan permukaan material yang masih terbuka; belum diimplementasikan.
- **PGO**: butuh permukaan profile generate/use dan reproduksibilitas;
  keputusan permukaan yang masih terbuka. **BOLT**: tool pasca-link eksternal,
  bertabrakan dengan tanpa-tool-eksternal diam-diam. Keduanya ditunda.
- **Target CPU `native`/fitur**: data lokal 25 Des 2026 tidak
  menunjukkan menang (geomean 0,999, di atas), dan `native`
  mengorbankan portabilitas/reproduksibilitas binary release.
  Bentuk config `claw.toml` adalah keputusan desain teratifikasi; `generic`
  tetap default.
- **O3 vs O2**: sudah diukur 25 Des 2026 (di atas): executable
  byte-identik 6/6, compile CPU geomean +1,0%; release tetap O2
  tanpa permukaan CLI/config level optimasi. **Codegen
  units/parallel/ThinLTO cache**: terukur tidak relevan
  25 Des 2026 (satu modul, compile CPU 28–45 ms; di atas).
  **`--icf`**: terukur 25 Des 2026 — `safe` byte-identik,
  `all` mengubah identitas function-pointer; MergeFunctions
  mengambil kemenangannya dengan aman (di atas).
- **Sanitizer/coverage sebagai permukaan produk**: hari ini test-only
  (modul gabungan whole-program ditandai `sanitize_address`, relink
  clang SDK; lihat catatan sanitizer di atas, termasuk segel UBSan
  level-IR; seluruh suite relink sanitizer sudah modul gabungan
  sejak 26 Des 2026). Menjadikannya flag
  CLI/config adalah keputusan permukaan yang masih terbuka.
