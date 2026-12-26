# Foreign `as_c_str` pinjaman + `[link] libraries` — 26 Des 2026

Irisan foreign batch integrasi 32 dari keputusan desain teratifikasi 26 Des 2026
persis: "as_c_str pinjaman raw/foreign saja, interior NUL
Result, return CStr ditolak, link libraries di claw.toml."
Basis `0663d229` (tree `ccf65e17`; main remote `936ecee0`
merge integration batch 31, tree sama). Label ledger tetap
`G2-PRD-22-FOREIGN`, tanpa label baru.

## Probe RED sebelum (basis `0663d229`)

- `strlen`/`puts` dengan parameter `raw CStr` +
  `try text.as_c_str()` ditolak: parameter `raw CStr`
  "rejected by name" `CAT0115`, `CStrError` unknown type,
  `Str.as_c_str(...)` "not available in Cat yet" `CAT0103`.
- Teks `"a\0b"` dengan `pick text.as_c_str()` ditolak sama,
  ditambah pick branch mismatch karena hasil staged bukan
  `Result`.
- Deklarasi return `raw CStr` ditolak `CAT0115` (kontrol:
  harus tetap ditolak sesudah irisan).
- Workspace `[link] libraries = ["m"]` + `fabs`/`fabsf`
  ditolak `CAT0005`: linking keys belum dipin, hanya libc
  default, libm tidak bisa ditautkan.

## Desain API persis

```cat
foreign c {
    fn strlen(s: raw CStr) -> USize
    fn puts(s: raw CStr) -> Int32
}

fn length(text: ref Str) -> Result[USize, CStrError] {
    val c = try text.as_c_str()
    raw {
        return Ok(strlen(c))
    }
}
```

- `Str.as_c_str()` dan `String.as_c_str()` ->
  `Result[raw CStr, CStrError]`, must-use seperti `Result`
  lain, didiskriminasi `pick`/`try`. `CStrError` choice
  builtin tanpa payload: `InteriorNul`, `NotTerminated`
  (pola `ArenaError`; `e.show()` mencetak nama varian).
- `Ok(c)`: `c` pinjaman ke byte sumber yang sama — tanpa
  alokasi, tanpa salinan byte teks — dengan `ptr[len] == 0`
  dan tanpa NUL di `ptr[0..len]`, jadi C melihat tepat
  `len` byte. Hanya sah sebagai argumen parameter
  `raw CStr` foreign di dalam `raw { }` selagi owner tidak
  dimutasi/dipindah/drop. Tidak disimpan kontainer/field/
  static/tuple/choice payload, tidak dikembalikan, tidak
  ditangkap closure, tidak lewat generik, tidak dianotasi
  (`raw CStr` hanya di parameter `foreign c`), tidak
  dibandingkan/dimutasi/dipakai di luar foreign/raw —
  semuanya ditolak `check` bernama `CAT0115` bertutor
  `pick`/`try`; discard hasil `CAT0106` must-use khusus;
  mutasi/move owner selagi pinjaman hidup `CAT0201`.
  Binding lokal hasil inferensi (`val result =
  s.as_c_str()` lalu `pick result`, `val c = try ...`)
  sah karena borrow guard tetap mengikat owner.
- `Fail(InteriorNul)`: ada NUL di dalam teks — bukan
  truncasi, bukan panic. `Fail(NotTerminated)`: view `Str`
  potongan yang byte sesudahnya bukan NUL — bukan alokasi
  pengganti. Interior NUL didahulukan bila keduanya ada.
  Scan interior NUL + cek terminator O(n) terhadap panjang
  teks, didokumentasikan jujur; `as_c_str` sendiri tidak
  mengalokasi/menyalin dan tidak memakai `strlen` untuk
  keputusan interior NUL.
- Return `raw CStr` dari foreign, callback `fn(...)`, dan
  variadic `...` tetap ditolak bernama `CAT0115` bertutor
  di deklarasi. Signature foreign tetap hanya di kode.

## Bukti representasi terminator

Sebelum irisan, dari kode: literal `Str` utuh berterminator
(global `len + 1`, `ConstantDataArray::getString(..., true)`,
slice `{ptr, len}`), tetapi `String` tidak terjamin —
`to_string()`/`clone()` mengalokasi tepat `capacity`,
default/f-string/Show tidak menulis `ptr[len] = 0`, jadi
pointer mentah `String` tidak sound. View potongan `Str`
juga tidak otomatis C string (byte sesudah potongan tengah
adalah byte berikutnya).

