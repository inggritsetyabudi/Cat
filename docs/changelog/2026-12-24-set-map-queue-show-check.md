# Show Set/Map/Queue ditolak di `claw check`, bukan admission — 24 Des 2026

`Set`/`Map`/`Queue` belum punya bentuk teks yang diputuskan
penulis, jadi `Show` kontainer ini tetap staged/ditolak bernama
dan **tidak** diimplementasikan di irisan ini. Yang berubah
hanya titik penolakannya: sebelumnya sema menyatakan
`Set[T]`/`Map[K, V]`/`Queue[T]` memenuhi `Show` bila
elemen/kunci/nilainya `Show`, sehingga `claw check` lolos dan
penolakan baru muncul di admission backend saat `claw build`
dengan kalimat subset/backend. Kini kepuasan kontrak di sema
(`satisfiesContract`, satu sumber untuk `.show()`, interpolasi
f-string, validasi field/payload `@derive(Show)`, cek bound
generik, dan rekursi kontainer/derive) menyatakan ketiganya
tidak memenuhi `Show`, jadi semua posisi itu menolak di
`claw check` — konsisten untuk `check`, `build`, dan
`build --release`, karena build menjalankan sema yang sama
sebelum backend.

Diagnostiknya `error[CAT0109]` (kategori kontrak/bound pada
peta CAT01xx: kontrak tidak diimplementasikan) dengan span
pada posisi pemakaian (method `show`, ekspresi interpolasi,
field/payload derive, situs panggilan bound), dan tutor
alternatif yang sah hari ini: tampilkan `len()`, atau walk
dengan `scan item over value { ... }` (Map:
`scan entry over value { ... }`, tampilkan `entry.0`/
`entry.1`) dan tampilkan tiap elemen. Tutor yang sama
menamai kontainer bersarangnya bila yang ditolak bentuk
seperti `Vec[Set[Int32]]` atau `Maybe[Map[K, V]]`, bukan
menyarankan `@derive(Show)` ke `Vec`/`Maybe` yang ditolak
aturan orphan. Tidak ada kalimat admission/subset backend
pada jalur ini; admission backend tetap menjadi backstop
internal untuk LIR yang tidak dihasilkan sema.

Yang tidak berubah:

- `Default` Set/Map/Queue tetap kontainer kosong dan native;
  `len()`/`scan`/method minimal lain tidak tersentuh.
- `Show` sah lain tidak regresi: skalar/teks/Unit,
  `Vec`/`Array`/`Span`/`Range`, `Maybe`/`Result`/tuple,
  `@derive(Show)` bentuk konstruksi, dispatch tulisan tangan,
  `Anchor`, `ArenaError`, bound `T: Show` pada tipe yang
  memang `Show`.
- Status lampiran tetap **R** bernama untuk Show
  Set/Map/Queue (kini R yang bersih: ditolak bernama di
  check, bukan lolos check lalu ditolak admission); tidak
  ada label G2 yang naik dan bentuk teksnya tetap keputusan
  permukaan penulis yang belum diambil.
- `Id`/`Arena`/`Pool` tetap tidak `Show` by design
  (keputusan 23 Des 2026) dengan tutor elemen `get(id)`;
  tutor bersarang yang sama kini juga menamai mereka di
  dalam kontainer penampil.

Bukti: fixture frontend
`compiler/claw_tests/semantic/fixtures/generic_contracts/bad_set_map_queue_show*.cat`
(`.show()`, f-string, field/payload `@derive(Show)`, bound
`T: Show`, bersarang `Vec[Set]`/`Maybe[Map]`/`Vec[Queue]`/
generik `Box[Set]`, dan workspace lintas modul
`bad_set_map_queue_show_workspace/`) masing-masing wajib
gagal `check` dengan `error[CAT0109]` + tutor `scan`/`len()`
dan tanpa kata admission/subset/native-backend, dipin di
`run_frontend_tests.sh`; pasangan sahnya
`set_map_queue_no_show_valid.cat` (`len`/`scan`/`Default`
ketiganya + Show `Vec`/`Maybe`/derive) wajib lolos check.
Probe paritas `check`/`build`/`build --release` dan gate
dijalankan pada binary hasil build irisan ini; hasilnya
dicatat di laporan irisan, bukan diklaim di sini sebelum
terbukti.
