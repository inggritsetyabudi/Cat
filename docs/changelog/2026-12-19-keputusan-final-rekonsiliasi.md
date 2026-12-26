# Keputusan final 13 poin + revisi Arena — rekonsiliasi dokumen (19 Des 2026)

Dokumen saja; tidak ada perubahan perilaku compiler pada irisan ini.

- Baru: PRD §22 mencatat 13 keputusan desain final teratifikasi (19 Des 2026) dan
  revisi Arena dalam sintaks Cat sebenarnya: generic fn
  `fn f[T](...) with T: Contract` (cek saat definisi,
  monomorphization, argumen tipe eksplisit), `implements` generik +
  orphan rule tanpa specialization, `Show`/`Default` stdlib +
  `@derive` tercek, `Send`/`Sync` turunan otomatis (threading sesudah
  v1), `x.span(a, b)`/`x.try_span(a, b)` + borrow dataflow sebagai
  spesifikasi, elemen koleksi bebas + indeks-pinjam + `replace`,
  `foreign c` hanya di kode dan `claw.toml` hanya penautan (penghapusan
  entri signature lama irisan eksekusi tersendiri), annotation wajib
  `@` dan tak dikenal error, payload `choice` posisional saja,
  bitwise di atas perbandingan + overshift panic semua mode + `is`
  hanya uji varian `choice`, closure pinjam/`move`, f-string wajib
  `Show` tanpa mini-bahasa format (revisi eksplisit dari ringkasan
  `{expr:spec}` sebelumnya), `Char` scalar + `String` tak terindeks
  bilangan + `Unit`/`()` nilai, overflow panic semua mode termasuk
  release + `checked_*`/`wrapping_*`/`saturating_*` eksplisit (memutuskan
  benturan efisiensi-vs-Safe: cek keamanan dipertahankan di release),
  dan `Pool[T, N]` inline tanpa heap sejajar `Arena[T]` (API identik,
  pool penuh semantik OOM, tanpa `free` per slot, alamat tetap lewat
  `static`; bump campur tipe dan ref tersimpan ditolak tetap).
- `try_get_mut` ditegaskan ada oleh keputusan desain teratifikasi 19 Des 2026 19:13 WIB:
  cermin `try_get`, tidak pernah panic,
  `Result[ref mut T, ArenaError]`, cek generasi+tag semua mode;
  `get_mut` panic id basi di debug. Alasan: pola `x`/`try_x` seragam,
  tanpa jendela balapan `try_get` lalu `get_mut`, satu pencarian.
- Teks lama yang bertentangan ditandai superseded di tempatnya (PRD
  §2/§4/§6/§8/§9/§10/§12/§13/§14/§15/§18/§19/§20/§21 dan tabel
  ringkasan), tidak dihapus; PRD-RINGKAS digenerate ulang.
- SPEC.md dan docs/compiler/STATUS.md mencatat keputusan yang belum
  terimplementasi terpisah dari subset terdukung; perilaku hari ini
  yang berlawanan (overflow membungkus termasuk `MIN / -1`, payload
  bernama wajib, `Unit` tersimpan ditolak, elemen plain-scalar,
  `Pool[T, N]` ditolak bernama) dinyatakan sebagai keadaan
  implementasi, bukan kontrak.
- Ledger G2: 14 atom baru `G2-PRD-22-*` berlabel keputusan (490 ID:
  62 diterima compiler, 304 diputuskan, 124 diusulkan) beserta manifest
  dan source index; tidak ada label yang naik. Atom lama yang
  superseded (overflow wrapping, `is` alamat, f-string ditunda,
  penyempitan release, milestone v0.8, pool reserved) diberi catatan
  superseded pada kolom sisa.
- Inventaris sintaks frontend: butir konflik 1–8, 10–15 ditutup
  sebagai keputusan desain §22 (implementasi tetap celah per baris
  bentuk), butir 9 tertutup sebagian (`Unit` diputuskan, aritmetika
  `Char` tetap terbuka), butir 16 (runtime C/legacy) tetap terbuka.
- Belum terimplementasi dari keputusan ini: hampir semuanya kecuali
  permukaan `Arena[T]`/`Id[T]` termasuk `try_get_mut`, `Char` scalar,
  penolakan indeks bilangan teks, defect bagi nol, dan cek batas.
  Keputusan bukan bukti penerimaan compiler.
