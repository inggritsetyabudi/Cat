# Bughunt2 — guard kedalaman parser (17 Desember 2026, lokal)

Fuzz multi-seed 28.500 kasus bersih, tetapi probe nesting terarah
menemukan compiler segfault tanpa diagnostik pada nesting dalam
(call ~1758, unary/chain/member ~4003, generic ~3369, paren ~10688)
dan hang kuadratik pada nested fn/pick tidak valid (recovery error
tanpa batas).

Perbaikan: guard kedalaman rekursi parser 256 (ekspresi, unary, tipe,
block, pattern), batas rantai biner/postfix 512, dan cap diagnostik
recovery 100 yang membuat parse fatal. Semua repro kini ditolak
rc=1 dengan diagnostik ber-span dalam <0,5 detik. Fixture regresi
`revise_bad_deep_nesting.cat` di frontend suite.
