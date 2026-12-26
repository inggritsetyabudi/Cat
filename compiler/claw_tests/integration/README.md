# Gerbang integrasi kombinasi v0.1–v0.3

`run_composition_tests.py` selalu dipanggil oleh `compiler/claw_tests/run_all_tests.sh`. Pengujian versi berikutnya harus tetap menjalankan gerbang ini: bukti lama dipertahankan sebagai regresi otomatis, bukan dianggap tidak perlu diuji lagi.

## Yang benar-benar dijalankan

Setiap fixture positif harus lolos `check`, emisi LLVM, native build, dan eksekusi dengan stdout persis. LLVM hasil build default (llvm-direct-lld, tanpa flag) wajib memiliki wrapper `@main`; LLVM tersebut kemudian direlink dengan Clang yang bisa mem-parse IR LLVM 23 pada **O0 dan O2** melawan `runtime-ir.ll` (teks runtime IR dari helper `claw-runtime-ir` di samping `claw`; `CLAW_RUNTIME_IR` override) sebagai cek optimizer non-sanitizer, plus **satu relink sanitizer modul gabungan whole-program** per fixture (program+runtime digabung dan ditandai `sanitize_address` oleh helper, ditaut ulang `-O0`; `-fsanitize` atas IR terpisah tidak menginstrumentasi akses memori apa pun, dan `-fsanitize=undefined` atas IR tidak menciptakan cek UBSan di LLVM 23). Setiap fixture menghasilkan empat eksekusi target bila runtime sanitizer tersedia: executable default, relink O0/O2, dan satu relink sanitizer gabungan. Dua fixture minimal cleanup juga direlink dengan oracle `free` nyata pada O0/O2 (empat eksekusi tambahan). Artefak modul LLVM, LLVM executable, dan executable disimpan di `artifacts/` (tidak dimasukkan ke commit).

- `composition_core.cat`: fungsi dan pilihan nilai `if`/`pick`, `Result`/`Maybe`/`try`, array lintas panggilan dengan scan berindeks dan assignment, nested tuple destructuring, serta view string.
- `composition_workspace/`: manifest, import alias, shared function melalui modul saudara, choice, `if`/`pick`, dan range scan. Array lintas panggilan ada di `composition_core.cat`, bukan fixture workspace.
- `composition_ownership_ranges.cat`: owned `String` melalui pilihan, fungsi, dan choice; jalur gagal `Result` dengan cleanup; view dari owner yang tetap hidup; `get` UTF-8 valid/tidak valid; Char scan melintasi surrogate gap; range UInt8 inklusif sampai 255; `loop`/`skip`/`stop`.
- `composition_implicit_result.cat`: `try` dan implicit return `Ok(...)` di fungsi bertipe `Result`, kemudian consumer `pick`; regresi defect konteks tipe yang ditemukan saat penyusunan matriks.
- `try_cleanup_minimal.cat`: reproducer leak 10 byte pada main `f8816eb`; shorthand `try` gagal setelah local owned dibuat. `try_cleanup_manual_else.cat` adalah kontrol setara dengan `else error { return Fail(error) }`. Keduanya harus mencetak `failure` lalu `after`, tanpa meneruskan pemakaian guard. Oracle khusus tes (`observe_cleanup.c`) wajib melihat cleanup guard **sebelum** output caller, lalu cleanup error setelah pemakaiannya: runner mengganti nama panggilan `@free` pada salinan `runtime-ir.ll` menjadi `@claw.observe.free`. Oracle tetap memanggil `free` asli dan tidak menggantikan sanitizer pada runtime produksi.
- `composition_owned_result_loops.cat`: fixture workstream test-only terdahulu yang kini menjadi regresi aktif; owned choice melalui Result lokal, `scan`/`loop`, `pick`, `skip`, `stop`, return awal, serta jalur sukses/gagal shorthand dan explicit `else`.
- `try_cleanup_paths.cat`: parameter owned, owner yang sudah dipindahkan, Result lokal yang dikonsumsi, success type pemanggil berbeda, scope bersarang/shadowing, cabang dengan owner lokal, chained `try`, owned shape/choice berisi `Anchor[String]`, borrowed view, dan kontrol explicit `else` dengan `skip`/`stop`. Sepuluh fixture positif menghasilkan **44 eksekusi target** bila sanitizer tersedia (40 default/O0/O2/sanitizer-gabungan dan empat oracle cleanup; hitungan lama 54 dari relink sanitizer O0/O2 terpisah yang tidak menginstrumentasi apa pun, dimigrasi 26 Des 2026).

Dua companion **wajib ada**, bukan skip opsional:

1. `run_negative_composition_tests.py`: 13 fixture × `check`/MIR/LLVM/build = **52 pemeriksaan**. Tiap penolakan memerlukan pesan diagnostik lengkap yang cocok, lokasi file/baris/kolom, exit bukan nol, stdout kosong, dan tidak ada LLVM/executable. Termasuk shape borrowed field dan owned tuple projection/partial move yang belum didukung. `try_shorthand_unit_function.cat` menolak `val value = try ...` dalam fungsi Unit; fixture ini bukan pengujian syntax `return try`.
2. `run_pattern_oracle.py`: **100 kasus deterministik**, seed `0xC0FFEE`, dengan matcher struktur independen atas domain choice dan nested tuple terbatas (44 accepted, 56 rejected, 13 build/run native). Mencakup accepted, missing coverage, duplicate/unreachable, wildcard ordering dan catch-all ganda, serta build/run subset accepted dengan stdout persis. Ini bukan bukti matematis exhaustiveness untuk seluruh bahasa.

## Menjalankan

```bash
CLAW_EXE=/path/to/claw python3 compiler/claw_tests/integration/run_composition_tests.py
```

Compiler host bersanitizer diuji **terpisah** oleh job CI Linux `linux-sanitizers`, yang menjalankan seluruh suite dengan `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1` dan `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`. Instrumentasi target tidak menggantikan instrumentasi compiler, dan sebaliknya.

Runtime sanitizer target wajib tersedia di Linux. Di platform lain, runner mencoba compile/run probe; hanya jika runtime tidak tersedia, runner menulis **SKIP** eksplisit berikut alasannya. O0/O2 biasa tetap wajib. Skip Windows tidak boleh dilaporkan sebagai sanitizer PASS.

## Batas penerimaan

Hanya syntax yang didukung masuk fixture positif. `String` memakai `as_str()` untuk slicing/get; owned choice hasil sementara diikat ke lokal sebelum `pick`; view dari owner berbeda tidak digabungkan; borrowed `Str` dalam tuple dan arbitrary owned aggregate bukan janji dukungan. Lihat [matriks penerimaan](../../../docs/compiler/v0.1-v0.3-acceptance-matrix.md) untuk pemisahan implementasi, proposal, dan batas implementasi yang tersisa setelah integrasi main.

Lulusnya gerbang ini berarti kasus yang disebutkan tidak menunjukkan regresi atau laporan sanitizer pada run tersebut. Ini **bukan** pernyataan seluruh PRD selesai atau compiler bebas semua bug kode/memori.
