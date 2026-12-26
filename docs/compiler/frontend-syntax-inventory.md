# Inventaris bentuk sintaks frontend Cat — audit kelengkapan sema/HIR/MIR/LIR

**Tanggal audit:** 19 Desember 2026. **Basis:** `origin/main` `4f413f4`
(Merge PR #50), working branch.
**Arahan desain teratifikasi 19 Des 2026 16:42:** prioritas menyelesaikan sema,
error/diagnostik, `dead_code`, dan semua aturan yang disepakati/tertulis
dalam bentuk sema/HIR/MIR/LIR mencakup **semua** bentuk sintaks, tiap
bentuk diproses/dilacak sempurna; produksi binary executable **tidak**
dituntut sekarang; lowering dibangun sesudah penerimaan sintaks + alur
benar; runtime C/legacy harus benar-benar pensiun (bottleneck masa
depan); tanpa penurunan standar/penyederhanaan; kejujuran absolut —
tidak mengklaim yang belum terbukti.

**Otoritas:** PRD (`docs/design/prd/PRD.md`) + dokumen desain penulis adalah
otoritas inventaris; keputusan chat penulis yang tercatat
(`~/memory/topics/cat.md`, `MEMORY.md`) juga otoritatif dan keputusan
eksplisit yang lebih baru menang atas teks PRD basi. Setiap konflik
PRD vs kode/SPEC/desain/keputusan ditandai **[conflict]** dengan sumber
persisnya, **tidak** diselesaikan/dikarang/disederhanakan di dokumen
ini. `SPEC.md` adalah referensi subset terimplementasi, bukan otoritas
desain; `docs/compiler/STATUS.md` keadaan implementasi; ledger G2
`docs/design/FEATURE-STATUS.md` (509 ID: 101 `[diterima compiler]`,
284 `[diputuskan]`, 124 `[diusulkan]` pada rekonsiliasi 26 Des 2026
basis `ecb1fe60`) tetap ledger
label per irisan — dokumen ini inventaris per **bentuk sintaks**, bukan
ledger label kedua, dan tidak menaikkan label G2 apa pun.

## Cara membaca

Status per lapisan: `●` diterima + divalidasi/dilacak pada lapisan itu
dengan bukti fixture/tes; `◐` parsial/terbatas (subset teruji saja,
batasnya disebut); `✕` ditolak jujur dengan diagnostik berkode;
`○` **celah**: bentuk diterima/disebut otoritas tetapi tidak terlacak
pada lapisan itu (termasuk dibuang diam-diam); `—` tidak berlaku;
`?` belum terbukti pada audit ini. Kolom MIR→LIR menilai representasi
MIR + lowering LIR saja, **bukan** klaim eksekusi native/backend
(sesuai arahan frontend-first). Kolom Diag adalah kode yang benar-benar
dihasilkan `compiler/claw_frontend/diagnostics/diagnostics.cpp` hari ini
(pemetaan per-stage, lihat §Diagnostik), bukan kode ideal per bentuk.

Verifikasi mekanis: `python3 compiler/claw_tests/semantic/audit_frontend_inventory.py`
mengekstrak AST struct, TokenKind, keyword, varian MirInst/LirInst,
kode CAT, dispatch per lapisan, dan hitungan fixture langsung dari
tree, lalu menggagalkan diri bila ada AST struct/TokenKind/kode
CAT/MirInst/LirInst yang tidak disebut dokumen ini atau fixture yang
dikutip tidak ada. Angka di bawah direkonsiliasi 26 Des 2026 pada
basis `ecb1fe60` (batch integrasi 28) dengan skrip yang sama; baris bentuk
yang terbukti basi terhadap basis itu diperbaiki di rekonsiliasi
yang sama, bagian [conflict]/probe bertanggal dibaca sebagai catatan
tanggalnya, bukan keadaan kini.
Sejak 20 Des 2026 audit ini dan guard inventaris bentuk sintaks
(`compiler/claw_tests/semantic/run_syntax_inventory_guard.py`, dipulihkan dari probe
divergensi yang dihapus Fase 4) berjalan di ctest kedua varian build
dan di `compiler/claw_tests/run_all_tests.sh` — bentuk sintaks baru tidak bisa lagi
mendarat tanpa terlacak diam-diam. Pada pemulihan itu audit menemukan
21 nama belum disebut dokumen ini (node/token closure, f-string,
bitwise, annotation `@`, TypeBound dari irisan keputusan final);
baris-baris terkait kini menyebutnya. Hitungan mekanis diverifikasi ulang
26 Des 2026 pada basis `ecb1fe60` dengan
`python3 compiler/claw_tests/semantic/audit_frontend_inventory.py`:
59 AST struct, 94 TokenKind (37 keyword), MirInst/LirInst 22/26,
31 kode CAT (termasuk CAT0005 config), 1338 fixture semantik
(847 `revise_bad_*`), 110 baris bentuk.

## Angka mekanis (basis ecb1fe60, rekonsiliasi 26 Des 2026)

| Objek | Hitungan | Sumber |
|---|---|---|
| AST struct di `ast.h` | 59 (Expr/Stmt/Decl + node pendukung/pattern/tipe/modul; rincian per node dicetak skrip audit) | `compiler/claw_frontend/ast/ast.h` |
| TokenKind | 94 (37 keyword) | `compiler/claw_frontend/lexer/lexer.h`, keyword di `lexer.cpp` |
| MirInst / LirInst | 22 / 26 varian; MirDecl/LirDecl 4/4 | `compiler/claw_ir/mir/mir.h`, `compiler/claw_ir/lir/lir.h` |
| Kode CAT di compiler | 31: CAT0000 CAT0001 CAT0002 CAT0003 CAT0004 CAT0005 CAT0007 CAT0008 CAT0101–CAT0119 CAT0200 CAT0201 CAT0202 CAT0301 (CAT0005 = config `claw.toml`/`claw.yaml` invalid, 25 Des 2026; ember semantik lama pensiun 24 Des 2026) | grep `compiler/**/*.cpp` |
| Fixture semantik | 1338 `.cat` di `compiler/claw_tests/semantic/fixtures/` (847 `revise_bad_*`), rekonsiliasi 26 Des 2026 basis `ecb1fe60` | `find compiler/claw_tests/semantic/fixtures -name '*.cat'` (rekursif, sama dengan audit) |
| Baris bentuk inventaris | 110 (`F-LEX` 12, `F-TYPE` 20, `F-DECL` 22, `F-STMT` 16, `F-EXPR` 22, `F-PAT` 9, `F-BUILTIN` 9) | dokumen ini, dihitung skrip |

Fakta dispatch yang menentukan banyak status di bawah (dari skrip +
baca kode):

- **LIR tidak menyentuh AST sama sekali** (0 referensi node AST);
  LIR mengonsumsi MIR lewat `std::visit` exhaustif atas 22 MirInst di
  `compiler/claw_ir/lir/lir_lower.cpp` — varian MIR baru yang belum
  ditangani LIR gagal compile. Ini jaminan terkuat antar-lapisan.
- **MIR expr dispatch lengkap** untuk bentuk yang diterima sema;
  fallback diam lama (`<expr>`/stmt dilewati) **tersegel 22 Des 2026**
  menjadi error internal bernama (`mir_seal.cpp`/`throwMirInternal`);
  BlockStmt bukan statement sumber (F-STMT-14).
- **HIR adalah emitter teks analyzed-AST, bukan tahap pipeline/cek
  ownership**: `emitDecl` menangani Fn/Shape/Choice/Implements/
  Contract/Static lalu `throwUnhandledHirNode` untuk yang tak dikenal;
  ada `hir.implements`/`hir.contract`/`hir.static`. Bukti HIR 4 fixture
  golden (`revise_choice_resolution`, `revise_hir_completeness`,
  `revise_numeric_literals`, `revise_tuples`).
- **Sema `analyzeDecl`** hanya FnDecl + metode ImplementsDecl;
  Shape/Choice/Static/Contract ditangani jalur registrasi top-level
  (`sema_top_level.cpp`), tetapi **body metode ContractDecl tidak
  pernah dianalisis** sema/ownership/HIR/MIR (lihat F-DECL-08).
- **Ownership `checkDecl`** hanya FnDecl + metode ImplementsDecl.
- **Parser tidak pernah mengonstruksi IfStmt/PickStmt**:
  `parseIf()`/`parsePick()` di `parser_statements.cpp` tidak dipanggil
  dari mana pun; `if`/`pick` sebagai statement menjadi
  ExprStmt(IfExpr/PickExpr). Seluruh cabang IfStmt/PickStmt di
  sema/ownership/HIR/MIR/dead_code adalah kode mati terhadap sumber
  hari ini (dilacak, tetapi tak terjangkau).
- **Token yatim:** Bang dilex tetapi parser tidak pernah
  mengonsumsinya (postfix `!` staged, F-EXPR-21); KwForeign dikonsumsi
  parser deklarasi `foreign c` sejak irisan foreign. KwFail dihapus 21 Des 2026:
  `fail` identifier biasa (`revise_fail_identifier.cat`).

## [conflict] — daftar menonjol dan resolusinya 19 Des 2026

Setiap butir: sumber otoritas vs keadaan kode/SPEC, persisnya, pada
audit dasar. **Pembaruan rekonsiliasi 19 Des 2026:** 13 keputusan final
penulis dan revisi Arena kini tercatat sebagai PRD §22 (sintaks Cat
sebenarnya; contoh dokumen sumber hanya ilustrasi). Butir 1–8 dan
10–15 tertutup sebagai **keputusan desain** oleh §22 — celah
implementasi per baris bentuk di bawah tidak berubah dan tidak ada
label G2 yang naik. Butir 9 tertutup sebagian (`Unit` diputuskan
sebagai nilai; aritmetika `Char` tetap terbuka). Butir 16 (runtime
C/legacy) tidak dicakup keputusan ini; **tertutup Fase 3 20 Des 2026** (runtime C + backend legacy clang pensiun; tidak ada flag pemilih backend, opsi tak dikenal ditolak generik; Fase 4 slice 2–4 selesai 20 Des 2026: token `llvm-direct`/`llvm-object` pensiun tanpa jeda deprekasi (sejak 23 Des 2026 opsi build tak dikenal generik), ekor link `clang` eksternal dan emitter teks dihapus, `claw llvm` mencetak IR terverifikasi builder direct (admission sama dengan build), alias lama perintah IR pensiun (sejak 23 Des 2026 perintah tak dikenal generik), varian frontend-only menolak `claw llvm` secara jujur. Satu-satunya backend `llvm-direct-lld` (tanpa `clang` eksternal).). Teks butir
asli dipertahankan sebagai catatan audit; baris **Resolusi** sesudah
tiap butir adalah keadaan sesudah §22. **Rekonsiliasi 26 Des 2026:**
kalimat keadaan-implementasi di teks asli butir ("belum berubah",
"tidak ada token", "belum ada") adalah snapshot 19 Des dan sebagian
besar sudah disupersede implementasi 20–25 Des; keadaan kini dibaca
dari baris bentuk di bawah + lampiran sintaks basis `ecb1fe60`, bukan
dari teks asli butir. Yang tetap terbuka apa adanya: aritmetika/
iterasi Char, generic `of`, CStr foreign + kunci link, visibilitas
field view non-share, `get_mut(...) = nilai`, JIT/PGO/target-CPU,
zero-size count-only menyusul.

1. **[conflict — tertutup 24 Des 2026] `foreign c` (PRD §15, v1) vs kode + signature claw.toml.**
   PRD §15: "`foreign c`: jadi bentuk resmi deklarasi fungsi C" dan
   "claw.toml hanya menyimpan opsi link (pustaka, path), bukan
   signature. Signature ganda di toml dan source = error." Kode:
   KwForeign dilex, parser tidak punya jalur foreign (error generik
   top-level); jalur hidup justru signature dependensi di `claw.toml`
   (legacy), tanpa kunci link. Tercatat persis sebagai konflik di
   `~/memory/topics/cat.md` (CAT FOREIGN, 12 Des): "Konflik legacy vs
   PRD: PRD melarang signature di claw.toml, jalur hidup justru dari
   situ, tidak ada kunci link — [conflict] keputusan desain teratifikasi."
   SPEC.md/STATUS.md jujur menyebut `foreign c` staged. Belum ada
   keputusan desain teratifikasi yang menutupnya; eskalasi foreign penuh berdiri.
   **Resolusi 19 Des 2026 (PRD §22 butir 6):** diputuskan — signature hanya di `foreign c { ... }` di kode, `claw.toml` hanya penautan. **Pembaruan 21 Des 2026:** `foreign c` terparse/terlacak frontend (19 Des) dan irisan skalarnya ter-lower native melawan libc default (panggilan hanya di `raw { }`). **Pembaruan 26 Des 2026 (keputusan desain teratifikasi):** parameter `raw CStr` pinjaman dari `as_c_str()` -> `Result[raw CStr, CStrError]` native terkurung argumen foreign di `raw` (interior NUL/view tak berterminator `Fail` bernama, tanpa alokasi/salinan), return `raw CStr`/callback/variadic tetap `CAT0115`, dan `[link] libraries = [...]` menautkan nama pustaka polos tervalidasi termasuk libm; search path belum diputuskan. **Pembaruan 24 Des 2026:** entri signature di `claw.toml` dihapus total (breaking); entri berbentuk signature adalah error generik kunci config tak dikenal yang menutor `foreign c` di kode. Butir ini tertutup.
2. **[conflict] Annotation bawaan v1 (PRD §15) vs tidak ada token `@`.**
   PRD §15: "Untuk v1, hanya annotation bawaan compiler:
   `@constructor`, `@test`, `@deprecated`" dan §1 "`new` otomatis lewat
   `@constructor` wajib ada sebelum rilis v1". Lexer tidak punya token
   `@`; tidak ada bentuk annotation apa pun yang terparse. SPEC tidak
   mengklaimnya. Ini kewajiban v1 yang belum mulai, bukan staging
   yang dinyatakan PRD.
   **Resolusi 19 Des 2026 (PRD §22 butir 7):** diputuskan — annotation wajib `@`, tak dikenal adalah error, `@derive(Show, Default)` bergabung dengan bawaan. Implementasi belum berubah: tidak ada token `@`.
2. **[tertutup 19 Des 2026] Annotation bawaan v1 (PRD §15).**
   Final ratified design decision poin 7: annotation wajib `@`, tak dikenal
   error. Terimplementasi daftar tertutup `@constructor`/`@test`/
   `@deprecated` (G2-PRD-6-KEPUTUSAN-FE1); `@derive`/`@inline` tetap
   tak dikenal sampai diratifikasi — konflik arah dokumen keputusan
   poin 3 vs daftar tertutup PRD §15 awaiting a design decision.
3. **[conflict] Generic function + `with` bounds (PRD §13) vs parser.**
   PRD §13 contoh `fn largest[T with Comparable](a: T, b: T) -> T`.
   `parseFnDeclaration` tidak memparse daftar parameter tipe sama
   sekali; `parseTypeParameterList` (shape/choice/implements/contract)
   hanya nama telanjang, tanpa `with`. Bentuk PRD tidak terparse.
   **Resolusi 19 Des 2026 (PRD §22 butir 1):** diputuskan — `fn f[T](...) with T: Contract`, cek badan saat definisi, monomorphization, argumen tipe eksplisit boleh; bentuk `[T with C]` superseded. Implementasi belum berubah.
4. **[conflict] `implements X with Add[X]` + orphan rule (PRD §13) vs
   parser/sema.** PRD §13: `implements Vector2 with Add[Vector2]`,
   orphan rule, duplikat pasangan (Tipe, Kontrak) = error. Parser
   hanya menerima nama kontrak telanjang sesudah `with` (tanpa argumen
   generic); grep `orphan` di compiler = 0 — aturan lokasi tidak
   ditegakkan. SPEC tidak mengklaim orphan.
   **Resolusi 19 Des 2026 (PRD §22 butir 2):** diputuskan — `implements` generik berkendala, orphan rule, tumpang tindih ditolak saat definisi, tanpa specialization. Penempatan persis klausa kendala pada `implements` dipin sebelum parser. Implementasi belum berubah.
5. **[conflict] Payload choice tanpa nama (PRD §4) vs parser bernama.**
   PRD §4: `choice Shape { circle(Float64), rect(Float64, Float64),
   none }`. Parser mewajibkan `nama: Tipe` per payload
   (`consumeNameToken("Expected payload name")` lalu `:`), jadi contoh
   PRD persis tidak terparse. Belum ditemukan keputusan desain teratifikasi yang
   mengubah bentuk payload menjadi bernama.
   **Resolusi 19 Des 2026 (PRD §22 butir 8):** diputuskan — payload hanya posisional, nama field lewat shape pembungkus. Implementasi berlawanan hari ini (parser mewajibkan bernama); migrasi fixture pekerjaan tersendiri.
6. **[conflict] Operator grup C/D (PRD §6) vs tidak ada token.**
   Tabel normatif PRD §6 memuat postfix `!`, unary `~`, `<<` `>>`,
   `&` `^` `|`, `is`; grup C (bitwise) dan D (`as`, `is`, `in`, range)
   bertahap, milestone v0.5 (PRD §18). Lexer tidak punya token
   `& | ^ ~ << >>` dan tidak ada keyword `is`; Bang dilex tetapi parser
   tidak mengonsumsinya. `as`/`in`/range sudah ada. SPEC jujur:
   "Bitwise operators, `as` casts, `is`, postfix `!` ... must not be
   inferred" (sebagian kalimat itu kini basi untuk `as`, yang sudah
   terimplementasi — lihat butir 12).
   **Resolusi 19 Des 2026 (PRD §22 butir 9):** diputuskan — bitwise di atas perbandingan, overshift panic semua mode, `>>` aritmetik bertanda/logika tak bertanda, `is` hanya uji varian `choice` (bukan alamat `ref`). Implementasi belum berubah: tidak ada token.
