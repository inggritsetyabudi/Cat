# Stamp provenance MIR: operator, proyeksi scoped, carrier rekursif, closure move — 25 Des 2026

integration batch 26 slice (basis main `6efc857`). Inventarisasi sumber MIR
tanpa stamp provenance: jalur mana yang masih unknown/
unstamped, probe sah vs berbahaya per jalur, stamp yang
terbukti aman, konservatif dipertahankan bila bentuknya
tidak terjangkau atau argumen keamanannya tidak ada.
May-set harus sound; tidak ada semantik yang diganti bentuk
trivial.

## Temuan utama: operator tanpa stamp (false-accept nyata)

Operator adalah call method implisit, tetapi hasil borrow-nya
tidak membawa stamp apa pun di MIR dan tidak punya token/
kandidat di frontend. Probe basis (73 probe):

- `a + b -> Str`, lalu `a.text = ...` selagi hasil hidup:
  lolos `check`, MIR definite=0, untracked=1.
- `a + b -> Span[Int32]`, lalu `a.values.push(3)`: lolos.
- `a + b -> Result[ref Int32, ArenaError]`, lalu `a.n = 99`:
  lolos, untracked=2.
- `scan x over a + b` + mutasi `a.values` di body: lolos.
- argumen by-value `take(b + a, ref mut b.values)`: lolos.
- Sebaliknya false-reject: rebind carrier dari hasil
  operator (termasuk operator statis terbukti) mempertahankan
  root lama, mutasi owner lama ditolak `CAT0202`; merge
  `Some(a + b)`/`None` ditolak frontend.

Perbaikan: stamp operator persis call eksplisit di lowering
(sumber eksak operand 0/1 terbukti/derivasi, statis terbukti,
atau may-set kandidat kedua operand bertipe borrow), dan
`borrowCandidateSet` frontend mengenal BinaryExpr operator
(resolusi signature + cek identitas nominal receiver sama
seperti lowering), jadi binding/merge/argumen
by-value/scrutinee/rebind mengikat token kandidat yang sama
di `check`. Argumen keamanan may-set sama dengan call:
body aman hanya boleh mengembalikan borrow dari input
bertipe borrow atau statis (return view dari receiver/
argumen owned ditolak `CAT0114`), jadi owner di luar
himpunan kandidat tidak dipinjam hasil. `return a + b` dari
fn pengembali `Str` tetap ditolak sema `CAT0114` — residual
body-provenance frontend, tidak diklaim tertutup irisan ini.

## Proyeksi dan carrier scoped/rekursif

- Field `ref[s] Str` view-shape (`parser.current`, termasuk
  dari temporary `make_parser(...).current` dan rebind antar
  parser): untracked=1 sebelum; field/index kini membawa
  stamp `borrowResult` dari tipe hasil ter-resolve, gate
  membuat event borrow ber-root objek (temporary berantai
  lewat provenance pembuatnya).
- `typeCarriesBorrow` rekursif: view shape scoped,
  `Box[Name[s]]`, `Maybe[Name[s]]`, `Maybe[ref T]` semua T,
  agregat generik lain yang membawa borrow; `Fn`/`Id` bukan
  carrier dari tipenya. Predikat hanya memutuskan stamp,
  bukan izin storage baru (storage carrier bersarang tetap
  ditolak sema `CAT0114` — probe nested Maybe/Result user/
  choice payload Span/Box[Span]/tuple/array/Vec[Maybe[Span]]/
  Anchor[Span]/Arena[Span] semua tertutup sema).
- `mirPlaceKind` carrier rekursif yang sama; kontainer/cell
  owned (`Vec/Set/Map/Queue/Arena/Pool/Anchor`, `Fn`, `Id`)
  tetap owned — buffer move/drop tidak berubah, provenance
  elemen dicatat di produksi.
- Varian payload-less carrier scoped (`None` dari
  `Maybe[Name[s]]`) statis lewat stamp `borrowCarrierResult`
  lowering, bukan ejaan tipe.
- Temp hasil call/operator/field/index/choice/if/pick/shape
  di-stamp place kind borrow-nya, jadi konsumen provenance
  mengenalinya sebagai carrier, bukan unknown.
- Stamp statis call hanya return statis terbukti body;
  statis turunan derivasi tanpa bukti jatuh ke may-set
  kandidat (input `Fn` yang capture-nya tak terlihat
  derivasi tetap terikat; kandidat kosong tercatat statis).

