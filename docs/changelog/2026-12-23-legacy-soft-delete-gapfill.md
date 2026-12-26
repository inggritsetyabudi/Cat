# Penghapusan soft-delete legacy: gap-fill A6/A10/A1-dokumen (23 Des 2026)

Aturan keputusan desain teratifikasi 23 Des 2026: penolakan bernama atas nama legacy yang
bertentangan desain adalah soft delete dan dihapus total; pemakaian
cukup error generik tidak dikenal bertutor cara sah. Audit
klasifikasi membagi 10 grup A; irisan lain sudah mencakup A2 (metode
byte teks), A3 (`slice`), A4 (`Vec/Set/Map.new/from`), A5
(`Arena.pool`), A7/A8 (token backend + alias CLI) dan entri lampiran
A1. Irisan ini hanya mengisi sisa di atas main `d2004ef`:

- **A6**: nama method arena campur tipe dihapus dari tiga situs
  khusus (`builtin_methods.cpp` pesan bernama, cabang associated di
  `sema_calls.cpp`, registrasi `isUnratifiedBuiltin` di
  `sema_type_resolution.cpp`). Method tak dikenal di `Arena` kini
  error generik `Type 'Arena' does not provide method '...'`
  (`revise_bad_arena_final_unknown_method.cat`); nama associated
  tak dikenal jatuh ke error konstruktor generik bertutor
  `Arena[T].new()`. Frasa campur tipe bernama dibersihkan dari
  SPEC, STATUS, dan `spec/memory_model/arena.md`; kebutuhan campur
  tipe tetap dijawab beberapa `Arena[T]`/`Pool[T, N]`.
- **A10**: cabang parser khusus ejaan bound lama di dalam kurung
  siku dihapus; `[T with Show]` kini parse error generik
  `Expected ']' after type parameters`
  (`bad_bound_in_brackets.cat`). Bound sah tetap klausa `with`
  sesudah daftar parameter (PRD §22.1).
- **A1 dokumen residual**: daftar nama kata legacy dihapus dari
  SPEC, FFI F-LEX-11, SFI Keywords, dan invariant P3
  memory-safety. Kata non-keyword adalah identifier biasa;
  penolakan kontekstual generik. Guardrail internal `AGENTS.md`,
  scanner contoh, dan provenance PRD/ledger tidak disentuh.
- **Lampiran**: entri R kelompok 7 kini hanya `Arena.pool(...)`
  (penghapusan pool milik slice integration batch 13); total tetap
  117/8/67/2 dari 194, dihitung ulang dari tree.

Belum dihapus: **A9** signature legacy di `claw.toml` +
`warning[CAT0303]` — masih berfungsi penuh (fixture native
`revise_foreign_safe_contract` dipakai dua runner native, jalur
`safe fn` menautkan libc tanpa `raw { }`), jadi penghapusannya
breaking nyata yang butuh keputusan/pengumuman desain plus fixture
pengganti `foreign c`, bukan slice diam-diam.
