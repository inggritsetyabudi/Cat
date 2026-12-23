# compiler/claw_ir/mir/validation

Slice awal nyata (18 Des 2026): `mir_validation.{h,cpp}` validasi
struktural MIR terhadap CFG (label duplikat, target lompat hilang,
instruksi sesudah terminator, pick kosong, try tanpa target gagal;
catatan: blok tak terjangkau, terminator hilang, definisi temporary
duplikat) dan `mir_check.cpp` orkestrasi validasi + drop dataflow,
laporan `claw mir-check`, dan gate pipeline di batas MIR -> LIR
(`enforceMirCheck`, dipanggil `buildLirProgram`). Laporan
menyertakan statistik cakupan dataflow (`moves`,
`untracked-call-args`, `untracked-receivers`,
`scrutinee-consumes`, `scan-borrows`, `tracked-borrows`,
`untracked-borrow-bindings`) supaya bagian yang belum terlacak
tidak pernah diklaim diam-diam.

Belum validasi MIR penuh: tipe operand, aritas call, dan konsistensi
layout belum diperiksa di sini.
