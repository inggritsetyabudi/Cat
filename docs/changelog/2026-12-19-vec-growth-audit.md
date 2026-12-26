# Audit Vec growth — 19 Desember 2026 (lokal)

Pertanyaan irisan ini: implementasi `push`/`pop` untuk `Vec[Int32]`/
`Vec[UInt8]`. Jawaban jujurnya: belum bisa, karena kontraknya belum
diratifikasi. PRD kanonik (`docs/design/prd/PRD.md` §2) meratifikasi literal
`vec[...]` dan representasi `{ptr, len, cap}`; PRD-CHANGES dan roadmap
tidak menyebut API growth. Nama+signatur `push(val: T)` /
`pop() -> Maybe[T]` hanya ada di arsip §31
(`docs/design/archive/cat-language-design-summary_all.md`), yang menurut
`AGENTS.md` tidak boleh mengoverride dokumen yang disetujui. Kapasitas
sesudah growth (teramati lewat `capacity()`), perilaku pop kosong, dan
kontrak destruksi elemen belum diputuskan. Jadi irisan ini hardening
audit irisan Vec yang sudah ada, bukan fitur growth baru. Keputusan
yang menunggu keputusan desain: ratifikasi semantik push/pop (termasuk kebijakan
kapasitas) sebelum implementasi.

## Bug terbukti yang diperbaiki

- **Span hasil return tidak meminjam owner di pemanggil (UAF).**
  `fn view(values: ref Vec[Int32]) -> Span[Int32] { return values.span() }`
  lalu pemanggil mengganti owner selagi span hidup lolos `check` dan
  membaca buffer yang sudah di-free di kedua backend (output sampah,
  bukan elemen lama). Akar: tiga situs provenance borrow hanya
  mengenali return view/`Maybe[ref Str]`, bukan `Span`
  (`compiler/claw_ownership/ownership_borrows.cpp`,
  `compiler/claw_semantic/type_checking/sema/sema_borrow_checks.cpp`,
  `compiler/claw_semantic/type_checking/sema/sema_type_validation.cpp`).
  Sekarang binding span hasil call meminjam owner pemanggil;
  penggantian owner ditolak dengan diagnostik tutor yang sama seperti
  span lokal. Rantai `outer -> view -> span()` yang sebelumnya ditolak
  keliru sekarang diterima dan tetap terlacak.
- **`push`/`pop`/`truncate` jatuh ke error generik.**
  SPEC menjanjikan growth methods "rejected in `check` by name", tapi
  ketiganya memberi `Type 'Vec' does not provide method ...` tanpa
  hint. Sekarang terdaftar staged seperti `clear`/`reserve`/
  `shrink_to_fit`: ditolak bernama dengan hint bahwa aturan kapasitas
  dan penghapusan elemen belum diputuskan, plus jalan keluar hari ini
  (bangun `vec[...]` baru / indexed store). Signatur berbentuk elemen
  hanya scaffolding pemulihan error, bukan API teratifikasi; tidak ada
  lowering di backend mana pun.

## Audit yang hasilnya sehat (probe, bukan fixture semua)

Span lokal/field/Anchor lalu reassign atau indexed store ditolak;
scan lalu reassign/store/`ref mut` alias ditolak; move lalu pakai,
move sebagian branch, dua `ref mut`, move+`ref mut` satu call ditolak;
self-assign `values = values`, RHS membaca owner
(`values = vec[values[2], values[0]]`), RHS memindahkan owner
(`values = vec[take(values)]`), reassign dalam loop, `ref mut`
indexed store + `len`/`capacity`, dan pick `Maybe[Vec]` (payload
move-keluar, jadi reassign `maybe` di dalam arm aman) benar di kedua
backend. Index negatif trap di kedua backend; compound store
`UInt8` wrap (250 += 10 -> 4), konsisten aritmetika scalar.

Catatan desain, bukan bug yang diubah: mutasi indexed store lewat
`ref mut` selagi span hasil reborrow dari `ref mut` yang sama hidup
diizinkan model reborrow yang ada (span edit adalah view mutabel
unik, ancestor disuspend); tidak ada realokasi hari ini sehingga
tidak unsound, tapi aturan ini harus ditinjau ulang saat push
diratifikasi. Relink ASan atas `.ll` legacy tidak menginstrumentasi
load IR, jadi bukti UAF di atas dari output sampah + IR, bukan ASan.

## Bukti

- Fixture baru `revise_vec_span_return.cat`: stdout eksak `1 3 3 6`
  di default, `llvm-object`/direct, dan legacy clang.
- Fixture negatif `revise_bad_vec_span_return_reassign.cat` ditolak
  "still borrowed"; `revise_bad_vec_mutation_staged.cat` sekarang
  mencakup push/pop/truncate/clear/reserve/shrink_to_fit, semuanya
  ditolak bernama di frontend suite.
- Atom `G2-PRD-2-VEC` tetap `[diputuskan]`; ini bukan penerimaan
  Vec secara luas dan tidak ada label G2 baru.
