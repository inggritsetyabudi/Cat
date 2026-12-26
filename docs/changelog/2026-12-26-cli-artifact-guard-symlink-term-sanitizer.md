# 2026-12-26 — Guard artefak implisit anti header ELF palsu, kontrak symlink eksplisit, TERM, sanitizer IR gabungan

Keputusan desain teratifikasi 26 Des 2026: "Output eksplisit boleh menimpa file
biasa yang ditunjuk user, tidak pernah source/input; symlink root
eksplisit init/fmt sah ke target asli dan dinyatakan di help."
Temuan audit eksternal independen atas `ecb1fe60` divalidasi mandiri (repro RED
dulu) dan ditutup di irisan CLI batch integrasi 30, basis lokal batch integrasi 29
`3d1db962`.

- **Guard implisit diperkuat.** Sebelumnya artefak implisit
  (`.cat.o` selalu, output default) cukup terlihat seperti header
  ELF64 x86-64: header ET_REL palsu 64 byte + sentinel di jalur
  `.cat.o` diterima sebagai artefak lama dan ditimpa diam-diam
  (build exit 0, sentinel hilang); ET_EXEC/ET_DYN palsu di output
  default sama. Sekarang bukti artefak Claw lama adalah section
  marker `.claw.artifact` (magic persis `claw-artifact-v1`) yang
  dibawa setiap objek yang diemit dan dipertahankan LLD di
  executable debug maupun release, atau — untuk artefak
  pra-marker — parse ELF ter-bounds-check yang `.symtab`-nya
  memuat FILE symbol `claw`/`claw.runtime.ir` plus `main`
  terdefinisi. Header saja, file terpotong, section table tidak
  konsisten, atau ELF generik tool lain ditolak bertutor, sentinel
  utuh byte-identik, rc bukan nol; artefak asli tetap bisa
  dibangun ulang. Ini guard anti-clobber tak-sengaja, bukan tanda
  tangan: ELF yang sengaja meniru bukti symtab lama di luar
  cakupan, marker adalah bukti ke depan.
- **Output eksplisit.** File biasa yang ditunjuk user boleh
  ditimpa apa pun isinya; symlink output eksplisit diikuti ke
  target file biasanya, target diganti dan link dipertahankan
  (symlink dangling membuat targetnya; `.cat.o` tetap di samping
  output yang dinamai). Tidak pernah source/input/manifest lewat
  ejaan apa pun — symlink ke source, hardlink ke source, folder
  bersymlink semua ditolak, source utuh. Help/docs menyatakan
  persis kontrak ini, tidak melebihkan guard.
- **TOCTOU publish.** Emit `.cat.o`, link executable, `claw fmt`,
  dan build-info sekarang staging `O_EXCL` nama acak di folder
  ter-pin fd, lalu publish atomik validate-and-exchange
  (`renameat2(RENAME_EXCHANGE)` + validasi ulang file lama,
  `RENAME_NOREPLACE` untuk tujuan baru): symlink/file palsu yang
  ditukar di tengah ditolak dengan link dan sentinel utuh, tanpa
  artefak setengah. `writeNewFile` init non-POSIX menjadi
  create-new `O_EXCL` (rollback hanya menghapus file buatan
  sendiri, sentinel tidak terhapus); rollback init POSIX
  menghapus hanya inode yang dibuatnya.
- **Auxiliary implisit.** Folder dan file build-info
  (`deps/`, `examples/`, `build-info/`, `symbols/`,
  `target/build/...`) serta folder induk output default di bawah
  root project adalah jalur implisit: symlink, bukan-folder, atau
  file user di sana ditolak sebelum apa pun ditulis, tidak
  diikuti/dipotong diam-diam. File build-info lama dikenali dari
  bentuk persisnya.
- **Symlink root eksplisit init/fmt.** `claw init <symlink>` membuat
  project di folder target aslinya, nama dari path yang diberikan;
  `claw fmt <symlink folder>` memformat pohon target aslinya dan
  `claw fmt <symlink file>` memformat targetnya dengan link utuh.
  Traversal fmt tetap melewati symlink di dalam pohon. Dinyatakan
  di help `init`/`fmt` dan CLI reference.
- **Warna terminal.** `TERM` kosong/unset sekarang polos seperti
  `NO_COLOR`, pipe, dan `TERM=dumb` (sebelumnya kosong/unset tetap
  berwarna di TTY, bertentangan dengan help/docs). Windows selalu
  teks polos; tidak ada klaim Windows berwarna, perilaku CLI
  Windows belum terbukti live, target terbukti GNU/Linux x86_64.
- **Input hilang jujur berkode.** `claw llvm --release missing.cat`
  (dan verb lain) melaporkan `error[CAT0003]: input path not
  found: ...` dengan detail jalur yang dicoba; varian no-LLVM
  tidak lagi menutupinya dengan penolakan backend.
- **Sanitizer atas IR `--release`.** IR `claw llvm --release`
  sudah modul gabungan program+runtime; memberikannya ke
  `claw-runtime-ir --whole-program-sanitizer` sebelumnya menggabung
  runtime kedua kali dan mati dengan error LLVM mentah
  "symbol multiply defined". Sekarang modul yang sudah gabungan
  (definisi `claw.runtime.*`) ditandai `sanitize_address` apa
  adanya — bukti modul gabungan yang sama, tanpa klaim palsu —
  dan overlap simbol terdefinisi lain ditolak bernama menyebut
  simbolnya. Berlaku juga mode `--sanitizer-library`.

Fixture exact: `run_build_ux_tests.py` (header palsu
ET_REL/ET_EXEC/ET_DYN sentinel utuh rc 1, symlink output eksplisit
diikuti/link utuh/dangling, symlink+hardlink ke source ditolak,
build-info user ditolak, folder `build/` bersymlink ditolak,
marker di kedua artefak, TERM unset/kosong/dumb polos di PTY,
CAT0003, root symlink init/fmt, traversal fmt melewati symlink),
`driver_fs_tests.cpp` (publish exchange/refusal/swap symlink/
staging unik/rollback inode), `run_cli_status_tests.sh` (TERM
unset/kosong PTY), `run_whole_program_sanitizer_tests.py` (IR
`--release` disanitasi exact tanpa multiply-defined).
