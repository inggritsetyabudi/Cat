# Paritas `claw check` vs `build`: closure escape + static `take()` — 23 Des 2026

Di atas `d2004ef` (main, PR #110). Dikerjakan lokal; saat catatan ditulis belum di-push.
Sumber: audit 23 Des 2026 (`borrow.md`/`false-accept.md`):
enam pola lolos `claw check` dan baru ditolak saat `build`
(MIR drop-while-borrowed / borrowed-again), plus konflik
borrow hasil call closure yang lolos check dan ditolak MIR.

## Yang berubah

Ownership frontend sekarang menolak di `check` dengan kode
yang sama seperti penolakan build-nya (`CAT0202`, bertutor
English, tanpa jargon lifetime); gerbang MIR dan admission
tetap sebagai pertahanan berlapis, tidak dilemahkan.

- Closure borrow-capture yang di-assign ke binding di luar
  scope owner-nya adalah escape, bagaimanapun dibungkus:
  langsung, `Maybe[fn]`, `Array[fn, 1]`, payload choice,
  generic identity, shape field, member/index store, dan
  storing builtin (`push`/`try_push`/`alloc`/`try_alloc`/
  `replace`) ke container luar. Pesan:
  `error[CAT0202]: This borrow-capture closure escapes its
  owner: \`f\` may still be called after \`text\` is gone.`
  dengan hint `move |...| ...`. Owner branch-local yang
  container-nya mengalir keluar dari ekspresi `if`/`pick`
  juga tertangkap (token capture yatim dipertahankan sampai
  carrier mengadopsinya). Payload `pick` mengadopsi token
  scrutinee, jadi ekstraksi lalu assign keluar tidak
  meloloskan guard.
- Return/tail container atau generic identity yang membawa
  closure borrow-capture ditolak sama (`cannot be returned
  where it may be called after ... is gone`); `move`,
  non-capturing, dan closure parameter tetap boleh return.
- Static `Pool[T, N]` di-seed sebagai root borrow di tiap
  fungsi, jadi `pool.take()` meminjam root static sungguhan:
  handle kedua selagi handle pertama hidup ditolak di check
  `error[CAT0202]: Cannot create ref mut view of \`pool\`
  while \`pool\` is still borrowed.` Handle kedua sesudah
  handle pertama last-use tetap compile (panic runtime
  `take()` kedua adalah semantik lama). `try_get` lewat
  handle menest token-nya di bawah borrow handle, jadi
  pola sah `pick taken.try_get(id)` tetap lolos dan reset
  selagi hasilnya hidup tetap ditolak.
- View hasil call closure mengadopsi token may-set dari
  capture callee dan argumen borrow-nya: mengganti owner
  selagi hasil hidup ditolak di check
  (`Cannot assign to \`text\` while \`text\` is still
  borrowed.`, keluarga kode assign-while-borrowed lama
  `CAT0201`; MIR memberi `CAT0202` untuk pola yang sama —
  perbedaan kode ini dicatat apa adanya). Hasil yang dipakai
  sebelum owner diganti tetap sah (last-use release).
- Diagnostik ownership identik pada span yang sama
  (borrow receiver transient `take()` + akuisisi carrier)
  kini dilaporkan sekali. Pin native
  `closure-borrow-outer-assign-staged` diperbarui ke pesan
  check baru, kode tetap `CAT0202`.

Pasangan sah tetap diterima dan jalan: closure borrow lokal
dipanggil di tempat, closure borrow ke parameter yang hanya
memanggil, `move` closure disimpan ke container luar,
`take()` sekali (alloc/get/try_get/reset), view hasil call
closure dipakai sebelum owner diganti.

## Residual jujur (check lolos, build menolak)

- Store lokal closure borrow-capture (`Maybe`/`Array`/choice
  lokal, generic identity lokal, stash-return lokal, push
  lokal) tetap check-pass dan ditolak admission sebagai
  staged native subset — ini batas lowering yang sudah
  didokumentasikan fixture lama, bukan escape melewati
  owner. Menutupnya di check berarti melarang permukaan
  yang sengaja di-stage.
- Helper yang menyimpan closure borrow ke parameter
  `ref mut Vec[fn]` (escape interprocedural lewat parameter)
  masih lolos check, ditolak admission saat build.
  Param-escape umum tidak diimplementasikan di irisan ini.
- Assign closure ke variabel luar yang dibuat ulang tiap
  iterasi loop dan hanya dipanggil di iterasi yang sama kini
  ditolak scope-fit, sama seperti view carrier yang sudah
  ketat sebelumnya (`part = text.as_str()` pola sama ditolak
  `CAT0200` sebelum irisan ini); MIR menerima pola closure
  itu, jadi ini lebih ketat dari build, dicatat apa adanya.
- `take()` static Pool impor dari modul lain belum
  root-tracked di frontend (seeding hanya deklarasi modul
  yang dicek); MIR tetap menolak handle kedua saat build.

## Bukti

- 12 fixture frontend baru (`revise_bad_closure_escape_*`
  9 pola, `revise_bad_static_take_twice_live`,
  `revise_bad_closure_call_borrow_conflict`,
  `revise_closure_escape_local_pairs`) terdaftar di
  `run_frontend_tests.sh`; tiap pola berbahaya check=1
  build=1, pasangan sah check=0 build=0.
- Frontend `[frontend/pass] 1017 counted cases` rc=0
  (binary produk); ctest produk 12/12 rc=0; build no-LLVM
  (`-DCLAW_WITHOUT_LLVM=ON`) rc=0, ctest no-LLVM 4/4, dan
  11 fixture berbahaya tetap ditolak binary no-LLVM
  (penolakan murni frontend). Suite frontend penuh memang
  dijalankan di binary produk (kasus `claw llvm`), sesuai CI.
