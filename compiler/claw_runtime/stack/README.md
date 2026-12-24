# compiler/claw_runtime/stack

Stack-overflow guard terimplementasi sebagai runtime IR di
`compiler/claw_native/src/runtime_stack_guard.cpp`
(`claw.runtime.stack_guard.install`, dipanggil sekali oleh wrapper
`main` sebelum kode pengguna): handler `SIGSEGV` di alternate
signal stack 64 KiB mengubah kehabisan stack thread utama menjadi
`fatal: stack overflow; …` + `_exit(101)`, nol overhead per
panggilan, GNU/Linux x86_64 saja. `SIGSEGV` bukan-overflow
mempertahankan perilaku asal (chain handler sebelumnya,
`SIG_IGN` dipertahankan, selain itu mati oleh `SIGSEGV`).
Threading belum ada; alternate stack hanya thread utama. Batas
diskriminasi: `docs/design/memory-safety-invariants.md` §3.6 B7
dan §5 butir rekursi. Manajemen stack lain (probe per frame,
batas kedalaman) tetap staged, tidak diklaim.
