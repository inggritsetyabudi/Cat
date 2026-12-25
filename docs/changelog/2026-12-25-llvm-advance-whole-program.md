# LLVM advance tahap kedua: release whole-program merge program+runtime + internalize + globaldce — 25 Des 2026

Tindak lanjut tahap pertama (function/data sections +
`--gc-sections` dua objek). Release kini membangun runtime di
`LLVMContext` yang sama dengan program, menggabungkannya dengan
`llvm::Linker::linkInModule`, menginternalize semua definisi kecuali
preserve-list teraudit (`main`, stack guard install/handler,
anggota `llvm.used`/`llvm.compiler.used`, global `llvm.*`; deklarasi
`foreign c`/libc tidak disentuh; `share` adalah visibilitas
antar-modul workspace, bukan ABI ekspor), lalu `GlobalDCEPass` + O2
atas modul gabungan dan satu objek `.cat.o` yang ditaut LLD sendirian
dengan `--gc-sections` sebagai lapisan kedua. Debug tetap dua objek
tanpa internalize/gc, artefak `.ll` tetap IR program pra-merge yang
sama persis. Tidak ada flag permukaan baru; JIT/target CPU/PGO tidak
diputuskan di sini.

Benchmark A/B lawan basis gc-sections `d291d89`, output exact
debug+release identik (panic overflow exit 134, stack guard exit
101, SIGSEGV asing tetap 139): ukuran release hello 8.128 → 7.864 B,
loop 20 jt 8.584 → 8.392 B, Vec 200 rb 9.880 → 9.152 B, f-string/Show
20 rb 9.904 → 8.792 B, foreign `labs` 8.584 → 8.392 B; compile median
interleaved menang struktural (tidak ada lagi O2 atas modul runtime
penuh terpisah; globaldce jalan sebelum O2) walau angka absolut kasar
karena VM berbagi beban; run minimum loop 105,7 → 94,3 ms dan Vec
9,4 → 8,0 ms, Show/foreign setara dalam noise. Bukti simbol:
`run_llvm_direct_lld_tests.py` memaku lewat `nm` bahwa simbol global
terdefinisi di objek release hanya `main` +
`claw.runtime.stack_guard.install` dan simbol foreign tetap
undefined. Detail, preserve-list lengkap, dan residual sanitizer
(relink ASan/UBSan menginstrumentasi IR program+runtime terpisah,
belum modul gabungan) di
`compiler/claw_backend/optimization/README.md`. Versi tetap 0.3.0
development build.
