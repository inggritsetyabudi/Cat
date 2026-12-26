# Provenance fn implisit dari parameter sumber — 26 Des 2026

Irisan batch integrasi 32 provenance di atas basis `0663d229`.
Keputusan desain teratifikasi: "Provenance fn implisit dari parameter
sumber, tanpa sintaks baru, compiler yang melacak."

## Aturan

Closure `move` yang menangkap carrier parameter (`Span`,
`Str`, `ref T`, `ref mut T` baca-saja) sah di-return atau
disimpan lintas frame — langsung, lewat helper penyimpan,
di dalam kontainer/field/`Maybe`, atau lewat `share`
lintas modul — selama compiler membuktikan sumbernya
parameter. Pemanggil tidak boleh mutasi, move, drop, atau
reassign sumber selagi closure hidup (`CAT0202` bertutor,
tanpa istilah lifetime). Banyak sumber dan cabang adalah
union may-set: semua sumber terjaga. Provenance yang
tersembunyi di kontainer, field, dan generik tetap
terlacak; instansiasi generik konkret yang tidak dapat
membawa provenance (plain/owned) tidak terjaga semu.
Store ke static/global ditolak. `share` menurunkan
provenance deterministik dari parameter, sehingga
`check`/`validate`/`build` debug dan release paritas.
Sumber lokal, rekursi, atau cabang ambigu yang tidak
terbukti parameter ditolak `CAT0202` dengan tutor
menangkap nilai owning-nya. Closure tangkapan pinjam
tetap tidak pernah menyeberang frame. Nol alokasi atau
salinan diam-diam, nol lifetime di permukaan.

## Akar desain

Persamaan sumber return yang sudah ada diperluas ke nilai
`fn`: ringkasan tiap fungsi mencatat parameter mana yang
mungkin dipinjam closure hasil, dan persamaan efek store
mencatat parameter tempat mana yang menerima closure dari
parameter sumber mana. Keduanya dievaluasi fixpoint dan
dispesialisasi per instansiasi (termasuk dispatch kontrak
dan `share` lintas modul lewat ringkasan workspace).
Ownership mengadopsi token guard sumber ke binding/tempat
tujuan, MIR men-stamp provenance yang sama sebagai gerbang
kedua, dan admission menerima bentuk exact-nya.

Audit P2-1: tangkapan `ref mut String` berpointee owned
dengan `len()` baca-saja kini exact debug+release, bukan
lolos check lalu ditolak build sebagai mutated-through-
method.

Klaim escape static diperiksa: `Vec[ref Pool]`
tetap ditolak `CAT0114` (payload borrowed view;
`Vec[fn() -> ref Pool]` sah, dikoreksi audit P3
integrasi33 — return signature bukan storage),
`Maybe[fn]` terjaga provenance sumbernya, dan store
static closure parameter `CAT0202`; tidak ada lubang.

## Bukti

Fixture frontend `revise_closure_provenance_implicit.cat`
(return/store/union/holder/`ref mut` baca-saja exact,
sumber berubah sesudah pemakaian terakhir) dan negatif
`revise_bad_closure_provenance_*.cat` (mutasi, move, drop
scope, static store, sumber lokal, kontainer tersembunyi,
cabang ambigu — semua `CAT0202`). Native
`revise_closure_provenance_native.cat` dan workspace
`share` `revise_closure_provenance_workspace/` exact
debug+release.
