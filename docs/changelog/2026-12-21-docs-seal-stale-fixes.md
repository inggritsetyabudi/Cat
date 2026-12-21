# Docs seal — perbaikan basi terverifikasi audit (21 Des 2026)

Docs-only, basis `60a9844`, tanpa mengubah semantik PRD atau label
ledger G2. Setiap klaim diverifikasi terhadap tree sebelum diubah.

- `compiler/claw_tools/formatter/README.md`: `claw fmt` diakui ada (brace-indent
  idempoten di driver, `--check`), dengan batas jujurnya (bukan
  formatter AST penuh); folder belum berisi implementasi terpisah.
- Path runner basi disamakan dengan tree nyata
  (`compiler/claw_tests/semantic/run_frontend_tests.sh`,
  `compiler/claw_tests/codegen/backend/run_backend_tests.sh`,
  `compiler/claw_tests/codegen/native/run_native_tests.sh`, fixture lintas-suite
  `../../semantic/fixtures/...` dan `../codegen/native/fixtures/...`)
  di `compiler/claw_tests/semantic/README.md`, `compiler/claw_tests/codegen/backend/README.md`,
  `compiler/claw_tests/codegen/native/README.md`, dan
  `docs/compiler/frontend-safety-status.md`. Dokumen terakhir juga:
  verifikasi MSYS2 UCRT64 diganti Linux-first, signature legacy
  `claw.toml` disebut deprecated `warning[CAT0303]` (signature
  `foreign c` hanya di kode, PRD §22 butir 6), dan celah
  `sendable`/`shareable` diganti fakta `Send`/`Sync` turunan otomatis
  (PRD §22 butir 3; runtime threading tetap belum ada).
- `compiler/claw_tests/integration/README.md`: tautan matriks penerimaan
  `../../../` diperbaiki menjadi `../../`.
- `docs/getting_started/CLI.md`: `clean` kini
  `claw clean [--cache | --all] [path]` atas `target/`
  (default `target/debug/` + `target/release/` + legacy `build/`,
  `--cache` hanya `target/build/cache/`, `--all` seluruh `target/`
  + legacy `build/`); redaksi backend disamakan menjadi backend
  produk tunggal `llvm-direct-lld` (token lain hanya ditolak bernama).
- `spec/memory_model/README.md`: Arena/Pool disebut diterima
  (PRD §21 + §22 butir 14, lowering native, `static` Pool lewat
  `take()`), bukan staged/eksperimental.
- `docs/design/GLOBAL-EXAMPLES.md` dan
  `docs/design/roadmap/ROADMAP-v1-plus.md`: banner superseded menunjuk
  PRD §21–22 (arti `is` hanya varian `choice`; Arena/Pool final);
  contoh dan teks roadmap tidak ditulis ulang.
- `docs/ownership/README.md`: `Arena[T]`/`Pool[T, N]` di permukaan
  eksplisit; batas checker disamakan (lexical utama + gerbang MIR
  parsial, dataflow penuh belum, `ref mut[s]` staged ditolak bernama).
- `docs/compiler/STATUS.md`: baris Fixed arrays disamakan dengan main
  (`Array[T, N]` semua skalar polos + elemen owned drop, `replace`,
  `len`/`is_empty`, nested/field; batas compound/global/store lewat
  parameter `ref mut` tetap disebut); kalimat label §22 disamakan
  (`G2-POOL-NATIVE`/`G2-STATIC-TAKE` `[diterima compiler]` di ledger,
  bagian itu sendiri tidak menaikkan label).
- `docs/compiler/frontend-syntax-inventory.md`: angka fixture
  diverifikasi ulang dengan `compiler/claw_tests/semantic/audit_frontend_inventory.py`
  pada basis `60a9844`: 686 fixture semantik (497 `revise_bad_*`),
  menggantikan 645 (465); angka lain tidak berubah (58 AST struct,
  95 TokenKind/38 keyword, MirInst/LirInst 21/25, 14 kode CAT,
  110 baris bentuk).
