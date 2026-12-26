# Span[fn] meminjam owner-nya: provenance fn-payload carrier — 25 Des 2026

Residual yang dicatat slice provenance transfer Fn
(`2026-12-25-mir-fn-transfer-provenance.md`) ditutup:
`Span[fn(..)]` atas `Vec[fn(..)]` yang di-push selagi span
hidup lolos `claw check`, sedangkan span `Vec[Int32]`
ditolak `CAT0202`.

## Akar

Dua lapis mencampur provenance closure dengan provenance
view:

- Frontend (`borrowCandidateSet`): carrier yang mengandung
  `fn` di payload-nya (`Span[fn]`, `Maybe[Span[fn]]`,
  `ref Vec[fn]`, `ref fn`) mengambil provenance closure —
  himpunan capture — sebagai himpunan kandidat owner-nya.
  Elemen closure non-capturing membuktikan himpunan kosong,
  jadi binding span tidak meng-acquire token owner mana pun
  dan push/pop/rebind/move owner di bawah span hidup lolos.
  Derivasi yang sama kosongnya: receiver builtin
  `fs.span()`/`entries.get(...)`, proyeksi field/index
  kontainer fn non-capturing, `ref fs`/`ref f` eksplisit
  (yang terakhir hanya mengguard capture, bukan slotnya),
  merge dua owner, span hasil helper `ref Vec[fn]`, alias,
  rebind, argumen `Span[fn]` berdampingan argumen
  `ref mut` owner yang sama, dan closure yang men-capture
  span-nya. `Arena.get`/`try_get`, span field
  `holder.fs`, generic identity, dan scan sudah tertolak
  sebelum irisan ini (state owner-nya tidak kosong atau
  jalur token langsung) dan sekarang dipin fixture.
- Gerbang MIR (forward provenance): event provenance dari
  receiver `fs` mengikuti state fn-carrier owner yang
  root-nya hanya set capture kosong/static, jadi span
  tidak me-root ke place owner dan konflik mutasi tidak
  definite, walau koleksi provenance flow-insensitive
  sudah menamai `fs`.

## Perbaikan

- Frontend: carrier berpayload `fn` mengguard token
  lexical/place owner-nya di samping token capture yang
  ditandai padanya. Proyeksi member/index dan `ref`
  eksplisit menambahkan token place saat himpunan
  capture-nya kosong terbukti (borrow eksplisit selalu
  mengguard place targetnya di samping capture). Sumber
  terbukti call/operator menambahkan token place
  storage-owner (Vec/Array/Map/Set/Queue/Arena/Pool atau
  shape) saat himpunan sumbernya kosong terbukti.
  Provenance closure murni tidak berubah: alias closure
  non-capturing tetap tidak me-root ke slot sumbernya,
  jadi rebind slot di bawah hasil turunan yang sah tetap
  legal, dan `Span[fn]` sah tetap usable penuh — owner
  dimutasi sesudah pemakaian terakhir view (rilis
  last-use dataflow yang sama).
- MIR: event operand menandai source place storage-owner
  atau `ref` eksplisit (`ownerPlace`); `resolveSource`
  menambahkan root place itu di samping root capture
  state sumbernya, termasuk owner temporary. Source `fn`
  polos bukan owner place, jadi set proven-no-env-nya
  tetap tanpa root.

## Bukti

- Probe sebelum (binary dari tree identik basis
  `01a75566`): 19 program berbahaya lolos `check`
  (direct/try_span/merge/helper/alias/rebind/pop/
  move-capture skalar/vec-kosong/argumen ref-mut/array
  assign/nested `Span[Vec[fn]]`/`ref Vec[fn]`/`ref fn`
  rebind/closure-capture/move owner/Map.get insert; varian
  adversarial borrow F1: replace, helper `ref mut`, scan
  atas binding span, push tangkapan skalar/variabel fn/
  closure ber-env sesudah elemen polos),
  pasangan `Span[Int32]` ditolak `CAT0202`, pasangan sah
  lolos; `mir-check` program direct definite 0. Repro
  adversarial `repro_span_fn_uaf.cat` (span ranged, push
  10000, reuse buffer) dibangun debug dan release dari
  binary basis yang sama dan keduanya segfault rc=139
  tanpa stdout sebelum perbaikan; sesudah perbaikan
  `check`/`build` menolaknya `CAT0202` sehingga program
  tidak pernah jalan.
- Fixture frontend baru: 24 `revise_bad_*fn*` ditolak di
  `check` (22 memin `error[CAT0202]`, move owner dan
  rebind slot closure memin pesan still-borrowed) plus
  pasangan sah exact `revise_span_fn_borrow` (26 baris
  stdout, terdaftar native debug+release).
- Closure yang borrow-capture `Span[fn]` sah dan dipanggil
  lokal kini jalan native exact (sebelumnya check lolos,
  admission menolak staged): admission mengizinkan borrow
  capture `Span` top-level — fat pointer disalin read-only,
  guard frontend menahan mutasi owner, non-escape
  dibuktikan admission. `move` capture Span dan borrowed
  storage bersarang tetap staged bernama.
- Unit MIR `testCarrierProvenance`: kasus `Span[fn]` atas
  owner `Vec[fn]` berstate static/kosong — mutasi owner
  selagi span hidup definite, sesudah pemakaian terakhir
  bersih.
- Gate: build produk LLVM SDK 23.1.3 (clang SDK) rc=0,
  0 `warning:`; frontend suite 1314 counted cases pass;
  exact manual pasangan sah 26 baris stdout debug dan
  release, rc=0, stderr kosong; unit MIR pass. ctest
  relevan: mir-analysis, syntax-form-inventory,
  frontend-inventory-audit, diagnostic-quality pass;
  native-direct-integration timeout 240 dtk di ctest di
  bawah kontensi CPU pekerjaan paralel, lalu runner yang sama
  dijalankan langsung tanpa timeout ctest: rc=0, 904
  invokasi tercatat, `span-fn-borrow` exact debug+release
  di dalamnya.

Residual jujur: guard view yang di-borrow-capture closure
masih leksikal sampai akhir scope — push owner sesudah
panggilan closure terakhir di scope yang sama masih
ditolak konservatif (fixture memakai blok dalam, push
sesudah blok, exact); ini false-reject lama capture,
bukan celah soundness. Source MIR berupa place shape langsung
(bukan field storage-nya) masih mengandalkan frontend
untuk root owner-nya, karena ejaan tipe MIR tidak
membedakan shape dari choice; jalur field storage
(`holder.fs`) tertutup di kedua lapis. Ini bukti test
pada korpus fixture/probe, bukan bukti formal mekanis;
teorema invariant tetap bersyarat seperti tertulis di
`docs/design/memory-safety-invariants.md`.
