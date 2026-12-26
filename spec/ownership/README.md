# spec/ownership — kontrak

Kontrak ownership C@ (keputusan desain teratifikasi, 18 Des 2026). Dokumen ini penanda
kontrak di pohon `spec/`; otoritas desain tetap
[`docs/design/prd/PRD.md`](../../docs/design/prd/PRD.md) dan permukaan yang
terimplementasi tetap [`SPEC.md`](../../spec/SPEC.md). Bila ketiganya berbeda,
PRD menang untuk desain dan SPEC/status menang untuk keadaan hari ini.

1. **Lifetime tidak muncul di permukaan.** Tidak ada parameter, anotasi,
   atau sintaks lifetime yang ditulis pemakai. Compiler yang membuktikan
   borrow tidak melebihi umur pemiliknya.
2. **Lifetime tidak muncul di pesan error.** Diagnostik ownership/borrow
   wajib menyebut masalah konkret dalam istilah program pemakai (nilai
   sudah dipindah, borrow masih aktif saat mutasi, referensi ke nilai yang
   akan hilang) dan menunjukkan cara yang benar memperbaikinya. Menyarankan
   pemakai mengubah lifetime adalah pelanggaran kontrak, karena konsep itu
   tidak tersedia untuk diubah.
3. **Ownership tetap eksplisit.** Pemilik, move, `ref` vs `ref mut`
   eksklusif, batas `scope`, dan `raw` auditable adalah permukaan bahasa;
   yang dihilangkan hanya lifetime, bukan kepemilikan atau biaya.
4. **Penolakan harus bisa ditindaklanjuti.** Setiap penolakan ownership
   pada jalur yang didukung membawa span sumber dan, bila ada perbaikan
   lokal yang jelas, petunjuk perbaikan itu. Penolakan tanpa jalan keluar
   yang bisa dipahami pemakai adalah bug diagnostik, bukan gaya.

Penjelasan untuk pemakai: [`docs/ownership/`](../../docs/ownership/README.md).
Batas checker saat ini: [`docs/compiler/STATUS.md`](../../docs/compiler/STATUS.md).
