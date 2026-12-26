# Dokumen invariant keamanan memori — 23 Des 2026

Tambahan keputusan desain teratifikasi 23 Des 2026: keamanan compiler tidak hanya ditunjukkan
test case; invariant dan argumen formal kondisi yang dijamin compiler
serta batas jaminannya harus tertulis.

[`docs/design/memory-safety-invariants.md`](../design/memory-safety-invariants.md)
merumuskan teorema keamanan yang dituju (program aman tanpa
`raw`/`foreign` yang lolos `check`+`build` di GNU/Linux x86_64 tidak
mengalami UAF/double-free/OOB diam-diam/data race/baca uninit-moved,
dengan trap terkendali untuk overflow/OOB/panic/OOM), asumsi dan
trusted base (LLVM/LLD/libc/ABI/allocator/OS/bootstrap C++),
invariant per lapisan parser/sema/ownership-borrow/MIR/LIR/admission/
builder/runtime/driver yang ditunjuk ke modul dan fungsi nyata,
kewajiban bukti tiap invariant dengan jenis bukti dibedakan tegas
(bukti formal mekanis belum ada; argumen formal tertulis; cek
compile/runtime; sanitizer; property/fuzz belum jadi gate; test case
biasa), batas jaminan eksplisit (`raw`, `foreign c`, OOM/panic/abort,
ABI, bug trusted base, threading belum ada, rekursi/stack, Arena/Pool
`get` release bounds-only sesuai kontrak), dan celah argumen vs
implementasi pada basis `main` `80c39a6` (PR #94) — termasuk
counterexample soundness `Span[T]` payload `choice` dari audit 23 Des
yang irisan perbaikannya belum merge, sehingga teorema dinyatakan
target desain yang belum berlaku tanpa syarat, bukan klaim terbukti.

Dokumen ditautkan dari indeks [docs/README.md](../README.md). Tidak
ada perubahan kode, sintaks, semantik, atom ledger, atau entri
lampiran sintaks.