5. **[tertutup 19 Des 2026] Payload choice posisional (PRD §4).**
   Keputusan desain final teratifikasi poin 8: payload hanya posisional; bernama di
   deklarasi/pattern/konstruksi ditolak berkode + hint shape. Repo
   dimigrasi; contoh PRD §4 kini terparse persis.
6. **[tertutup sebagian 19 Des 2026] Operator grup C/D (PRD §6).**
   Final ratified design decision poin 9: bitwise `& | ^ ~ << >>` (+compound)
   dan `is` uji varian terimplementasi backend default, overshift defect
   semua mode. Postfix `!` tetap belum ada token konsumsi parser —
   sisa grup D di luar irisan ini.
7. **[conflict] Closure (PRD §20.5) vs tidak ada sintaks.**
   PRD §20.5 memutuskan capture default meminjam (`ref`), `move`
   mengambil kepemilikan, `return` keluar dari closure — tetapi tidak
   ada bentuk sintaks closure di PRD maupun parser, dan tabel
   milestone §18 tidak menjadwalkannya. STATUS menyebut closures
   belum tersedia. Keputusan semantik tanpa bentuk = terbuka.
   **Resolusi 19 Des 2026 (PRD §22 butir 10):** diputuskan — `|x| x * 2`, `|x, y| -> { ... }`, tangkapan pinjam, `move |x| ...` milik, closure lolos wajib `move`, tipe fungsi `fn(Int32, Int32) -> Int32`. Irisan frontend terimplementasi (parser/sema/ownership/HIR/MIR/LIR tag `Closure.*`, fixture `closure_fstring/`); lowering native ditolak bernama di admission.
8. **[conflict] F-string: PRD §18 v0.4 vs keputusan desain teratifikasi 18 Des.**
   PRD §12 menunda f-string/interpolasi; PRD §18 tetap mencantumkan
   f-string di v0.4. Keputusan chat keputusan desain teratifikasi 18 Des 2026
   (`MEMORY.md`): "F-string f\"\" dibahas nanti kalau sudah sampai
   tahapnya" — lebih baru, menang atas jadwal v0.4. Kode: tidak ada
   f-string. Ditandai konflik agar jadwal PRD tidak dibaca sebagai
   janji v0.4.
   **Resolusi 19 Des 2026 (PRD §22 butir 11):** diputuskan — `f"...{expr}..."`, `{{`/`}}` literal, ekspresi wajib `Show`, **tanpa mini-bahasa format** (revisi eksplisit dari ringkasan `{expr:spec}`); penundaan 18 Des dan jadwal v0.4 superseded sebagai keputusan bentuk. Implementasi belum dimulai.
9. **[conflict] Aritmetika Char + Unit-sebagai-nilai: terbuka, eskalasi
   penulis.** SPEC menolak aritmetika Char dan Unit tersimpan; PRD §8
   menetapkan `()` = Unit dan tuple satu elemen `(a,)` tanpa membatasi
   Unit hanya return. `~/memory/topics/cat.md` (pematangan 15–16 Des):
   "aritmetika Char ditolak (hidupkan perlu desain cek scalar teratifikasi),
   Unit nilai penuh keputusan semantik baru". Belum diputuskan;
   penolakan hari ini jujur bernama, bukan keputusan desain final.
   **Resolusi sebagian 19 Des 2026 (PRD §22 butir 12):** `Unit`/`()` diputuskan sebagai nilai yang boleh disimpan dan fn tanpa tipe kembalian mengembalikan `Unit` (implementasi masih menolak `Unit` tersimpan); `Char` scalar dan `String` tak terindeks bilangan ditegaskan. **Aritmetika `Char` tetap terbuka** — tidak diputuskan butir ini.
