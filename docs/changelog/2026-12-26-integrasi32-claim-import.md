# Batch integrasi 32 irisan claim-import: ringkasan claim bersarang maker impor — 26 Des 2026

Menutup residual irisan P1: maker antar-modul belum membawa
ringkasan static-claim bersarang di signature ekspor, jadi
`make_grabber` dari `src.lib` yang mengembalikan closure
peng-claim static Pool lolos `check`/`validate`/`build`
rc0 untuk dua grab hidup, lalu panic double-take saat run.
Claim langsung impor sudah bekerja lewat return equation.

## Ringkasan travel di signature ekspor

`FnClaimSummary` pindah ke `types.h` dan travel di
`FunctionSignature` bersama `ClaimEffectSummary` baru:
maksimum claim eksklusif yang simultan hidup di body
callee per root, per dependensi parameter (path tempat,
indeks input, delta kedalaman), dan per dispatch bound.
Algebra ringkasan (union, prefix path, apply ke input,
shift kedalaman, substitusi tipe, term dispatch) kini
satu implementasi bersama ownership lokal dan walk
ekspor workspace, deterministik (map/set terurut, term
dispatch terdeduplikasi terurut, sibling fixpoint urutan
identity), sehingga kedua sisi tidak bisa divergen.

Walk ekspor menurunkan ringkasan dan efek tiap sibling
modul pendefinisi dengan fixpoint terkecil yang sama:
closure yang mengembalikan claim/maker, field Holder,
parameter maker, generik, method, dispatch bound, dan
re-export dari modul inner semuanya teringkas; efek
membedakan claim simultan hidup dari claim sekuensial
sesudah last-use (maksimum hidup, bukan jumlah event).
Signature ekspor dengan body selalu membawa efek
(termasuk kosong terbukti); ringkasan bersarang dibawa
bila return dapat memegang closure di mana pun di
dalamnya. Deklarasi contract tanpa body tetap tanpa
ringkasan: term dispatch menyelesaikannya ke
implementasi konkret saat instansiasi.

Di importer, ringkasan impor diterapkan persis seperti
ringkasan lokal, efek impor menolak dua claim hidup di
dalam callee maupun satu claim saat caller memegang
root yang sama, dan generik lokal atas contract impor
di-recheck pada instansiasi konkret dengan binding tipe
dan root hidup caller ter-seed. Provenance tak terbukti
tetap unknown dan tidak di-stamp tebakan.

Terbukti `CAT0202` di check (paritas validate/build)
untuk dua grab hidup lewat maker impor: dasar, generik
maker, generik identity, field Holder, field identity,
parameter pass/wrap, triple nesting, method maker,
module-qualified, contract impl konkret, bound dispatch
di modul pendefinisi, generik lokal atas contract impor,
re-export, callee impor yang claim dua kali lewat
parameter, dan callee impor yang claim sekali di bawah
claim hidup caller.

Kontrak `take()` tidak berubah: sekali claim lewat
maker impor sah exact debug+release (`41` lalu `1`),
claim kedua sesudah hasil pertama last-use tetap panic
bernama `static value was already taken` di kedua mode,
bukan error compile.

## Gate

Build produk 0 warning. Frontend 1480 counted cases
lulus. CTest 16/16 lulus (property-fuzz di luar slice
ini), termasuk native direct/matrix/sanitizer dengan
fixture exact legal dan panic after-last-use maker
impor debug+release.

Residual: bentuk payload `Vec`/`Maybe`/choice berisi
`fn` pengembali view ditolak sema `CAT0114` di
permukaan, jadi bukan jalur claim; keputusan tertunda
lain tidak diputuskan di irisan ini.
