# Ownership di C@: tanpa lifetime di permukaan

C@ diciptakan menjawab lifetime Rust: **lifetime dihilangkan dari permukaan
pemakai, compiler yang menangani** (keputusan desain teratifikasi, 18 Des 2026). Pemakai
menulis ownership dan borrow yang eksplisit — `val`/`var`, `ref`,
`ref mut`, move, `scope`, `Anchor`, `Arena[T]`, `Pool[T, N]` — dan tidak pernah menulis,
menamai, atau mengutak-atik parameter lifetime. Tidak ada sintaks lifetime
untuk dipelajari, dan tidak ada anotasi yang harus ditambahkan supaya
program yang benar diterima.

## Pesan error adalah tutor, bukan kuliah lifetime

Konsekuensi langsungnya ada di diagnostik: **pesan error tidak boleh
membahas lifetime**. Error harus menunjuk masalahnya dalam istilah program
pemakai sendiri, lalu menunjukkan cara yang benar. Polanya:

- Sebut **apa yang salah** pada baris itu: nilai sudah dipindah, borrow
  masih dipakai saat pemiliknya diubah, referensi menunjuk nilai lokal yang
  akan hilang, dan sebagainya.
- Tunjukkan **cara memperbaikinya**: pakai nilai sebelum dipindah, akhiri
  borrow sebelum mutasi, kembalikan nilai owned (`String`, `Anchor`)
  alih-alih referensi ke lokal, persempit `scope`, dan sejenisnya.
- Jangan pernah menyuruh pemakai "menambah lifetime", "memperpanjang
  lifetime", atau membaca aturan elision — konsep itu tidak ada di
  permukaan bahasa, jadi menyebutnya di error adalah kebocoran implementasi.

Contoh bentuk yang dituju (ilustrasi redaksi, bukan kutipan output persis):

```text
error: `name` sudah dipindah ke `register(name)`, jadi tidak bisa dipakai lagi di sini
  cara benar: pakai `name` sebelum baris itu, atau pinjam dengan `ref name`
  bila `register` hanya perlu membaca
```

```text
error: `items` diubah sementara `first` masih meminjam isinya
  cara benar: selesaikan pemakaian `first` sebelum mengubah `items`,
  atau salin nilai yang dibutuhkan ke variabel sendiri
```

## Yang tetap eksplisit

Menghilangkan lifetime bukan berarti menyembunyikan biaya atau kepemilikan.
Yang tetap terlihat di permukaan: siapa pemilik nilai, kapan nilai dipindah,
borrow baca vs borrow mutabel eksklusif, batas `scope`, dan titik `raw`
yang auditable. Yang ditangani compiler: membuktikan borrow tidak hidup
lebih lama dari pemiliknya, urutan drop, dan penolakan escape — tanpa
meminta pemakai membuktikannya lewat anotasi.

Batas implementasi saat ini (checker utama path-based/lexical plus gerbang
MIR move-state/liveness parsial, belum checker dataflow CFG penuh sebagai
spesifikasi PRD §22 butir 5, `ref mut[s]` staged ditolak bernama) ada di
[status implementasi](../compiler/STATUS.md). Kontrak normatifnya:
[`spec/ownership/`](../../spec/ownership/README.md); aturan bahasa yang
berlaku hari ini: [`SPEC.md`](../../spec/SPEC.md); desain yang diratifikasi:
[`docs/design/prd/PRD.md`](../design/prd/PRD.md).
