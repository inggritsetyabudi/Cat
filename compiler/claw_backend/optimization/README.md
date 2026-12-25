# compiler/claw_backend/optimization

Inventaris dan roadmap optimasi LLVM Claw (25 Des 2026, arahan Setya:
pakai fitur canggih LLVM seperti LTO, JIT, Polly, dan dead-code
elimination, tidak terbatas itu saja, tetapi tetap menyesuaikan
kebutuhan). Prinsipnya: fitur hanya diklaim aktif bila terbukti jalan
lewat IR/objek/simbol/benchmark exact, bukan karena flag disebut.
Versi tetap claw 0.3.0 development build.

## Pipeline saat ini (terbukti dari kode)

Sumber: `claw_backend/codegen/native_object.cpp`,
`claw_backend/linker/elf_linker.cpp`, `claw_driver/native_build.cpp`.

| Aspek | Debug | Release |
|---|---|---|
| IR pipeline | tidak ada | `PassBuilder::buildPerModuleDefaultPipeline(O2)` per modul (inlining, instcombine/simplifycfg/GVN, loop passes, vectorizer/SLP sebagai bagian pipeline standar O2) |
| CodeGenOptLevel | `None` | `Default` |
| Function/data sections | tidak | ya (25 Des 2026) |
| LLD `--gc-sections` | tidak | ya (25 Des 2026) |
| Target CPU/fitur | `generic`, fitur kosong | sama |
| Reloc/code model | PIC, default | sama |
| Verifier | sebelum emit | sebelum + sesudah O2 |

Struktur modul menentukan bentuk LTO yang jujur:

- Program Cat adalah **satu modul LLVM**: semua unit multi-modul
  digabung di LIR, dimonomorphisasi, satu objek `.cat.o`. Inlining
  lintas file `.cat` sudah terjadi di dalam modul itu pada O2.
  ThinLTO antar-modul Cat karena itu tidak bermakna; mengklaimnya
  aktif akan jadi pura-pura.
- Runtime adalah objek kedua (`claw.runtime.ir`, dioptimasi O2
  sendiri di release). Sebelum 25 Des 2026 tidak ada DCE lintas
  program↔runtime: 91 simbol `claw.runtime.*` ikut tertaut di
  setiap executable, termasuk program hello.
- Arsip `lto`/`dtlto` yang ter-link ke `claw` dibutuhkan
  `liblldELF`; itu bukan bukti LTO aktif. Komponen Polly dan
  ORC/JIT tidak diminta di `claw_cmake/NativeObject.cmake`, walau
  header dan `libPolly.a`/`libPollyISL.a` tersedia di SDK 23.1.3.

## Aktif: release function/data sections + `--gc-sections`

Diaktifkan 25 Des 2026 sesudah pengukuran. LLVM memberi satu section
per fungsi/global di kedua objek release, LLD membuang section tak
terjangkau. Ini DCE LLVM/LLD, berbeda lapisan dari diagnostik
dead-code Cat `CAT0301` (debug warning, release error), yang tetap
berjalan di frontend dan tidak ditelan DCE.

Benchmark lokal (median 3 build, VM yang sama, program representatif;
angka absolut kasar, perbandingan sebelum/sesudah yang dipakai):

| Program | Release sebelum | Release sesudah | Simbol `claw.*` |
|---|---|---|---|
| hello | 23.432 B | 8.128 B | 91 → 2 |
| loop numerik 20 jt | 23.528 B, run ~59 ms | 8.648 B, run ~42 ms | 91 → 3 |
| koleksi Vec 200 rb | 23.640 B | 9.848 B | 91 → 7 |
| string/Show 20 rb | 23.528 B | 9.216 B | 91 → 5 |

Compile time release tidak berubah berarti (~115–130 ms kedua sisi).
Output exact debug+release sama; stack guard terbukti tetap hidup
(rekursi non-tail release berakhir `fatal: stack overflow` exit 101);
`run_llvm_direct_lld_tests.py` memaku simbol runtime tak terjangkau
hilang di release, tetap ada di debug, dan root stack guard bertahan.
Debug sengaja tidak di-gc: layout setia, compile cepat.

## Roadmap bersyarat (belum aktif, jangan diklaim)

- **Whole-program merge program+runtime + internalize + globaldce**
  (bentuk LTO yang jujur di arsitektur ini): meng-inline helper
  runtime kecil lintas objek, bukan hanya membuangnya. Syarat:
  daftar preserve teraudit (`main`, stack guard/signal handler,
  global ber-constructor/`used`, simbol yang dirujuk CRT/foreign),
  benchmark menang lawan gc-sections sekarang, exact debug+release,
  sanitizer subset hijau. Foreign `c` tetap deklarasi eksternal.
- **Polly**: library tersedia di SDK tetapi belum ter-link. Loop Cat
  membawa overflow/bounds-check panic eksplisit dan aliasing tak
  diketahui, deteksi SCoP kemungkinan menolak sebagian besar.
  Syarat sebelum linking Polly+ISL ke `claw` (bloat ukuran dan
  permukaan build baru): eksperimen eksternal atas `.ll` hasil emit
  menang jelas pada benchmark loop (ambang usul >10% geomean) tanpa
  mengubah output/panic. Sampai itu terbukti: ditunda.
- **JIT (ORC)**: nilai hanya dev-loop `claw run`/`claw test`, bukan
  jalur produksi dan bukan fallback diam-diam. Biaya: komponen ORC
  baru, resolusi simbol foreign/libc, stack guard/signal, argv/env/
  exit-code, dan permukaan CLI/config kapan JIT vs AOT. Itu
  keputusan permukaan material Setya; belum diimplementasikan.
- **PGO**: butuh permukaan profile generate/use dan reproduksibilitas;
  keputusan permukaan Setya. **BOLT**: tool pasca-link eksternal,
  bertabrakan dengan tanpa-tool-eksternal diam-diam. Keduanya ditunda.
- **Target CPU `native`/fitur**: mungkin menang performa, mengorbankan
  portabilitas/reproduksibilitas binary release. Bentuk config
  `claw.toml` adalah keputusan Setya; `generic` tetap default.
- **O3 vs O2**: layak diukur compile-time vs runtime/ukuran sebelum
  diganti. **Codegen units/parallel/ThinLTO cache**: tidak relevan
  untuk satu modul in-process; memecah modul kehilangan optimasi
  lintas fungsi. **`--icf`**: ditolak kecuali terbukti aman, karena
  bisa mengubah identitas function-pointer.
- **Sanitizer/coverage sebagai permukaan produk**: hari ini test-only
  (relink clang SDK). Menjadikannya flag CLI/config adalah keputusan
  permukaan Setya.
