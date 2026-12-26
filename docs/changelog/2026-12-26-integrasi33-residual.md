# Integrasi33 residual: last-use kontainer closure, guard legacy, symlink jujur, audit P3 — 26 Des 2026

Integration batch 33 residual slice di atas basis `7c05a054`
(batch integrasi 32 union). Tiga residual diprobe satu per satu
dan diperbaiki di akarnya tanpa keputusan desain baru;
keputusan tertunda tidak disentuh.

## Closure tersimpan kontainer: guard berakhir di last-use

Closure `move` tangkapan carrier yang disimpan ke
kontainer sesudah binding kontainer ada — `push`,
assignment field/index, nested `bag.fs.push`, helper
store-effect, metode `self`, `Arena`/`Pool` `alloc` —
kini menjaga sumbernya tepat selagi kontainer masih
mungkin dipanggil. Mutasi sumber sesudah call terakhir
sah tanpa drop/rebind kontainer, termasuk mutasi di
dalam cabang sesudah call terakhir dan sesudah loop;
bentuk berbahaya (mutasi lalu call lagi, mutasi di
cabang lalu call sesudah join, pindah ke kontainer luar,
ekstraksi/return lalu call, simpan lewat alias
`ref mut Vec[fn]` atau `Span[fn]` writable) tetap
`CAT0202`, tangkapan pinjam tetap `CAT0114`.

Akarnya empat: walker last-use menandai receiver/argumen
store lokal sebagai escaping padahal adopsi token sudah
ada (kini hanya root lokal owned non-view yang
non-escaping; alias/parameter/static tetap escaping),
tail cabang `if`/`pick` melewatkan pelepasan borrow
mati, candidate token view `ref mut Vec[fn]` menaikkan
owner tangkapan menjadi eksklusif, dan konflik
intra-call MIR menganggap `BorrowMut` kontainer
eksklusif atas semua root padahal eksklusivitas hanya
atas tempat kontainer. `Id[fn]` adalah indeks plain,
bukan closure: argumennya ke `try_get` tidak
memforward nilai turunan di analisis escape MIR.

Bukti: `revise_closure_container_last_use_native.cat`
exact debug+release; negatif
`revise_bad_closure_container_*.cat` delapan bentuk
`CAT0202` di suite frontend.

## Audit P3: `Vec[fn() -> ref Pool]` sah, downgrade return

Deklarasi kosong `Vec[fn() -> ref Pool]` lolos check
hanya dengan dead-code karena memang sah: elemen Vec
adalah fat pointer owned dan return signature
diserahkan saat call, bukan storage tersimpan. Klaim
appendix/changelog lama yang menyebutnya `CAT0114`
mencampur `Vec[ref Pool]` (payload borrowed view, tetap
`CAT0114`) dengan `Vec[fn() -> ref Pool]`; keduanya
dikoreksi. Push grabber `fn() -> ref mut Pool` ke
`Vec[fn() -> ref Pool]` yang dulu `CAT0101` kini sah:
nilai `fn` boleh melemahkan return `ref mut` → `ref`,
parameter dan kontainer `fn` tetap invariant, upgrade
`ref` → `ref mut` tetap `CAT0101`, admission backend
menerima downgrade yang sama sehingga check/build
paritas. Claim sequential panic tidak berubah:
memanggil grabber tersimpan kedua kali tetap panic
runtime pada claim kedua.

Bukti: `revise_fn_return_downgrade_native.cat` exact
debug+release; negatif `revise_bad_vec_ref_pool_payload`
(`CAT0114`), `revise_bad_fn_return_upgrade` dan
`revise_bad_vec_fn_container_invariant` (`CAT0101`).

## Guard implisit legacy diperkuat sejauh anti-clobber

Bukti legacy di path implisit kini struktural: simbol
hanya dari `.symtab`, FILE `claw` lokal `SHN_ABS`, `main`
global FUNC berukuran di `.text`/`.text.*` allocatable
executable, header ELF64 x86_64 waras, dan bukti runtime
(simbol `claw.runtime.*`, atau bentuk release
terinternalisasi: `.comment` LLD + `_start` entry +
PT_INTERP + PT_LOAD executable menutupi entry). ELF
asing yang hanya meniru FILE+`main`, atau artefak asli
yang nama runtime/LLD-nya dilucuti, ditolak
byte-identical. Ini tetap anti-clobber, bukan tanda
tangan: pemalsuan marker `.claw.artifact` persis di
luar cakupan dan dinyatakan begitu di docs.

## Windows symlink dinyatakan jujur

Help `build`/`run`/`init`/`clean`/`fmt`, README, dan
CLI/BUILDING menyatakan penanganan symlink terbukti
POSIX/GNU/Linux dan belum live-proven di Windows; test
symlink di-skip eksplisit di Windows/MSYS/Cygwin. Tidak
ada klaim perilaku Windows. TOCTOU adjacent tetap
dugaan, tidak diperluas tanpa bukti.
