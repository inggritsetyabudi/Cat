# src/examples/generics

Staged jujur: belum ada `main.cat` di sini karena contoh generics
belum bisa jalan. Fungsi generik `fn f[T](...) with T: Contract`,
`implements` generik, dan `@derive(Show, Default)` sudah lengkap
di frontend (parser/sema/HIR/MIR/LIR, bound dicek saat definisi),
tetapi lowering native monomorphization dan derive `Show`
masih staged dan ditolak bernama di admission backend default —
jadi program generik lolos `claw check` tetapi `claw build`
menolaknya dengan nama batasnya, bukan jalan diam-diam.
(`Show` bawaan skalar/teks dan `Default` bawaan/kontainer/
`@derive(Default)` shape sudah jalan native, termasuk shape
generik pada argumen konkret seperti `Box[String].default()`.)
Lihat SPEC.md bagian Functions dan
`docs/changelog/2026-12-19-generic-contracts-derive.md`; fixture
frontend-nya di `compiler/claw_tests/semantic/fixtures/generic_contracts/`.
Contoh yang jalan menyusul saat lowering-nya mendarat.
