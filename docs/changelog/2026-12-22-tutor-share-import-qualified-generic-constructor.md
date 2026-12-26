# Diagnostik tutor: share/import, qualified type, konstruktor generik

Slice irisan D (22 Des 2026): probe atas tiga permukaan yang pesannya
menyesatkan, lalu perbaikan pesan tutor berbahasa Inggris saja.
Tidak ada sintaks baru dan tidak ada perubahan semantik: setiap
program yang sebelumnya ditolak tetap ditolak, yang sebelumnya
diterima tetap diterima; yang berubah hanya alasan dan jalan
keluar yang ditunjuk pesan.

## Temuan probe

- Import grup yang gagal selalu berbunyi sama ("does not share
  item") tanpa hint, padahal sebabnya berbeda-beda: item privat,
  item tidak ada, beda kapital saja, `static`, atau modul
  perantara yang hanya mengimpor (re-export). Bentuk import
  langsung malah menyarankan `share` untuk item yang tidak ada.
  Modul tidak ketemu, alias salah kapital (tanpa span), dan nama
  import duplikat juga tanpa jalan keluar.
- Qualified type (`api.Point` di posisi tipe, bound, target
  `implements`) jatuh sebagai parse error generik ("Expected
  expression", "Expected ')' after parameters"), literal
  `api.Point { ... }` sama, dan `api.Point.new(...)` mencetak
  error yang sama dua kali.
- Konstruktor generik: help `@constructor` generik menyuruh
  `implements Crate { fn new(...) }`, padahal bentuk generiknya
  `implements Crate[T]` dan badan generik itu pun belum bisa
  membangun literal (`Box { value: value }` di konteks `Box[T]`
  ditolak, anotasi lokal `Box[T]`/`T` tidak dikenal). Pesan
  literal generik menyuruh `Box[SomeType]` bahkan ketika pemakai
  sudah menulis `Box[Int32] { ... }`. `Box.new(...)` yang belum
  dideklarasikan disarankan oleh hint-nya sendiri.

## Yang berubah

- Import: pesan membedakan privat (tambah `share` di deklarasi),
  tidak ada (cek ejaan/kapital atau modul pendefinisi), beda
  kapital (ejaan persis disarankan), `static` (lewat `share fn`),
  dan re-export (impor langsung dari modul pendefinisi). Modul
  tidak ketemu menamai file yang diharapkan (`src/nosuch.cat`),
  alias salah kapital dan nama duplikat menunjuk baris import
  (span import kini dibawa `ImportedBinding`) dan menamai bentuk
  alias yang benar. Panggilan namespace ke member privat/tidak
  ada dan method privat lintas modul menamai batas `share`.
- Qualified type: nama bertitik di posisi tipe, bound kontrak,
  dan target/kontrak `implements` ditolak bernama
  ("Qualified type names are not part of Cat") dengan tutor impor
  per nama lalu tulis nama polosnya. Literal `api.Point { ... }`
  dan panggilan `api.Point.new(...)` ditolak sekali dengan tutor
  yang sama; tipe privat lewat namespace menamai batas `share`.
- Konstruktor generik: help `@constructor` generik menamai
  konstruktor konkret per instansiasi
  (`implements Crate[Int32] { share fn new(...) -> Crate[Int32] }`,
  terverifikasi lolos check), literal generik membedakan tiga
  sebab (type arguments di literal, konteks generik yang belum
  bisa membangun literal, dan tidak ada expected type konkret)
  masing-masing dengan perbaikan yang benar, `Box.new` yang
  hilang menamai cara mendeklarasikannya, dan anotasi lokal
  parameter tipe (`val copy: T`) menamai jalan inferensi.

## Batas yang tetap jujur

- Konstruktor generik sungguhan (`implements Box[T]` yang
  membangun `Box { ... }`, `@constructor` generik, anotasi lokal
  `Box[T]`) tetap belum didukung; irisan ini hanya membuat
  penolakannya mengajar jalan yang memang jalan hari ini
  (konstruktor konkret, literal beranotasi di titik konkret).
- Qualified type tetap bukan sintaks Cat; impor per nama adalah
  satu-satunya jalan (Simple).
- `share` pada field shape yang tidak `share` tetap diterima
  diam-diam (fixture annotation memakainya); tidak diubah di
  slice pesan ini.

## Bukti

Fixture frontend baru di `compiler/claw_tests/semantic/fixtures/`
(`revise_bad_import_*`, `revise_bad_qualified_*`,
`revise_bad_generic_*`, `revise_bad_namespace_private_call`,
`revise_bad_duplicate_import_item`,
`revise_bad_unknown_shape_constructor`,
`revise_bad_type_param_annotation`, `revise_bad_share_static`)
dengan ekspektasi substring tutor di `run_frontend_tests.sh`.
Gate lokal: frontend 902 counted cases, ctest product 12/12,
ctest no-LLVM 4/4, `run_all_tests.sh` lulus penuh (clang SDK
23.1.3 di PATH setelah drift apt clang 18 di tengah gate; CI
runner bersih tetap membuktikan clang 18, job sanitizer tidak
dijalankan lokal).
