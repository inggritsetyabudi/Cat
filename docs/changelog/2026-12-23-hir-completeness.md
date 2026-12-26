# Kelengkapan HIR — 23 Des 2026

Di atas `b222095` (batch integrasi 11). Dikerjakan lokal; saat catatan ditulis belum di-push.

## Audit

HIR adalah emitter teks AST + tipe sema, bukan pipeline penuh;
dispatch tak dikenal sudah error internal bernama. Audit probe
per kelompok sintaks yang diterima frontend (deklarasi,
generik, closure, koleksi, Arena/Pool, derive, foreign, uninit,
share/import) menemukan bentuk yang hilang, placeholder, atau
salah render. Sweep `claw hir` atas 962 fixture semantik/integrasi
(385 diterima sema) dipakai sebagai bukti cakupan: sebelum
perbaikan ada placeholder `<unknown>`/`[...]` dan render salah
pada program yang diterima; sesudah perbaikan sweep yang sama
bersih (0 file) dari `<unknown>`, `[...]`, `(as:`, dan marker
internal (`__fn_type_args`, `<pattern>`, `<none>`).

## Yang berubah

- `try` binding: tipe teresolusi sema (`tryBindingTypes`)
  dirender selalu; placeholder `Anchor[...]` dan binding tanpa
  anotasi tanpa tipe hilang.
- `Arena[T].new()` / `Pool[T, N].new()`: indeks ter-encode tipe
  dirender sebagai argumen tipe, bukan `Arena[T : <unknown>]` /
  `Pool[(T, N) : <unknown>]`; termasuk payload
  `Arena[fn(A) -> R]`.
- Cast dirender `(value as T)`, bukan `(as:T value)`.
- Closure: tipe parameter (anotasi atau terinferensi dari tipe
  `fn`) dan capture (`var` bila mutable, beserta tipenya)
  dirender, tidak lagi hanya nama.
- `foreign c`: signature skalar dirender utuh di HIR
  (signature `raw CStr` dan callback `fn` sejak seal fix
  ditolak bernama di frontend, jadi bukan lagi bentuk yang
  diterima).
- F-string: kurung kurawal literal digandakan kembali sehingga
  teks HIR terbaca sebagai literal yang sama.
- `formatTypeNode` lengkap: `raw`, tipe `fn(A) -> R`,
  `ref[s]`, tuple singleton.
- Anotasi pada `implements`/`contract` dan bound `implements`
  tanpa method dirender.
- `claw hir` pada workspace terstruktur meng-emit semua modul,
  seperti `claw mir`; sebelumnya hanya modul entry sehingga
  deklarasi modul terimpor hilang diam-diam.
- Sema mencatat tipe terinferensi assignment pertama binding
  deferred pada target assignment-nya, sehingga HIR/MIR tidak
  merender `<unknown>` untuk `val inferred; inferred = 2`.

Tidak ada redesign representasi/semantik HIR; HIR tetap emitter
teks. Residual jujur: `values.span` tanpa panggilan masih
bertipe `span` dari sema (juga di MIR) — konflik permukaan
`span` dua cara yang sudah dikenal, bukan celah emitter HIR.

## Bukti

- Fixture + golden baru `revise_hir_completeness.cat` /
  `.hir.golden` dan assert HIR workspace di
  `run_frontend_tests.sh` (2 kasus terhitung baru); golden
  `revise_choice_resolution.hir.golden` dan assert try/closure
  lama diperbarui ke render bertipe yang kini lengkap.
- Gate: lihat laporan slice (build produk + no-LLVM 0 warning,
  frontend, ctest).
