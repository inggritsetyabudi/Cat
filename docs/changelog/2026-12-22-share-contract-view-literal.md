# `share contract` ekspor-impor dan literal view lintas modul

Keputusan desain teratifikasi, 22 Des 2026, menutup dua hal yang sebelumnya terbuka:
`share contract` diekspor-diimpor sebagai slice tersendiri, dan literal
`view shape` lintas modul ditolak outright.

## Yang berubah

- `share contract Name { ... }` diterima parser dan diekspor. Pengimpor
  menyebut kontrak impor (termasuk lewat alias `as`) dalam bound
  `with T: Kontrak`, mengimplementasikannya untuk tipenya sendiri, dan
  memanggil method implementasi manual dari modul pendefinisi.
- Identitas kontrak adalah modul pendefinisinya (`src.lib::Greeter`),
  bukan ejaannya: alias adalah kontrak yang sama untuk bound,
  kepuasan generik/konkret, dan overlap; kontrak bernama sama dari
  modul lain adalah kontrak berbeda (`revise_same_name_contracts`).
  Kontrak builtin beridentitas `builtin::Show` dan kawan-kawan.
- Implementasi manual menyeberang sebagai satu unit bersama
  `share shape`/`share choice` dan/atau `share contract`-nya:
  implementasi di modul shape yang mengimpor kontrak, implementasi di
  modul contract yang mengimpor shape, implementasi untuk tipe
  builtin, kontrak generik `Converter[T]`, dan manual `Show`/`Default`
  pada shape bersama semuanya terpakai dari modul pengimpor.
  Kontrak privat tidak bocor lewat shape bersama, dan shape privat
  tidak bocor lewat kontrak bersama.
- Aturan orphan tetap modul, bukan paket (PRD §13 menang atas kata
  "paket" lama di §22 butir 2): implementasi hanya di modul
  pendefinisi tipe atau modul pendefinisi kontrak; mengimpor
  `share contract` tidak membuat modul pengimpor menjadi modul
  kontrak, dan modul ketiga ditolak orphan. Dua implementasi untuk
  pasangan (tipe, kontrak) yang sama ditolak overlap di seluruh
  program; implementasi yang sama yang terjangkau lewat shape dan
  contract-nya sendiri terdaftar sekali.
- `share implements` tetap ditolak bernama karena blok implements
  bukan item yang bisa diimpor. `share fn` di dalam implementasi
  kontrak tetap ditolak, dengan alasan baru: implementasi diekspor
  sebagai satu unit, jadi `share` per method adalah cara kedua.
- Literal `view shape` lintas modul ditolak outright, sama seperti
  literal shape biasa, dengan hint `share fn` factory dari modul
  pendefinisi (view belum punya `@constructor`). Literal view lokal
  tetap sah; fixture scoped workspace dimigrasi ke factory
  `make_pair`/`make_name` di modul pendefinisi.
- `claw doc` menampilkan `share contract` terdokumentasi.

## Bukti

Fixture frontend baru: `revise_cross_module_contracts` (juga native,
stdout persis `42`/`2`), `revise_cross_module_contract_bounds`,
`revise_contract_locality_shape_module`,
`revise_contract_locality_contract_module`,
`revise_same_name_contracts`,
`revise_cross_module_contract_builtin_target`,
`revise_cross_module_manual_show`,
`revise_cross_module_generic_contract`,
`revise_bad_private_contract_import`,
`revise_bad_cross_module_contract_orphan`,
`revise_bad_contract_third_module`,
`revise_bad_contract_duplicate_cross_module`, dan
`revise_bad_cross_module_view_literal`. Fixture lama
`revise_bad_share_contract.cat` menjadi `revise_share_contract.cat`
(program yang kini sah).

Ledger G2: `G2-PRD-1-SHAPE`, `G2-PRD-13-CONTRACT-LOCALITY`,
`G2-PRD-13-THIRD-MODULE`, dan `G2-PRD-13-DUPLICATE` naik ke
`[diterima compiler]`, ditambah atom baru `G2-PRD-17-SHARE-CONTRACT`
`[diterima compiler]` — 500 ID, 85/291/124.

## Residual jujur

- Pengecualian visibilitas field `view shape` (baca field
  non-`share` lintas modul) adalah permukaan terpisah dari literal
  dan belum diputuskan; tidak diubah irisan ini.
- Re-export kontrak lewat modul perantara dan qualified type syntax
  tidak diklaim; kontrak diimpor dengan nama/alias dari modul
  pendefinisinya.
- Lowering native metode generik dan monomorphization tetap staged
  bernama; bound generik atas kontrak impor adalah bukti frontend,
  sedangkan method konkret lintas modul ter-lowering native.
- HIR mencetak deklarasi contract; penanda `share` pada contract di
  HIR mengikuti penanda share deklarasi lain.
