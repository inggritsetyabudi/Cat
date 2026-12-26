# Vec push/pop/try_push — 19 Desember 2026 (lokal)

Paket pertumbuhan `Vec` diratifikasi desain 19 Des 2026 ("Ratifikasi
paket push/pop Vec sesuai rekomendasi, langsung implementasikan") dan
diimplementasikan end-to-end. Kontrak tertulis di PRD §2 dan SPEC.md;
label G2 baru tepat satu: `G2-PRD-2-VEC-GROWTH` `[diterima compiler]`
(ledger 476 ID — 62 diterima, 290 diputuskan, 124 diusulkan).

## Kontrak

- `push(value: T)` receiver `ref mut`, tanpa return; alokasi gagal
  abort seperti `Arena.alloc` dan konstruksi `vec[...]`.
- `try_push(value: T) -> Maybe[T]`: `None` tersimpan, `Some(value)`
  mengembalikan elemen bila alokasi gagal, `Vec` tidak berubah.
  Must-use.
- `pop() -> Maybe[T]` receiver `ref mut`: `None` bila kosong, tidak
  pernah panic. Must-use. Elemen berpindah keluar, tidak di-drop di
  dalam `Vec`; elemen tersisa di-drop tepat sekali urutan terbalik
  saat `Vec` drop (slice elemen plain scalar + `Id[T]` belum punya
  drop glue; aturan mengikat sejak awal).
- Pertumbuhan geometrik: kapasitas 0 menjadi 4, selain itu
  digandakan. `capacity()` boleh diamati, angka persisnya bukan
  kontrak program; yang dijamin hanya `capacity() >= len()`.
- `Span` hidup memblokir `push`/`try_push`/`pop` lewat borrow
  eksklusif `ref mut` biasa, termasuk span hasil reborrow dari
  `ref mut` yang sama (catatan audit growth) — pertumbuhan bisa
  realokasi. Fixture negatif membuktikannya, bukan diasumsikan.
- `truncate`/`clear`/`reserve`/`shrink_to_fit` tetap ditolak bernama
  dengan hint yang sekarang menunjuk push/try_push/pop.

## Implementasi

- Sema: signature element-shaped nyata untuk push/try_push/pop
  (truncate tetap staged), diagnostik tutor receiver (val / ref
  read-only / temporary), tipe elemen salah, dan must-use
  pop/try_push. Semua pesan English berkode, tanpa menyebut lifetime.
- Ownership: tidak ada aturan baru; receiver edit biasa yang menolak
  span hidup, termasuk reborrow. MIR menandai receiver Vec growth
  sebagai Mutate agar analisis borrow MIR ikut melihatnya, dan
  receiver proyeksi (`bag.items.push(...)`,
  `arena.get_mut(id).items.push(...)`) diturunkan ke alamat place,
  bukan salinan field.
- ABI internal: parameter `ref Vec[T]`/`ref mut Vec[T]` sekarang
  membawa alamat slot header pemilik di kedua backend (sebelumnya
  salinan `{ptr, len, cap}` by value, yang akan menghilangkan
  pertumbuhan lewat parameter).
- Runtime: `claw.runtime.vec.reserve/try_reserve/commit/pop_slot`
  di runtime IR (`runtime_vec.cpp`) dan runtime C legacy dengan
  kontrak identik; overflow kapasitas/ukuran dicek, `realloc` gagal
  mempertahankan buffer lama untuk `try_push`.
- Kedua backend: admission + builder direct, emitter text
  (`llvm_vec.cpp`); receiver yang tidak resolve ke alamat place
  ditolak, tidak pernah spill-copy.

## Bukti dan kejujuran batas

- Fixture positif `revise_vec_push_pop.cat`: growth dari `vec[]`
  melewati kapasitas awal (10 elemen), pop berurutan dan kosong,
  `try_push` sukses, `Vec[UInt8]`/`Vec[Int64]`/`Vec[Float64]`/
  `Vec[Id[T]]`, push lewat parameter `ref mut`, field shape; stdout
  exact di backend default dan legacy, masuk matrix default baris S4
  dan subset sanitizer, golden MIR `vec-push-pop`.
- Fixture negatif: push/pop/try_push saat span hidup (termasuk
  reborrow dari `ref mut` yang sama dan alias lokal), push pada
  `val`/`ref`/temporary, hasil pop/try_push tidak dipakai, tipe
  elemen salah, dan truncate/clear/reserve/shrink_to_fit tetap
  staged.
- Jalur OOM `try_push` **code-reviewed, tidak dieksekusi**: tidak ada
  fault injection alokasi (sama seperti `Arena.try_alloc`, yang
  fixture-nya hanya jalur sukses). Tidak dipalsukan.
- Elemen owned/borrowed/generic/agregat/nested/Float128 tetap staged;
  irisan ini tidak membuka tipe elemen baru.
