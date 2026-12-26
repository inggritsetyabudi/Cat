# Migrasi native LLVM Cat

> Catatan migrasi bertanggal. Kontrak backend saat ini ada di [CLI reference](../getting_started/CLI.md) dan status di [STATUS.md](STATUS.md); bila berbeda, dua dokumen itu yang berlaku.
>
> **Penutupan Fase 3 (20 Des 2026):** runtime C dan jalur legacy clang sudah pensiun; tidak ada flag pemilih backend (opsi tak dikenal ditolak generik) (backend satu-satunya `llvm-direct-lld`). Varian tanpa LLVM kini frontend-only (check/fmt/doc/mir-check + inspeksi hir/mir/lir jalan; build/run native dan `claw llvm` ditolak jujur, rebuild dengan SDK LLVM tepat 23.1.3). Fase 4 slice 2–4 selesai 20 Des 2026: token `llvm-direct`/`llvm-object` pensiun tanpa jeda deprekasi (sejak 23 Des 2026 opsi build tak dikenal generik), ekor link `clang` eksternal dan emitter teks dihapus, `claw llvm` mencetak IR terverifikasi builder direct (admission sama dengan build), alias lama perintah IR pensiun (sejak 23 Des 2026 perintah tak dikenal generik), varian frontend-only menolak `claw llvm` secara jujur. Satu-satunya backend `llvm-direct-lld` (tanpa `clang` eksternal). Windows belum punya backend native sampai backend produk Windows ada, CI Windows parkir nonaktif; target terbukti hanya GNU/Linux x86_64. Label G2 tidak naik oleh penutupan ini (hitungan ledger kini 101/284/124, 509 ID pada rekonsiliasi 26 Des 2026). Isi di bawah adalah catatan bertanggal; kalimat yang menyebut legacy masih hidup dibaca sebagai sejarah sebelum penutupan ini.

Migrasi dikerjakan pada `work/v0.1-v0.3-llvm-migration-20261020`, dari baseline `74fab2e39e301a25b4a6ff97fa7d84f898e6fce1`. `main` bukan tempat eksperimen. Tidak ada keputusan merge, versi, tag, atau release dalam pekerjaan ini.

## Default switch (keputusan desain teratifikasi, 13 Des 2026)

`claw build` tanpa flag sekarang adalah **`llvm-direct-lld`**: LIR dikonstruksi langsung ke LLVM Module API, runtime diemisi Claw sendiri sebagai LLVM IR (48 simbol, hanya memanggil libc), dan LLD me-link in-process — tanpa clang eksternal. Ini identitas produk Cat. Jalur legacy clang saat itu tetap eksplisit persis perilaku lama (pensiun Fase 3, 20 Des 2026 — lihat penutupan di atas); token transisi lain tetap eksplisit sampai Fase 4. Sejak 25 Des 2026 tidak ada flag pemilih backend sama sekali: satu backend, tanpa pilihan.

Tidak ada fallback diam-diam: program di luar admission default ditolak (sweep default-vs-`llvm-object` saat ini tanpa penolakan; sejak Fase 4 slice 1 kandidat sweep dan tes `llvm-direct` lama build tanpa flag; Arena heap polos eksperimental admitted atas keputusan desain teratifikasi 14 Des 2026) sebelum artefak ditimpa, dengan diagnostik yang menyebut batas admission (cara rerun legacy yang dulu disebut sudah pensiun Fase 3); artefak lama (exe/`.ll`/`.cat.o`) utuh byte-identical.

CMake produk default = LLVM: configure polos menuntut SDK tepat 23.1.3 lewat `-DCLAW_LLVM_CONFIG=...` dan gagal jelas bila tidak ada. Varian tanpa LLVM adalah opt-in eksplisit bernama jelas `-DCLAW_WITHOUT_LLVM=ON` (sejak Fase 3 frontend-only); binary varian itu menolak default dan semua backend `llvm-*` dengan diagnostik, tidak pernah fallback diam-diam. Alias lama `CLAW_ENABLE_LLVM_OBJECT=ON` tetap dihormati bila diberikan eksplisit; `=OFF` gagal configure dengan petunjuk ke `-DCLAW_WITHOUT_LLVM=ON`, tidak lagi memilih varian tanpa LLVM diam-diam. Produk LLVM saat ini hanya GNU/Linux x86_64; Windows/macOS/AArch64/cross belum produk. CI membangun varian tanpa LLVM frontend-only secara eksplisit dan backend produk dengan SDK tepat 23.1.3 dari rilis resmi LLVM (SHA-256 dipin), termasuk ctest produk penuh (sweep direct) dan job sanitizer produk. Label G2 tidak naik karena switch ini.