10. **[conflict] Overflow debug defect + `checked_*`/`wrapping_*`/
    `saturating_*` + `x.to[T]()` (PRD §6/§19/§20.2) vs kode.**
    PRD: debug overflow = defect, release wrap; API eksplisit
    `checked_*` dst.; `x.to[Int8]() -> Maybe`. Kode: tidak ada profil
    debug/release bahasa yang bisa dipilih (SPEC/STATUS menyatakan
    staged), grep `checked_`/`wrapping_`/`saturating_` di sema/IR = 0.
    Pembagi nol defect sudah sesuai PRD §6 (keputusan 18 Okt 2026).
   **Resolusi 19 Des 2026 (PRD §22 butir 13):** diputuskan — overflow panic semua mode termasuk release, bagi nol panic, `checked_*`/`wrapping_*`/`saturating_*` eksplisit, cek keamanan dipertahankan di release (memutuskan benturan efisiensi-vs-Safe); kebijakan wrapping release superseded. Terimplementasi 19 Des 2026 backend default (PR #54, `G2-PRD-22-OVERFLOW` `[diterima compiler]`); pilihan semantik tak-terenumerasi (enumerasi add/sub/mul/div/rem/neg, `checked_rem(MIN, -1)` = `Some(0)`, cast `as` perubahan tanda defect, `checked_div`/`checked_rem` nol = `None`, wrapping/saturating div/rem nol tetap defect) diratifikasi desain 19 Des 2026 23:54 WIB.
11. **[conflict] Koleksi umum PRD §2 vs subset plain-scalar.**
    PRD §2: `Array[T, N]`, `vec[]`, `set()`, `map{}`, `Queue.new()`
    umum. Kode: Array elemen hanya Int32/UInt8/Id[T]; Vec/Span hanya
    plain scalar + Id[T]; `set(...)`/`map{...}` ditolak bernama staged
    di parser; Queue ditolak staged. SPEC/STATUS jujur soal batas ini;
    konfliknya dengan permukaan PRD §2 yang umum, bukan dengan
    kejujuran docs. Push/pop Vec diratifikasi desain 19 Des (PRD §2
    diperbarui) dan terimplementasi — bukan konflik.
   **Resolusi 19 Des 2026 (PRD §22 butir 5):** diputuskan — elemen `Array`/`Vec`/`Set`/`Map`/`Arena` bebas termasuk drop urutan terbalik, indeks pinjam, `replace` memindah keluar. Implementasi frontend kini melacak elemen bebas + `replace` (lowering drop glue/storage ditolak bernama di admission); kontrak hash/kesamaan kunci `Set`/`Map` tidak dicakup keputusan ini.
12. **[conflict] Kalimat SPEC basi soal `as`.** SPEC bagian operator:
    "Bitwise operators, `as` casts, `is`, postfix `!`, and a complete
    overload system must not be inferred from the approved future
    operator table." Padahal SPEC sendiri di bagian modul dan PRD §17/
    keputusan desain teratifikasi 18 Des menetapkan `as` casting terimplementasi
    (saturating float→int, truncate int→int release, Char bukan
    target). Kalimat operator itu bertentangan dengan SPEC sendiri +
    kode. Perbaikan docs trivial diusulkan, tidak dilakukan diam-diam
    di audit ini selain dicatat (lihat §Rekomendasi).
   **Resolusi 19 Des 2026:** kalimat SPEC itu sudah diluruskan (`as` terimplementasi) dan SPEC kini juga mencatat penyempitan `as` di luar rentang diputuskan panic semua mode (§22 butir 13), belum terimplementasi.
12. **[tertutup 19 Des 2026] Kalimat SPEC basi soal `as`/bitwise/`is`.**
    SPEC bagian operator kini mendokumentasikan bitwise, `is`, dan
    `as` sesuai implementasi; postfix `!` tetap dinyatakan belum ada.
13. **[conflict] sub-view Span (PRD §14) vs hanya Str.**
    PRD §14 contoh `val chunk = data[1..=3] // Span[Int32]`. Kode:
    range indexing hanya `Range[Int32]` atas Str (+ `get`); Span
    range indexing koleksi ditolak; method tak dikenal di Span adalah error umum bertutor `span`/`try_span` dari owner (`revise_bad_span_unknown_method.cat`).
    `docs/compiler/builtin-methods.md` mencatat perbedaan PRD ini
    sebagai "requiring design reconciliation".
   **Resolusi 19 Des 2026 (PRD §22 butir 4):** diputuskan — `x.span(a, b)` panic / `x.try_span(a, b)` `Maybe`, borrow dataflow, cek batas semua mode; indexing range koleksi untuk Span superseded, view range byte `Str` tetap. Implementasi `span(a, b)`/`try_span` selesai 20 Des 2026 backend default elemen plain-scalar/Id[T] (trap diam seperti cek batas indeks, pilihan implementasi belum ratifikasi terpisah); `span()` seluruh koleksi lama dipertahankan (konflik permukaan dicatat).
14. **[conflict] Kontrak bawaan `Show`/`Default`/`Send`/`Sync`
    (PRD §10/§20.3) vs tidak ada kontrak bawaan.**
    PRD menamai kontrak konversi teks `Show`, nilai awal `Default`
    (`Tipe.default()`), thread `Send`/`Sync`. `contract` deklarasi
    pengguna ada, tetapi tidak ada kontrak bawaan terdaftar dengan
    nama itu yang ditemukan audit ini; `Default` dicatat PRD sendiri
    sebagai item tertunda. Threading/channel roadmap pasca-v1.
   **Resolusi 19 Des 2026 (PRD §22 butir 3):** diputuskan — `Show`/`Default` kontrak stdlib + `@derive` tercek, `Send`/`Sync` turunan otomatis tak pernah manual (`Id[T]` tanpa syarat, `Arena[T]`/`Pool[T, N]` mengikuti `T`), threading sesudah v1. Implementasi belum ada.
15. **[conflict] Borrow checking dataflow (PRD §9, v0.7) vs leksikal
    primer + gerbang MIR parsial.** PRD §9 merumuskan dataflow +
    liveness + elision, `ref mut[s]` ditolak v1. Kode: checker
    leksikal `compiler/claw_ownership` primer; gerbang MIR CFG/move/borrow
    adalah cek kedua level-liveness dengan hitungan untracked
    (`claw mir-check`: untracked-drops/call-args/borrow-bindings);
    STATUS menyatakan ini bukan checker dataflow v0.7 selesai.
    Keputusan desain teratifikasi 18 Des: cek sederhana di semantic+HIR, pemeriksaan
    utama CFG/dataflow di MIR — HIR hari ini emitter teks tanpa cek
    ownership apa pun, jadi separuh kontrak penempatan itu belum
    terwujud (lihat §HIR).
   **Resolusi desain 19 Des 2026 (PRD §22 butir 5):** spesifikasi borrow adalah dataflow; pemeriksa leksikal hanya perancah yang menolak lebih banyak. Keadaan implementasi (leksikal primer + gerbang MIR parsial, HIR tanpa cek) belum berubah.
16. **[conflict — tertutup Fase 3 20 Des 2026] Runtime C/legacy vs arahan pensiun.** Arahan desain teratifikasi
    19 Des 16:42: runtime C/legacy harus benar-benar pensiun.
    Rencana `RENCANA-PENSIUN-RUNTIME-C.md` (audit main `4f413f4`):
    runtime C 680 baris hanya dipakai backend legacy clang;
    emitter teks 5.114 baris juga dipakai `llvm-object`; divergensi
    teks-vs-direct belum terenumerasi mekanis (contoh diketahui:
    `Span[Float64]` indexing, `Vec.len` pada parameter). Selama
    divergensi belum terdaftar eksak, bentuk yang hanya hidup di
    jalur teks adalah celah inventaris frontend→lowering, bukan
    sekadar utang backend.

   **Status 19 Des 2026:** butir 16 tidak dicakup 13 keputusan + revisi Arena; saat itu tetap terbuka, deprekasi legacy berkode warning dan probe divergensi Fase 0/1 dicatat di STATUS.
   **Penutupan Fase 3 20 Des 2026:** runtime C dan jalur legacy clang pensiun; tidak ada flag pemilih backend (opsi tak dikenal ditolak generik) (backend satu-satunya `llvm-direct-lld`). Varian tanpa LLVM frontend-only (check/fmt/doc/mir-check + inspeksi IR; build/run native ditolak jujur, rebuild SDK LLVM tepat 23.1.3). Fase 4 slice 2–4 selesai 20 Des 2026: token `llvm-direct`/`llvm-object` pensiun tanpa jeda deprekasi (sejak 23 Des 2026 opsi build tak dikenal generik), ekor link `clang` eksternal dan emitter teks dihapus, `claw llvm` mencetak IR terverifikasi builder direct (admission sama dengan build), alias lama perintah IR pensiun (sejak 23 Des 2026 perintah tak dikenal generik), varian frontend-only menolak `claw llvm` secara jujur. Satu-satunya backend `llvm-direct-lld` (tanpa `clang` eksternal). Windows belum backend native, CI Windows parkir; target terbukti hanya GNU/Linux x86_64. Label G2 tidak naik (74/297/124, 495 ID). Butir 16 tertutup.
   **Fase 4 selesai 20 Des 2026:** Fase 4 slice 2–4 selesai 20 Des 2026: token `llvm-direct`/`llvm-object` pensiun tanpa jeda deprekasi (sejak 23 Des 2026 opsi build tak dikenal generik), ekor link `clang` eksternal dan emitter teks dihapus, `claw llvm` mencetak IR terverifikasi builder direct (admission sama dengan build), alias lama perintah IR pensiun (sejak 23 Des 2026 perintah tak dikenal generik), varian frontend-only menolak `claw llvm` secara jujur. Satu-satunya backend `llvm-direct-lld` (tanpa `clang` eksternal). Label G2 tidak naik (74/297/124, 495 ID).

## A. Leksikal

TokenKind terdaftar di sini (77; enumerator baru sesudah audit
dasar dicakup audit mekanis): KwFn KwVal KwVar KwReturn KwIf KwElse KwLoop
KwScan KwStop KwSkip KwShape KwChoice KwView KwScope KwImport KwShare
KwSuper KwAs KwOver KwPick KwRaw KwAnd KwOr KwNot KwIn KwRef
KwMut KwTry KwForeign KwStatic KwContract KwImplements KwWith KwSelf
KwTrue KwFalse LBracket RBracket LBrace RBrace LParen RParen Colon
Equal PlusEqual MinusEqual StarEqual SlashEqual PercentEqual Arrow
Comma Dot DotDot DotDotEqual Bang EqEq NotEq Less LessEq Greater
GreaterEq Plus Minus Star Slash Percent Identifier IntLiteral
FloatLiteral StringLiteral StringError CharLiteral CharError
DocComment CommentError Eof Error.

Keyword lexer (37): fn val var return if else loop scan stop skip shape
choice view scope import share super pick raw as over and or not in
ref mut try foreign static contract implements with self true
false is. `fail` bukan keyword lagi (dihapus 21 Des 2026). Kata cadangan literal `vec`/`set`/`map` bukan keyword lexer —
Identifier yang diperlakukan khusus parser/sema (binding bernama itu
ditolak sema: `revise_bad_reserved_vec_param.cat`,
`revise_bad_reserved_set_function.cat`, `revise_bad_reserved_map_binding.cat`;
field `owner.map` tetap boleh).

| ID | Bentuk (sumber) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Bukti / catatan |
|---|---|---|---|---|---|---|---|---|
| F-LEX-01 | komentar `//`, blok `/* */` bersarang | ● | — | — | — | — | CAT0001 | `lexer_nested_valid.cat`, `lexer_unterminated_*.cat`, `compiler/claw_tests/semantic/run_lexer_comment_tests.py` |
| F-LEX-02 | doc comment `///` melekat deklarasi berikut (PRD §12) | ● | ◐ | ○ | ○ | — | CAT0007 | `revise_doc_comments.cat`; peringatan non-share/tanpa deklarasi; HIR/MIR tidak membawa dokumentasi (claw doc parse-only satu file, STATUS) |
| F-LEX-03 | identifier + aturan huruf (PRD §4): tipe kapital, lain kecil, varian pengguna kecil, Ok/Fail/Some/None kapital | ● | ● | — | — | — | CAT01xx | `revise_name_case.cat`, `revise_bad_case_*.cat`, `revise_bad_binding_true.cat`, `revise_bad_binding_false.cat`, `revise_bad_variant_true.cat` |
| F-LEX-04 | scalar case-insensitive daftar tertutup + alias Int/UInt/Float (PRD §4) | ● | ● | ◐ | ● | — | CAT01xx | `revise_builtin_type_name_case.cat`, `revise_bad_builtin_*_case.cat`; HIR mencetak tipe sema canonical |
| F-LEX-05 | literal integer desimal/0x/0b/0o, pemisah `_`, suffix `_Tipe` (PRD §11) | ● | ● | ● | ● | — | CAT0001/CAT01xx | `revise_integer_radix_literals.cat`, `revise_numeric_literals.cat`, `revise_bad_integer_*.cat` (radix digit, separator, suffix tak dikenal, overflow per lebar) |
| F-LEX-06 | literal float fraksi/eksponen/suffix; `1.` ditolak; `0..10` bukan float (PRD §7/§11) | ● | ● | ● | ● | — | CAT01xx | `revise_bad_trailing_decimal_dot.cat`, `revise_bad_float_repeated_separator.cat`; Float128 literal: F-TYPE-03 |
| F-LEX-07 | literal Char satu scalar Unicode + escape `\n \t \r \\ \' \" \0 \u{hex}` (PRD §11) | ● | ● | ◐ | ● | — | CAT0002 | `revise_char_literals.cat`, `revise_bad_char_*.cat`; HIR mencetak nilai numerik Char, bukan literalnya |
| F-LEX-08 | literal string UTF-8 Str + escape sama, NUL length-aware, tanpa raw newline (PRD §12) | ● | ● | ● | ● | — | CAT0002 | `revise_string_escapes.cat`, `revise_bad_string_*.cat`, `revise_bad_string_raw_newline.cat` |
| F-LEX-09 | f-string `f"..."` interpolasi (PRD §22 butir 11) | ● | ● | ● | ● | ○ | CAT01xx | lexer bermode nested (token FStringStart/FStringMiddle/FStringEnd, FStringError untuk bentuk rusak) + `{{`/`}}`, AST FStringExpr/FStringPart, sema wajib Show tanpa mini-bahasa format, HIR/MIR/LIR tag `FString.format`; interpolasi Show builtin lowering native ke `String` owned di backend default (`revise_fstring_native.cat`), interpolasi Show pengguna/derive ditolak bernama; fixture `closure_fstring/` |
| F-LEX-10 | raw string | ✕ | — | — | — | — | CAT0002 generik | PRD §12: tidak ada raw string di v1 — penolakan generik, bukan bernama |
| F-LEX-11 | kata di luar kosakata keyword = identifier biasa (generic `of` dikecualikan oleh keputusan desain teratifikasi 20 Des 2026) | ◐ | ◐ | — | — | — | CAT0002/CAT01xx | Tidak ada daftar kata legacy terlarang di lexer: kata non-keyword hidup sebagai identifier (probe P1: nama bebas di posisi `val` lolos check), penolakan kontekstual generik di posisi deklarasi/tipe. `of` boleh dipakai dengan penyesuaian desain saat ini; bentuk penyesuaiannya keputusan desain yang masih terbuka, tidak dipin ditolak; render MIR `Result of T, E` representasi internal |
| F-LEX-12 | nesting/chain sangat dalam | ✕ | — | — | — | — | CAT0002 | guard parser 256, rantai biner/postfix 512, cap recovery 100; `revise_bad_deep_nesting.cat` |

## B. Tipe (TypeNode)

TypeNode satu struct untuk semua: `name`, `params`, `isTuple`,
`isIntegerConst`, `viewKind` (`ref`/`ref mut`, kosakata desain; string legacy `look`/`edit` dihapus 20 Des 2026),
`scopeName`, `viewScope`. Tidak ada node tipe fungsi, tipe raw, atau
bound generik.

| ID | Bentuk (sumber) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Bukti / catatan |
|---|---|---|---|---|---|---|---|---|
| F-TYPE-01 | scalar Bool Char Unit Int8..Int128 UInt8..UInt128 USize Float32 Float64 | ● | ● | ● | ● | — | CAT01xx | SPEC daftar tertutup; Unit nilai tersimpan: F-TYPE-02 |
| F-TYPE-02 | `Unit` / `()` tersimpan (binding/param/field/payload/tuple/Maybe/ref/static) | ● | ● | ● | ● | — | CAT01xx | §22 butir 12 irisan scalar-final: Unit nilai frontend (`scalar_final/revise_unit_value.cat`, `revise_unit_binding.cat`, `revise_unit_tuple_element.cat`), `==`/`!=` lowering konstan; elemen koleksi Unit (`Array`/`Vec`/`Span`, payload Arena/Pool, slot dummy 1 byte) dan lowering Unit tersimpan native exact debug+release 21 Des 2026 (`revise_unit_collections.cat`). |
| F-TYPE-03 | `Float128` | ● | ◐ | ◐ | ○ | — | CAT01xx | nama dikenal; lowering staged v0.4 ditolak bernama di admission/static/Arena payload; sema menerima sebagian posisi — batas persis per posisi belum terinventarisir fixture-per-posisi |
| F-TYPE-04 | `Str` view borrowed / `String` owned move-only (PRD §12) | ● | ● | ● | ● | — | CAT01xx/CAT0200 | `revise_bad_str_*.cat` (escape, field, generic storage), `revise_bad_string_*.cat`; storage generik Str/String ditolak |
| F-TYPE-05 | tipe tuple `(T, U)`, singleton `(T,)`, grouping `(T)` (PRD §8) | ● | ◐ | ● | ◐ | — | CAT01xx | `revise_tuples.cat` native, `revise_bad_tuple_*.cat`; owned/view/generic element terbatas |
| F-TYPE-06 | `ref T` / `ref mut T` | ● | ● | ● | ● | — | CAT0200/CAT0202 | path-based borrow; return ref mut ditolak sema; `revise_bad_ref_mut_*.cat`, `revise_field_borrow_paths.cat` |
| F-TYPE-07 | `ref[s] T` scoped + elision satu param ref (PRD §9) | ● | ● | ● | ● | — | CAT01xx | `revise_scope_refs.cat`, `revise_scoped_type_propagation.cat`, `revise_bad_scoped_*.cat` |
| F-TYPE-08 | `ref mut[s] T` | ✕ | — | — | — | — | CAT0002 | ditolak parser bernama sesuai PRD §9 v1: "`ref mut[s]` is not supported" |
| F-TYPE-09 | generik `Name[Args]` shape/choice pengguna | ● | ◐ | ◐ | ◐ | — | CAT01xx | nested generic butuh expected concrete type; `revise_nested_scoped_generic.cat`, `revise_bad_nested_scoped_generic_*.cat`; generic fn: F-DECL-03 |
| F-TYPE-10 | `Array[T, N]` N literal (PRD §2) | ● | ◐ | ● | ● | — | CAT0002/CAT01xx | elemen bebas termasuk drop terlacak frontend (§22 butir 5), lowering native untuk elemen yang ter-resolve native (termasuk owned drop), elemen tak ter-resolve ditolak bernama di admission; `revise_span_range_frontend.cat`, `revise_bad_fixed_array_*.cat`. |
| F-TYPE-11 | `Range[T]` integer/Char; float/mixed ditolak (PRD §7) | ● | ● | ● | ● | — | CAT01xx | `revise_bad_range_*.cat`; string range hanya Range[Int32]: F-EXPR-14 |
| F-TYPE-12 | `Span[T]` / `Vec[T]` elemen bebas | ● | ◐ | ● | ● | — | CAT01xx | elemen owned/agregat terlacak frontend dan lowering native untuk elemen yang ter-resolve native (termasuk owned); borrowed/Float128 ditolak check `revise_bad_vec_element_staged.cat`, `revise_bad_span_element_staged.cat` |
| F-TYPE-13 | `Set[T]` `Map[K,V]` `Queue[T]` | ● | ● | ● | ● | ● | CAT01xx | tipe/storage/field Set/Map/Queue native buffer urutan-insertion (layout 24 byte sama Vec), literal/metode/scan native exact debug+release `revise_set_map_queue_native.cat`; literal Queue/`Queue.new()` ditolak bernama bertutor `Queue[T].default()` + `push` |
| F-TYPE-14 | `Result[T,E]` `Maybe[T]` must-use (AGENTS/PRD §5) | ● | ● | ● | ● | — | CAT01xx | `revise_maybe.cat`, `revise_error_handling.cat`, `revise_bad_unused_result.cat`, `revise_bad_unused_maybe.cat`, `revise_ignore_must_use.cat` |
| F-TYPE-15 | `Anchor[T]` sel heap stabil | ● | ◐ | ● | ● | — | CAT01xx | `revise_anchor.cat`, `revise_bad_anchor_*.cat`; nested payload terbatas |
| F-TYPE-16 | `Arena[T]` `Id[T]` `ArenaError` final (PRD §21, penulis 19 Des) | ● | ● | ◐ | ● | — | CAT01xx | `compiler/claw_tests/semantic/fixtures/arena_final/`; `Pool[T, N]` API identik Arena, lowering inline native di backend default (F-BUILTIN-06); nama associated tak dikenal di Arena adalah error konstruktor generik bertutor `Arena[T].new()`, `bump` bukan bagian desain; HIR mencetak sebagai call/member biasa, tanpa node khusus |
| F-TYPE-17 | `Never` (cabang return/defect, PRD §3) | ○ | ● | ◐ | ● | — | — | tidak bisa ditulis pengguna — probe P2: `-> Never` ditolak `error[CAT01xx]: Unknown type: Never`; internal sema/MIR |
| F-TYPE-18 | tipe fungsi `fn(A) -> R` / closure | ● | ● | ● | ● | ○ | CAT01xx | §22 butir 10: tangkapan pinjam/move, escape wajib move (simpan langsung CAT0114 di check, lewat parameter/method/generik/share/dispatch bound-contract CAT0202 di check dari ringkasan param-escape sensitif-instansiasi MIR; instansiasi bound yang hanya memanggil tetap sah), panggilan nilai fn-type; lowering native tangkapan pinjam skalar/agregat plain dan tangkapan `move` owned/agregat (mutasi persisten lewat slot environment), tangkapan pinjam owned dan signature owned/agregat ditolak bernama; fixture `closure_fstring/`, `revise_closure_owned_native.cat` |
| F-TYPE-19 | tipe raw/foreign `raw CStr`, Addr/RawPtr/Fn (PRD §15) | ◐ | ● | ● | ● | — | CAT0115 | [conflict] butir 1; `raw CStr` hanya parameter `foreign c` dari payload `as_c_str()` -> `Result[raw CStr, CStrError]` terkurung raw/foreign (keputusan desain teratifikasi 26 Des 2026, native exact), anotasi/return/simpan/capture ditolak bernama, Addr/RawPtr/RawMut/OwnedCStr tetap ditolak bernama |
| F-TYPE-20 | `Self` receiver | ● | ● | ◐ | ● | — | CAT01xx | ditutup 21 Des 2026: `Self` di luar contract/implements ditolak bernama+tutor (`revise_bad_self_outside_contract.cat`); di dalam signature/body implements + signature contract tetap sah; nama internal telanjang `Fn`/`Tuple` juga ditolak bernama (`revise_bad_bare_fn_type.cat`, `revise_bad_bare_tuple_type.cat`), bentuk sah `fn(A) -> R` / `(A, B)` |

## C. Deklarasi (Decl: FnDecl ShapeDecl ChoiceDecl ImplementsDecl ContractDecl StaticDecl; ImportDecl; ModuleDecl)

| ID | Bentuk (sumber) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Bukti / catatan |
|---|---|---|---|---|---|---|---|---|
| F-DECL-01 | `fn name(params) -> T { body }`, return dihilangkan = Unit, argumen posisional (PRD §1) | ● | ● | ● | ● | ● | CAT01xx | named argument ditolak bernama CAT0002 + hint posisional/shape (19 Des 2026, `revise_bad_choice_named_payload_construct.cat`); param >4 lint PRD §1 tidak ada |
| F-DECL-02 | `fn` tanpa body di top-level / metode `implements` | ● | ● | — | — | — (exempt) | CAT01xx | **ditutup 21 Des 2026**: fn/metode implements tanpa body ditolak bernama+tutor di sema (`revise_bad_fn_without_body.cat`, `revise_bad_implements_method_without_body.cat`); body-less sah hanya metode contract + signature `foreign c`. Probe P5 lama: ghost lolos + MIR kosong + param owned bocor |
| F-DECL-03 | generic fn `fn f[T](...) with T: Contract` (PRD §22 butir 1) | ● | ● | ● | ● | — | CAT01xx | irisan frontend generik: bound (AST TypeBound) dicek saat definisi, inferensi/argumen tipe eksplisit, instansiasi dilacak HIR/MIR/LIR (`generic_contracts/`); ejaan lama `[T with C]` ditolak; lowering native monomorphization irisan 1-3 (fn bebas dan metode generik, argumen tipe konkret termasuk owned/agregat, bound builtin dan kontrak pengguna, closure yang menyebut parameter tipe diinstansiasi per argumen konkret) eksekusi; tangkapan carrier `ref T` dan signature owned pada argumen owned staged bernama. |
| F-DECL-04 | receiver `self` / `self: ref` / `self: ref mut` / `self: Tipe` | ● | ● | ◐ | ● | — | CAT01xx | `revise_bad_implements_mut_on_val.cat`; HIR mencetak param tanpa penanda receiver khusus |
| F-DECL-05 | `shape Name[T] { share? field: T }`, field borrowed dilarang | ● | ● | ● | ● | ○ | CAT01xx | `revise_bad_shape_ref_field.cat`, `revise_bad_shape_*_name.cat` (nama builtin cadangan); visibilitas field ditegakkan 22 Des 2026: field non-`share` privat modul pendefinisi (baca/tulis/borrow lintas modul ditolak CAT01xx + hint, view shape dikecualikan sementara — permukaan terpisah dari literal view yang ditutup 22 Des 2026, belum diputuskan), `revise_cross_module_fields`, `revise_bad_cross_module_private_field_*`; shape privat nol-referensi dilaporkan CAT0301 sejak 22 Des 2026 (`revise_dead_code_decls.cat`), field privat tak pernah dibaca juga, dengan guard share/derive-Show/view |
| F-DECL-06 | `view shape Name[s] { ... }` lokal + `share view shape` + literal `Name[s] { ... }` hanya modul pendefinisi | ● | ● | ● | ● | ○ | CAT01xx | `revise_view_shape_scope.cat`, `revise_bad_view_shape_*.cat`; literal view lintas modul ditolak outright 22 Des 2026 (keputusan desain teratifikasi), konstruksi luar modul lewat `share fn` factory (`revise_scoped_workspace`, `revise_bad_cross_module_view_literal`) |
| F-DECL-07 | `choice Name[T] { tag, tag(T) }` varian kecil, payload posisional saja | ● | ● | ● | ● | ○ | CAT0002/CAT01xx | keputusan desain final teratifikasi 19 Des 2026 poin 8 menutup [conflict] butir 5: payload bernama di deklarasi/pattern/konstruksi ditolak bernama + hint bungkus shape (`revise_choice_positional_payload.cat`, `revise_bad_choice_named_payload_*.cat`); fixture lama dimigrasi ke posisional; choice privat nol-referensi dan varian tak pernah dibangun dilaporkan CAT0301 sejak 22 Des 2026 (guard `@derive(Default)`/`share`) |
| F-DECL-08 | `contract Name[T] { fn ... }` signature saja | ● | ● | ◐ | ○ | ○ | CAT0002/CAT01xx | signature divalidasi; **body metode ditolak bernama di parser sejak 21 Des 2026** (`revise_bad_contract_method_body.cat`) — contract bukan default method, implementasi di `implements`. HIR mencetak signature; MIR tanpa representasi contract. Probe P6 lama: body buruk lolos check |
| F-DECL-09 | `implements Name[T] { fn ... }` metode | ● | ● | ● | ● | ○ | CAT01xx | metode dianalisis + di-lowering MIR sebagai `Name.method`, HIR mencetak `hir.implements` + metode (baris lama yang menyebut dibuang sudah basi, terverifikasi 22 Des 2026); metode inheren privat tak terjangkau dilaporkan CAT0301 (22 Des 2026), metode contract/share root dispatch |
| F-DECL-10 | `implements Name with Contract`, generik `implements Box[T] with Show with T: Show` (PRD §22 butir 2) | ● | ● | ● | ● | ○ | CAT01xx | irisan frontend generik: orphan rule, overlap generik-vs-konkret dan derive-vs-manual ditolak, tanpa specialization (`generic_contracts/`); pin ejaan `with` ganda menunggu ratifikasi desain; lowering metode generik staged bernama. |
| F-DECL-11 | `share fn/shape/choice/contract` export; hanya share bisa diimport (keputusan desain teratifikasi 18 Des; contract 22 Des 2026) | ● | ● | ◐ | ● | — (exempt) | CAT0003/CAT01xx | `revise_bad_private_item_import`, `revise_bad_private_type_export`; `share fn` di dalam `implements` mengekspor method itu bersama shape-nya (21 Des 2026); blok inherent pada tipe impor = orphan ditolak bernama (22 Des 2026, `revise_bad_cross_module_orphan_inherent`); `share contract` diekspor-diimpor dengan identitas modul pendefinisi (alias = kontrak sama, nama sama modul lain = kontrak beda) dan implementasi manual menyeberang bersama share shape/contract-nya (`revise_cross_module_contracts`, `revise_cross_module_contract_bounds`, `revise_same_name_contracts`); HIR mencetak `share` sejak 22 Des 2026 |
| F-DECL-12 | `share implements` ditolak / `share contract` diekspor | ● | ● | ◐ | ● | — | CAT0002 | `share implements` tetap ditolak bernama+tutor di parser sejak 21 Des 2026 (`revise_bad_share_implements.cat`) karena blok implements bukan item impor; `share contract` diterima dan diekspor-diimpor sejak keputusan desain teratifikasi 22 Des 2026 (`revise_share_contract.cat`, `revise_cross_module_contracts`); `share fn` di implementasi contract ditolak karena implementasi diekspor sebagai satu unit. Probe P7 lama: share dibuang diam-diam, nol efek |
| F-DECL-13 | `static name: T = literal` scalar whitelist + `Pool[T, N]` payload tanpa drop dengan `take()`, nama kecil (PRD §20.6, §22 butir 14) | ● | ● | ● | ● | ○ | CAT01xx | `revise_bad_static.cat`, `revise_static_str_return.cat`, `revise_bad_maturity_static_string.cat`; HIR mencetak `hir.static` sejak 22 Des 2026 (sebelumnya dibuang diam-diam); static privat nol-referensi dilaporkan CAT0301 sejak 22 Des 2026 (termasuk Pool tak pernah `take()`); inisialisasi non-literal ditolak |
| F-DECL-14 | `import a.b.c` namespace + `as alias` | ● | ● | ◐ | ● | ● | CAT0003 | `revise_module_aliases/`; HIR mencetak alias import sejak 22 Des 2026; unused import dilaporkan CAT0301 sejak 22 Des 2026 (`revise_dead_code_unused_import/`) |
| F-DECL-15 | `import a.b.{ item, Shape as Alias }` | ● | ● | ● | ● | ● | CAT0003 | import shape/choice/contract wajib kapital (keputusan desain teratifikasi 18 Des); `revise_bad_case_module_*`; item grup tak terpakai dilaporkan per nama CAT0301 (22 Des 2026) |
| F-DECL-16 | `import work.module.name` / `work.module.{...}` / `work.module.Shape` | ● | ● | ◐ | ● | ● | CAT0003 | `work` = root workspace (keputusan desain teratifikasi 18 Des); terparse sebagai path biasa, sema/workspace yang memberi arti; item langsung tak terpakai dilaporkan CAT0301 (22 Des 2026) |
| F-DECL-17 | `import super.{ item }` satu level (PRD §17) | ● | ● | ◐ | ● | ● | CAT0003 | `revise_super_import/`, `revise_bad_super_directory/`; `import super.name` tanpa kurung tidak terparse — probe P8: `error[CAT0002]: Expected '{' for import items`; item super tak terpakai dilaporkan CAT0301 (22 Des 2026) |
| F-DECL-18 | siklus import, alias ganda, path tak teratasi, bocor tipe privat | ● | ● | — | — | — | CAT0003 | `revise_bad_module_cycle/`, `revise_bad_duplicate_module_aliases/` |
| F-DECL-19 | `foreign c { fn ... }` (PRD §15, §22 butir 6) | ● | ● | ● | ● | — (exempt) | CAT0002/CAT0115 | keputusan desain teratifikasi 19 Des 2026 poin 6 + 26 Des 2026: signature hanya di kode, claw.toml `[link] libraries`; parser menolak bahasa selain c/body/self/share/annotation/blok kosong bernama, sema external contract raw-only (panggilan hanya raw; skalar terbukti + parameter `raw CStr` pinjaman `as_c_str()` terkurung, return CStr/callback/variadic `CAT0115`), HIR `hir.foreign c fn`, MIR/LIR metadata external, admission+builder lowering native libc default dan pustaka `[link] libraries` tervalidasi termasuk libm `fabs`/`fabsf` exact debug+release, panggilan dependensi tak bertipe ditolak bernama di admission; entri signature di `claw.toml` error generik kunci tak dikenal bertutor `foreign c` (`compiler/claw_tests/semantic/fixtures/foreign_c/`, `revise_foreign_c_cstr_native.cat`, `revise_foreign_c_link_m/`) |
| F-DECL-20 | annotation `@constructor/@test/@deprecated` (PRD §15) | ● | ● | ● | ● | ● | CAT0002/CAT01xx | keputusan desain final teratifikasi 19 Des 2026 poin 7 menutup [conflict] butir 2: token `@` (TokenKind At), daftar tertutup PRD §15, annotation tak dikenal (`@derive`/`@inline`) error bernama tidak diabaikan, tanpa `@` ditolak bernama, argumen/duplikat/target salah ditolak; `@constructor` shape non-generik membangkitkan `new` di modul yang sama, `@test` fn root dead-code, `@deprecated` fn/metode warning di call site (`revise_annotation_builtins.cat`, `revise_annotation_deprecated.cat`, `revise_bad_annotation_*.cat`) |
| F-DECL-21 | entry `fn main` root main.cat, claw.toml entry, single-file tanpa claw.toml | ● | ● | — | ● | — (exempt) | CAT0004 | `revise_bad_double_main.cat`, `revise_bad_non_entry_main/`, `revise_bad_main_*.cat`, `revise_bad_call_main.cat`; main.cat tidak bisa diimport |
| F-DECL-22 | nama tipe cadangan builtin (Arena/Id/Vec/Result/... dideklarasikan pengguna) | ● | ✕ | — | — | — | CAT01xx | `revise_bad_shape_arena_name.cat` dkk.; PRD §21 Arena/Id cadangan |

## D. Statement (Stmt)

Stmt lengkap: BlockStmt ExprStmt ReturnStmt AssignStmt BindingStmt
TryStmt IfStmt LoopStmt ScanStmt ScopeStmt StopStmt SkipStmt PickStmt
RawStmt. IfStmt/PickStmt tak terjangkau dari parser (lihat angka
mekanis); bentuk sumbernya ExprStmt(IfExpr/PickExpr).

| ID | Bentuk (sumber) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Bukti / catatan |
|---|---|---|---|---|---|---|---|---|
| F-STMT-01 | `val name (: T)? = expr`, `val _ = expr` discard eksplisit | ● | ● | ● | ● | ● | CAT01xx/CAT0200 | must-use + owned temporary tidak boleh dibuang: `revise_bad_discarded_*.cat`, `revise_underscore_discard.cat`, `revise_bad_underscore_read.cat` |
| F-STMT-02 | `var name: T` tanpa nilai, wajib isi sebelum baca (PRD §10) | ● | ● | ● | ● | ● | CAT01xx | doc-test PRD §10; definite initialization sema+ownership |
| F-STMT-03 | `var name = expr` / `var name: T = expr` | ● | ● | ● | ● | ● | CAT01xx | assign ke val ditolak ber-hint `revise_bad_assign_immutable_hint.cat` |
| F-STMT-04 | destructuring `val (a, _, (b, c)) = tuple` | ● | ◐ | ● | ◐ | ○ | CAT01xx | hanya val, plain konkret non-view/non-owned; `revise_bad_tuple_destructuring_*.cat`, `revise_bad_nested_tuple_destructuring_*.cat`; binding pattern bersarang tak pernah dibaca dilaporkan CAT0301 (22 Des 2026; `_` dikecualikan) |
| F-STMT-05 | `val x = try expr` shorthand error identik (PRD §5) | ● | ● | ● | ● | ○ | CAT01xx | `revise_try_contract.cat` native, `revise_bad_try_error_type.cat`, `revise_bad_try_var.cat`, `revise_bad_try_return*.cat`; binding try sukses tak pernah dibaca dilaporkan CAT0301 (22 Des 2026) |
| F-STMT-06 | `val x = try expr else err { ... }` handler Never | ● | ● | ● | ● | ○ | CAT01xx | `revise_bad_try_else_nonterminal.cat`; binding err tak pernah dibaca dilaporkan CAT0301 (22 Des 2026) |
| F-STMT-07 | assignment `target = expr` (ident/field/index) | ● | ◐ | ● | ◐ | ◐ | CAT01xx | nested field assign ditolak bernama `revise_bad_nested_field_assignment.cat`; assignment langsung ke hasil `get_mut(...)`/`try_get_mut(...)` ditolak `CAT0112` bertutor bind-carrier/field/`pick` (konflik terbuka, belum normatif); indexed store terbatas Array lokal/Vec/Span; target tak didukung MIR `<unsupported>` diam (mir_statements.cpp) — sema yang harus menolak lebih dulu, tidak ada jaminan mekanis |
| F-STMT-08 | compound `+= -= *= /= %=` eval-sekali (PRD §6 grup B) | ● | ◐ | ● | ◐ | ● | CAT01xx | `revise_operator_index_compound.cat`, `revise_bad_operator_compound_*.cat`; compound membaca target untuk dead code |
| F-STMT-09 | `return` / `return expr` / tail expression blok | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_implicit_return.cat`; return di closure: F-TYPE-18 |
| F-STMT-10 | `loop { }` / `loop cond { }`, `stop`, `skip` | ● | ● | ● | ● | ● | CAT01xx | stop/skip di luar loop ditolak sema; move dalam loop `revise_bad_loop_*.cat` |
| F-STMT-11 | `scan item over iterable` / `scan item, i over iterable` i:USize (PRD §7) | ● | ◐ | ● | ● | ○ | CAT01xx | iterable whitelist Range/Array/Vec/Span/Str; `revise_bad_maturity_scan_maybe.cat`, `revise_bad_indexed_scan_str.cat`; binding scan item/index tak pernah dibaca dilaporkan CAT0301 (22 Des 2026) |
| F-STMT-12 | `scope s { ... }` | ● | ● | ● | ● | ◐ | CAT01xx | `revise_bad_scope_*.cat`; dead code menembus scope untuk unreachable, binding di dalamnya tetap dilacak |
| F-STMT-13 | `raw { ... }` batas unsafe auditable | ● | ◐ | ● | ● | ◐ | CAT01xx | raw-address fencing; isi raw: dead code hanya menghitung pemakaian nama, suppress laporan di dalam; panggilan `foreign c` hanya sah di raw (sema) dan blok raw ter-lower native bila isinya lolos admission biasa, kontrak raw-only legacy tetap ditolak bernama |
| F-STMT-14 | blok telanjang `{ ... }` sebagai statement | ○ | — | ○ | ○ | ● | CAT0002 generik | parser tidak menghasilkan BlockStmt statement; HIR/MIR tidak punya kasusnya (fallback diam) — konsisten hari ini, rapuh bila parser berubah |
| F-STMT-15 | `if`/`pick` sebagai statement | ● | ● | ● | ● | ● | CAT01xx | lewat ExprStmt(IfExpr/PickExpr); IfStmt/PickStmt mati (angka mekanis) |
| F-STMT-16 | expression statement nilai dibuang | ● | ● | ● | ● | ◐ | CAT01xx | must-use Result/Maybe + owned temporary ditolak; nilai plain dibuang tidak dilaporkan dead code |

## E. Expression (Expr)

Expr lengkap: BoolExpr IntExpr FloatExpr StringExpr CharExpr
TupleExpr ArrayExpr IdentExpr BinaryExpr UnaryExpr CallExpr
MemberExpr IndexExpr BorrowExpr ShapeInitExpr IfExpr PickExpr.
Dispatch MIR 17/17, HIR 17/17, dead code menembus 17/17 untuk
pemakaian nama (literal tidak membawa nama).

| ID | Bentuk (sumber) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Bukti / catatan |
|---|---|---|---|---|---|---|---|---|
| F-EXPR-01 | literal Bool/Int/Float/String/Char | ● | ● | ● | ● | — | CAT01xx | F-LEX-05..08; negated literal range-check `-1` UInt8 ditolak `revise_bad_negative_unsigned_literal.cat` |
| F-EXPR-02 | identifier, `self`, nama modul/tipe sebagai callee | ● | ● | ● | ● | ● | CAT01xx | shadowing, same-name lintas modul `revise_same_name_cross_module/` |
| F-EXPR-03 | tuple `(a, b)`, singleton `(a,)`, unit `()`, grouping `(a)` | ● | ◐ | ● | ◐ | ● | CAT01xx | F-TYPE-05; owned tuple cleanup terbatas Anchor |
| F-EXPR-04 | array literal `[a, b, c]`, kosong butuh konteks | ● | ◐ | ● | ● | ● | CAT01xx | `revise_bad_fixed_array_*.cat`; elemen F-TYPE-10 |
| F-EXPR-05 | `vec[a, b]`, `vec[]` butuh konteks Vec | ● | ◐ | ● | ● | ● | CAT01xx | `revise_bad_vec_*.cat`; ArrayExpr.isVec |
| F-EXPR-06 | `set(a, b)` / `map{k: v}` (PRD §2) | ● | ● | ● | ● | ● | CAT01xx | literal Set/Map native sejak 24 Des 2026, dievaluasi insert berurutan (duplikat Set mempertahankan kunci/posisi pertama, Map nilai terakhir), bentuk kosong butuh konteks bertipe; literal Queue tetap staged bernama bertutor `Queue[T].default()` + `push`; `revise_set_map_queue_native.cat` |
| F-EXPR-07 | shape literal `Name { field: v }` / `Name[s] { ... }` hanya modul pendefinisi (PRD §1) | ● | ● | ● | ● | ● | CAT01xx | field lengkap/ganda/tipe dicek; aturan modul-pendefinisi ditegakkan sejak 21 Des 2026 (probe P9 ditutup): literal lintas modul ditolak CAT01xx + hint `Type.new(...)`, `share fn` method + `@constructor` shape `share` diekspor; literal view lintas modul ditolak outright 22 Des 2026 (keputusan desain teratifikasi) dengan hint `share fn` factory, literal view lokal tetap sah; `revise_cross_module_methods`, `revise_bad_cross_module_shape_literal`, `revise_bad_cross_module_view_literal`; ShapeInitField |
| F-EXPR-08 | borrow `ref expr` / `ref mut expr` / `ref[s] expr` | ● | ● | ● | ● | ● | CAT0200/CAT0202 | BorrowExpr; `revise_bad_borrow_temporary.cat`, `revise_span_borrow.cat` |
| F-EXPR-09 | unary `-x`, `not x` | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_operator_not_operand.cat`; Char unary minus ditolak (butir 9) |
| F-EXPR-10 | biner `+ - * / %` + pembagi nol defect + overflow panic semua mode | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_operator_modulo_float.cat`; Keputusan §22 butir 13 terimplementasi 19 Des 2026: `+ - *` tercek intrinsic with-overflow, `MIN / -1` defect overflow, `MIN % -1` = 0, compound ikut jalur sama; `run_overflow_tests.py` + `run_division_by_zero_tests.py` backend default + `--release`. |
| F-EXPR-11 | perbandingan `== != < <= > >=` non-asosiatif, `and`/`or` short-circuit | ● | ● | ● | ● | ● | CAT0002/CAT01xx | `revise_bad_operator_comparison_chain.cat`, `revise_bad_maturity_bool_ordering.cat`, `revise_bad_maturity_span_equality.cat`; equal/compare kustom wajib Bool/Int32 |
| F-EXPR-12 | `x in range`, range `a..b` / `a..=b` non-asosiatif (PRD §7) | ● | ● | ● | ● | ● | CAT0002/CAT01xx | `revise_bad_range_comparison.cat`, `revise_bad_int32_range_chain.cat`; presedensi parser: or<and<cmp/in<add<mul<as, range terlemah — sesuai relatif PRD §6 untuk grup yang ada |
| F-EXPR-13 | cast `x as Tipe` (keputusan desain teratifikasi 18 Des, PRD §20.2) | ● | ● | ◐ | ● | ● | CAT01xx | parser menyimpan TypeNode target utuh di UnaryExpr sejak 22 Des 2026 (probe P10 ditutup): target wajib nama numerik polos — `x as ref T`/`ref mut T`/`ref[s] T` dan `x as Int64[Int32]` ditolak bernama CAT01xx menyebut ejaan penuh + hint tutor, tidak lagi dibuang diam-diam jadi cast polos (`revise_bad_cast_*_target.cat`); target non-numerik (`Vec[Int32]`, `String`, tuple, fn, raw) ditolak menyebut ejaan penuh. Char bukan target, `Char.from` F-BUILTIN-03 |
| F-EXPR-14 | index `xs[i]`, `text[a..b]`, `text[a..=b]` | ● | ◐ | ● | ● | ● | CAT01xx | bounds-check; Str range Range[Int32] byte UTF-8; Span range: [conflict] butir 13; `revise_bad_str_*_range_index.cat` Keputusan §22 butir 4: span(a, b)/try_span(a, b) untuk Span koleksi; range Str tetap. |
| F-EXPR-15 | call `f(args)` posisional, method `x.m(args)`, konstruktor `Name.new(...)`, varian `Ok(v)` | ● | ● | ● | ● | ● | CAT01xx | CallExpr+MemberExpr; trailing comma argumen tidak terparse (probe); `Arena[T].new()` dikodekan IndexExpr khusus parser |
| F-EXPR-16 | member `x.field`, proyeksi tuple `t.0`, `x.0.1` | ● | ◐ | ● | ● | ● | CAT01xx | partial move field owned ditolak; `revise_bad_tuple_projection.cat`, `revise_bad_member_assign_immutable_hint.cat` |
| F-EXPR-17 | `if cond { } else if { } else { }` sebagai nilai, else wajib (PRD §3) | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_if_value_*.cat`, `revise_bad_inline_*.cat`; posisi operan/argumen/tail teruji komposisi |
| F-EXPR-18 | `pick value { pattern { } ... }` sebagai nilai, exhaustive (PRD §3/§4) | ● | ● | ● | ● | ◐ | CAT01xx | PickBranch+PickPattern; binding pattern bersarang tak pernah dibaca dilaporkan CAT0301 (nama polos puncak cabang bisa tag varian, tidak dilaporkan; `_` dikecualikan); `revise_bad_pick_value_*.cat` |
| F-EXPR-19 | bitwise `& \| ^ ~ << >>` + compound `&= \|= ^= <<= >>=` (PRD §6 grup C) | ● | ● | ● | ● | ● | CAT01xx | keputusan desain final teratifikasi 19 Des 2026 poin 9 menutup [conflict] butir 6 (bitwise): presedensi di atas perbandingan (`a & b == c` = `(a & b) == c`), operan integer satu tipe, `>>` aritmetik signed/logika unsigned, overshift/negatif defect runtime semua mode backend default; token Amp/Pipe/Caret/Tilde/ShiftLeft/ShiftRight + compound AmpEqual/PipeEqual/CaretEqual/ShiftLeftEqual/ShiftRightEqual (`revise_bitwise_operators.cat`, `revise_bitwise_is_annotation.cat`, `run_shift_defect_tests.py`) |
| F-EXPR-20 | `value is variant` uji varian choice → Bool | ● | ● | ● | ● | ● | CAT0002/CAT01xx | keputusan desain final teratifikasi 19 Des 2026 poin 9 menggantikan arti ref-identity PRD §6 lama: hanya varian choice (termasuk Result/Maybe), tanpa binding/konsumsi, misuse non-choice/varian tak dikenal/binding ditolak bernama + hint `pick` (`revise_is_operator.cat`, `revise_bad_is_*.cat`); keyword `is` (`KwIs`) |
| F-EXPR-21 | postfix `x!` rewrite/macro (PRD §15 v1.x) | ○ | ○ | ○ | ○ | — | CAT0002 generik | Bang dilex, parser tidak mengonsumsi; staging v1.x dinyatakan PRD — penolakan generik, bukan bernama |
| F-EXPR-22 | closure / fn sebagai nilai | ● | ● | ● | ● | ○ | CAT01xx | F-TYPE-18; AST ClosureExpr/ClosureParam/ClosureCapture; badan closure di-outline sebagai fn MIR terpisah `closure#N` (tag `Closure.create`/`create_move`/`Closure.call`), lowering native tangkapan pinjam skalar/agregat plain dan tangkapan `move` owned/agregat, sisanya (tangkapan pinjam owned, signature owned/agregat/borrowed, storage payload/koleksi) ditolak bernama |

## F. Pattern pick (PickPatternKind: Wildcard Binding Tuple Variant)

| ID | Bentuk (sumber) | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Bukti / catatan |
|---|---|---|---|---|---|---|---|---|
| F-PAT-01 | `_` catch-all wajib terakhir untuk exhaustiveness tanpa tipe | ● | ● | ● | ● | — | CAT01xx | `revise_bad_pick_value_wildcard_nonfinal.cat`, `revise_bad_tuple_pick_wildcard_nonfinal.cat` |
| F-PAT-02 | binding nama kecil posisi non-choice | ● | ● | ● | ● | ○ | CAT01xx | `revise_pick_binding_*.cat`; binding tak terpakai tidak dilaporkan |
| F-PAT-03 | varian telanjang `none` / `None`, payload `Ok(v)`, multi-payload | ● | ● | ● | ● | ○ | CAT01xx | bare name diputuskan sema dari tipe (PRD §4); `revise_bad_pick_variant_on_int.cat`, `revise_bad_choice_variant_case.cat` |
| F-PAT-04 | pattern bersarang `Ok(Some(x))`, `Ok((a,b))`, `pair(Ok(x), y)` | ● | ● | ● | ● | ○ | CAT01xx | matriks exhaustiveness + missing case dinamai; `revise_bad_pick_nested_*.cat` |
| F-PAT-05 | pattern tuple `(a, b)` di pick + destructuring | ● | ◐ | ● | ◐ | ○ | CAT01xx | plain konkret saja; varian di dalam tuple belum bisa ditulis (tuple field belum bisa choice) |
| F-PAT-06 | literal pattern `1 { }` / `"x" { }` | ✕ | — | — | — | — | CAT0002 | ditolak parser bernama + hint if; `revise_bad_pick_literal_pattern.cat`; PRD grammar §4 memang tanpa literal — konsisten |
| F-PAT-07 | guard `pattern if cond { }` | ✕ | — | — | — | — | CAT0002 | ditolak parser bernama "not part of Cat"; `revise_bad_pick_guard.cat` |
| F-PAT-08 | or-pattern `a or b { }` / `a \| b` | ✕ | — | — | — | — | CAT0002 | ditolak parser bernama; `revise_bad_pick_or_pattern.cat` |
| F-PAT-09 | cabang duplikat/tertutup/unreachable | ● | ✕ | — | — | — | CAT01xx | error sema semua profil, bukan CAT0301 (keputusan dead code 19 Des); `revise_bad_pick_binding_unreachable.cat`, `revise_bad_pick_nested_unreachable.cat` |

## G. Permukaan builtin (bentuk call, bukan sintaks baru)

Audit metode rinci: `docs/compiler/builtin-methods.md`. Di sini hanya
keluarga bentuknya; registrasi sema ≠ lowering terbukti.

| ID | Bentuk | Parser | Sema+Own | HIR | MIR→LIR | Dead | Diag | Bukti / catatan |
|---|---|---|---|---|---|---|---|---|
| F-BUILTIN-01 | `print(x)` / `println(x)` satu argumen domain terbatas | ● | ● | ● | ● | ● | CAT01xx | agregat/Unit/Float128 ditolak di lokasi argumen; `compiler/claw_tests/semantic/run_inline_value_errors.py` |
| F-BUILTIN-02 | `String.as_str`, `clone`, `len/is_empty/capacity`; `String.from(...)` staged non-`Str` | ● | ● | ● | ● | ● | CAT01xx | `revise_bad_string_*.cat`, `revise_bad_string_has_capacity.cat`; `String.from` diperluas ke sumber selain `Str` saja (keputusan desain teratifikasi 2026-12-23): argumen `Str`/literal ditolak bertutor `value.to_string()`, sumber non-`Str` belum ada yang diratifikasi (`Char`/`UInt8`/`Span[UInt8]`/`String` staged bernama, tanpa tag MIR/jalur backend), `revise_bad_string_from_*` |
| F-BUILTIN-03 | `Char.from(UInt32) -> Maybe[Char]`, `x.to[T]()` | ● | ● | ● | ● | ● | CAT01xx | Char.from ada `revise_bad_char_from_arg.cat`; `to[T]` PRD §20.2/§22.13 terimplementasi 21 Des 2026 integer→integer `Maybe[T]` must-use exact debug+release (`revise_to_conversion.cat`); `to[Char]`/float ditolak bernama+tutor (`revise_bad_to_char.cat`, `revise_bad_to_float.cat`, `revise_bad_to_discard.cat`) |
| F-BUILTIN-04 | Str `len/is_empty/starts_with/ends_with/contains/get(range)/as_str/to_string` | ● | ● | ● | ● | ● | CAT01xx/CAT0201 | `revise_str_search_methods.cat`, `revise_str_text_walk.cat` (pengganti pertanyaan posisi byte: starts/ends/scan/range/contains exact native), `revise_bad_string_subview_method.cat` (method sub-view tak dikenal di String = diagnostik umum yang sama bertutor range view; tidak ada nama terhapus yang dikhususkan, audit 24 Des 2026), `revise_bad_str_unknown_method.cat` (method tak dikenal di teks = diagnostik umum bertutor search/scan/range; Cat tanpa method posisi byte, penulis 2026-12-20, nama lama dihapus dari permukaan aktif 2026-12-23) + method tak dikenal di Span error umum bertutor span/try_span dari owner (`revise_bad_span_unknown_method.cat`); pasangan konversi as_str/to_string (keputusan desain teratifikasi 2026-12-23) `revise_str_string_conversion.cat` + workspace exact debug+release, `revise_bad_str_as_str_*`, `revise_bad_string_to_string.cat` — as_str pinjaman identitas tanpa alokasi terikat sumber sama, to_string alloc+copy owned bebas sumber — satu-satunya ejaan `Str` ke `String`; `String.from` hanya sumber non-`Str` dan staged bernama (keputusan desain teratifikasi 2026-12-23, konflik tumpang tindih selesai, PRD §12) |
| F-BUILTIN-05 | Vec `len/is_empty/capacity/span/span(a,b)/try_span/push/try_push/pop/replace` | ● | ● | ● | ● | ◐ | CAT01xx | span/span(a,b)/try_span/replace native untuk elemen ter-resolve native termasuk owned; truncate/clear/reserve/shrink_to_fit/has_capacity ditolak bernama staged |
| F-BUILTIN-06 | Arena+Pool `new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/reset/len`, static `take()`, Id `==`/`!=` | ● | ● | ◐ | ● | ◐ | CAT01xx | F-TYPE-16; Pool API identik, lowering inline native backend default; tanpa `free` per slot; static Pool payload tanpa drop diterima lewat `take()` (flag atomik, kedua panic); payload drop ditolak bernama |
| F-BUILTIN-07 | Anchor `new/get`, Array/Vec `span()`/`span(a,b)`/`try_span`/`replace` | ● | ◐ | ● | ● | ◐ | CAT01xx | F-TYPE-15; Span dari koleksi lokal return ditolak; span/try_span/replace native untuk elemen ter-resolve native termasuk owned |
| F-BUILTIN-08 | Set/Map/Queue literal/metode/scan native (`Hash`+`Equal`+urutan insertion, keputusan desain teratifikasi 24 Des 2026); `Set[T].default()`/`Map[K, V].default()`/`Queue[T].default()` kosong, literal Queue staged, `Queue.new()` bukan bentuk Cat; Vec/Set/Map/Queue tanpa konstruktor `new`/`from` | ● | ● | ● | ● | ● | CAT01xx | literal/metode/scan/storage Set/Map/Queue native exact debug+release `revise_set_map_queue_native.cat` + OOM fault-injection (PRD bagian akhir, spec/semantics butir 15); nama associated tak dikenal error generik bertutor literal/default; `revise_bad_queue_new_staged.cat`, `revise_bad_vec_unknown_constructor.cat` |
| F-BUILTIN-09 | `checked_*/wrapping_*/saturating_*` integer, `Default.default()`, `show()`/`@derive(Show, Default)`, Send/Sync | ● | ● | ● | ● | ● | CAT01xx | §22 butir 3+13: 18 method × 11 tipe integer (add/sub/mul/div/rem/neg) terimplementasi backend default debug+release, checked `Maybe[T]`, receiver float/Char/Bool/Unit ditolak bernama; `revise_overflow_checked_methods.cat`, `revise_bad_checked_*.cat`, `scalar_final/revise_overflow_methods.cat`, `run_overflow_tests.py`. Show builtin skalar/teks/Unit, `@derive(Show)` bentuk konstruksi (23 Des 2026), dan Default builtin skalar/teks/Unit + kontainer (Vec/Set/Map/Queue kosong, Array per elemen, Maybe None) + shape `@derive(Default)` per field (generik pada argumen konkret) lowering native backend default (`revise_builtin_show_default.cat`, `revise_derive_show_native.cat`, `revise_derive_default_native.cat`), derive choice Default ditolak by design, Show kontainer (`Vec`/`Array`/`Span` literal koleksi, `Range` `1..3`), field tulisan tangan dispatch, dan `ArenaError` nama varian native (`revise_container_show_native.cat`), `Set`/`Map`/`Queue` Show staged bernama, ditolak di `claw check` `CAT0109` tutor `scan`/`len()` di semua posisi Show (`.show()`/f-string/field `@derive(Show)`/bound `T: Show`/bersarang/lintas modul); Send/Sync turunan otomatis, manual ditolak (`generic_contracts/`). |

## Diagnostik: kode, tutor, tanpa lifetime

Keadaan persis di `compiler/claw_frontend/diagnostics/diagnostics.cpp`
(`diagnosticCode`) dan peta kanonik
[diagnostic-codes.md](diagnostic-codes.md): keluarga stage lexer
CAT0001, parse CAT0002, module CAT0003, entry CAT0004, doc CAT0007,
dead-code CAT0301, config CAT0005 (`claw.toml`/`claw.yaml` invalid, 25 Des 2026), sisanya CAT0000;
CAT0008 hanya ringkasan release di `compiler/claw_driver/main.cpp`.
Semantik bukan
lagi satu ember (ember lama pensiun 24 Des 2026, keputusan desain teratifikasi
atas peta audit 23 Des): setiap site pelaporan sema membawa kode
kategori eksplisit `Diagnostic::code` — CAT0101 mismatch tipe,
CAT0102 nama tak dikenal, CAT0103 field/method/member tak dikenal,
CAT0104 arity/bentuk call, CAT0105 duplikat deklarasi, CAT0106
must-use, CAT0107 literal di luar rentang/bentuk, CAT0108
pick/pattern, CAT0109 contract/bound, CAT0110 visibilitas/share,
CAT0111 bentuk deklarasi/tipe tak sah, CAT0112 konteks
statement/kontrol tak sah, CAT0113 bentuk staged/tak didukung
bernama, CAT0114 aturan view/scope/temporary-owner, CAT0115 batas
raw/foreign, CAT0116 nama dipakai sebagai jenis yang salah,
CAT0117 kegagalan inferensi tipe, CAT0118 pemakaian deprecated,
CAT0119 residual defensif (nol site; mencapai formatter tanpa kode
eksplisit adalah bug compiler). Kolom kode per baris di inventaris
ini menulis `CAT01xx` bila baris mencakup beberapa kategori
semantik; kategori persisnya di peta kanonik.
Ownership dipecah dengan **substring pesan**: mengandung `mov`/`Move`
→ CAT0201, mengandung `borrow` huruf kecil → CAT0202, selain itu
CAT0200. Konsekuensi jujur:

- Kesalahan sema kini terbedakan per kategori aturan (di atas),
  dipilih di site pelaporan, bukan ditebak dari teks pesan;
  `reportError`/`reportWarning` mewajibkan kode sehingga site baru
  tidak bisa diam-diam jatuh ke ember generik. Guard
  `check_diagnostic_codes.py` (doc tests) gagal bila kode di
  compiler tak terdokumentasi, kategori CAT01xx tak terbit, atau
  ember lama muncul lagi di `compiler/`.
- Klasifikasi ownership rapuh terhadap redaksi pesan: pesan borrow
  berhuruf kapital awal atau tanpa kata "borrow" jatuh ke CAT0200;
  pesan mengandung "mov" di kata lain naik ke CAT0201. Tidak ada tes
  yang mengunci pemetaan per pesan selain contoh CAT0201/CAT0002 di
  `compiler/claw_tests/cli/run_build_ux_tests.py` dan `compiler/claw_tests/cli/fixtures/diagnostic_format.cpp`.
- Tutor `= help:` hanya muncul bila pesan mengandung ` Hint: ` yang
  disisipkan penulis pesan. Hitungan kemunculan `Hint:` di
  `compiler/**/*.cpp` di luar claw_tests pada rekonsiliasi 26 Des
  2026: 556 (grep `Hint:`; angka persis bergantung metode hitung,
  bukan kontrak). Bentuk staged/terlarang yang ditolak bernama
  membawa tutor bentuknya; penolakan generik tersisa untuk bentuk
  di luar bahasa (mis. blok telanjang, raw string).
- `= note:`/label sekunder hanya dirender `formatBuildDiagnostic`
  (jalur `build`); jalur `check` memakai `formatDiagnostic` yang
  membuang primaryLabel/secondaryLabels. Note yang dijanjikan desain
  CLI penulis karena itu tidak muncul di `check`.
- **Tanpa lifetime: terbukti.** Grep `lifetime` di seluruh
  `compiler/**/*.cpp|h` hanya menemukan komentar internal yang justru
  melarangnya di permukaan; tidak ada string diagnostik pengguna yang
  menyebut lifetime. Sesuai filosofi penulis 18 Des dan
  `spec/ownership/README.md`.
- Bahasa diagnostik English (keputusan desain teratifikasi 18 Des): pesan compiler
  yang diaudit berbahasa Inggris; contoh diagnostik PRD berbahasa
  Indonesia adalah target historis, bukan output.

## Dead code CAT0301 per bentuk

Implementasi `compiler/claw_driver/driver_dead_code.cpp`, analisis AST
konservatif per unit. Yang dilaporkan (terbukti
`compiler/claw_tests/semantic/fixtures/revise_dead_code.cat` +
`revise_dead_code_clean.cat`, kontrak debug/release/run di
`compiler/claw_tests/cli/run_build_ux_tests.py`): statement sesudah
return/stop/skip, sesudah if/else atau pick yang semua cabangnya
meninggalkan blok (pick butuh `_` untuk membuktikan cakupan tanpa
tipe), sesudah loop tak berujung tanpa stop yang menargetnya; cabang
mati `if true/false` (+ `not` literal) dan body `loop false`; binding
lokal val/var tak pernah dibaca (assign `=` tulis, compound baca,
assign lewat borrow baca); parameter (selain `self`), parameter
closure, binding scan item/index, binding pattern bersarang
(payload/tuple), dan binding try sukses/gagal tak pernah dibaca
(22 Des 2026; nama polos di puncak cabang pick tidak dilaporkan
karena bisa berupa tag varian `None`, dan `_` selalu dikecualikan);
fungsi privat top-level tak terjangkau dari
main/share/metode/contract/static, termasuk rantai mati; import
tak terpakai per nama (item grup, alias, modul, item langsung,
super) sejak 22 Des 2026 — nama yang ditulis di mana pun (tipe,
nilai, literal, metode statis, bound, implements, cabang mati,
raw) dihitung terpakai, dan import shape/choice/contract tanpa
nama tertulis yang plausibel terpakai lewat metode receiver/
field/contract, varian pick/`is`, derived show/default, bound
generik, atau f-string tidak dilaporkan (pengaman false-positive
terhadap registrasi impl yang menyeberang bersama import;
`revise_dead_code_unused_import/` +
`revise_dead_code_unused_import_clean/`). Warning amber
check/debug, error release + CAT0008. Teks sesuai ratified design approval
19 Des.

Yang **tidak** dilaporkan — celah terhadap arahan "semua bentuk
dilacak", sebagian disengaja dan dinyatakan SPEC, tetap dicatat
sebagai celah kelengkapan, bukan disembunyikan:

Deklarasi privat nol-referensi dilaporkan sejak 22 Des 2026
(`driver_dead_code_decls.cpp`, graph reachability terpadu
callable+deklarasi): shape/choice/contract/static privat yang
tidak dirujuk kode terjangkau (termasuk static Pool tak pernah
`take()`, shape `@derive` tak terpakai, dan cascade lewat kode
mati), field shape privat terjangkau yang tak pernah dibaca,
dan varian choice privat terjangkau yang tak pernah dipakai
(konstruksi, penanganan pick, dan uji `is` semuanya pemakaian
sejak batch integrasi 28, 25 Des 2026).
Root: main, deklarasi `share` (termasuk tipe privat yang bocor
lewat signature share), fn `@test`/foreign, metode
contract/share, target+contract `implements`; `@derive` bukan
root bagi tipenya sendiri. Referensi ditandai di posisi
resolusinya (tipe, literal shape, implements, bound, tag varian
konstruksi/pick/`is`, nama nilai yang tidak resolve ke binding
lokal; shadow lokal/type-param bukan referensi; cabang mati dan
ekor unreachable tidak menghidupkan apa pun). Guard field:
field `share`, shape `@derive(Show)`, dan view shape
dikecualikan; guard varian: choice `@derive(Default)` dan
choice `share` dikecualikan. Nama member dan tag varian bersama hanya
over-approximate pemakaian. Bukti: `revise_dead_code_decls.cat`
+ `revise_dead_code_decls_clean.cat`.

| Bentuk tak dilaporkan | Alasan tercatat |
|---|---|
| metode contract tak terpakai | root dispatch (bound/operator/f-string/lintas modul); celah disengaja |
| field shape `share`/view tak pernah dibaca | guard false-positive; staged |
| kondisi konstan selain Bool literal (`if 1 < 2`, `loop 1 == 2`) | disengaja AST-only |
| isi raw selain hitung pemakaian nama | disengaja (suppress) |
| pick exhaustive tanpa `_` yang semua cabangnya diverge | butuh info tipe; konservatif |
| nilai plain dibuang sebagai statement | must-use hanya Result/Maybe/owned |

Kekuatan yang harus dipertahankan: reachability nama-based hanya
over-approximate pemakaian (shadowing dihitung pakai), jadi tidak ada
false positive dari jalur itu; satu diagnostik per ekor mati, tanpa
cascade; cabang mati tidak dianalisis/dihitung pemakaiannya.

## HIR: emitter teks, bukan tahap pipeline

`compiler/claw_ir/hir/hir.cpp` (1012 baris) mencetak teks dari AST + tipe
sema:

- ImplementsDecl/ContractDecl tercetak (`hir.implements`/
  `hir.contract`); StaticDecl dibuang diam-diam sampai 22 Des 2026,
  kini tercetak `hir.static`. Dispatch deklarasi/statement/ekspresi
  yang tak dikenal kini error internal bernama, bukan dibuang/
  `<expr>` diam (22 Des 2026); fallback MIR `<expr>` yang sama juga
  jadi error internal.
- Import alias modul hilang; `share` tidak dicetak; receiver self
  tanpa penanda; tipe try dicetak `Nama[...]` kasar; Char dicetak
  angka; binding tanpa tipe sema `<unknown>`.
- BlockStmt bukan statement sumber; cabang ScopeStmt muncul di dua
  jalur emit (statement dan ekspresi-blok).
- Tidak ada cek ownership/semantik di HIR, padahal kontrak penempatan
  penulis 18 Des: "cek sederhana/diagnostik awal di semantic+HIR,
  pemeriksaan utama CFG/dataflow di MIR" (`~/memory/topics/cat.md`,
  `spec/ownership/README.md` menunjuk PRD). Separuh HIR kontrak itu
  belum terwujud: [conflict] butir 15.
