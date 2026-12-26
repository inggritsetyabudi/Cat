# LLVM O3 vs O2 dan Polly terukur, keduanya tidak diaktifkan — 25 Des 2026

Pengukuran lanjutan roadmap `compiler/claw_backend/optimization/README.md`
enam program representatif (loop bersarang, stencil Vec, Vec
push/index, string/Show, saxpy Float64, rantai inline), CPU-time
proses anak ter-interleave (median 7× compile, 9× run; wall tidak
dipakai karena VM berbagi pekerjaan paralel). Output semua varian exact;
panic bounds-check pesan+exit sama.

O3 (`buildPerModuleDefaultPipeline(O3)`, claw dibangun ulang lalu
dikembalikan ke O2): executable byte-identik 6/6 program, ukuran
identik, compile CPU geomean rasio 1,010 lawan O2. Tidak ada kode
berbeda yang dihasilkan pada bentuk program ini, jadi release
tetap O2 dan tidak ada permukaan CLI/config level optimasi baru.

Polly (eksperimen eksternal atas `.ll` dari `claw llvm` +
`claw-runtime-ir`, `opt` SDK 23.1.3 `-O2 -polly` termasuk flag
kuat, dan modul gabungan program+runtime): modul program tidak
ada SCoP diterima (panggilan panic bounds/overflow, multiple
exits, bounds non-afine), executable byte-identik 6/6, geomean
loop 1,016 adalah noise; modul gabungan 5/6 identik dan
`float_vec` yang tertransformasi justru lebih lambat (run CPU
median 299 vs 196 ms, konfirmasi 331 vs 189 ms). Ambang >10%
geomean loop tidak tercapai; Polly+ISL tidak di-link (komponen
tidak diminta di `NativeObject.cmake`, arsip 3,76+5,62 MB).
Syarat ukur ulang tercatat di optimization README.

Target CPU `native` data lokal saja (`llc -mcpu=native`): geomean
run CPU 0,999, tidak ada bukti menang; `generic` tetap default
dan bentuk config tetap keputusan desain teratifikasi. JIT/PGO tidak
dieksperimenkan (keputusan permukaan). Tidak ada perubahan kode
atau permukaan; versi tetap 0.3.0 development build.
