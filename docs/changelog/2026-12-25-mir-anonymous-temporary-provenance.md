# Provenance temporary anonim MIR: root slot temporary — 25 Des 2026

Slice di atas `1d6a88a` (bare-case elemen literal koleksi, di
atas head PR #129): residual untracked MIR terakhir yang
disebut STATUS/ARCHITECTURE — proyeksi temporary anonim dan
scan item atas literal/temporary tanpa root bernama.

## Probe sebelum (binary `1d6a88a`)

- Fixture gabungan bentuk sah (scan atas `make_values()`,
  `vec[...]` literal, `"hello"` literal, `make_holder().values`,
  pick `make_box().view().get(0..2)` Some(slice), scan
  `ident_holder(ref holder).values` dengan mutasi field
  disjoint): `check` lolos, `mir-check` definite=0 tetapi
  `scan-borrows=0 untracked-borrow-bindings=1 tracked-borrows=6`.
  Payload pick atas scrutinee temporary adalah untracked-nya;
  kelima scan tidak terhitung borrow sama sekali.
- Item scan atas temporary sebenarnya terhitung tracked,
  tetapi root-nya dirinya sendiri (tidak ada event kreasi
  borrow scan bila iterable tanpa binding key/root key, jadi
  item jatuh ke jalur "borrow parameter"): assign item ke
  binding luar tidak terlihat gerbang MIR sebagai escape
  (checker AST menolak bentuk sumbernya `CAT0200`, jadi ini
  lubang lapisan kedua, bukan lubang `check` hari ini).
- Sweep korpus repo (compiler/docs/spec/stdlib, 1.512 file
  `.cat`, 596 mencapai MIR): `untracked-borrow-bindings`
  total 7 — 6 dari fixture escape definite yang disengaja
  (maybe-escape 2, imported-escape 2+2 terhitung dua pintu)
  dan 1 dari fixture transient sah (payload pick di atas).
  `scan-borrows` total 149, borrow terlacak 1.383.
- Pasangan berbahaya sebelum: `saved = Some(make().view())`
  `CAT0202` di `check` (gerbang MIR), mutasi
  `holder.values.push(..)` di dalam scan
  `ident_holder(ref holder).values` `CAT0202` di `check`,
  assign item/slice temporary ke binding luar `CAT0200`.

## Aturan

Satu identitas root baru di gerbang MIR, tanpa perubahan
sintaks/semantik bahasa: borrow yang sumbernya slot
temporary (`%tN`) tanpa root bernama ber-root slot itu
sendiri, `$anon:%tN` (unik per fungsi).

- Scan atas iterable yang meminjam owner-nya selalu membuat
  event borrow item dan terhitung `scan-borrows`, termasuk
  literal/temporary/proyeksi temporary. Root bernama + path
  yang di-stamp nilai iterable (proyeksi hasil call `ref`,
  `ident_holder(ref holder).values` -> `holder.values`) tidak
  lagi ditimpa path kosong root-ident; mutasi field disjoint
  tetap sah, mutasi owner yang di-scan tetap konflik.
- Payload pick/try atas scrutinee temporary, proyeksi
  temporary (`make().values`, `make().text.as_str()`), dan
  carrier yang mengadopsi borrow temporary (`Some(make()
  .view())`) ber-root slot temporary pemiliknya, mengikuti
  rantai stamp provenance yang sudah ada. Terlacak, bukan
  untracked.
- Konflik atas root slot sama seperti root bernama:
  drop/move/mutasi slot atau borrow `ref mut` kedua atas
  slot yang sama selagi borrow hidup adalah definite, dengan
  pesan "a temporary value" (nama slot tidak bocor ke
  diagnostik). Drop borrowed-owner yang terjadwal sebelahan
  dengan kreasi borrow-nya (header scan atas view temporary)
  bukan destroy borrow baru itu.
- Root slot bukan owner bernama yang bisa dipertahankan:
  menyimpan borrow-nya melampaui statement/konstruk
  pembuatnya tetap `temporary-borrow-escape` definite —
  binding/rebind/return, assign item scan atau payload pick
  ke binding luar. Pasangan berbahaya tidak berubah:
  maybe-escape tetap `CAT0202` di `check`, mutasi owner
  scan-proyeksi tetap `CAT0202` di `check`.
- Yang tidak bisa diikuti tetap jujur untracked: hasil call
  borrow tanpa stamp sumber tidak ber-root slot. Rebind
  carrier dari nilai tak dikenal yang terbaca dari slot
  temporary tidak membersihkan root sebelumnya (root slot
  ter-union konservatif di dataflow provenance), jadi
  presisi rebind tidak melemah.

Implementasi: kreasi borrow scan tanpa syarat root key di
`mir_uses.cpp`; root `$anon:%tN` di resolusi provenance,
snapshot flow, dan scan konflik `mir_borrow_check.cpp`.
Tanpa perubahan parser/sema/ownership AST/HIR/LIR/backend.

## Bukti

- Unit MIR `testAnonymousTemporaryProvenance` (TDD: 5 FAIL
  sebelum fix — scan-borrows tak terhitung, assign item scan
  ke luar lolos gerbang, untracked payload pick dan carrier
  Maybe): scan temporary sah bersih + terhitung, assign item
  ke luar definite escape, payload pick scoped bersih +
  terlacak, `Some(make().view())` definite escape + terlacak.
- Fixture `mir-anonymous-temporary-provenance.cat` dipin di
  `run_mir_check_tests.sh`: sebelum `scan-borrows=0
  untracked-borrow-bindings=1`, sesudah `scan-borrows=5
  untracked-borrow-bindings=0` definite=0; pasangan
  berbahaya `mir-scan-projection-mutate.cat` tetap
  `CAT0202` di `check`, maybe-escape tetap `CAT0202`.
- Sweep korpus sesudah (596 file yang sama mencapai MIR,
  dua fixture baru dikecualikan dari total): untracked
  7 -> 0, `scan-borrows` 149 -> 169, borrow terlacak
  1.383 -> 1.404, definite tetap 25 dengan himpunan file
  yang identik (semua fixture bad/escape yang disengaja) —
  tidak ada false-reject baru di korpus. Dengan fixture
  baru: 597 file, untracked 0, scan 174, terlacak 1.412.
- Gate: build produk clang SDK LLVM 23.1.3 rc 0, 0 warning
  compiler (ninja portabel + `libzstd.a` dari
  `~/workspace/tools/zstd-dev/root`, drift VM yang sama
  seperti slice bare-case); unit MIR
  `claw-mir-analysis-tests` lolos; `run_mir_check_tests.sh`
  lolos; frontend 1.180 counted cases (tetap); ctest produk
  15/15; doc tests lolos, appendix 191 entri
  (121N/6C/62R/2?, tanpa entri baru).

## Residual

Sumber borrow tanpa stamp provenance sama sekali (hasil call
yang sumbernya tidak dibuktikan body dan tidak masuk
may-set kandidat) tetap dihitung untracked dan konservatif;
itu bukan bentuk temporary anonim — slot-nya tidak bernama
sebagai owner. Presisi provenance closure per-literal tetap
may-set konservatif. `claw check` menjalankan gerbang MIR
(MS-06), jadi escape temporary dan konflik hasil call
closure tertolak di `check`, bukan hanya build.