- Bukti 4 golden fixture; tidak ada gate yang membandingkan HIR
  untuk korpus fixture semantik.

Kesimpulan HIR: emitter teks analyzed-AST untuk alat lihat
(`claw hir`), bukan tahap pipeline dan bukan cek ownership;
dispatch tak dikenal error internal bernama, bukan dibuang diam.
Separuh kontrak penempatan HIR (cek awal di HIR) tetap belum
terwujud — itu residual tercatat, bukan klaim selesai.

## MIR → LIR: terlacak kuat, fallback tersegel, gerbang kedua

MirInst (22): MirBindingInst MirStoreInst MirStoreFieldInst
MirReturnInst MirDiscardInst MirDropInst MirDropFlagInst MirBranchInst MirGotoInst
MirScanInst MirScanInitInst MirPickInst MirTryInst MirChoiceMakeInst
MirStopInst MirSkipInst MirCallInst MirFieldInst MirIndexInst
MirStoreIndexInst MirUnaryInst MirBinaryInst.
LirInst (26): LirObjectInst LirPhiInst LirBoundsCheckInst LirStoreInst
LirStoreFieldInst LirReturnInst LirDiscardInst LirDropInst LirDropFlagInst
LirBranchInst LirGotoInst LirIterNextInst LirScanInitInst LirSwitchInst
LirTryInst LirChoiceMakeInst LirBreakInst LirContinueInst LirCallInst
LirFieldInst LirIndexInst LirStrRangeViewInst LirStoreIndexInst
LirUnaryInst LirBinaryInst LirDefectInst.
MirDecl/LirDecl: MirFunction MirShape MirChoice MirStatic /
LirFunction LirShape LirChoice LirStatic. ContractDecl tidak punya
representasi MIR/LIR (body metode hilang, F-DECL-08); ImplementsDecl
diratakan jadi MirFunction `Name.method`.

