# Kode method/member tak dikenal diselaraskan ke peta CAT01xx — 24 Des 2026

Audit site emisi `CAT0103`/`CAT0110` sesudah taksonomi CAT01xx
(`2026-12-24-diagnostic-cat01xx-taxonomy.md`) menemukan dua site
yang masih mengategorikan method/member tak dikenal sebagai
visibilitas:

- Method tak dikenal pada receiver yang terlihat penuh (builtin
  seperti `Str`/`Vec`/`Arena`/`Pool`/`Span`, shape/choice lokal)
  tercetak `CAT0110`; kini `CAT0103` sesuai peta kanonik
  (`docs/compiler/diagnostic-codes.md`: field/method/member tak
  dikenal). Method yang absen dari permukaan `share` tipe impor
  tetap `CAT0110`: dari modul pemanggil ia tak terbedakan dari
  method privat (tanpa `share`), sama seperti member modul yang
  tidak diekspos. Itu mencakup shape dan choice impor (identitas
  nominalnya menamai modul lain; choice builtin tidak membawa
  identitas) serta tipe asing yang deklarasinya tidak diimpor,
  dan hint-nya kini menyebut batas `share` itu juga.
- Baca member bukan-call pada tipe non-shape yang terlihat penuh
  (`text.frobnicate`, proyeksi desimal `1.`) tercetak `CAT0110`
  ("does not expose fields"); kini `CAT0103`. Cabang deklarasi
  tidak diimpor tetap `CAT0110` karena field-nya ada tetapi tidak
  diekspos di modul ini.

Site `CAT0110` lain terverifikasi memang visibilitas/share dan
tidak berubah: member modul tidak diekspos/tidak di-`share`,
field privat (baca, tulis, field closure), literal shape di luar
modul pendefinisi, field tipe yang tidak diimpor, dan `share`
tanpa efek. Site `CAT0103` lain (field/varian/konstruktor/member
tak dikenal, field literal hilang, method builtin tak diratifikasi,
handle opaque, proyeksi tuple) juga tidak berubah. Semantik
terima/tolak, pesan, help tutor, dan span tidak berubah; yang
berubah hanya kode pada dua site di atas (plus hint batas `share`
untuk receiver asing yang tidak diimpor).

Ekspektasi tes yang menyentuh kasus ini kini mengunci kodenya:
method tak dikenal `Str`/`Vec`/shape lokal/member `Str` (fixture
baru), `Arena`/`Pool`/`Span`/`Int32`/`String`, field tak dikenal,
dan sisi visibilitasnya (method/field privat lintas modul, method
shape senama dari modul lain, field tidak diimpor, `static` modul)
tetap `CAT0110`. Aturan batasnya ditulis di peta kanonik.
