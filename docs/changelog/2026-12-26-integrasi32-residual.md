# Batch integrasi 32 residual: guard legacy, wording move-carrier, pick wildcard, claim static Vec[fn], audit P2/P3 — 26 Des 2026

Irisan residual batch integrasi 32 di atas batch integrasi 31 (`0663d229`),
termasuk residual audit eksternal independen batch integrasi 30 dan audit adversarial batch integrasi 32
(P2-2, P3-1..3), semua probe RED dulu lalu fix akar, tanpa
keputusan semantik baru dan tanpa menyentuh provenance `fn`
lintas frame.

## Guard implisit legacy diperkuat

Probe basis: ELF minimal tempaan (`.symtab` FILE `claw` +
`main` terdefinisi, tanpa struktur artefak) di jalur
implisit `.cat.o` dan output default ditimpa diam-diam;
satu file build-info legacy persis (mis. `compiler-version`
berisi tepat `0.3.0`) juga ditimpa.

Bukti legacy ELF kini menuntut struktur artefak asli:
FILE symbol lokal `claw`/`claw.runtime.ir` sebelum batas
lokal symtab, `main` global/weak FUNC berukuran nonzero di
dalam section PROGBITS allocatable executable dengan nilai
di dalam section itu, dan untuk executable entry point
nonzero plus tabel program header di dalam file. Artefak
asli pra-marker (marker dinolkan pada build nyata) tetap
rebuild exact. Build-info legacy hanya diterima sebagai
trio lengkap bentuk-persis yang ditulis structured build
bersama (termasuk trio setengah-termarker sisa upgrade
terputus, dan versi `x.y.z` lama); satu file legacy
sendirian ditolak byte-identical, file bermarker berdiri
sendiri. Ini tetap guard anti-clobber tak-sengaja, bukan
tanda tangan: format bermarker persis atau trio legacy
utuh yang ditempa sengaja di luar cakupan, dinyatakan di
CLI/BUILDING. Kontrak desain teratifikasi utuh: output eksplisit boleh
menimpa file biasa yang ditunjuk (symlink diikuti ke
target), tidak pernah source/input; symlink root eksplisit
init/fmt sah ke target asli dan dinyatakan di help.

## Wording diagnostik move-carrier jujur

Return/simpan closure `move` yang menangkap carrier
(`move || s[0]`) berbunyi "borrow-capture closure" dan
menutor menulis `move` padahal sudah `move`. Token guard
kini membawa metadata diagnostik asal tangkapan; teksnya:
"This closure escapes its owner: it holds a view of `a`
(a `move` capture copies the view, not the owner), ..."
dengan tutor menangkap owning value-nya sendiri. Kode
tetap `CAT0202` di semua jalur (return lokal, parameter,
simpan ke kontainer luar, sel `Map.get`/`get_mut`).

## Reinisialisasi pick bentuk wildcard

`pick holder { Some(s) { holder = Some(s) } _ { ... } }`
lalu baca holder ditolak `CAT0201`, padahal `_` tersisa
hanya `None`. Cabang wildcard kini mengonsumsi scrutinee
hanya bila varian yang belum tercakup cabang sebelumnya
membawa payload owned — sama di ownership frontend,
helper MIR, dan decision-tree lowering (case
`consumesScrutinee` akurat, drop wildcard sisa
payload-less dilewati). Wildcard yang masih bisa mengenai
payload owned tetap `CAT0201`. Exact debug+release di
`revise_pick_reinit_native.cat` (statement, ekspresi,
choice dua varian payload-less, holder absent yang diisi
di cabang wildcard).

## Claim static `Vec[fn() -> ref mut Pool]` exact

Probe basis: `var fs = vec[|| pool.take()]` lolos check,
build staged `Vec[fn]`; bentuk binding langsung, merge
if, dan return closure malah gagal verifikasi LLVM
internal (`ret ptr` vs struct Pool). Akarnya tiga lapis:
return `ref`/`ref mut` Pool (inline storage seperti
Array) kini membawa alamat owner di ABI named/closure/
thunk/call; elemen koleksi backend tidak lagi menolak
`ref` di dalam signature `fn` (signature bukan stored
storage, elemennya fat pointer owned); katalog tipe sema
menyamakan aturan itu sehingga anotasi
`Vec[fn() -> ref mut Pool[T, N]]` sama sahnya dengan
literal terinferensi. Exact debug+release di
`revise_static_vec_fn_ref_pool_native.cat` (Vec
teranotasi, binding langsung, merge, payload Maybe,
mutasi lewat handle mencapai storage static, claim
sekali per static). Dugaan Maybe[fn]/merge/closure-return
terbukti akar yang sama dan tertutup; Pool helper-loop
sudah exact di basis.

