# Penutupan lubang ownership Span parameter dan closure tail

Tanggal: 2026-12-20. Acuan: PRD §22 butir 4 (Span), butir 5
(indexing meminjam elemen), butir 10 (closure). Dua lubang
terverifikasi probe ditutup di ownership checker saja; tidak ada
perubahan sintaks, sema, atau backend.

## Yang berubah

- Store lewat `Span` kini butuh provenans mut terbukti, bukan hanya
  ketiadaan borrow yang konflik: Span dari `ref mut`, parameter
  `ref mut Span[T]`, atau copy binding dari keduanya. Parameter
  polos `Span[T]` bisa berasal dari borrow bersama, dan copy-nya ke
  `var` (langsung atau lewat tail `if`) tidak lagi mencuci jenis
  borrow-nya menjadi view mutabel; ditolak `error[CAT0202]` dengan
  hint memakai `ref mut Span[T]`.
- Copy binding Span yang terbukti mutabel mempertahankan bukti itu:
  initializer memindahkan binding sumber, jadi copy tetap satu-satunya
  view mutabel (termasuk copy dari binding `pick` `try_span`).
  Assignment tidak mempertahankan bukti karena sumber tidak pindah,
  dan Span hasil return polos tidak membawa bukti mutabel, sama
  seperti parameter polos.
- Tail closure (bentuk ekspresi dan tail blok) kini konteks consume
  sesuai tipe return, sama seperti tail/return fungsi: proyeksi
  owned lewat index/field ditolak (`error[CAT0201]`, arahan
  `replace`/`clone`), untuk capture move, capture borrow, dan
  parameter closure sekaligus.
- Capture owned tidak boleh di-move di dalam badan closure (tail,
  return, binding, argumen call, `pick`/destructure), karena closure
  bisa dipanggil lebih dari sekali dan panggilan pertama akan
  mengosongkan capture. Parameter utuh, lokal segar, baca capture,
  dan `clone()` capture tetap sah.

## Batas jujur

- Checker leksikal menolak superset: capture yang di-assign ulang
  lalu di-move dalam badan yang sama ikut ditolak, store lewat Span
  capture ditolak karena provenans hilang di capture, Span mutabel
  yang di-return sebagai `Span[T]` polos hanya-baca di pemanggil,
  dan meneruskan Span mutabel sebagai argumen `Span[T]` tetap
  konflik borrow seperti sebelumnya. Borrow dataflow penuh tetap
  pekerjaan lanjutan; lowering native closure tetap staged ditolak
  bernama.

## Bukti

- Fixture negatif baru: `revise_bad_span_param_copy_mutate`,
  `revise_bad_span_param_if_copy_mutate`, dan delapan fixture
  `closure_fstring/revise_bad_closure_tail_*` /
  `revise_bad_closure_block_tail_index`; positif pasangan
  `revise_span_copy_mut_reborrow` dan
  `closure_fstring/revise_closure_tail_owned`. Semua terdaftar di
  runner frontend.
- Gate lokal: build no-LLVM (clang SDK 23.1.3) rc=0, ctest no-LLVM
  2/2; runner frontend penuh dengan binary produk LLVM 23.1.3
  (libzstd.a diambil dari .deb archive.ubuntu.com ke /tmp karena
  drift paket VM) 725 counted cases PASS. Runner frontend dengan
  binary no-LLVM berhenti di sub-runner inline-value yang memanggil
  `claw build`, yang memang ditolak jujur di varian frontend-only.
