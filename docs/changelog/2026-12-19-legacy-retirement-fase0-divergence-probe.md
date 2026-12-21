# Pensiun legacy Fase 0 — probe divergensi teks-vs-direct (19 Desember 2026)

Fase 0 rencana pensiun runtime C + jalur legacy clang: enumerasi
mekanis divergensi teks-vs-direct sebelum penghapusan apa pun.
Tidak ada yang dihapus, tidak ada label G2 yang naik, klaim subset
default tidak melebar.

## Probe

`compiler/claw_tests/codegen/native/run_text_direct_divergence_probe.py`, terdaftar
sebagai ctest produk `native-text-direct-divergence` (timeout 1800).
Korpusnya:

- semua fixture `*.cat` di `compiler/claw_tests/` dan `src/examples/` (file modul
  workspace dilewati kecuali entry `main.cat`; fixture tanpa
  `fn main` dan fixture yang ditolak `claw check` tidak bisa build
  di backend mana pun karena frontend-nya bersama, jadi dihitung
  lalu dilewati), dan
- 206 bentuk batas hasil generate: tipe elemen kontainer x posisi
  receiver (`Span[T]`/`Vec[T]` index/len untuk semua plain scalar,
  parameter owned/`ref`/`ref mut`, field, temporary, `Anchor.get()`),
  lebar `Array[T, N]`/`Range[T]`, `static` semua lebar, payload
  tuple/shape/choice/Maybe/Result/Arena/Anchor, shape generik, dan
  proyeksi agregat borrowed.

Tiap kasus dibangun di default tanpa flag (`llvm-direct-lld`).
Bila default menolak, kedua jalur teks dicoba (`llvm-object` dan
legacy `clang`); salah satu menerima = divergensi. Bila default
menerima, `llvm-object` dibandingkan stdout/stderr/exit persis;
REVERSE dan RUN-MISMATCH tidak boleh ada. Daftar divergensi di-pin
di `EXPECTED_DIVERGENCES` beserta klasifikasinya; probe gagal bila
divergensi baru muncul atau yang ter-pin tertutup tanpa memperbarui
pin dan tabel di `docs/compiler/STATUS.md` bersamaan.

Dua bentuk yang disebut pass pematangan 15 Des sebagai divergensi
dikenal ada permanen di probe dan sekarang MATCH di semua backend:
indeks `Span[Float64]` (tertutup slice Vec/Span plain scalar) dan
`Vec.len` pada parameter owned maupun `ref`.

## Hasil

`SUMMARY MATCH=362 DIVERGENCE=8 ALL-FAIL=4 CHECK-REJECT=486 NO-MAIN=81 REVERSE=0 RUN-MISMATCH=0 total=941`

Delapan divergensi, satu akar: baca field bersarang lewat agregat
borrowed (`value.inner.left` dengan `value: ref Outer`,
`ref mut Outer`, atau binding `ref` lokal) ditolak admission direct
("field access object ... is a borrowed aggregate without a
supported address"), sementara kedua jalur teks me-lowering-nya
dengan benar. Baca satu level lewat borrow, baca bersarang pada
nilai owned/lokal/`Anchor`, dan panggilan method bersarang sudah
MATCH. Bentuknya Cat valid biasa (`check` lolos; suite owned-shape
safety mem-pin stdout-nya di jalur legacy), jadi kedelapannya
diklasifikasi **close-in-direct** untuk Fase 1; tidak ada yang
reject-in-sema dan tidak ada yang butuh keputusan semantik Setya.
Daftar eksaknya (1 fixture korpus
`compiler/claw_tests/codegen/native/owned_shape/ref_view_nested.cat` + 7 bentuk
batas generated) ada di tabel STATUS.

Empat fixture lolos `check` tetapi gagal di semua backend (batas
staged, bukan divergensi): Float128
(`revise_float128_rejected.cat`,
`revise_builtin_type_name_case.cat`) dan fixture workspace foreign
aggregate/raw. REVERSE 0, RUN-MISMATCH 0.

## Inventaris bentuk sintaks (frontend-first)

Arahan Setya 19 Des 2026 (frontend-first): kelengkapan berarti
setiap bentuk sintaks terhitung di sema/HIR/MIR/LIR — diterima dan
tervalidasi, atau ditolak jujur dengan diagnostik berkode —
sebelum produksi executable dituntut darinya. Probe yang sama
sekarang juga menjaga `docs/compiler/syntax-form-inventory.md`:
112 bentuk terklasifikasi accepted+validated (85), honestly
rejected (25), not yet tracked (2 gap: cakupan dead code di luar
lingkup konservatif `CAT0301`, dan anotasi). Inventaris di-seed
mekanis dari node AST (`ast.h`) dan token keyword (`lexer.h`);
probe gagal bila bentuk sintaks baru belum terdaftar di sana.
Dalam kerangka ini divergensi di atas adalah celah lowering
admission/builder direct sesudah penerimaan sintaks yang benar
di sema/HIR/MIR/LIR — Fase 1 menutupnya di direct, bukan
menolak bentuknya di sema. Inventaris adalah seed, bukan
sertifikat kelengkapan, dan tidak menggantikan ledger G2.

## Bukti TDD

Probe pertama dijalankan dengan pin kosong: gagal (rc=1) dan
menyebut divergensi yang belum ter-pin persis — probe memang
menemukan divergensi dikenal, bukan sekadar hijau kosong. Sesudah
pin + klasifikasi ditulis, probe yang sama hijau.

## Gate

Build produk segar dari nol (`PATH=/usr/bin:$PATH`, clang++
18.1.3 `/usr/bin`, SDK LLVM 23.1.3
`~/workspace/tools/LLVM-23.1.3-Linux-X64`): rc=0, 0 warning.
`ctest --test-dir build-product`: 11/11 lolos, termasuk ctest
baru `native-text-direct-divergence` (probe di atas, 941 kasus).
Tidak ada push; commit lokal saja di branch
`work/cat-retire-fase0-20261219`.
