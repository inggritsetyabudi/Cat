# `claw validate` menjalankan gerbang MIR; `claw run` exec tanpa shell — 25 Des 2026

Dua P1 driver di atas main `01a75566` (batch integrasi 27).

## Probe sebelum perubahan (basis `01a75566`)

- `Maybe[Str]` temporary escape
  (`part = Some(make().view())`, fixture
  `mir-temporary-borrow-maybe-escape.cat`): `check`/`build`/`lir`
  rc 1 `error[CAT0202]`, tetapi `validate` rc 0
  "Workspace graph validated". Akarnya: cabang `validate` di
  driver kembali sukses sesudah sema+ownership tanpa masuk
  cabang gerbang MIR yang dijalankan `check`.
- `claw run` di folder bernama `evil"; touch PWNED; echo "`:
  file `PWNED` tercipta, program tidak jalan (stdout berisi
  fragmen `echo`), rc 0. Akarnya: path binary diinterpolasi ke
  string berkutip `std::system` tanpa escaping. Exit program
  2/42/255 semuanya diratakan jadi rc 1, dan program yang abort
  (overflow) jadi rc 1 plus pesan shell `Aborted`.

## Perubahan

- `validate` masuk cabang yang sama dengan `check`: MIR semua
  unit diturunkan (`buildMirProgram`) dan `enforceMirCheck`
  dijalankan, sesudah validasi entry yang tetap wajib hanya
  untuk `validate`/`build`. Diagnostik, span (termasuk modul
  impor, `src/lib.cat:17:5`), dan urutan warning/dead-code
  persis `check`: `CAT0301`/`CAT0106` tetap warning yang lolos
  rc 0, error MIR dilaporkan sebelum warning. Ringkasan sukses
  "Workspace graph validated …" tidak berubah.
- `claw run` mengeksekusi binary lewat `posix_spawn`+`waitpid`
  (`compiler/claw_driver/driver_run.cpp`), tanpa shell: path
  adalah satu path literal, jadi spasi/quote/`;`/`$(...)`/
  backtick di nama folder atau output eksplisit menjalankan
  program, bukan sintaks shell. Stdin/stdout/stderr diwarisi
  utuh, baris `Running` tetap. Exit status diteruskan exact
  (2/7/42/101/255 teruji); program yang mati sinyal membuat
  claw mati sinyal yang sama (disposisi default dipulihkan dan
  sinyal di-unblock sebelum di-raise ulang; `128+sig` hanya
  fallback bila raise kembali). Overflow yang abort kini
  terlihat sebagai kematian `SIGABRT`, tanpa pesan shell.
  Cabang Windows memakai `CreateProcessW` dengan command line
  ter-quote untuk parser CRT anak (tetap tanpa shell); Windows
  belum punya backend native dan CI-nya parkir, jadi cabang itu
  belum teruji live.
- Docs CLI: baris `check`/`validate` menyebut gerbang MIR;
  paragraf `run` mencatat exec tanpa shell, pewarisan stdio,
  dan penerusan exit/sinyal.

## Bukti

- `run_build_ux_tests.py`: fungsi baru
  `run_run_exec_and_validate_tests` — validate repro entry +
  modul impor `CAT0202`, pasangan sah named-owner lolos, entry
  tetap wajib (library lolos `check`, gagal `validate`),
  dead-code+semantic warning konsisten `check` (lolos sendiri,
  sesudah error MIR bila bersama), exit 2/7/42/101/255 exact,
  folder metacharacter dan output eksplisit metacharacter
  tanpa `PWNED`, folder spasi/`$(...)`/backtick/quote, dan
  overflow abort diteruskan sebagai `SIGABRT` dengan stdout
  sebelum defect + baris fatal stderr utuh.
- Frontend counted: dua kasus validate baru (escape gagal
  `CAT0202`, pasangan sah lolos) memakai fixture IR yang sama,
  jalan juga di varian frontend-only.
- Slice gate: build produk LLVM SDK 23.1.3 0 warning; CLI
  build-ux lulus; frontend 1291 counted cases. Ctest penuh
  dijalankan sekali di tree integrasi, bukan per slice.

Residual jujur: `claw mir` tetap inspeksi yang mencetak MIR
rc 0 untuk program escape (bukan gerbang; `mir-check` yang
melaporkan finding). Cabang exec Windows belum teruji live
(tidak ada backend native Windows). Program yang berhenti
(`SIGSTOP`) tidak diteruskan sebagai stop claw — `waitpid`
tanpa `WUNTRACED` menunggu sampai program benar-benar berakhir,
sama seperti menjalankan program langsung dari shell yang
menunggu job-nya.
