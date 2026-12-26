# Crash checker: assignment agregat owned dari ekspresi `if`/`pick` — 24 Des 2026

Probe paritas check/build (irisan E, di atas `81ed9e9`) menemukan
crash compiler pada kode sah: meng-assign ulang agregat owned
dari ekspresi `if` melempar `std::bad_alloc` /
`basic_string::_M_create` di `claw check` dan `claw build`
sekaligus, misalnya:

```cat
var part: Maybe[Int32] = None
part = if flag {
    Some(5)
} else {
    None
}
```

Bentuk yang sama crash untuk `Result`, `Vec[String]`, dan
`Maybe[Str]` dari owner bernama; bentuk binding
(`val part = if ...`), assignment skalar/`String`/shape, dan
assignment `Some(5)` langsung tidak crash. Bentuk berbahaya
pasangannya (`part = if flag { Some(make().view()) } else {
None }`) ikut crash sebelum sempat ditolak `CAT0202`.

## Sebab

Jalur assignment di ownership checker
(`ownership_statements.cpp`) mencari target di `varStates`
sebelum memeriksa nilai assignment, lalu membaca target lewat
iterator itu sesudahnya. Memeriksa ekspresi `if`/`pick`
mengganti `varStates` secara keseluruhan (merge state cabang
dengan assignment map), sehingga iterator lama dangling dan
pembacaan `state.type` membaca memori bebas.

## Perbaikan

Target dicari ulang di map hasil merge sesudah nilai
diperiksa (satu `find` tambahan, tanpa perubahan semantik:
state yang dipakai adalah state dataflow sesudah ekspresi,
persis yang jalur lain sudah pakai). Audit pola yang sama di
ownership: pencarian lain yang melintasi `checkExpr` sudah
mencari sesudahnya atau menyalin state; `acquire`/`release`
token memakai `find` tanpa insert, jadi tidak ada rehash yang
menginvalidasi referensi `state` di jalur ini.

## Bukti

Fixture baru `revise_assign_if_expr_owned_native.cat`
(Maybe/Result/Vec[String] di-assign dari `if`, Maybe dari
`pick`, kedua cabang): terdaftar sebagai check-pass di suite
frontend dan build/run exact di suite native
(`5 0 5 6 hello 1 x 2 8 0`, debug dan release sama).
Pasangan berbahaya temporary-carrier lewat `if` kini ditolak
`CAT0202` di check dan build, bukan crash.

Residual probe yang sama, tidak diubah di irisan ini:
merge carrier satu sisi (`Some(box.view())` vs `None` di
cabang `if`, binding maupun assignment) tetap ditolak
`CAT0202` "Cannot merge borrowed views from different branch
owners" — konsisten check/build, konservatif; dan keluarga
escape closure lewat parameter helper / store lokal tetap
check-lolos ditolak admission (slice lain).
