# compiler/claw_ir/mir/validation

Slice awal nyata (18 Des 2026): `mir_validation.{h,cpp}` validasi
struktural MIR terhadap CFG (label duplikat, target lompat hilang,
instruksi sesudah terminator, pick kosong, try tanpa target gagal;
catatan: blok tak terjangkau, terminator hilang, definisi temporary
duplikat) dan `mir_check.cpp` orkestrasi validasi + drop dataflow,
laporan `claw mir-check`, dan gate pipeline di batas MIR -> LIR
(`enforceMirCheck`, dipanggil `buildLirProgram`).

Belum validasi MIR penuh: tipe operand, aritas call, dan konsistensi
layout belum diperiksa di sini.
