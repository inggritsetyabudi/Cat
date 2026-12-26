# Sanitizer menginstrumentasi modul gabungan whole-program — 25 Des 2026

Residual batch integrasi 27 ditutup dengan temuan yang lebih tajam dari
catatan awalnya. Relink sanitizer lama (`clang
-fsanitize=address,undefined,leak` atas IR program + IR runtime
terpisah) ternyata tidak menginstrumentasi akses memori apa pun:
pass ASan clang hanya menginstrumentasi fungsi beratribut
`sanitize_address`, dan IR Cat tidak membawanya, jadi yang jalan
hanya runtime sanitizer + interceptor (LSan, cek alokator). Probe:
heap overflow sengaja lewat pointer yang lolos ke `printf`
(`malloc(argc)`, store/load offset `argc+7`) exit 0 tanpa laporan
di O0/O1/O2 pada relink terpisah, dilaporkan
`heap-buffer-overflow` dengan atribut. Klaim lama "program dan
runtime terinstrumentasi" ditarik di optimization README, TESTING,
dan STATUS.

Jalur baru test-only, tanpa permukaan CLI/config:
`claw-runtime-ir --whole-program-sanitizer <program.ll> <out.ll>`
menjalankan transformasi whole-program yang persis sama dengan
release (kode bersama `applyWholeProgramTransform` di
`native_object.cpp`: link runtime ke program, verifier,
internalize kecuali preserve-list teraudit, globaldce + O2,
verifier) lalu menandai tiap fungsi terdefinisi
`sanitize_address` kecuali handler stack guard (async-signal di
alternate stack; fault asing di-chain ke handler sebelumnya, di
bawah ASan itu handler ASan). Relink clang SDK
`-fsanitize=address,undefined,leak -O0` atas satu modul gabungan;
`-O0` agar pipeline optimasi kedua tidak mengeliminasi akses
sebelum pass ASan (eliminasi heap O1 terbukti menyembunyikan
overflow probe). Artefak `.ll` produk dan perilaku release tidak
berubah.

Bukti ctest baru `native-whole-program-sanitizer`: IR gabungan
dari build `--release` empat kasus (single-file, string-owner,
vec-push-pop, arena-heap) global terdefinisinya dalam
preserve-list, runtime tak terjangkau hilang, semua fungsi
terdefinisi kecuali handler beratribut, objek tersanitasi
mereferensikan `__asan_report_*`, run exact `detect_leaks=1`,
stack overflow tetap fatal bernama exit 101 di bawah ASan,
fixture IR sengaja heap-overflow/leak dilaporkan, kontrol negatif
relink terpisah tidak melaporkan apa pun. Subset sanitizer
`native-default-matrix` dimigrasi ke jalur gabungan (input IR
build default/debug).

Segel UBSan: LLVM 23 tidak punya pass UBSan level-IR/atribut
`sanitize_undefined`; `-fsanitize=undefined` atas IR tidak
menciptakan cek (objek tanpa `__ubsan_handle_*`, dipaku test;
fixture `mul nsw` membungkus -2 tanpa laporan). Flag dipertahankan
demi paritas runtime/interceptor, bukan klaim cakupan; kelas UB
itu ditangani panic Cat sendiri (overflow/shift/bagi-nol/bounds
semua mode). Residual jujur: suite relink lain (native shell,
composition, division, float, fixed-alloca, owned-shape) masih
IR terpisah tanpa atribut — nilai ASan mereka interceptor/LSan
saja; migrasi mekanis menyusul. Versi tetap claw 0.3.0
development build.
