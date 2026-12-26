# Pick atas scrutinee borrowed mengikat payload owned sebagai `ref payload` (25 Des 2026)

Irisan eqchoice batch integrasi 28. Akar: `pick` atas `ref Key` menolak
binding payload owned secara blanket (`CAT0201: Cannot pick an
owned payload out of a borrowed ...`), termasuk wildcard dan
binding copy saja di varian yang sama. Akibatnya `implements
Equal` manual untuk choice berpayload `String` tidak bisa ditulis
sama sekali, jadi kunci `Set`/`Map` choice berpayload owned
mustahil walau Hash/Equal manual adalah bentuk yang diratifikasi
(derive choice tetap staged bernama).

Semantik, tanpa sintaks baru: binding payload dalam `pick` atas
scrutinee borrowed (`ref`/`ref mut`) mengikuti borrow scrutinee,
persis seperti item `scan` mengikat `ref T` dan `Map.get`
mengembalikan `Maybe[ref V]`.

- Payload yang mengandung owned (predikat satu rumah di sema,
  `pickTypeContainsOwned`) mengikat sebagai `ref payload`
  read-only — juga di bawah scrutinee `ref mut`. Membaca,
  method `ref`, `as_str()`, `hash()`, `clone()` eksplisit sah;
  move ke binding owned, return owned, simpan ke kontainer/field
  owned, mutasi lewat binding, dan lend `ref mut` ditolak aturan
  `ref` biasa bertutor.
- Payload plain tetap copy (`Int32`); payload yang sudah borrow
  (`Str`, `Span`, `Maybe[ref T]`, `Result[ref T, ArenaError]`)
  mempertahankan tipenya.
- Wildcard atas scrutinee borrowed tidak men-drop apa pun;
  exhaustiveness/unreachable tidak berubah.
- Owner diguard selama binding hidup: mutasi owner, termasuk
  menulis lewat scrutinee `ref mut` itu sendiri, konflik di
  `check`. Sesudah pick owner utuh dan bisa dimutasi lagi.
- `pick` atas owned tetap move/consume seperti sebelumnya.
- `try` atas borrowed berpayload owned tetap ditolak bernama
  (di luar scope irisan ini): `try` memindahkan payload ke binding
  owned, bentuknya beda dari binding pola.

Implementasi: tipe binding satu sumber di sema
(`borrowedPickBindingType`) dipakai ownership (drop/guard) dan
MIR (place kind + stamp `bindingBorrowed` per case, diteruskan
LIR); backend mengekstrak payload dari alamat slot owner asli
untuk scrutinee borrowed — binding adalah alamat slot, bukan
salinan dangkal yang berbagi alokasi — dan membaca tag dari
alamat owner (scrutinee hasil call `ref Choice` adalah pointer
SSA). Decision tree bersarang meneruskan borrow per kolom.

Bukti: fixture native `revise_pick_ref_owned_payload_native.cat`
exact debug+release (Hash/Equal manual kunci choice `String`,
Set/Map, blocker `alpha(Int32, String)` copy+wildcard, nested,
pick-expression, proyeksi, `ref` hasil call, generik `ref T`,
payload shape/Vec/Array, deferred `ref String`, closure capture
owner); tiga fixture frontend lama yang mengunci penolakan kini
pass dengan nama baru; fixture negatif move/return/store/mutasi
binding/mutasi owner/escape/exhaustiveness ditolak bertutor.

Slice gate (basis `01a75566`, gate penuh di integrasi): build
produk Release LLVM SDK 23.1.3 `claw` rc=0, 0 warning compiler
(satu-satunya baris warning di log adalah ninja build-log version
sesudah restart runtime mengganti ninja/clang++ symlink; compiler
host clang++ 23.1.8); frontend counted
`[frontend/pass] 1298 counted cases`; fixture native
`pick-ref-owned-payload-native` exact debug+release, dan 53
fixture native relevan (pick/choice/try/borrow/scan/Set/Map/
Hash/Equal) exact debug+release. Probe adversarial di luar
fixture: mutasi/move owner di dalam pick atas proyeksi, hasil
call `ref`, nested whole-payload, dan carrier may-set semuanya
konflik di `check`; deferred `ref String` dari binding memblokir
penggantian owner sebelum pemakaian terakhir; closure `move`
capture binding dan escape binding dari owner lokal ditolak;
`Box[ref Key]`/`Box[Str]` tetap tidak bisa menyimpan borrow;
pick owned tetap move (pemakaian kedua use-after-move).

Residual: `try` borrowed owned tetap ditolak bernama; derive
Hash/Equal choice tetap staged bernama; capture closure atas
binding `ref payload` mengikuti batas admission lama yang sama
untuk semua capture `ref String` (staged bernama di backend,
bukan regresi irisan ini — capture owner-nya yang jalan native);
perbandingan `==` langsung atas binding `ref String` ditolak
seperti `ref` biasa, bandingkan `as_str()`.
