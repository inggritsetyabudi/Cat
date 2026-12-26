# Batch integrasi 32: enam irisan di atas batch integrasi 31 — 26 Des 2026

Union residual, provenance `fn` implisit dari parameter
sumber, foreign `as_c_str`/`[link] libraries`, TOCTOU
identity-pinned, P1 mutasi owner cabang RHS + claim static
closure bersarang lokal, dan claim-import (ringkasan claim
bersarang + efek claim di signature ekspor) di atas main
integration batch 31 `0663d229`.

Titik temu union terakhir adalah walk ekspor
`workspace_borrow_provenance.cpp`: kedua ringkasan travel
bersama di signature ekspor — provenance implisit sumber
parameter (`StoreEffect` store effects + may-set return
berisi `fn`) dan `FnClaimSummary`/`ClaimEffectSummary`
claim bersarang maker impor — tanpa menghilangkan salah
satu dan tanpa stamp tebakan; provenance tak terbukti
tetap fallback konservatif, claim tak terbukti tetap
unknown. Closure membawa may-set tangkapannya sekaligus
ringkasan claim dari analisis bodinya; tulis field/index
menjoin provenance tersimpan ke root sekaligus ringkasan
claim di path tempatnya.

Gate penuh dicatat di integration report integration batch 32.
Lampiran sintaks tetap 197 entri 126N/6C/63R/2?; basisnya
naik ke commit sebelum union ini.
