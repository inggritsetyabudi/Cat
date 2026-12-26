# CLI: help berwarna, flag backend dihapus, tanpa sibling `.ll`, guard artifact (25 Des 2026)

Arahan desain teratifikasi: `claw --help`/`-h` berwarna semua; flag pemilih
backend bernilai tunggal (satu-satunya nilai yang diterima adalah
default-nya sendiri) melanggar Simple; sibling `.ll` kurang
berguna dan membebani memory/storage. Ditambah temuan P1 audit
adversarial CLI: artifact sibling bisa menimpa source dan file
user. Semuanya ditutup tuntas di irisan ini:

- **Help berwarna penuh, satu permukaan.** `claw --help`/`-h`/`help`,
  `claw <command> --help`/`-h`, dan `claw help <command>` mencetak
  teks yang sama per topik ke stdout, exit 0, berwarna palet Claw
  saat stream tujuan TTY berwarna (heading/`claw` cyan, command
  hijau, option kuning, placeholder silver redup, deskripsi
  silver). Pipe/non-TTY/`NO_COLOR`/`TERM=dumb` mencetak teks yang
  persis sama tanpa byte escape. Usage error bernama di stderr
  exit 1, warna mengikuti TTY stderr, typo command dekat mendapat
  did-you-mean (`claw chek` → `claw check`). Progress build tidak
  lagi memancarkan `ESC[K` saat non-TTY/`NO_COLOR`/`TERM=dumb`:
  garis animasi hanya berjalan di terminal berwarna.
- **Flag pemilih backend dihapus total.** Parser, help, docs aktif,
  dan test aktif tidak lagi mengenalnya di verb mana pun
  (`build`/`run`/`check`/`llvm`/…): ejaan lama adalah unknown
  option generik yang sama seperti opsi tak dikenal lain, bertutor
  `claw build [--release] <input> [output]` (bentuk verb-nya untuk
  `run`). Bukan soft-delete khusus: tidak ada cabang, daftar, atau
  pesan yang menyebutnya di kode produk. Backend internal tetap
  satu-satunya (`llvm-direct-lld`, tanpa clang eksternal, tanpa
  fallback). Changelog historis tidak ditulis ulang.
- **Build/run tidak menulis sibling `.ll`** dan tidak
  mematerialisasi string IR terverifikasi bila tidak diminta
  (`finishNativeModule`/`finishWholeProgramModule`/
  `emitDirectNativeObject` kini `void`). IR on-demand:
  `claw llvm <input>` mencetak IR program debug, dan
  `claw llvm --release <input>` mencetak modul whole-program
  release yang persis di-link build release (runtime ter-merge,
  internalize di luar preserve list, globaldce + O2) dengan
  admission yang sama seperti `claw build --release` (entry wajib;
  library tetap bisa diinspeksi tanpa `--release`). Link failure
  tidak meninggalkan `.ll` dan menutor
  `claw llvm [--release] <input> > output.ll`. Test yang dulu
  membaca sibling `.ll` bermigrasi ke `claw llvm`; `.cat.o` tidak
  diubah (kandidat penghematan berikutnya, diukur di laporan
  irisan).
- **Guard artifact (P1).** Tujuan artifact hanya executable dan
  `.cat.o` implisitnya; staging/temp dibuat eksklusif bernama acak
  sehingga tidak pernah menamai file yang ada. Kedua tujuan
  ditolak bertutor sebelum apa pun ditulis bila: sama file dengan
  source modul ter-load/input/`claw.toml` (kanonis, symlink
  direktori, hardlink), berupa symlink, atau bukan file reguler.
  Tujuan implisit (`.cat.o` selalu; executable bila path-nya
  default) yang sudah ada dan bukan artifact build lama yang
  dikenali (ELF64 x86-64 object/executable) ditolak, bukan ditimpa
  diam-diam. Output yang dinamai eksplisit adalah instruksi user
  mengganti file itu, jadi isinya tidak dipertanyakan ulang —
  kecuali tabrakan source/symlink di atas. Probe sentinel:
  `build collide/foo.ll collide/foo` kini sukses dan source utuh;
  `bar.cat.o` berisi data user ditolak dan utuh.

Gate irisan ini dicatat di laporan integrasi (build SDK LLVM
23.1.3 nol warning, frontend, ctest produk + no-LLVM, pty warna
vs pipe/`NO_COLOR` polos persis, build/run sukses dan link gagal
tanpa `.ll` baru, executable exact).
