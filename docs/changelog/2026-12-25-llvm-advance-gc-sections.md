# LLVM advance tahap pertama: release function/data sections + LLD `--gc-sections` — 25 Des 2026

Arahan desain teratifikasi: pakai fitur canggih LLVM seperti LTO, JIT, Polly, dan
dead-code elimination, tidak terbatas itu saja, tetapi menyesuaikan
kebutuhan. Audit pipeline menemukan program Cat satu modul LLVM
(ThinLTO antar-modul Cat tidak bermakna, inlining lintas file sudah
di dalam modul pada O2 release) dan runtime objek kedua tanpa DCE
lintas objek: 91 simbol `claw.runtime.*` tertaut di setiap executable.

Yang diaktifkan sesudah pengukuran: release memberi satu section per
fungsi/global di kedua objek (`TargetOptions.FunctionSections` +
`DataSections` saat `optimize`) dan LLD menautkan dengan
`--gc-sections`. Debug tidak berubah. Ini DCE LLVM/LLD, berbeda dari
diagnostik dead-code Cat `CAT0301` yang tetap berjalan di frontend.

Benchmark lokal median 3 build: hello release 23.432 → 8.128 B
(simbol `claw.*` 91 → 2), loop numerik 23.528 → 8.648 B (91 → 3),
Vec 23.640 → 9.848 B (91 → 7), string/Show 23.528 → 9.216 B
(91 → 5); compile time release ~115–130 ms kedua sisi; output exact
debug+release sama; rekursi non-tail release tetap berakhir
`fatal: stack overflow` exit 101 (stack guard tidak ter-gc).
`run_llvm_direct_lld_tests.py` memaku simbol tak terjangkau hilang di
release, tetap ada di debug, root stack guard bertahan.

Yang ditunda bersyarat, tercatat di
`compiler/claw_backend/optimization/README.md`: whole-program merge
program+runtime + internalize + globaldce (bentuk LTO yang jujur di
arsitektur ini), Polly (library ada di SDK, belum ter-link; syarat
eksperimen `.ll` menang >10% geomean loop), JIT ORC untuk dev-loop
(keputusan permukaan CLI/config yang masih terbuka, bukan fallback diam-diam),
PGO/BOLT, target CPU `native` (keputusan config yang masih terbuka), O3 vs O2,
sanitizer/coverage sebagai permukaan produk. Tidak ada yang diklaim
aktif selain gc-sections di atas. Versi tetap 0.3.0 development build.