## Irisan pertama: Cat mengendalikan emisi object

Jalur opt-in ini adalah **jembatan transisi**, bukan backend direct-LIR yang sudah selesai:

```text
Cat source → parser → sema → ownership → MIR → LIR
  → emitter LLVM text Cat yang sudah ada
  → LLVM 23.1.3 di dalam proses: parse → verify → DataLayout
  → O0 atau pipeline LLVM O2 → native ELF object
  → clang eksternal: kompilasi runtime C + link executable
```

Cat memilih target, PIC, optimasi, lokasi object, verifikasi, dan publikasi object melalui API LLVM. Clang tidak lagi menerima `.ll` pada jalur ini. Akan tetapi pembuatan LLVM IR masih memakai emitter teks Cat, runtime masih C, dan linking masih memakai driver Clang. Menyebut ini migrasi penuh atau penghapusan Clang adalah keliru.

Pada irisan pertama itu backend default masih `clang`; sejak default switch 13 Des 2026 (di atas) default adalah `llvm-direct-lld`. Tidak ada fallback diam-diam ketika pengguna memilih backend LLVM yang tidak tersedia atau ketika parsing/verifikasi/emisi gagal. Semantik, sintaks, dan batas keselamatan Cat tidak berubah. Profil `debug` di sini memilih O0; ini **bukan** implementasi lengkap defect overflow debug dalam PRD.

## Build dan penggunaan

Build produk default membutuhkan SDK LLVM **tepat 23.1.3**, komponen static dengan header yang sesuai, dan host Linux x86_64 GNU; varian tanpa LLVM eksplisit adalah `-DCLAW_WITHOUT_LLVM=ON`. Windows, macOS, AArch64, dan cross-compilation belum diterima untuk jalur LLVM. Tidak ada fallback ke LLVM lain dari PATH.

```bash
cmake -S . -B <build-product> -DCMAKE_BUILD_TYPE=Release \
  -DCLAW_LLVM_CONFIG=/absolute/path/to/llvm23-sdk/bin/llvm-config
cmake --build <build-product> -j2
<build-product>/claw build app.cat out.exe
<build-product>/claw build --release app.cat out.exe
# backend legacy clang pensiun Fase 3 (20 Des 2026); tidak ada flag pemilih backend
```

Artefak yang dipertahankan (historis; sejak 25 Des 2026 build tidak menulis sibling `.ll` — IR lewat `claw llvm [--release]`): `out.ll` berisi IR terverifikasi sebelum optimasi beserta DataLayout; `out.exe.cat.o` berisi object; `out.exe` berisi executable hasil link. Metadata SDK disimpan sebagai `native-object-sdk.txt` pada direktori build. Jika emisi gagal, IR awal tetap dapat diperiksa. Object lama tidak ditimpa sebelum object baru selesai dibangkitkan dan ditulis pada staging file satu filesystem; staging yang gagal dibersihkan. Ini bukan transaksi atomik atas ketiga artefak atau perbaikan transaksi output jalur linker lama.

Staging memakai nama unik yang dibuat eksklusif di direktori output dan dipublikasikan dengan rename: file user bernama staging lama tidak dihapus, build konkuren tidak saling menimpa staging, symlink tujuan diganti bukan diikuti (historis; guard artifact 25 Des 2026 menolak tujuan symlink/bukan file reguler), mode executable lama dipertahankan, dan kegagalan link mempertahankan executable lama byte-identical di semua backend. Penolakan admission tidak membuat direktori output.

Pemisahan modul: `codegen/native_object.*` hanya mengurus LLVM dan object; driver mengatur tahapan native serta linking; `cmake/NativeObject.cmake` menjaga kontrak SDK. Tipe/header LLVM tidak menjadi API publik frontend Cat.

## Bukti yang wajib diperiksa

