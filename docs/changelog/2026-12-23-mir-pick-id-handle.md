# MIR pick: scrutinee Id/Span handle tidak dikonsumsi — 23 Desember 2026 (lokal)

Fix integrasi slice closure-koleksi + slice MIR scrutinee-consume:
gate gabungan gagal `drop-after-move` untuk `pool_full`/`pool_tried`
di `revise_closure_collection_native.cat`.

Akarnya bukan drop terjadwal dan bukan checker: salinan MIR dari
`pickTypeContainsOwned` (`compiler/claw_ir/mir/mir_helpers.cpp`)
kehilangan guard `Id`/`Span` yang ada di versi ownership
(`OwnershipChecker::pickTypeContainsOwned`). `Id[T]` tidak menyimpan
`T` dan `Span[T]` adalah view pinjaman, jadi `Maybe[Id[fn(...)]]`
dari `Pool.try_alloc` tidak memiliki apa pun walau closure di Pool
owned; pick atasnya tidak mengonsumsi scrutinee (pick kedua sah di
ownership). MIR tetap menandai scrutinee consumed lewat parameter
phantom `Id`, sehingga drop scope terjadwal terbaca
drop-after-move dan pemakaian ulang terbaca use-after-move.

Perbaikan: guard `Id`/`Span` yang sama di
`pickTypeContainsOwnedImpl` MIR, persis aturan konsumsi AST yang
memang diklaim dicerminkan stempel `consumesScrutinee`. Payload
owned asli (mis. `Maybe[String]`) tetap mengonsumsi. Fixture regresi
`compiler/claw_tests/ir/fixtures/mir-pick-id-handle.cat` (pick
`Maybe`/`Result[Id[closure]]` dan `Maybe[Span[closure]]` dua kali)
di-pin `scrutinee-consumes=0` di `run_mir_check_tests.sh`.

Gate: ctest product 12/12 (termasuk native-direct-integration,
matrix, sweep), frontend 947 kasus, mir-check script, dan build
no-LLVM `mir-check` fixture regresi bersih.