- LIR visit exhaustif compile-time atas MirInst (jaminan mekanis
  terkuat di frontend).
- Gerbang MIR→LIR: validasi CFG + drop-state + move-state dataflow +
  borrow-conflict liveness (`claw mir-check`), dengan hitungan
  untracked eksplisit. Irisan 23–25 Des 2026 menutup argumen call
  builtin/foreign/closure/print, konsumsi scrutinee pick/try, borrow
  scan, presisi field-path, provenance carrier/token, root parameter,
  dan temporary anonim. STATUS jujur: MIR gerbang kedua, belum
  checker utama/dataflow penuh; residual untracked adalah sumber
  tanpa stamp provenance yang bisa diikuti, dihitung eksplisit di
  laporan `claw mir-check`.
- Fallback diam MIR: **tersegel 22 Des 2026**
  ([changelog](../changelog/2026-12-22-mir-fallback-seal.md)). Stmt,
  decl, static init, target assign, target call, operator, pick
  kosong, dan stop/skip tanpa loop yang tak dikenal kini error
  internal bernama, bukan dilewati/placeholder (`<expr>`,
  `<unsupported>`, `<unknown_init>`, `<callee>`; `Arena[Node].new()`
  kini bernama asli, static `Unit` jadi nilai `unit`). Sisa
  placeholder `<...>` yang masih lolos (tipe hasil call closure-field
  `<unknown>` hari ini, ditahan admission backend) ditandai finding
  note `placeholder-value` di `claw mir-check`. Jaminan mekanisnya
  tetap beda kelas dengan visit LIR: throw per cabang dispatch,
  bukan exhaustiveness compile-time.