```bash
ctest --test-dir <build-product> --output-on-failure
ctest --test-dir <build-without-llvm> --output-on-failure
CLAW_EXE=<build-product>/claw bash compiler/claw_tests/run_all_tests.sh
```

Admission memverifikasi layout shape/choice terhadap layout natural, state inisialisasi/ownership CFG (double drop, use-after-drop, use belum inisialisasi), aturan mutability/address untuk store, dan cap ukuran/kedalaman tipe yang finite; LIR malformed ditolak dengan diagnostik bernama. Sweep direct ter-commit sebagai `compiler/claw_tests/codegen/native/run_direct_sweep.py` (default tanpa flag, set build-fail terpin sejak Fase 4 slice 2–4) dan terdaftar di ctest produk; penolakan varian tanpa LLVM dieksekusi ctest varian itu sendiri. Discovery CRT mencakup layout Debian/Ubuntu (terbukti) plus Fedora/RHEL dan Arch (terimplementasi dari path instalasi terdokumentasi, belum terbukti di distro tersebut). Span kini punya jalur konstruksi `Array.span()` (saat itu `Span[Int32]`/`Span[UInt8]`; kini elemen ter-resolve native termasuk owned, dari fixed array yang di-borrow) dan dieksekusi lewat `main` di backend default (bukti historis sejak pematangan 15 Des 2026); mengembalikan Span dari array lokal tetap ditolak.

Tes API memeriksa object runtime IR, target mismatch, penolakan link non-X86, dan discovery CRT. Tes native menguji output exact pada fixture Cat, kedua profil, default produk tanpa clang (spy PATH kosong, termasuk fixture Arena heap), penolakan flag pensiun sebagai opsi build tak dikenal generik, compiler varian tanpa LLVM frontend-only yang menolak build native dan `claw llvm`, penolakan semantik, dan path dengan spasi/metakarakter. Tes tersebut bukan bukti seluruh subset PRD atau ABI lintas platform.

## Urutan lanjutan dan pengaman merge

1. Selesaikan bukti jembatan object dan jalur default pada snapshot sama; perluas matriks fitur Cat, ABI runtime, target sanitizer, serta kegagalan emisi/link. Pastikan fixture Safe tetap ditolak sebelum artefak native.
2. Ganti emitter teks dengan konstruksi LLVM API langsung dari LIR Cat secara modular. Admission per irisan harus eksplisit; tidak boleh mengubah identitas binding, cleanup, kontrol alur, atau semantik agar sesuai kemudahan backend. Perbandingan output dan diagnostik dengan baseline tetap wajib.
3. Ambil alih kompilasi runtime dan perencanaan linker/platform. Pilihan LLD/driver linker memerlukan bukti startup, CRT, simbol, dependensi, diagnostics, dan failure behavior; object-only tidak menyelesaikannya. (Runtime C + legacy clang pensiun Fase 3 20 Des 2026; emitter teks + `llvm-object`/`llvm-direct` yang masih me-link `clang` eksternal adalah Fase 4 terpisah; paketnya diratifikasi desain 20 Des 2026, slice 1 migrasi ekspektasi tes ke default selesai sebagai irisan ini, slice 2–4 pensiun token/emitter belum dikerjakan.)
4. Tutup gap v0.1–v0.3 menurut [matriks penerimaan](v0.1-v0.3-acceptance-matrix.md) dan tiga otoritas `design`, bukan dari jumlah tes yang hijau. Koleksi/pattern/slicing yang belum lengkap tetap belum lengkap.
5. Sebelum mempertimbangkan merge: review independen; full suite Release dan sanitizer compiler/target; Linux pada SHA sama (Windows parkir, belum backend native); bukti Fast/Safe/Simple; tidak ada regresi native/CLI; seluruh blocker terbuka diklasifikasi jujur. Merge tetap menunggu kematangan, bukan otomatis setelah irisan pertama.

PR #36 hanya referensi eksperimen. Kegagalan stack Windows `0xC0000005` versus `0xC00000FD` belum terbukti penyebabnya dan tidak diselesaikan oleh jalur Linux ini. PR #37 tidak menjadi basis kode atau otoritas yang sudah digabungkan. Arena self-reference dan borrowed ordinary shape fields tetap ditunda; tidak disentuh. Ledger PRD tidak dinaikkan labelnya oleh tersedianya opsi backend ini.
