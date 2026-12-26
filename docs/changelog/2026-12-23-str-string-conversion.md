# Pasangan konversi `Str.as_str` / `Str.to_string` (23 Des 2026)

Keputusan desain teratifikasi 23 Des 2026: `String.from` tetap dipakai pada
kondisi tertentu, dan sekarang juga bisa `"".as_str()` ataupun
`"".to_string()`. Pasangan efeknya disetujui: `as_str`
meminjam tanpa alokasi, `to_string` menyalin jadi owned
dengan alokasi. `Str` adalah teks borrowed/ref, `String`
teks owned.

Probe sebelum (binary basis `b222095`): `"".to_string()`,
variabel `Str.to_string()`, `"".as_str()`, dan variabel
`Str.as_str()` semuanya `error[CAT0006]: Type 'Str' does not
provide method ...`; `String.as_str()` sudah native dan
mengganti/memindahkan owner selagi view-nya hidup sudah
ditolak `error[CAT0201]: Cannot assign/move ... while ...
is still borrowed` dengan help tanpa kata lifetime.

- **Yang diterima.** Dua spec builtin baru di
  `builtin_methods.cpp`: `Str.as_str` (`ref` receiver,
  `viewReturnFromReceiver`, hasil `ref Str`) dan
  `Str.to_string` (`ref` receiver, hasil owned `String`).
  Tag MIR/LIR `Str.as_str`/`Str.to_string` mengalir dari
  signature builtin yang sama seperti `String.as_str`/
  `String.clone`, termasuk provenance borrow receiver dan
  drop temporary owner sesudah call. Admission menerima
  kedua tag dengan keluarga receiver yang cocok; builder
  `Str.as_str` mengembalikan nilai slice penerima apa adanya
  (identitas, tanpa alokasi/copy) dan `Str.to_string`
  memakai jalur alloc+copy yang sama persis dengan
  `String.from` (satu helper `copy_str_to_owned`: kapasitas
  panjang byte, satu byte bebas untuk teks kosong), jadi
  kedua ejaan mengalokasi identik dan hasilnya di-drop
  tepat sekali.
- **Efek terbukti.** Fixture
  `revise_str_string_conversion.cat` exact debug+release:
  literal kosong (`len 0`, `is_empty true`) dan Unicode,
  variabel `Str`, parameter `Str`/`ref Str`/`ref mut Str`
  (share; pemanggil hari ini hanya bisa meneruskan
  `ref mut Str`, bukan membentuknya), field `String` lewat
  `as_str().to_string()`, field view-shape, fn generik
  berparameter `Str` (`to_string` bukan kontrak, jadi tidak
  ada bound generik untuknya), temporary owner yang drop
  sesudah copy, salinan tetap valid sesudah owner sumber
  diganti dan sesudah scope sumber drop, rantai
  `as_str().as_str().to_string().as_str()`, dan `scan byte`
  atas view identitas. Workspace lintas modul
  `revise_str_string_workspace/` exact: `share fn own`
  menyalin, `share fn borrow` mengembalikan pinjaman
  identitas terikat sumber pemanggil.
- **Penolakan bernama.** View identitas terikat sumber yang
  sama: mengganti owner (`revise_bad_str_as_str_replace_owner`)
  atau memindahkannya (`revise_bad_str_as_str_move_owner`)
  selagi view hidup ditolak `still borrowed`, escape dari
  owner lokal ditolak
  (`revise_bad_str_as_str_local_return`), aritas dicek
  (`revise_bad_str_to_string_arity`). `String.to_string()`
  sengaja **tidak** ditambah: `String` sudah owned dan
  `clone()` adalah salinan owned-nya — satu cara per
  pekerjaan (Simple); diagnostiknya menutor `text.clone()`
  atau `text.as_str().to_string()`
  (`revise_bad_string_to_string`).
- **[conflict] `String.from` vs `Str.to_string()`.**
  `String.from` dipertahankan sesuai keputusan, tetapi
  batas "kondisi tertentu" belum dirumuskan dan hari ini
  tidak ada pembedanya: `String.from` hanya menerima tepat
  satu `Str` (sema, admission, dan builder alloc+copy yang
  sama), jadi ia tumpang tindih persis dengan
  `Str.to_string()` untuk semua input yang ada dan tidak
  ada sumber non-`Str`. Pembeda, pembatasan, atau
  penghapusan salah satu ejaan menunggu keputusan desain;
  tidak ada deprekasi sepihak. Dicatat di PRD §12/§14,
  SPEC, lampiran sintaks, dan ledger.
- **Dokumen/ledger.** PRD §12 (keputusan + konflik) dan §14,
  SPEC, lampiran sintaks (kelompok 4 +1 N +1 R, total
  116/8/65/2 dari 191), `builtin-methods.md`, inventaris
  FFI F-BUILTIN-04 dan SFI, STATUS/TESTING (matrix 117
  exact), ledger +1 baris
  `G2-PRD-12-STR-STRING-CONVERSION` (509 ID, 94 diterima)
  beserta atoms/source-index dan guard hitungannya.

Gate (clang SDK LLVM 23.1.3; ninja + libzstd dari
`~/workspace/tools` sesudah VM restart menghapus paket apt):
build produk + no-LLVM 0 warning, frontend 976 counted
cases, doc tests rc=0 (83 tests OK, lampiran 191 =
116N/8C/65R/2, ledger 509 ID / 94 diterima), ctest produk
12/12 (termasuk direct suite exact debug+release, sweep,
dan default-matrix 29 baris / 117 exact / 18 trap / 38
pinned / 32 sanitizer dengan fixture konversi di subset
sanitizer), ctest no-LLVM 4/4.

> Catatan sesudahnya (23 Des 2026): konflik `String.from`
> di atas diselesaikan keputusan desain teratifikasi — `String.from`
> diperluas ke sumber selain `Str` saja dan staged bernama
> sampai sumber itu diratifikasi; lihat
> [`2026-12-23-string-from-staged.md`](./2026-12-23-string-from-staged.md).
