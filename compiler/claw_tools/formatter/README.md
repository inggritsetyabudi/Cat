# compiler/claw_tools/formatter

`claw fmt` sudah ada: formatter idempoten di driver
(`compiler/claw_driver/driver_fmt.cpp` untuk shell keamanan,
`compiler/claw_driver/driver_fmt_format.cpp` untuk mesin format),
didokumentasikan di
[`docs/getting_started/CLI.md`](../../../docs/getting_started/CLI.md).
Satu gaya tanpa opsi: indentasi 4 spasi per level kurung
kurawal/kurung biasa/kurung siku, spasi antar-token mengikuti gaya
dominan fixture (`fn main() -> int32 {`, `val x = 1`, `println(x)`,
`vec[int32]`, `Point { x: 1 }`, `0..10`, `|x| x * 2`, `a | b`),
nama builtin bentuk kecil, baris kosong ganda diringkas, dan isi
string/char/f-string/komentar dipertahankan byte-per-byte (termasuk
interior komentar blok multi-baris dan interpolasi f-string).
Batasnya jujur: bukan formatter AST penuh — pemenggalan baris karya
penulis dipertahankan (tidak me-reflow pernyataan/argumen), jadi
pernyataan yang ditulis sebaris tetap sebaris.

Keamanan (25 Des 2026): setiap berkas divalidasi parse sebelum ada
yang ditulis, dan hasil format di-parse ulang; sumber tidak valid
adalah error berkode, keluar nonzero, dan tidak ada berkas yang
berubah (semua-atau-tidak-sama-sekali per pemanggilan). Traversal
folder melewati `target/`, `build/`, folder/berkas tersembunyi, dan
symlink; berkas yang disebut eksplisit diformat apa adanya.
Penulisan atomik lewat berkas sementara + rename (symlink eksplisit
ditulis tembus agar tautannya utuh). `claw fmt [path] [--check]`;
`--check` hanya melaporkan dan keluar nonzero bila ada berkas yang
akan berubah atau tidak valid. Folder ini belum berisi implementasi
terpisah; formatter hidup di driver.
