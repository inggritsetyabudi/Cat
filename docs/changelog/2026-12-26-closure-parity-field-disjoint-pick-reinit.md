# Paritas closure/carrier, field-disjoint, reinisialisasi pick — 26 Des 2026

Slice closure/paritas integration batch 30 (basis integration batch 29 lokal
`3d1db962` di atas main `ecb1fe60`) menutup residual
closure/carrier batch integrasi 29 dan temuan audit eksternal independen soal
analisis moved pick, tanpa menyederhanakan semantik bentuk
sah menjadi bentuk trivial.

## Tangkapan `move` carrier `Str`/`ref` dan escape frame

Probe basis: `move || sa.len()` untuk `sa: Str` dan
`move || rc + 1` untuk `rc: ref Int32` ditolak check
`CAT0114`, padahal padanan `Span`/`Maybe[Str]` sudah native
exact. Sebaliknya closure `move` yang men-capture carrier
parameter (`fn make(s: Span[Int32]) -> fn() -> Int32 {
return move || s[0] }`) lolos check dan build, lalu
dipanggil sesudah owner caller drop menghasilkan garbage;
bentuk simpan lewat parameter kontainer/field, simpan
carrier lokal ke kontainer parameter, dan forward ke helper
penyimpan juga lolos.

Perbaikannya membuka tangkapan `move` view `Str`/`ref`
sejajar `Span`: environment menyalin bit view, guard
ownership menjaga owner selama closure/kontainernya hidup
dan rilis di last-use (termasuk loop-store `Str`/`Span[fn]`
dan call transient call-only). Carrier parameter tanpa
token sumber kini mendapat guard orphan yang dilihat cek
return/store; ringkasan param-escape MIR diperluas ke
pembuatan `move` carrier, dengan identitas merambat lewat
kontainer/field/payload lokal dan hanya escape frame
(return, simpan lewat parameter, forward ke parameter
penyimpan) yang ditolak `CAT0202` di check. Bentuk sah
exact debug+release di `revise_closure_carrier_move_native.cat`;
pasangan berbahaya (mutasi owner selagi closure hidup,
return/simpan/forward escape, call sesudah mutasi loop)
tetap berkode di fixture frontend.

## Tangkapan mutasi bersarang

Probe basis: inner closure dibuat di dalam outer `move`
closure dan memutasi tangkapan plain outer lolos check
tetapi ditolak admission bernama staged. Semantik yang
dipakai: inner menyalin nilai slot environment outer saat
inner dibuat; mutasi inner persisten antar-call inner,
slot outer mempertahankan nilainya untuk call outer
berikutnya (`11, 12`; inner dua call `2, 3, 1` lalu
`3, 4, 2`). Tangkapan owned bersarang tetap `CAT0201`,
mutasi tangkapan pinjam tetap `CAT0114`. Exact
debug+release di `revise_closure_nested_mutated_native.cat`.

## Field-disjoint dari persamaan return

Probe basis: `s.view()` yang mengembalikan
`self.values.span()` (langsung maupun lewat bound
`Viewer`) mengunci seluruh `s`, jadi `s.name = ...` selagi
carrier hidup ditolak `CAT0202`. Persamaan sumber return
kini membawa path field per parameter sumber, terkomposisi
lewat forwarding/generik/operator dan distempel ke
provenance MIR, jadi mutasi field disjoint dan argumen
non-sumber sah exact debug+release
(`revise_borrow_field_disjoint_native.cat`), sedangkan
push/assign field yang dipinjam dan move owner tetap
`CAT0202`/`CAT0201`. Sumber tanpa bukti path tetap
whole-root konservatif.

## Reinisialisasi pick

External audit finding terverifikasi: ekstraksi
`Maybe[Wrap[Pool]]` dengan tulis-kembali di kasus `Some`
dan kasus `None` tanpa payload menghasilkan nilai exact,
tetapi membaca holder sesudah pick ditolak `CAT0201`
possibly moved. Akarnya analisis moved menandai scrutinee
moved untuk semua kasus. Kasus varian tanpa payload owned
kini tidak mengonsumsi scrutinee di frontend maupun
dataflow move MIR (per-kasus), jadi holder yang semua
kasusnya mengisi ulang atau tidak memindahkan sah dibaca
lagi exact debug+release (`revise_pick_reinit_native.cat`,
termasuk WrapWrap dan pick ekspresi). Tanpa tulis-kembali,
tulis-kembali kondisional, dan baca holder di dalam kasus
mengonsumsi tetap `CAT0201`.

## Residual jujur

Provenance `fn` lintas frame yang sesungguhnya (return
closure carrier parameter yang sah dengan guard caller)
belum dirancang; escape frame ditolak `CAT0202`. Capture
generik `T`/view-shape yang ejaan tipenya tidak menamai
carrier belum terbukti tertutup untuk forward ke helper
penyimpan. Tangkapan `move` di field tuple tetap R.
