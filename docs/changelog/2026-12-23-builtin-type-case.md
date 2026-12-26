# Nama tipe builtin bebas kapital + fmt huruf kecil — 23 Des 2026

Keputusan desain teratifikasi 23 Des 2026: untuk tipe data, besar kecil hurufnya
tidak masalah dan artinya sama, karena kapital terus-menerus
menyulitkan programmer. Cakupan yang disetujui: hanya tipe bawaan
bebas kapital (`int32`, `string`, `bool`, `vec`, `result`, dan
sejenisnya sama persis bentuk kapitalnya); tipe buatan pengguna
tetap PascalCase; aturan import kapital tidak berubah; `claw fmt`
merapikan tipe bawaan ke bentuk kecil.

## Yang berubah

- Daftar tertutup builtin (skalar, `Str`/`String`, kontainer
  `Vec`/`Array`/`Span`/`Set`/`Map`/`Queue`/`Result`/`Maybe`/`Range`,
  `Arena`/`Pool`/`Id`/`Anchor`/`ArenaError`, kontrak
  `Show`/`Default`/`Send`/`Sync`, alias `Int`/`UInt`/`Float`)
  diterima segala kapitalisasi ASCII di semua posisi tipe:
  anotasi, parameter, return, field, payload, argumen tipe, bound
  `with T: show`, `@derive(show, default)`, `implements ... with
  show`, cast `as`, `x.to[int32]()`, argumen tipe eksplisit
  `identity[int32](x)`, dan head associated `arena[int32].new()`,
  `pool[int32, 4].new()`, `string.from(...)`, `char.from(...)`,
  `anchor.new(...)`, `int32.default()`, `vec[int32].default()`.
  Satu tabel bersama frontend
  (`compiler/claw_frontend/ast/builtin_type_names.h`)
  mengkanonikalisasi ke identitas PascalCase internal; MIR dan
  backend tidak berubah.
- `claw fmt` menulis nama builtin bentuk kecil termasuk suffix
  literal (`255_UInt8` menjadi `255_uint8`), mempertahankan string,
  char literal, dan komentar byte-per-byte, dan idempoten. Batasan
  jujur: interpolasi f-string diperlakukan teks string, jadi tipe di
  dalam `{...}` tidak dinormalisasi; fmt tidak mem-parse, jadi ejaan
  builtin di posisi yang parser tolak pun dinormalisasi.
- Tipe buatan huruf kecil tetap ditolak bertutor PascalCase
  (`shape point`, `point` sebagai tipe). Varian builtin
  `Ok`/`Fail`/`Some`/`None` tetap kapital. `Fn`/`Tuple` internal
  tetap ditolak bernama segala kapitalisasi.
- Tabrakan nama tidak ambigu diam: variabel/fungsi bernama
  `string`, `result`, `show`, `int32`, `arena`, `anchor` tetap sah;
  binding menaungi head associated di scope-nya (`result[int32]`
  dengan keduanya binding adalah index biasa). Presedensi yang
  terdokumentasi: bracket nama builtin sebelum `(` adalah argumen
  tipe; `vec[tipe].member` adalah associated call (literal elemen
  variabel builtin sebelum member ditulis `vec[(int32)]`).

## Bukti

- Probe basis sebelum slice: `vec[int32]`, `arena[int32]`,
  `result[...]`, bound `show`, `@derive(show)` ditolak;
  `1 as int64` menghasilkan tipe bernama `int64` yang print-nya
  gagal.
- Fixture baru `revise_builtin_type_case_all.cat` (semua posisi
  tipe/kontrak/derive/implements/foreign/static/tuple/fn/set/map
  check-pass) dan `revise_builtin_case_native.cat` (native exact
  `42/cat/shadow/63/300`, termasuk tabrakan variabel). Fixture lama
  array/range/vec huruf kecil dibalik dari penolakan menjadi
  check-pass; `revise_bad_builtin_user_type_case.cat` tetap
  ditolak. Tes CLI fmt: normalisasi + string/komentar utuh +
  idempoten.
- Lampiran sintaks: 190 entri (N=116, C=8, R=64, ?=2). Ledger G2:
  508 ID, 94 `[diterima compiler]` / 290 `[diputuskan]` / 124
  `[diusulkan]` (atom `G2-PRD-4-CONSTRUCTOR-CASE` aturan lama
  dibatalkan keputusan ini, naik diterima).
- Gate penuh dan CI Linux dicatat di laporan merge irisan ini.
