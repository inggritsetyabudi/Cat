# Integrasi33: alt stack thread provisioning dipulihkan sebelum exit — 26 Des 2026

Perbaikan kegagalan CI job ASan/UBSan/LSan non-full pada
batch integrasi 33: 10 dari 16 ctest gagal di teardown
compiler sesudah build selesai dan output tertulis, dengan
`AddressSanitizer failed to deallocate 0x138c0 (80064)
bytes ... error code 22` dari
`UnsetAlternateSignalStack` di `AsanThread::Destroy`.
Bukan leak LSan dan bukan ukuran stack provisioning.

Akarnya terbukti dengan probe minimal ASan + LLVM Support:
registrasi signal handler LLVM (tercapai lewat link LLD
in-process) memasang alternate signal stack hasil
`malloc(SIGSTKSZ + 64 KiB)` pada thread yang menjalankannya
bila stack terdaftar saat itu lebih kecil — stack per-thread
runtime AddressSanitizer memang lebih kecil. Selama pipeline
berjalan di main thread itu tidak berbahaya karena teardown
sanitizer main thread tidak meng-unmap stack terdaftar.
Sejak pipeline berjalan di thread provisioning 512 MiB,
thread itu exit sesudah tiap build dan
`AsanThread::Destroy` meng-unmap apa pun yang terdaftar;
`munmap` alamat hasil malloc yang tidak page-aligned gagal
EINVAL. Probe yang sama gagal di thread 8 MiB maupun
512 MiB, dan lolos di main thread, jadi pemicunya adalah
registrasi handler di thread non-main, bukan ukuran stack.

Perbaikannya di `compiler_stack.h`: thread provisioning
mencatat alternate signal stack aslinya sebelum pipeline
dan memulihkannya sebelum exit bila ada library yang
menggantinya, sehingga registrasi yang di-teardown runtime
sanitizer adalah miliknya sendiri lagi. Stack library tetap
teralokasi dari state registrasi statisnya (bukan leak) dan
handler-nya tetap terpasang. Envelope depth-guard 256/512,
stack provisioning 512 MiB, ASan, dan leak detection tidak
diubah; tidak ada semantik bahasa yang berubah.

Bukti lokal dengan flag persis job CI non-full
(`-fsanitize=address,undefined -fno-omit-frame-pointer`,
Release, `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`):
sebelum perbaikan, `claw build` hello selesai dan output
tertulis lalu teardown gagal persis pola CI (79040 byte di
mesin lokal; selisih dari 80064 CI adalah SIGSTKSZ glibc).
Sesudah perbaikan build yang sama exit 0 dan program
berjalan. Subset ctest job itu hijau seluruhnya:
`native-direct-integration` lolos dijalankan langsung
(6m19s lokal, melewati timeout ctest 240s karena kontensi
CPU VM, bukan kegagalan), 15 test lain lolos via ctest
termasuk property-fuzz-gate, diagnostic-quality, dan
native-stack-guard. Rantai biner 512 sah tetap build dan
berjalan di bawah ASan.
