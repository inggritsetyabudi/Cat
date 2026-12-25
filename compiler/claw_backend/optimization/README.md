# compiler/claw_backend/optimization

Inventaris dan roadmap optimasi LLVM Claw (25 Des 2026, arahan Setya:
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
| IR pipeline | tidak ada | internalize (preserve-list teraudit) → `GlobalDCEPass` → `PassBuilder::buildPerModuleDefaultPipeline(O2)` atas modul gabungan (inlining lintas program↔runtime, instcombine/simplifycfg/GVN, loop passes, vectorizer/SLP sebagai bagian pipeline standar O2) |
| CodeGenOptLevel | `None` | `Default` |
| Function/data sections | tidak | ya (25 Des 2026) |
| LLD `--gc-sections` | tidak | ya (25 Des 2026), lapisan kedua sesudah globaldce |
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
VM sedang berbagi beban dengan lane lain (load ~3–8), jadi angka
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

Catatan sanitizer: relink ASan/UBSan/LSan yang ada menginstrumentasi
IR program + IR runtime terpisah (artefak `.ll` tidak berubah), jadi
subset sanitizer tetap membuktikan kode program+runtime, tetapi
tidak menginstrumentasi modul gabungan hasil internalize/globaldce
itu sendiri. Transformasi gabungan dibuktikan verifier LLVM
sebelum/sesudah merge dan pipeline, output exact debug+release,
panic/trap, stack guard, dan pin simbol di atas. Mengemit IR
gabungan khusus test untuk sanitizer adalah permukaan test baru;
belum dikerjakan, dicatat sebagai residual.

## Terukur 25 Des 2026: O3 tidak menang, Polly tidak lolos ambang

Metode: enam program representatif (loop bersarang 700³, stencil
Vec 1 jt × 200 pass, Vec push/index 200 rb × 200 ronde,
string/Show f-string 2 jt, saxpy Float64 Vec 100 rb × 2000 pass,
rantai inline f1–f5 20 jt). Waktu yang dibandingkan adalah CPU-time
proses anak (rusage user+sys), bukan wall, karena VM berbagi dengan
lane paralel; urutan varian di-interleave, median 7× compile dan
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
config tetap keputusan Setya, `generic` tetap default. JIT dan
PGO tidak dieksperimenkan: keduanya keputusan permukaan, bukan
pilihan pipeline internal.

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
  keputusan permukaan material Setya; belum diimplementasikan.
- **PGO**: butuh permukaan profile generate/use dan reproduksibilitas;
  keputusan permukaan Setya. **BOLT**: tool pasca-link eksternal,
  bertabrakan dengan tanpa-tool-eksternal diam-diam. Keduanya ditunda.
- **Target CPU `native`/fitur**: data lokal 25 Des 2026 tidak
  menunjukkan menang (geomean 0,999, di atas), dan `native`
  mengorbankan portabilitas/reproduksibilitas binary release.
  Bentuk config `claw.toml` adalah keputusan Setya; `generic`
  tetap default.
- **O3 vs O2**: sudah diukur 25 Des 2026 (di atas): executable
  byte-identik 6/6, compile CPU geomean +1,0%; release tetap O2
  tanpa permukaan CLI/config level optimasi. **Codegen
  units/parallel/ThinLTO cache**: tidak relevan
  untuk satu modul in-process; memecah modul kehilangan optimasi
  lintas fungsi. **`--icf`**: ditolak kecuali terbukti aman, karena
  bisa mengubah identitas function-pointer.
- **Sanitizer/coverage sebagai permukaan produk**: hari ini test-only
  (relink clang SDK). Menjadikannya flag CLI/config adalah keputusan
  permukaan Setya.
