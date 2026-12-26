# Docs stale direkonsiliasi + seluruh relink sanitizer ke modul gabungan — 26 Des 2026

Irisan batch integrasi 29 di atas main `ecb1fe60` (PR #134). Dua pekerjaan,
tanpa perubahan semantik bahasa dan tanpa label G2 naik.

## Docs aktif yang terbukti basi, diperbaiki

Setiap klaim diverifikasi ke kode/fixture/changelog integration batch 28,
bukan ditebak; changelog historis tidak ditulis ulang (catatan
supersede bertanggal saja), keputusan tertunda tetap terbuka
(CStr foreign + kunci link/libm, aritmetika/iterasi Char, generic
`of`, visibilitas field view non-share, `get_mut(...) = nilai`,
`claw test`/`@test`, Show Set/Map/Queue, JIT/PGO/target-CPU,
zero-size count-only menyusul).

- PRD §21: payload `Unit`/fungsi tidak lagi "ditolak" — `Unit`/
  zero-size native semua kontainer + `Hash`/`Equal` builtin,
  payload `fn` closure owned native; banner supersede §22 butir 14
  (Pool sejajar Arena). Sama di `spec/memory_model/arena.md`.
- `diagnostic-codes.md`: `CAT0005` bukan "unallocated" — keluarga
  config `claw.toml`/`claw.yaml` invalid; contoh CAT0113 dipersempit
  ke literal Queue.
- FFI (`frontend-syntax-inventory.md`): header/angka mekanis
  direkonsiliasi ke basis `ecb1fe60` (59 AST, 94 TokenKind/37
  keyword, Mir/Lir 22/26, 31 kode CAT, 1338 fixture, ledger
  509 = 101/284/124); dispatch MIR/HIR/KwForeign diperbaiki
  (fallback tersegel, `hir.implements/contract/static`, 4 golden);
  baris unused pattern/try/scan/pick kini CAT0301; literal
  Set/Map native; span/replace elemen owned native; seksi
  diagnostik/dead-code (varian pick/`is` = pemakaian)/HIR/MIR dan
  hitungan cast diselaraskan; banner [conflict] menyatakan teks
  asli snapshot 19 Des.
- SFI (`syntax-form-inventory.md`): Unit tersimpan, Set/Map/Queue,
  raw/foreign skalar, dead-code deklarasi, elemen literal/Vec/Span
  owned, literal set/map, konflik generik/operator/f-string/
  closure/anotasi/Unit ditutup dengan remainder jujur (postfix `!`
  staged, Char arithmetic terbuka).
- STATUS paragraf duplikat lama (Set[Unit] ditolak) dihapus +
  klausa f-string kontradiktif dibuang; ARCHITECTURE Arena final/
  validate=check+MIR/driver helpers/runtime gabungan; SPEC Pool
  Unit, profil debug/release, closure parameter tipe, konflik Unit
  Set/Map/Queue, interpolasi; semantics generik/Show/derive/raw
  CStr; builtin-methods Pool; frontend-safety panggilan dependensi;
  compiler/README emitter teks pensiun + `claw_native` nyata;
  stdlib staging 0.4 (root + subfolder + prelude); drop_analysis
  dan trait_resolution marker; fuzz pick-ref (Equal diskriminasi
  kini bisa ditulis, varian-saja pilihan cakupan generator);
  native-llvm-migration + acceptance matrix catatan supersede
  bertanggal; README check/validate gerbang MIR.
- Lampiran sintaks: basis `a06c5e0a` (tree pra-squash, bukan
  ancestor main) naik ke `ecb1fe60`; entri/status/hitungan tidak
  berubah (191 = 121N/6C/62R/2?, ledger 101/509) karena audit
  tidak menemukan entri yang berubah.

## Migrasi relink sanitizer ke modul gabungan

Relink `-fsanitize` atas IR program+runtime terpisah tidak
menginstrumentasi akses memori apa pun (tidak ada
`sanitize_address`; terukur 25 Des 2026). Suite yang masih begitu
dimigrasi ke helper gabungan integration batch 28
(`claw-runtime-ir --whole-program-sanitizer`, modul
whole-program release yang sama ditandai, relink satu modul
`-O0`, set flag per situs dipertahankan):

- native shell: 26 situs lewat `sanitizer_relink()`; relink
  terpisah tersisa hanya harness ABI non-sanitizer.
- owned-shape: satu run gabungan per positif (menggantikan
  O0/O1 identik substansi).
- composition: satu run gabungan per fixture menggantikan
  sanitizer O0/O2; eksekusi target 54 → 44; oracle cleanup
  `@free` non-sanitizer tidak diubah.
- float: dua program modul gabungan `-O0`.
- fixed-alloca: satu run gabungan per kasus (sanitizer checks
  6 → 3), flag situs `address,undefined` dipertahankan.
- division: modul library `share fn` + harness C tidak bisa
  lewat transformasi whole-program (internalize/globaldce akan
  menghapus ekspor yang dipanggil harness), jadi helper mendapat
  mode `--sanitizer-library`: gabung program+runtime, tandai
  `sanitize_address` sama persis (kecuali handler stack guard),
  tanpa internalize/globaldce/O2, ekspor utuh; harness tetap
  terinstrumentasi frontend clang.
- `claw_runtime_ir.py`: `runtime_ir_helper()` +
  `whole_program_sanitizer_ir()` + `sanitizer_library_ir()`;
  override `CLAW_RUNTIME_IR=*.ll` saja tidak bisa membuat modul
  gabungan dan gagal jujur menyebut butuh helper binary.

Segel UBSan tetap: LLVM 23 tidak punya pass/atribut UBSan
level-IR, `-fsanitize=undefined` atas IR tidak menciptakan cek;
flag dipertahankan demi paritas runtime/interceptor, bukan klaim
cakupan. Bukti non-vacuous tetap ctest
`native-whole-program-sanitizer` (heap-overflow + leak
terdeteksi, kontrol negatif relink terpisah diam).

Residual: sanitizer/coverage sebagai permukaan produk keputusan
penulis; MIR gerbang kedua belum checker utama; Windows/macOS/
AArch64 belum terbukti.

## Temuan audit adversarial i29 (validasi mandiri, 26 Des 2026)

- P2-4 pick temporary berpayload owned: terverifikasi ditolak
  `CAT0201` bertutor bind lokal; kini tercatat sebagai batas
  staged bernama di baris pick lampiran sintaks (status entri
  tidak berubah). Mengangkatnya jadi native adalah pekerjaan
  semantik tersendiri, bukan irisan docs ini.
- Standalone `main.cat` tanpa `claw.toml` menulis
  `target/debug/main` (release `target/release/main`), sedangkan
  nama lain (`solo.cat`) menulis `build/solo`: terverifikasi,
  kini disebut eksplisit di CLI.md, BUILDING.md, README.
- `claw clean` dengan `target` berupa file: `--all` menolak
  tetapi default/`--cache` menjawab "nothing to clean" rc0.
  Diperbaiki sempit: intermediate non-folder menolak di semua
  mode dengan pesan yang sama, tidak ada yang dihapus.
- `claw build -h x.cat` rc0 mengabaikan argumen ekstra sedangkan
  `--version x` rc1: diperbaiki, help perintah hanya sah
  sendirian (`claw <command> --help`), selebihnya usage error
  rc1 bertutor bentuk sendirian, sama seperti `--version`.
- Diagnostik `claw.toml` non-UTF8 menggemakan byte mentah
  `0xff` ke stderr: snippet diagnostik kini mengganti byte
  UTF-8 tidak valid dengan `?` (satu byte, alignment caret
  utuh), output selalu UTF-8 valid.
- BOM dan identifier unicode (`café`) hanya `CAT0002`
  generik: lexer kini satu token Error per karakter UTF-8,
  parser menamai BOM di awal file dan menutor identifier
  ASCII. Permukaan bahasa tidak berubah (tetap ditolak).
