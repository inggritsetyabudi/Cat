# README: aturan output, level bukti, dan batas klaim Fast/Safe — 25 Des 2026

Tiga temuan review eksternal atas README (audit eksternal independen, lingkup terbatas materi publik) divalidasi terhadap
README commit `643560d` dan CLI reference, lalu diperbaiki atas
persetujuan desain teratifikasi. Dokumentasi saja; tidak ada perubahan compiler.

1. **Aturan output build.** Contoh `./hello.exe` dan kalimat
   ".exe suffix is Claw's default naming convention even on Linux"
   adalah sisa sebelum perbaikan suffix per target OS. Contoh kini
   `claw build hello.cat` lalu `./build/hello`, dengan aturan
   eksplisit: tanpa argumen output, hasil di `build/<name>` di
   bawah package root, suffix `.exe` hanya Windows, tanpa ekstensi
   di Linux/macOS, dan path output eksplisit dipakai persis seperti
   diberikan. Bagian Compiler tools kini membedakan output
   workspace `target/debug|release/` dari default standalone
   `build/<name>`.
2. **Level bukti tabel permukaan.** Tabel Language at a glance kini
   diawali catatan bahwa tabel itu peta permukaan, bukan level
   bukti per baris: sebagian diterima frontend, sebagian native
   terbukti dieksekusi, sebagian ditolak bernama, sebagian gap
   tercatat. Bukti per bentuk dirujuk ke frontend syntax inventory
   dan implementation status.
3. **Batas klaim pembuka.** Bullet Fast kini menyatakan tujuan
   desain native tanpa klaim benchmark yang belum diukur; bullet
   Safe menyebut cakupan terbukti dan batasnya di Project status,
   dengan `raw`/`foreign c` di luar jaminan bahasa aman. Slogan
   Fast, Safe, Simple tidak berubah; yang diperbaiki hanya
   ketepatan klaimnya terhadap bukti saat ini.
