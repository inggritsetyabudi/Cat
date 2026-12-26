# Perapian folder + pematangan grade (18 Des 2026)

- Tata letak repo mengikuti pohon yang diratifikasi: `compiler/{bootstrap,frontend,semantic,ownership,ir/{hir,mir,lir},backend,driver,native}`, `compiler/claw_runtime/`, `stdlib/` (staged, ditulis dalam Cat mendekati major), `compiler/claw_tools/`, `compiler/claw_tests/`, `src/examples/`, `docs/`, `spec/`, `compiler/claw_scripts/`. Folder masa depan penanda staged jujur, bukan file kosong.
- Filosofi: lifetime hilang dari permukaan dan pesan error; error = masalah + tutor cara benar. Pemeriksaan sederhana di semantic/HIR, pemeriksaan utama CFG/dataflow direncanakan di MIR (staged, belum MIR penuh).
- Bug diperbaiki: move dalam loop/scan lolos check (double-free legacy), mutasi pemilik selagi ref hidup, modul lokal ditolak backend default, nama builtin bisa dideklarasi, signature main lolos check, `true`/`false`/`_` sebagai binding, binding pattern non-choice ditolak, builtin belum diratifikasi lolos check, `ref mut` skalar write-through, pick irrefutable backend.
- Versi satu sumber: CMake `project(VERSION 0.3.0)` → `--version`.
