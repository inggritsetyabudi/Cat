# Guard stack overflow bernama (SIGSEGV + sigaltstack) — 24 Des 2026

Di atas `c10df82` (main, PR #120). Lokal di branch
branch kerja; saat catatan ditulis belum di-push/PR/merge
(integrasi oleh maintainer). Keputusan desain teratifikasi 24 Des 2026: guard stack rekursi
handler `SIGSEGV`+`sigaltstack`, nol overhead jalur sukses, pesan
fatal bernama, hanya stack overflow yang ditangani.

## Masalah

Program Cat hasil `claw build` (LLVM direct + LLD, runtime IR
`claw.runtime.*`) yang rekursi tak hingga mati `SIGSEGV` diam:
probe di basis ini, rekursi cabang
`dive(n) = dive(n + 1) + dive(n + 2)` berakhir rc=139
(128+SIGSEGV), stdout/stderr kosong, di debug dan `--release`.
Trap bernama lain (OOB/overflow/div0/shift) sudah `fatal: …` +
`abort()`; kehabisan stack satu-satunya berhenti-tak-bernama yang
tersisa di jalur aman (invariant §5 butir rekursi mencatatnya
terbuka).

## Yang berubah

- Runtime IR baru `compiler/claw_native/src/runtime_stack_guard.cpp`
  (`addStackGuardDefinitions`, terdaftar di `runtime_object.cpp`,
  `runtime_ir_internal.h`, `NativeObject.cmake`):
  `claw.runtime.stack_guard.install` memasang handler `SIGSEGV`
  (`SA_SIGINFO|SA_ONSTACK`) di alternate signal stack 64 KiB
  (`sigaltstack`), sesudah mengestimasi batas bawah stack utama
  dari `__libc_stack_end` − `RLIMIT_STACK` (best effort). Estimasi
  ini sengaja tanpa alokasi: `pthread_getattr_np` mengalokasi
  (terbukti `realloc(32)` di dalamnya), yang menggeser urutan
  alokasi program sebelum kode pengguna jalan dan tertangkap
  suite `native-alloc-fault`; estimasi mendarat beberapa KiB di
  bawah batas sebenarnya dan diserap toleransi jendela deteksi.
  Offset struct adalah layout glibc x86_64 terverifikasi
  `offsetof` (`si_code` 8, `si_addr` 16, `REG_RSP` di ucontext
  160, `sa_flags` 136/152, `stack_t` 24, `rlimit` 16); semua
  simbol dari libc/dynamic linker yang sudah tertaut.
- Wrapper `main` (`builder.cpp`) memanggil install sekali sebagai
  panggilan pertama sebelum entry pengguna. Tidak ada cek di call
  site: nol overhead per panggilan/jalur sukses selain install
  sekali di awal program. Inspeksi library (`claw llvm` tanpa
  `fn main`) tidak memasang apa pun.
- Diskriminasi: fault dilaporkan stack overflow hanya bila kode
  hardware `SEGV_MAPERR`/`SEGV_ACCERR`, alamat fault dalam
  jendela stack pointer fault (−1 MiB..+16 MiB), dan — bila batas
  stack diketahui — di bawah estimasi batas bawah + 256 KiB dan dalam
  64 MiB di bawahnya (jangkauan satu frame raksasa); tanpa batas
  diketahui jendela atas menyempit ke +4 KiB. Jalur overflow
  async-signal-safe: `write(2, "fatal: stack overflow; the call
  stack exhausted its space. Reduce the recursion depth or
  rewrite the recursion as a loop.\n")` lalu `_exit(101)`, tanpa
  unwinding/cleanup.
- `SIGSEGV` lain mempertahankan perilaku asal: handler yang
  terpasang sebelum program mulai disimpan dan di-chain (argumen
  ekstra register diabaikan handler plain SysV), `SIG_IGN`
  dipertahankan, selain itu aksi default dipulihkan dan sinyal
  di-raise ulang sehingga proses tetap mati oleh `SIGSEGV`
  (termasuk yang dikirim `raise(11)`, `si_code=SI_TKILL`, yang
  tidak ditelan dan tidak salah lapor). Trap bernama lama tidak
  disentuh (mereka SIGABRT).
- Regresi `run_stack_guard_tests.py` + ctest
  `native-stack-guard`: wiring IR (install panggilan pertama di
  `main`, definisi runtime + deklarasi `sigaction`/`sigaltstack`),
  rekursi tak hingga debug+release (stack dibatasi 2 MiB di
  runner), rekursi dalam sah 50.000 exact, program normal exact,
  `raise(11)` foreign mati SIGSEGV tanpa pesan overflow, dan
  relink clang program IR + runtime IR + harness C: deref liar
  null mati SIGSEGV diam, handler sebelumnya (constructor)
  di-chain exact.
- Dokumen: invariant §3.6 B7 baru + §5 butir rekursi ditulis
  ulang, paragraf SPEC sesudah overflow, baris STATUS
  "Stack-overflow guard", README `claw_runtime/stack` dan
  `claw_runtime/startup` tidak lagi staged untuk guard ini.

## Probe sebelum/sesudah (binary yang sama bentuknya, debug+release)

- Sebelum: rekursi tak hingga rc=139, stderr kosong (kedua mode);
  rekursi dalam 50.000 exact `1250025000`; normal exact;
  `raise(11)` rc=139 sesudah `before`, stderr kosong.
- Sesudah: rekursi tak hingga rc=101, stderr exact pesan fatal di
  atas (kedua mode); rekursi dalam/normal exact sama;
  `raise(11)` tetap rc=139 tanpa pesan overflow.
- Probe tambahan manual: relink ASan/UBSan/LSan rekursi tak
  hingga tetap pesan yang sama + rc=101 dan program normal bersih
  (handler menggantikan handler ASan, handler lama jadi yang
  di-chain); `SIG_IGN` yang dipasang constructor sebelum `main`
  dipertahankan (`raise(11)` kembali 0, program lanjut exact);
  rekursi berframe `Array[Int64, 4096]` (32 KiB/frame) fatal
  bernama rc=101 debug+release.

## Batas jujur

- Hanya GNU/Linux x86_64 yang terbukti (satu-satunya target
  produk); platform lain tidak diklaim.
- Handler process-wide, alternate stack per-thread hanya untuk
  thread utama. Threading Cat belum ada; thread dari kode
  asing/`raw` tidak tercakup (overflow-nya tidak cocok jendela
  stack utama dan jatuh ke perilaku asal). Kode asing yang
  memasang handler `SIGSEGV` sendiri sesudah program mulai
  menimpa guard.
- Fault liar yang jatuh di jendela deteksi tidak bisa dibedakan
  dari kehabisan stack dan dilaporkan sebagai stack overflow;
  frame tunggal yang melompat jauh melewati jendela (di bawah
  batas bawah −64 MiB) tidak tertangkap dan mati `SIGSEGV` asal.
- Install best effort: `sigaltstack`/`sigaction` gagal berarti
  program jalan tanpa guard, tidak digagalkan. Batas stack yang
  gagal diperoleh menyempitkan diskriminasi ke jendela stack
  pointer saja.
- Diagnostik fail-stop saja: tidak ada batas kedalaman yang
  dijanjikan, tidak ada pemulihan/unwinding; kedalaman sah
  maksimum tetap fungsi ukuran frame dan `RLIMIT_STACK`.

## Gate lokal

Toolchain: clang SDK LLVM 23.1.3 (`~/workspace/tools/LLVM-23.1.3-Linux-X64`,
clang sistem hilang sesudah reset VM) + ninja portabel 1.12.1;
`libzstd.a`/`libxml2.so` yang hilang direstorasi sebagai symlink
ke `.so` sistem yang ada (di luar repo, ephemeral).

- Build produk: penuh 134 langkah di basis sebelum perubahan,
  lalu rebuild inkremental berkas berubah (13 + 5 langkah),
  0 warning di semua log.
- Build no-LLVM (`-DCLAW_WITHOUT_LLVM=ON`): penuh 91 langkah,
  0 warning (varian ini tidak mengompilasi builder/runtime IR).
- Frontend counted: `[frontend/pass] 1030 counted cases`.
- `ctest` produk: 15/15 lolos, termasuk `native-stack-guard`
  baru dan `native-alloc-fault` (yang sempat gagal 14/15 saat
  install masih memakai `pthread_getattr_np` yang mengalokasi;
  sesudah estimasi batas tanpa alokasi, lolos lagi).
- `ctest` no-LLVM: 6/6 lolos.
- Runner guard langsung: 2 fatal overflow exact (exit 101),
  4 sukses exact (rekursi dalam + normal, debug+release),
  3 kematian SIGSEGV bukan-overflow tanpa pesan overflow,
  2 kasus relink (deref liar, chain handler sebelumnya).