- Place/use kind MIR (MirPlaceKind: Unknown Plain Owned Ref RefMut
  Carrier; MirUseKind: Unknown Read Borrow BorrowMut Move) menandai
  operand; Unknown adalah lubang pelacakan yang dihitung mir-check,
  bukan ditolak.

## Appendix: node pendukung AST

Di luar 17 Expr / 14 Stmt / 6 Decl: AstNode (basis + span), TypeNode
(F-TYPE), ImportItem (nama + alias import item), ShapeInitField
(field literal shape), PickPattern + PickBranch (F-PAT), FnParam
(parameter/self/payload choice), ShapeField (field + share),
ChoiceVariant (tag + payload), ImportDecl (path/alias/items/super),
ModuleDecl (imports + declarations + warnings doc). Semua disebut di
sini agar skrip audit menggagalkan diri bila node baru muncul tanpa
baris inventaris. Dispatch per node per lapisan dicetak skrip audit;
ringkasannya dicetak skrip audit per lapisan atas 59 struct
(angka cast persis tidak dipaku di sini agar tidak basi diam-diam;
jalankan skripnya). LIR 0 cast AST (konsumsi MIR, bukan AST).
Angka cast bukan bukti kelengkapan semantik — node pendukung ditangani
lewat field induknya — tetapi node tanpa cast di lapisan mana pun
selain parser adalah sinyal celah yang harus dijelaskan barisnya.

