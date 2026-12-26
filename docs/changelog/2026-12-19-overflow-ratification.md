# Ratifikasi pilihan semantik overflow (keputusan final poin 13)

Tanggal: 2026-12-19. Acuan: PRD §22 butir 13 dan implementasi
[changelog overflow](2026-12-19-overflow-checked.md) (PR #54).

Pilihan semantik yang tidak dienumerasi PRD §22 butir 13 diratifikasi
keputusan desain teratifikasi pada 19 Des 2026 23:54 WIB, sehingga statusnya keputusan
keputusan desain teratifikasi, bukan pilihan implementasi:

- Enumerasi keluarga method eksplisit `checked_*`/`wrapping_*`/
  `saturating_*` adalah add/sub/mul/div/rem/neg untuk 11 tipe
  integer.
- `MIN % -1` = 0 dan `checked_rem(MIN, -1)` = `Some(0)`.
- Cast `as` defect juga untuk perubahan tanda selebar sama dan
  negatif signed ke unsigned yang lebih lebar, bila di luar rentang.
- `checked_div`/`checked_rem` oleh nol mengembalikan `None`;
  `wrapping_*`/`saturating_*` div/rem oleh nol tetap defect
  pembagi-nol.

Pencatatan: PRD §22 butir 13, baris Integer overflow di
`docs/compiler/STATUS.md`, dan resolusi konflik 10 di
`docs/compiler/frontend-syntax-inventory.md` diperbarui. Tidak ada
perubahan perilaku compiler pada pencatatan ini; batas jujur slice
overflow (elisi cek hanya optimizer LLVM, `x.to[T]()` belum ada,
biaya cek belum diukur) tidak berubah.