## Closure, builtin, foreign, Default, kandidat nol-input

- `Closure.create_move`: capture carrier (Span/Str/
  Maybe[Span]/view aggregate) dicatat root-nya pada binding
  closure; capture owned adalah environment closure sendiri
  (tanpa root luar — mencatatnya akan false-reject reassign
  owner lama sesudah move). Tanpa capture tercatat:
  provenance statis, hasil call turunan dikenal. Residual
  jujur: campuran capture owned+carrier, hasil call yang
  meminjam environment owned hanya terwakili root carrier;
  frontend menjaga bentuk berbahaya terprobe.
- Builtin borrow-return semuanya receiver eksak (Arena/Pool
  get/try_get/get_mut/try_get_mut/take, Anchor.get, Map.get,
  span/try_span, as_str, Str.get) dan sudah ber-stamp;
  builtin lain owned/plain. Elemen carrier di kontainer
  ditolak sema, kecuali elemen `fn` ber-capture: `Vec[fn]`
  pop + mutasi owner ditolak frontend `CAT0202`,
  untracked=0 — provenance kontainer-of-fn tidak ditambah
  (risiko false conflict, dicatat residual lapisan MIR).
- Foreign hanya skalar di `raw {}`: carrier borrow tidak
  bisa lahir darinya (probe `Maybe[Int32]` dari foreign
  sah, untracked=0). Tetap unknown/konservatif, dipin
  sebagai bukti negatif inventaris.
- Default/kandidat nol-input `Maybe[Span]`/`Maybe[Str]`/
  `Maybe[ref T]` sudah tertutup slice sebelumnya; bentuk
  scoped (`Maybe[Name[s]].default()`, `@derive(Default)`
  view shape, kontrak mengembalikan `Name[borrow]`,
  parameter `fn() -> Str`) tidak terjangkau (`CAT0109`/
  `CAT0114`/`CAT0116`) — tidak dikarang stamp-nya.
- Scan literal/temporary dan proyeksi temporary anonim
  sudah ber-root `$anon:%tN` sejak batch integrasi 25; irisan ini
  menambah scan atas hasil operator.

## Bukti

Fixture sah `revise_borrow_carrier_stamp_provenance`
(operator Str/Maybe[Span]/statis/scan, merge operator,
argumen by-value operator, field scoped rebind, choose
`Box[Name[s]]` rebind) exact debug+release
(`3 3 12 7 7 102 6 14 4 5 6 6 11 4 2`); closure move
capture Span dipin frontend
(`revise_borrow_carrier_stamp_closure_move` sah +
`revise_bad_borrow_carrier_stamp_closure_move` `CAT0202`)
karena backend native men-staged move capture borrowed
storage; enam fixture berbahaya
`revise_bad_borrow_carrier_stamp_operator_*` ditolak
`check` `CAT0202`; unit MIR `testStampedProvenanceSources`
(field/index scoped, None scoped, create_move carrier,
closure nol-capture, kandidat operator); mir-check fixture
sah dipin `untracked-borrow-bindings=0` (tracked 31).

Probe ulang 72 berkas: pasangan operator berbahaya
(Str/Span/Result[ref]/merge/scan/by-value alias) kini
`CAT0202` di `check`; rebind operator Maybe[Span] dan
operator statis sah untracked 0; field scoped
p01/p35/p61 untracked 1 -> 0; bentuk tertutup sema tetap
kode yang sama. Sweep korpus daftar file yang sama
(1.520 file, 597 mencapai MIR): tracked 1.445 -> 1.500,
untracked 0 -> 0, definite 25 -> 25, scan-borrows 174;
dengan 9 fixture baru: 1.529 file, tracked 1.534,
untracked 0, definite 25.

Gate lokal: build produk Release rc=0, 0 warning/error
compiler; unit `claw-mir-analysis-tests` lolos;
`run_mir_check_tests.sh` lolos; frontend suite 1.196
counted cases lolos; ctest `mir-analysis`,
`syntax-form-inventory`, `frontend-inventory-audit`,
`diagnostic-quality` 4/4 lolos; suite LLVM-direct penuh
(`run_llvm_direct_tests.py`, 863 record hasil) rc=0,
termasuk entri exact debug+release
`borrow-carrier-stamp-provenance`.
