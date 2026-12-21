# compiler/claw_tools/formatter

`claw fmt` sudah ada: formatter brace-indent idempoten di driver
(`compiler/claw_driver/main.cpp`), didokumentasikan di
[`docs/getting_started/CLI.md`](../../../docs/getting_started/CLI.md).
Batasnya jujur: hanya indentasi berbasis kurung kurawal (4 spasi per
level, baris kosong ganda diringkas, teks string/komentar dipertahankan);
bukan formatter AST penuh — tidak menata ulang ekspresi, argumen, atau
spasi di dalam baris. `claw fmt [path] [--check]`; `--check` hanya
melaporkan dan keluar nonzero bila ada berkas yang akan berubah.
Folder ini belum berisi implementasi terpisah; formatter hidup di driver.
