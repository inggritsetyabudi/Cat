# Audit legacy lanjutan: sisa soft-delete slice + tutor nama (24 Des 2026)

Aturan keputusan desain teratifikasi 23 Des 2026: legacy yang bertentangan desain dihapus
total, bukan soft-delete penolakan bernama; penolakan bernama
hanya untuk fitur staged masa depan dan bentuk terlarang
keamanan/desain bukan-legacy dengan alasan tertulis. Audit ulang
permukaan aktif di atas main `81ed9e9` (PR #123) — kode
`compiler/`, dokumen aktif, dan lampiran sintaks — menemukan
sisa berikut, semuanya dihapus total di irisan ini:

- **Daftar nama lama di tutor sema**: `undefinedNameHint`
  menekan hint generik untuk 15 ejaan lama (`hold`/`slot`/`give`/
  `look`/`edit`/`when`/`otherwise`/`realm`/`air`/`oir`/`lift`/
  `Rune`/`Bits`/`break`/`continue`), bertentangan F-LEX-11 (kata
  non-keyword adalah identifier biasa; `stop`/`skip` keyword
  loop yang sah). Daftar dan komentarnya dihapus; nama tak
  terdefinisi mana pun kini error generik yang sama bertutor
  deklarasi `val`/`var` atau did-you-mean. Probe sebelum:
  `println(hold)` = `error[CAT0102]` tanpa help; sesudah: help
  generik yang sama seperti nama lain.
- **Near-miss sub-view khusus**: method tak dikenal bernama
  sub-view lama di `Vec`/`Array`/`String` masih cabang khusus
  yang menyebut nama terhapus ("Cat has no ..."). Cabang itu
  dihapus; method tak dikenal di `Vec`/`Array` kini satu tutor
  generik yang sama untuk nama apa pun (`span(start, end)` trap /
  `try_span(start, end)` `Maybe[Span[T]]` dari owner, plus
  `len()`/`is_empty()`/indexing/`scan`), dan di `String` jatuh
  ke tutor teks generik yang sudah ada (search/`scan byte`/range
  view). Kode tetap `CAT0103`.
- **Jalur bounds-check mati nama sub-view lama**: LIR masih
  mengklasifikasikan call bernama itu sebagai known builtin +
  bounds-check wajib, admission menerima kind-nya, builder
  punya cabang fallthrough-nya, dan runtime mendefinisikan
  defect-nya di setiap program ("no public slice surface
  today"). Seluruh rantai dihapus. Bounds check LIR kini hanya
  untuk call yang ditag frontend sebagai builtin
  `span(a, b)`/`replace(i, v)`: method pengguna yang kebetulan
  bernama sama (termasuk nama terhapus) adalah panggilan
  langsung biasa. Probe sebelum: shape dengan method bernama
  itu lolos `check` tetapi `build` ditolak admission
  ("bounds check ... has no explicit receiver value"); sesudah:
  native exact `13/6/13` untuk ketiga nama
  (`revise_user_method_names_native.cat`, debug+release di
  suite direct). Builder fail-closed dengan defect generik
  untuk kind bounds tak dikenal yang lolos admission (bug
  compiler), bukan menebak cek.
- **Dokumen aktif basi**: banner dua dokumen rencana bertanggal
  11 Des masih menyebut `error[CAT0302]` hidup dan Fase 4 belum
  selesai; banner diselaraskan (isi historis tidak ditulis
  ulang). Baris `CAT0002` di peta kode diagnostik tidak lagi
  menyebut penolakan bernama "legacy". Inventaris frontend,
  audit builtin-methods, STATUS, dan delta lampiran
  (total tetap 118/7/64/2 dari 191) diselaraskan.

Yang dipertahankan dengan alasan tertulis: penolakan bernama
staged (`String.from` non-`Str`, `as_c_str`/`raw CStr`,
Set/Map/Queue + `Queue.new()`, `Vec.truncate/clear/reserve/
shrink_to_fit/has_capacity`, `Float128`, kunci penautan
`claw.toml`, generic method, pattern literal/guard/or-pattern)
dan terlarang desain/keamanan (`*value`, payload choice
bernama/borrowed, `@derive(Default)` choice, `Fn`/`Tuple`/
`Self`/`Never` telanjang, annotation tak dikenal termasuk
`@inline` sebagai anggota generik daftar tertutup, `to[Char]()`,
checked_* di non-integer). Historis changelog/arsip/PRD
provenance tidak ditulis ulang; `CAT0006`/`CAT0303` hanya
disebut sebagai kode pensiun di peta kode + delta lampiran,
dengan guard mekanisnya.

Ambigu, tidak diputuskan sepihak (decision-ready di laporan
slice): `span()` utuh di samping `span(a, b)` (PRD §22 butir 4
mencatatnya permukaan lama yang dipertahankan; 218 pemakaian di
fixture), `@inline` disebut PRD §22 butir 7 vs daftar tertutup,
aritmetika `Char`, permukaan byte scan/range dan
`starts_with`/`ends_with`/`contains` hidup native belum
teratifikasi tertulis, katalog `Addr`/`RawPtr`/`RawMut`/
`OwnedCStr`/`CStr` di tabel builtin/katalog (di luar daftar
builtin teratifikasi PRD/SPEC; probe: `shape Addr` ditolak
sebagai nama builtin, `val p: Addr` dikenal sebagai tipe),
alias CLI `emit-hir`/`emit-mir`/`emit-lir`/`build-native`/
`check-mir`, dan flag `--native-backend=` yang hanya menerima
satu nilai `llvm-direct-lld`.

Gate (GNU/Linux x86_64, SDK LLVM 23.1.3, `libzstd.a` dipulihkan
dari salinan dev di workspace sesudah drift VM): build produk
Release rc=0; diagnostic-quality 31 kasus; frontend 1057
counted cases; lampiran 191 entri (118/7/64/2) dan peta kode
diagnostik lolos checker mekanis; ctest produk 15/15
(628,63 dtk, termasuk direct integration dengan fixture method
pengguna baru dan direct sweep); `run_all_tests.sh` produk
lolos penuh (fuzz 628 kasus; jalan pertama berhenti di suite
Windows argv karena `clang++` apt hilang dari PATH, jalan
ulang dengan `clang++` SDK di PATH lolos); varian no-LLVM
build rc=0 dan ctest 6/6.
