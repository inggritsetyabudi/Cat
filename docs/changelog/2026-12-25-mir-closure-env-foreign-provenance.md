# Provenance environment closure + batas foreign — 25 Des 2026

integration batch 27 slice (basis main `d291d89`, integration batch 26 #132).
Inventarisasi sumber MIR tanpa stamp dari closure call /
nilai bertipe fn dan carrier builtin/foreign: probe sah vs
berbahaya per bentuk, provenance eksak untuk literal yang
diketahui, may-set konservatif hanya untuk environment
receiver yang tidak dikenal. Tidak ada semantik permukaan
baru dan tidak ada semantik `CStr` yang dikarang; foreign
tetap batas jaminan eksplisit.

## Temuan utama: environment closure hilang dari provenance

Hasil call closure sudah di-stamp `borrowFromClosureInputs`,
tetapi provenance receiver tereduksi menjadi root capture/
statis sehingga slot/environment closure sendiri hilang, dan
drop/rebind binding carrier dikecualikan dari konflik.
False-accept basis (lolos `check`, MIR definite=0):

- `var f = move || text.as_str(); val part = f();
  f = || "static"; println(part)` — `part` menunjuk `text`
  di environment lama `f` yang sudah di-drop.
- Bentuk yang sama lewat merge `if` dua closure `move`,
  literal immediate yang hasilnya diikat, closure hasil
  `identity`/generik, copy parameter closure, hasil
  `Maybe[Span]` dari environment owned, capture campuran
  carrier+owned, dan payload choice `active(fn() -> Str)`
  yang di-copy lalu di-rebind.
- `return move || s[0]` dengan `s` Span atas Vec lokal:
  lolos `check` padahal closure yang dikembalikan memegang
  view ke lokal yang hancur (native menolak staged, `check`
  seharusnya menolak escape-nya).

Sebaliknya false-reject: capture `move` atas carrier tidak
memindahkan token borrow-nya, jadi token lexical `s` tetap
mengikat owner sesudah closure/container di-rebind ke
`pop`/`Default`/literal statis (`a.push` ditolak `CAT0202`
padahal closure lama sudah di-drop).

Yang sudah benar di basis dan dipertahankan: field closure
(`holder.f()` + ganti `holder`/`holder.f` ditolak, mutasi
field disjoint sah), Arena/Pool `get(id)()` + `reset`
ditolak, borrow-capture + mutasi owner ditolak, storage
`fn() -> Str` di Vec/Maybe/Map/Anchor/tuple ditolak sema
`CAT0114` (bentuk tidak terjangkau, provenance kontainer-
of-fn-carrier tidak dibangun).

## Perbaikan MIR

- Creation `Closure.create_move` dengan capture storage
  owned (String/Vec/shape/closure bersarang) mencatat root
  environment anonim; capture borrow/statis/plain/carrier
  saja membuktikan tidak ada environment owned
  (`provenNoEnv`). Capture campuran mencatat root carrier
  dan root environment.
- Hasil call closure ber-root place receiver di samping root
  capture + argumen borrow. Root place ditekan hanya bila
  creation receiver terbukti `provenNoEnv`, jadi hasil
  closure statis/borrow-capture tetap sah melewati rebind
  slot; receiver tak dikenal (parameter/copy, field/index,
  payload, hasil call) ber-root slotnya konservatif dengan
  presisi path field.
- Root environment berpindah ke place pengadopsi (binding
  Fn/Maybe[Fn]/Vec[Fn]/field/payload/agregat owned),
  return memindahkannya ke caller, dan adopsi ke carrier
  borrow adalah `temporary-borrow-escape` definite.
  Drop/define/move/mutasi place root konflik selagi hasil
  hidup walaupun place itu binding carrier.
- Lowering menunda drop temporary receiver closure ke
  konsumen hasil bila hasil membawa borrow, jadi transient
  `println((move || text.as_str())())` sah eksak; mengikat
  hasilnya tetap ditolak escape.
- Move-out elemen builtin (`Vec.pop`/`try_push`/`replace`,
  `Array.replace`, `Queue.pop`/`try_push`, `Map.insert`/
  `remove`) men-stamp `borrowEnvResult`: environment elemen
  berpindah keluar bersama hasil, bukan root kontainer
  (push kontainer sesudah pop tetap sah, rebind dari pop
  melepas owner sebelumnya). `Default` pembawa Fn
  (`Maybe[fn(..)].default()` = `None`, kontainer Fn kosong)
  tercatat statis dengan alasan yang sama seperti carrier
  `Default` sebelumnya; `Default` Span/Fn telanjang tidak
  ditambah (sema tetap menolak).

## Perbaikan frontend (cermin `check`)

- Pengetahuan environment per binding carrier: terbukti
  tanpa environment / mungkin owned / tak dikenal, monoton
  (rebind tidak pernah membuktikan slot yang mungkin pernah
  memegang environment owned di jalur lain).
  `borrowCandidateSet` dan `acquireCarrierCandidateTokens`
  menambah token slot receiver (ident, proyeksi
  `holder.f`/`fs[i]`, merge `if`/`pick`, literal immediate
  lewat token capture pending, hasil call pengembali
  closure) kecuali terbukti tanpa environment.
- Capture `move` atas carrier/view/Fn memindahkan token
  borrow capture ke carrier closure (clone ber-ancestor
  token sumber, token binding yang di-move dilepas, alias
  yang dibuat sebelumnya tetap menjaga owner). Rebind
  closure/Maybe/Vec melepas owner capture; return closure
  ber-capture carrier terlihat cek escape dan ditolak
  dengan tutor capture owning value pakai `move`.

## Foreign: bukti negatif, batas tetap

Deklarasi `foreign c` hanya menerima skalar
(Int32/Int64/UInt32/UInt64/USize/Float32/Float64) atau
return Unit. Probe/fixture baru: return `Maybe[Int32]`,
return `fn() -> Str`, dan parameter `Str` ditolak deklarasi
`CAT0115` seperti `raw CStr`/callback/`String` sebelumnya.
Karena itu hasil foreign tidak bisa melahirkan carrier
borrow dan tidak di-stamp provenance carrier; call skalar
foreign (`abs`) di bawah borrow hidup sah dan masuk fixture
exact. `CStr`, callback, pointer, dan bukti Float32/libm
bukan bagian irisan ini.

## Fixture dan gate

- Legal exact debug+release
  `revise_borrow_closure_env_provenance` (move-env sebelum
  rebind, statis/borrow melewati rebind slot, field
  disjoint, immediate transient, merge/identity, pop lalu
  push, foreign skalar), terdaftar frontend check-pass,
  mir-check untracked=0, dan native exact runner LLVM
  direct.
- Berbahaya ditolak `check` `CAT0202`: delapan fixture
  `revise_bad_borrow_closure_env_*` (move/merge/immediate/
  identity/parameter-copy/campuran/payload choice/return
  carrier-capture) + tiga fixture foreign negatif.
- Release false-reject check-pass
  `revise_borrow_closure_env_carrier_capture_release`
  (rebind closure/Maybe dari pop/Maybe dari Default/Vec
  dari Default lalu mutasi owner; check-only karena capture
  `move` atas borrowed storage masih staged native).
- Unit MIR di `testStampedProvenanceSources`: pasangan
  move-env konflik/sah, statis sah, receiver tak dikenal
  konflik, immediate escape, pop/Default release.
- Gate: build produk Release `claw` rc=0 tanpa warning
  compiler; frontend suite 1.252 counted cases pass;
  mir-check suite pass (fixture environment untracked=0,
  definite=0); unit MIR analysis pass; ctest relevan
  4/4 (mir-analysis, syntax-form-inventory,
  frontend-inventory-audit, diagnostic-quality); fixture
  exact dibangun dan dijalankan debug+release dengan stdout
  identik 13 baris.
- Sweep untracked korpus `compiler/claw_tests`: 1.595 file
  `.cat`, 626 mencapai MIR, tracked-borrows 1.727,
  untracked-borrow-bindings 0, definite 32 file yang
  semuanya fixture escape/rejected/bad yang disengaja.

## Residual jujur

- Root capture elemen builtin tidak dinamai lapisan MIR:
  environment pop/remove/replace ber-root place pengadopsi,
  owner capture di dalam elemen dijaga token frontend.
- Closure statis di field/parameter/kontainer tetap
  ber-root slot konservatif di call site (may-set sound,
  bukan eksak per-literal); pengetahuan environment
  frontend monoton, jadi rebind ke statis sesudah move-env
  bisa tetap konservatif di frontend walau MIR eksak.
- Hasil closure di luar tipe carrier sempit frontend
  (mis. `Maybe[ref Int32]`) tetap mengandalkan gerbang MIR
  untuk presisi merge/rebind frontend.
- Capture `move` atas borrowed storage masih staged di
  backend native; soundness check/MIR bukan lowering
  selesai. Bahasa belum diklaim matang/bug-free publik.
