# Taksonomi diagnostik CAT01xx — 24 Des 2026

Keputusan desain teratifikasi 24 Des 2026: taksonomi diagnostik keluarga `CAT01xx`
menggantikan ember semantik umum, mengikuti peta usulan audit
diagnostik 23 Des (`2026-12-23-diagnostic-span-help-quality.md`).
Semantik terima/tolak program tidak berubah; pesan, help tutor, dan
span tidak berubah. Yang berubah hanya kode yang dicetak.

## Peta kode

`CAT0101`–`CAT0110` persis peta audit: `0101` mismatch tipe, `0102`
nama tak dikenal, `0103` field/method/member tak dikenal, `0104`
arity/bentuk call, `0105` duplikat deklarasi, `0106` must-use,
`0107` literal di luar rentang/bentuk, `0108` pick/pattern, `0109`
contract/bound, `0110` visibilitas/share.

Usulan audit menyisakan "semantik lain" di ember lama; karena ember
itu pensiun total, sisa itu dilengkapi konsisten dalam keluarga
yang sama: `0111` bentuk deklarasi/tipe tak sah (casing nama,
signature `main`, bentuk static, bentuk argumen tipe, siklus
layout), `0112` konteks statement/kontrol tak sah (`stop`/`skip`
di luar loop, bentuk `try`, assignment ke immutable/target tak sah,
bentuk scan), `0113` bentuk staged/tak didukung bernama
(`String.from`, `Queue`, elemen `Float128`), `0114` aturan
view/scope/temporary-owner (view borrowed lolos dari owner/scope,
payload borrowed di storage owned, return `ref mut`, escape
capture closure, `take()` static Pool), `0115` batas raw/foreign
(nilai/tipe raw di luar `raw { }`, `raw CStr` di luar signature
`foreign c`, nilai opaque external dipakai sebagai nilai Cat
biasa), `0116` nama dipakai sebagai jenis yang salah (tipe/
contract/modul/fungsi sebagai nilai, method dibaca lewat nama
tipe, konstruksi varian berkualifikasi), `0117` kegagalan
inferensi tipe, `0118` pemakaian `@deprecated` (warning), `0119`
residual defensif untuk diagnostik semantik yang mencapai
formatter tanpa kode eksplisit — nol site pelaporan memakainya,
mencapainya adalah bug compiler.

Aturan batas agar kategori tidak tumpang tindih: aturan utama yang
menentukan kode, bukan kata di help tutor (method builtin tak
dikenal yang help-nya menyebut pengganti staged tetap `0103`);
varian tak dikenal di posisi ekspresi `0103`, di pattern pick
`0108`; nama contract telanjang sebagai nilai `0116`, contract tak
terimplementasi `0109`; konflik borrow dari dataflow ownership
tetap `CAT02xx`, aturan view/scope di sema `0114`; mismatch tipe
argumen `0101`, arity `0104`. Kode lain tidak berubah
(`CAT0000`–`CAT0008`, `CAT02xx`, `CAT0301`, `CAT0303`).

## Mekanisme

Sesuai usulan audit, kode adalah field eksplisit `Diagnostic::code`
yang dipilih site pelaporan, bukan substring pesan:
`SemanticAnalyzer::reportError`/`reportWarning` mewajibkan kode
(tanpa default, jadi site baru tidak bisa diam-diam jatuh ke ember
generik) dan 13 konstruksi diagnostik di `types_catalog.cpp`
membawa kodenya masing-masing — total 486 site semantik berkode
eksplisit. Formatter mengutamakan kode eksplisit; pemetaan per
stage tetap untuk keluarga stage (lexer/parse/module/entry/doc/
dead-code). Ember lama tidak lagi dikeluarkan untuk kesalahan user
mana pun; sisa sebutannya hanya di changelog historis dan catatan
pensiun di peta kanonik.

Peta kanonik baru
[`docs/compiler/diagnostic-codes.md`](../compiler/diagnostic-codes.md)
(tertambat dari indeks docs) mendaftar semua keluarga + kategori
`CAT01xx` + aturan batas. Guard mekanis baru
`compiler/claw_tests/docs/check_diagnostic_codes.py` (doc tests)
gagal bila kode di `compiler/` tak terdokumentasi, kategori
`CAT0101`–`CAT0119` terdokumentasi tapi tak pernah dikeluarkan,
atau ember lama muncul lagi di `compiler/`. Inventaris frontend
(kolom kode per baris kini `CAT01xx` bila baris mencakup beberapa
kategori, bagian diagnostik ditulis ulang, hitungan kode 31),
lampiran sintaks (kode per konteks + delta 24 Des), STATUS,
builtin-methods, SPEC, PRD, FEATURE-STATUS, dan invariant
keamanan memori diperbarui ke kode barunya per konteks.

Ekspektasi tes yang mengunci ember lama diperbarui per kategori
dan diprobe ke binary: bare-name `CAT0116` (member tak dikenal
`CAT0103`), return `ref mut` dan escape temporary-borrow MIR
`CAT0114`, warning implicit-return `CAT0106`, deprecated
`CAT0118`, mismatch diagnostik-quality `CAT0101`, kasus float
literal `CAT0107` vs mismatch `CAT0101`, dan matriks inline-value
per kasus (`CAT0101`/`CAT0104`/`CAT0112`).

## Verifikasi

Gate lokal (SDK LLVM 23.1.3, clang++ SDK; ninja portabel 1.12.1):
build produk dan no-LLVM bersih 0 warning compiler, ctest produk
dan no-LLVM, frontend counted cases, mir-check, inline-value, dan
doc tests — angka persis di laporan slice. Probe satu kasus per
kategori `CAT0101`–`CAT0118` ke binary `check` cocok dengan peta
di atas; grep ember lama di `compiler/` dan fixture aktif nol.