## Audit i32: P2-2 dead-code, P3-1 sanitasi, P3-2 perf, P3-3 rantai symlink

- P2-2: payload write-only lewat return generik
  `wrap[T](...) -> Maybe[ref mut T]` kena `CAT0301`
  unused pattern binding dan release menolak, padahal
  assignment lewat carrier adalah use-nya. Dead-code
  (AST-only) kini mengumpulkan nama callable berreturn
  `Maybe[ref mut ...]`/`Result[ref mut ...]`/`ref mut T`
  dari deklarasi semua unit (termasuk alias impor), bukan
  hanya member `get_mut`/`try_get_mut`. Exact
  debug+release di fixture `Map.get_mut`.
- P3-1: kutipan diagnostik menggemakan byte ESC/OSC8 dari
  komentar baris error dan byte surrogate mentah ke
  stderr. Sanitasi echo kini mengganti byte kontrol
  (selain tab), DEL, C1, overlong, surrogate, dan di atas
  U+10FFFF menjadi `?` satu byte (alignment caret utuh),
  di snippet, pesan, path, dan label.
- P3-2: check pick-reinit sekuensial kuadratik (400 pick
  ~1,15 dtk, 2000 >30 dtk di audit). Profil fase:
  analisis drop MIR ~563 ms dan move ~676 ms dari 400
  pick — state `unordered_map<string, uint8_t>` disalin
  per block per putaran fixpoint. Kedua analisis kini
  state padat: key di-intern ke id sekali, state satu
  byte per key. Terukur sesudahnya (user time): 100 pick
  0,011 dtk, 400 pick 0,076 dtk, 2000 pick 0,326 dtk.
- P3-3: rantai symlink eksplisit 46 hop ditolak sebagai
  "symlink loop" padahal batas 40 hop. Loop sejati dan
  rantai melebihi 40 hop kini dibedakan pesannya di
  output build dan init; rantai dangling dua tingkat
  tetap membuat target akhir (sudah tertutup batch integrasi 31,
  terverifikasi ulang).

## Clean home guard dan Windows symlink

Guard home `claw clean`: `HOME`/`USERPROFILE` adalah
environment pemanggil sendiri — guard kemudahan, bukan
batas keamanan terhadap pemanggil; nilai palsu hanya bisa
membuat clean menolak lebih banyak. Yang diperkuat: HOME
bogus/kosong tidak lagi mematikan guard, karena home
passwd uid asli di-union di POSIX. Dinyatakan di CLI.md.
Symlink output/init/fmt dinyatakan jujur di help dan
docs: terbukti POSIX (GNU/Linux), Windows belum
live-proven, tanpa klaim Windows.

## Slice gate

Build produk penuh 0 warning (LLVM SDK 23.1.3). Frontend
1444 kasus pass. CLI status, build UX, diagnostic-format
pass. CTest relevan hijau: `mir-analysis`, `driver-fs`,
`syntax-form-inventory`, `frontend-inventory-audit`,
`diagnostic-quality`, `native-object-api`,
`native-direct-integration`, `native-direct-lld-integration`,
`public-examples-default`, `composition-default`,
`native-whole-program-sanitizer`. Fixture baru exact
debug+release lewat native-direct-integration.

Residual jujur: guard legacy tetap bukan tanda tangan
(format persis utuh yang ditempa sengaja di luar
cakupan); Windows symlink output belum live; keputusan
tertunda penulis tidak disentuh (get_mut assignment,
CStr/link, Char, claw test, generic of, field view,
re-export, hash table, Show koleksi, JIT/PGO,
CAT0110/0103, hapus .cat.o, stack protector, alias
emit/build-native, argumen program/doc, zero-size
count-only menyusul tercatat).