Invariant baru: buffer `String` selalu dialokasi
`capacity + 1` byte dengan `ptr[len] == 0` (`capacity()`
teramati tidak berubah); semua produsen diperbarui
(`to_string`, `clone`, default nilai/field, f-string/Show
assembly, Show buffer bertumbuh). Dengan itu setiap `Str`
dari permukaan safe punya byte `ptr[len]` yang terbaca
dalam alokasi/global sumber yang hidup: literal utuh,
`String.as_str()`, dan potongan yang berakhir di akhir
sumber menghasilkan `Ok`; potongan tengah berbyte berikut
nonzero menghasilkan `Fail(NotTerminated)`; potongan yang
byte berikutnya kebetulan NUL tepat di batas adalah C
string tepat sepanjang potongan dan `Ok`. Byte terminator
adalah invariant representasi `String` sejak konstruksi,
bukan alokasi/salinan oleh `as_c_str`.

Admission membuktikan tipe argumen `CStr` dan region raw;
provenance penuh payload dari `as_c_str()` dan owner hidup
dibuktikan sema/ownership, bukan admission sendirian.

## `[link] libraries`

```toml
[link]
libraries = ["m"]
```

- Satu-satunya key `[link]` pada irisan ini. Nilai array
  TOML satu baris berisi string nama polos: 1–128 byte,
  diawali alfanumerik ASCII/`_`, berikutnya alfanumerik/
  `_`/`+`/`-`/`.` tunggal pemisah. Ditolak `CAT0005`:
  kosong, flag menyamar (`-lm`, `-L...`, `--...`), path
  traversal/slash/backslash, whitespace/control/non-ASCII,
  metacharacter shell/link, `..`, dot memimpin/mengakhiri/
  berurutan, non-array, entry non-string, koma ganda,
  section/key duplikat. `search_paths` ditolak bernama
  staged (belum diputuskan); `libraries` di section salah
  ditutor bentuk `[link] libraries = [...]`; signature di
  `claw.toml` tetap error generik kunci tak dikenal.
- Duplikat dibuang deterministik, kemunculan pertama
  dipertahankan, urutan lain tidak berubah. Linker
  memvalidasi ulang tiap nama sebelum membentuk argv
  `-l<name>` LLD in-process (tanpa shell) sesudah objek
  program/runtime dan sebelum `-lgcc`/`-lc`, jadi pustaka
  pengguna boleh bergantung pada libc.
- `fabs` (`Float64`) dan `fabsf` (`Float32`) via
  `libraries = ["m", "m"]` exact debug+release, membuktikan
  dedupe dan penautan libm sekaligus.

## Bukti sesudah

- Native exact debug+release `revise_foreign_c_cstr_native`:
  `try`+`strlen` 5, whole/tail/middle/empty/interior
  (`InteriorNul`)/string/string-middle (`NotTerminated`)/
  clone/fstring/default, `puts` mencetak `abcdef` return 7.
- Native exact debug+release `revise_foreign_c_link_m`:
  `fabs` 2.5/3.25, `fabsf` 1.5/0.5, `strlen` 4, `puts`
  `libm` return 5.
- Frontend fixture pasangan berbahaya ditolak `check`:
  argumen langsung `Result`, simpan Vec, return payload,
  mutasi owner, pakai di luar foreign, generik, tangkapan
  closure `move`, anotasi `raw CStr`, discard must-use,
  parameter bare `CStr`, return `raw CStr`, callback,
  variadic, injeksi library `-lm`, `search_paths` staged.
- Lampiran sintaks: kelompok 9 tiga entri R lama dipecah
  dua N + tiga R, total 197 entri 126N/6C/63R/2?, basis
  `0663d229`; ledger G2 tetap 509 ID 101/284/124.

Gate mentah slice: build produk LLVM SDK
`~/workspace/tools/LLVM-23.1.3-Linux-X64` rc 0, 0 warning;
frontend 1453 counted cases rc 0; ctest
syntax-form-inventory + frontend-inventory-audit +
diagnostic-quality + native-object-api lulus (4/4 dalam
subset itu); runner native langsung
`run_llvm_direct_tests.py` rc 0 (292 detik — melewati
timeout ctest default 240 detik untuk
native-direct-integration, jadi ctest subset mencatat
Timeout pada test itu walau runner yang sama lulus penuh
di luar batas ctest); checker lampiran
`197 entries (N=126 C=6 R=63 ?=2)` rc 0; `git diff --check`
rc 0.

## Residual

Return `CStr` (kepemilikan/nullability/freeing hasil
asing), callback, variadic, search path, `OwnedCStr`,
ABI Bool/Char/integer kecil/agregat, export Cat ke C, dan
unwind melintasi C tetap belum diputuskan dan ditolak
bernama. Payload adalah `const char*` secara semantik; C
yang menulis melalui deklarasi salah melanggar kontrak
raw/foreign, bukan fitur. Hanya GNU/Linux x86_64 terbukti.