## Probe audit (claw check/hir/mir pada basis 4f413f4)

Hasil probe bentuk yang statusnya tidak bisa diputuskan dari baca
kode saja. Diisi dari run nyata; bukan klaim dari ingatan.

Probe dijalankan 19 Des 2026 dengan `claw` basis `4f413f4` dibangun
varian tanpa-LLVM (`-DCLAW_WITHOUT_LLVM=ON`, g++, PATH=/usr/bin;
clang++/ninja hilang dari VM — drift toolchain tercatat). Frontend
suite pada binary yang sama: **569 counted cases, lolos (rc=0)**
(`compiler/claw_tests/semantic/run_frontend_tests.sh`, CLAW_EXE menunjuk build itu).
Hasil per probe (program minimal satu berkas kecuali P8/P9 workspace
dua modul):

| Probe | Bentuk | Hasil nyata |
|---|---|---|
| P1 | `val hold: Int32 = 1` | lolos check — nama legacy adalah identifier biasa (F-LEX-11) |
| P2 | `fn f() -> Never` | `error[CAT01xx]: Unknown type: Never` (F-TYPE-17) |
| P3 | `fn f(x: Self) -> Int32` di luar implements/contract | lolos check pada audit dasar; **ditolak bernama sejak 21 Des 2026** (F-TYPE-20, `revise_bad_self_outside_contract.cat`) |
| P4 | `add(a: 1, b: 2)`; `add(1, 2,)` | CAT0002 generik keduanya (F-DECL-01, F-EXPR-15) |
| P5 | `fn ghost(x: Int32)` tanpa body + dipanggil | lolos check pada audit dasar; **ditolak bernama CAT01xx sejak 21 Des 2026** (F-DECL-02) |
| P6 | body metode contract: tipe salah + nama tak dikenal | lolos check pada audit dasar; **body ditolak bernama CAT0002 sejak 21 Des 2026** (F-DECL-08) |
| P7 | `share implements` + `share contract` | lolos check pada audit dasar; `share implements` **ditolak bernama CAT0002 sejak 21 Des 2026**, `share contract` **diekspor-diimpor sejak 22 Des 2026** (F-DECL-12) |
| P8 | `import super.math` | `error[CAT0002]: Expected '{' for import items` (F-DECL-17) |
| P9 | literal shape `share` dari modul pengimpor | **lolos check** — aturan modul-pendefinisi PRD §1 tidak ditegakkan (F-EXPR-07) |
| P10 | `xs as Vec[Int32]`; `n as ref Int32` | yang pertama ditolak CAT01xx; yang kedua **lolos** pada audit dasar, **ditolak bernama sejak 22 Des 2026** (F-EXPR-13) |
| P11 | blok telanjang `{ ... }` sebagai statement | CAT0002 generik (F-STMT-14) |
| P12 | `claw hir` atas static+contract+implements+shape+fn | HIR hanya mencetak shape + fn main; static, contract, implements hilang tanpa penanda (§HIR) |

Probe bukan fixture repo; programnya tidak disimpan. Temuan P3/P5/P6/
P7/P9/P10 adalah celah terlacak-di-sini, bukan perbaikan — menutupnya
slice tersendiri sesudah keputusan/urutan penulis.

## Penilaian kesiapan lowering (frontend-first)

**Belum siap** untuk menyatakan "setiap bentuk sintaks diproses/
dilacak sempurna di sema/HIR/MIR/LIR", dan karena itu lowering baru
di atasnya akan mewarisi lubang diam. Bukti penentunya bukan jumlah
fixture (699 fixture semantik, frontend suite ratusan kasus) melainkan
celah struktural yang terenumerasi di atas:

1. Tiga bentuk deklarasi hilang diam-diam di HIR (Implements, Contract,
   Static) dan body contract hilang di semua lapisan — bentuk yang
   diterima parser tanpa pelacakan.
2. Fallback diam MIR (`<expr>`, `<unsupported>`, stmt dilewati) tanpa
   diagnostik/assert; hanya LIR yang exhaustif mekanis.
3. Bentuk PRD v1 yang belum terparse sama sekali: foreign c,
   annotation, generic fn + with, implements with generic + orphan,
   payload choice tanpa nama (contoh PRD), bitwise/is, closure —
   sebagian [conflict] terbuka keputusan desain teratifikasi, sebagian kewajiban
   milestone yang belum dikerjakan. Lowering tidak bisa dibangun untuk
   bentuk yang belum diterima sintaksnya (arahan desain teratifikasi sendiri).
4. Diagnostik berkode per-stage, bukan per-aturan; klasifikasi
   ownership substring; help tutor tidak merata; note hilang di check.
5. Dead code konservatif yang disengaja menyisakan kelas bentuk tak
   dilaporkan (parameter, pattern/scan/try binding, shape/choice/
   static, import, metode) — jujur dinyatakan, tetapi belum "semua
   bentuk terlacak".
6. Divergensi jalur teks/legacy vs direct saat audit belum terenumerasi
   mekanis — **tertutup**: probe Fase 0 mengenumerasi, Fase 1 menutup daftar
   terpin, Fase 3 (20 Des 2026) memensiunkan runtime C + legacy clang.

Yang **sudah** kuat dan menjadi fondasi: dispatch MIR expr 17/17,
visit LIR exhaustif compile-time, gerbang MIR CFG/move/borrow dengan
hitungan untracked jujur, must-use + ownership leksikal + definite
initialization dengan ratusan fixture negatif, penolakan staged
bernama untuk koleksi/Float128/pool-bump/literal-guard-or pattern,
diagnostik tanpa lifetime terbukti grep, dead code tanpa false
positive dari reachability nama.

Urutan penutupan yang disarankan (frontend dulu, lowering sesudahnya,
tanpa menurunkan standar):

1. Putuskan [conflict] yang menghalangi sintaks: payload choice
   bernama vs PRD, closure bentuknya, Char/Unit (foreign c vs
   signature claw.toml tertutup 19–24 Des 2026). Tanpa keputusan
   penulis, parser tidak boleh mengarang.
2. HIR: jangan buang deklarasi diam-diam — cetak Implements/Contract/
   Static atau tolak bernama; hapus cabang mati ScopeStmt/IfStmt/
   PickStmt atau hidupkan jalurnya; gate golden korpus.
3. MIR: fallback diam sudah tersegel jadi error internal bernama (22 Des 2026); Unknown
   place/use dihitung dan diturunkan ke nol untuk bentuk terdukung.
4. Parser bentuk PRD yang sudah diputuskan: generic fn + with,
   implements with generic + orphan, annotation, bitwise/is sesuai
   milestone — masing-masing sema/ownership/HIR/MIR/LIR + fixture
   positif/negatif dalam slice yang sama (standar AGENTS.md).
5. Diagnostik: kode per-aturan (bukan substring/per-stage), help tutor
   untuk penolakan parser generik, note di check.
6. Dead code: perluas ke parameter/pattern/scan/try/shape/choice/
   static/import/metode dengan bukti false-positive nol, atau
   nyatakan permanen di luar cakupan atas keputusan desain teratifikasi.
7. ~~Enumerasi divergensi teks-vs-direct lalu tutup/putuskan tiap butir
   sebelum runtime C dihapus.~~ Selesai Fase 0/1/3 (20 Des 2026); sisa
   Fase 4 slice 2–4 selesai 20 Des 2026: token `llvm-direct`/`llvm-object` pensiun tanpa jeda deprekasi (sejak 23 Des 2026 opsi build tak dikenal generik), ekor link `clang` eksternal dan emitter teks dihapus, `claw llvm` mencetak IR terverifikasi builder direct (admission sama dengan build), alias lama perintah IR pensiun (sejak 23 Des 2026 perintah tak dikenal generik), varian frontend-only menolak `claw llvm` secara jujur. Satu-satunya backend `llvm-direct-lld` (tanpa `clang` eksternal).

Dokumen ini tidak mengubah perilaku compiler. Perbaikan docs trivial
yang menyertainya: kalimat SPEC soal `as` ([conflict] butir 12)
diluruskan dan indeks `docs/compiler/README.md` + `docs/README.md`
menunjuk dokumen ini.
