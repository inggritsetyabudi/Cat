# Lampiran kanonik sintaks Cat (26 Des 2026)

Basis: commit `adc2d45` (batch integrasi 32 union; residual
integration batch 33 di atasnya memperluas entri carrier closure
tanpa entri/status baru: last-use kontainer closure
tersimpan dan koreksi audit P3 `Vec[fn() -> ref Pool]`
sah dengan downgrade return `fn` `ref mut` → `ref`;
provenance `fn` implisit
dari parameter sumber tanpa sintaks baru — closure `move`
tangkapan carrier parameter sah return/store lintas frame,
pemanggil tidak boleh mutasi/move/drop/reassign sumber
selagi closure hidup, union may-set, provenance tersembunyi
kontainer/field/generik, store static/global ditolak,
`share` lintas modul deterministik, rekursi/ambigu tak
terbukti `CAT0202` bertutor owning capture; keputusan
Keputusan desain teratifikasi 26 Des 2026: "as_c_str pinjaman raw/foreign saja,
interior NUL Result, return CStr ditolak, link libraries
di claw.toml" — `Result[raw CStr, CStrError]` terkurung,
`[link] libraries` tervalidasi; return/callback/variadic/
search path tetap ditolak bernama). Hitungan
dihitung ulang
mekanis dari entri dan ledger G2 dari kolom Label-nya; tidak ada
status yang diubah tanpa bukti probe/gate. Lampiran ini dokumen repo
kanonik untuk status per bentuk sintaks; ia tidak menggantikan
[SPEC](../../spec/SPEC.md) sebagai referensi bahasa, PRD sebagai
keputusan desain, atau [STATUS](../compiler/STATUS.md) sebagai
ringkasan status implementasi. Hitungan tabelnya dijaga mekanis oleh
`compiler/claw_tests/docs/check_syntax_appendix.py` (jalan di doc
tests) agar entri dan tabel hitungan tidak berpisah diam-diam;
checker yang sama menolak header basi: sebutan basis sebelum
bagian Delta harus sama dengan baris Basis ini, dan commit
sesudah basis yang menyentuh lampiran tanpa mengubah baris Basis
di commit yang sama ditolak bila riwayat git tersedia (slice yang
mengubah entri menaikkan basis ke basis slice-nya sendiri).

Kode status: **N** = native terbukti (lowering + eksekusi native
backend satu-satunya `llvm-direct-lld` menurut sumber); **C** = check
staged (lolos check/sema/HIR/MIR/LIR, native belum/staged bernama di
admission); **R** = ditolak bernama (diagnostik bernama, bukan lubang
diam); **?** = belum terverifikasi dari sumber yang dibaca.
Entri campuran dipecah per batas yang sumbernya beda; status entri
adalah status batas yang tertulis di kolom bentuk, bukan klaim semua
kombinasi bentuk itu.

Sumber singkat: SFI =
[syntax-form-inventory.md](../compiler/syntax-form-inventory.md);
FFI = [frontend-syntax-inventory.md](../compiler/frontend-syntax-inventory.md)
(ID F-*); STATUS = [STATUS.md](../compiler/STATUS.md);
SPEC = [SPEC.md](../../spec/SPEC.md);
BM = [builtin-methods.md](../compiler/builtin-methods.md);
CL22 = changelog `docs/changelog/2026-12-22-*.md`,
CL23 = `2026-12-23-*.md`, CL24 = `2026-12-24-*.md`,
CL25 = `2026-12-25-*.md`, disebut namanya
(indeks: [changelog](../changelog/README.md)).
Peringatan basi: baris FFI/SFI/SPEC yang tertinggal dari STATUS/changelog
soal native Array/Vec/Pool/f-string/closure dan Fase 4 (FFI
F-TYPE-10/12/16, F-LEX-09, F-TYPE-18, F-EXPR-22; SFI baris
Array/Vec/Span dan f-string; SPEC baris backend dan
closure/f-string) diselaraskan 22 Des 2026 bersama lampiran ini.
Baris inventaris lain bisa tetap tertinggal; di lampiran ini status
mengikuti sumber termuda yang eksplisit (STATUS/changelog/BM), dan
ketertinggalan yang diketahui dicatat, bukan disembunyikan.

## 1. Modul / share / import

Konsep kelompok: satu file satu modul; hanya deklarasi `share` yang
menyeberang modul, diimpor per nama (tanpa qualified type).

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| file = modul; `fn main()`/`-> Int32` hanya root `main.cat` workspace | entry tunggal, tidak bisa diimpor/dipanggil | N | SFI Declarations; FFI F-DECL-21 |
| `share fn` / `share shape` / `share choice` | ekspor item; non-share privat modul pendefinisi | N | SFI; FFI F-DECL-11; STATUS Modules |
| `share contract Name { ... }` ekspor-impor (alias = identitas sama) | kontrak menyeberang sebagai dirinya + implementasi manualnya | N | CL22 share-contract-view-literal (`revise_cross_module_contracts` native 42/2); SFI |
| `share fn` di dalam `implements` shape share | method ikut terekspor bersama shape-nya | N | FFI F-DECL-11; STATUS Modules |
| `import work.module.name`, `work.module.{ a, Shape }` | `work` = root workspace; shape/choice/contract wajib kapital | N | SFI; FFI F-DECL-15/16 |
| `import src.math as alias` | alias modul/item, wajib unik | N | SFI; FFI F-DECL-14 |
| `import super.{ sibling }` | impor satu level ke atas, wajib kurung grup | N | SFI; FFI F-DECL-17 |
| literal shape/view lintas modul | konstruksi hanya modul pendefinisi; luar lewat `share fn` factory/`Type.new` | R | CL22 share-contract-view-literal; FFI F-DECL-06, F-EXPR-07 |
| field non-`share` diakses lintas modul (baca/tulis/borrow) | field privat modul pendefinisi | R | STATUS Modules; FFI F-DECL-05 |
| field `view shape` non-`share` dibaca lintas modul | pengecualian visibilitas view: hari ini baca field non-`share` view hasil factory lintas modul lolos `claw check` (probe workspace 24 Des, diulang 25 Des 2026; kontrasnya field non-`share` shape biasa lintas modul ditolak `CAT0110`), tetapi ratifikasinya belum diputuskan dalam keputusan desain teratifikasi — status tetap `?`, perilaku aktual dicatat apa adanya | ? | STATUS Modules; CL22 share-contract residual |
| `implements` inherent pada tipe impor (orphan) | blok inherent hanya di modul pendefinisi tipe | R | STATUS Modules; FFI F-DECL-11 |
| qualified type `module.Name` (tipe/bound/literal/`api.Point.new()`) | bukan sintaks Cat; impor per nama/alias lalu nama polos | R | CL22 tutor-share-import; SFI Types |
| import item privat/tidak ada/beda kapital/`static`/re-export | tiap sebab ditolak dengan tutor perbaikannya sendiri | R | CL22 tutor-share-import |
| `share implements` | blok implements bukan item impor | R | FFI F-DECL-12; CL22 share-contract |
| `share fn` di implementasi contract | implementasi diekspor satu unit, share per method cara kedua | R | CL22 share-contract |
| siklus import, alias ganda, path tak teratasi | graf modul harus asiklik dan teratasi | R | FFI F-DECL-18 |
| re-export (`share import`, impor lewat modul perantara) | tidak ada bentuk re-export; impor dari modul pendefinisi | R | SPEC Dead code; CL22 tutor (re-export ditolak bernama) |

## 2. Deklarasi: val/var/fn/shape/choice/contract/static

Konsep kelompok: deklarasi eksplisit bertipe; `val` tak berubah,
`var` berubah, tanpa inisialisasi wajib definite assignment.

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| `fn name(params) -> Type { ... }`, return dihilangkan = `Unit` | fungsi bertipe eksplisit, argumen posisional saja | N | SFI; FFI F-DECL-01 |
| ekspresi terakhir blok = nilai (implicit return) | tail expression adalah hasil blok | N | SFI (`revise_implicit_return.cat`) |
| `val name = expr` / `val name: Type = expr` | binding immutable | N | SFI Statements; FFI F-STMT-01 |
| `var name = expr` / `var name: Type = expr` | binding mutable | N | FFI F-STMT-03 |
| `var name: Type` tanpa inisialisasi | definite assignment: wajib terisi di semua jalur sebelum baca, tanpa zero default; assign di operand kanan `and`/`or` kondisional (mungkin tak dievaluasi), baca sesudahnya `CAT0200` | N | SPEC Bindings; STATUS Ownership; CL22 uninit (`revise_uninit_native.cat`); CL23 short-circuit DA |
| `val name: Type;` deferred, diisi tepat sekali | tepat sekali di semua jalur lalu immutable; view deferred memperoleh borrow saat assignment itu | N | SPEC Bindings; STATUS Ownership (drop flag parsial) |
| baca mungkin-belum-terisi / `val` diisi dua kali | `CAT0200` mungkin-belum-terisi, beda dari maybe-moved `CAT0201` | R | SPEC Bindings; STATUS Ownership |
| deklarasi tanpa inisialisasi tak pernah diisi | `warning[CAT0301]`, error di `--release` | R | SPEC Bindings |
| `val _ = expr` | discard eksplisit, owned drop tepat sekali | N | SFI; FFI F-STMT-01 |
| `val (a, b) = tuple` destructuring (bersarang) | bongkar tuple plain konkret; batas owned/view ditolak bernama | N | SFI; FFI F-STMT-04 |
| `shape Name { field: Type }` | tipe produk nominal; field borrowed dilarang di shape biasa | N | SFI; FFI F-DECL-05 |
| `view shape Name[s] { field: ref[s] T }` | shape pembawa borrow ter-scope lokal | N | SFI; FFI F-DECL-06 |
| `choice Name { variant(Payload), ... }` | tipe jumlah, varian pengguna huruf kecil, payload posisional saja; varian payload-less (semua/campuran) native di binding beranotasi/parameter/return/field shape/elemen Vec-Array-Map/pick/`is`/derive Show, operand perbandingan `color == green` mengambil expected type dari operand choice lain, elemen literal koleksi (`vec`/`Array`/`set`, kunci/nilai `map` pool terpisah) dari elemen sibling yang menentukan tipe elemen, scrutinee `pick` dari pattern cabangnya bila tepat satu choice terlihat konsisten dengan pattern dan case scrutinee (`pick green { green { ... } red { ... } blue { ... } }`; nama ambigu dipilih pattern lain, argumen tipe choice generik diikat pattern bersarang/payload bare/payload konkret, scrutinee `if`/`pick` bersarang/call generik dan choice `share` lintas modul ikut), operand `try` dari `Result` yang ditentukan tipe binding terdeklarasi, tipe failure propagasi, dan payload `Ok`/`Fail`, receiver method bila metode/arity/argumen/expected result memilih tepat satu kandidat (`green.show()`, `none.code()` vs `none.code(5)`, `none.label()`; elemen literal koleksi hanya bila metode mengikat elemennya, `vec[green].len()` tetap ditolak), operand kiri `is` bersama tag-nya (`none is other` vs `none is level`), isi/return closure dari expected `fn`/sibling closure/sibling return/ikatan generik (`apply` dengan closure bare dan fallback konkret, return bare di samping return konkret), kedua operand perbandingan/operator (`green == red`, `green + red`, operand bertipe meneruskan tipe parameter metode), posisi `Show` (`println(green)`, f-string), dan expected type yang diteruskan lewat index/call closure (`vec[green][0]`, call closure literal langsung); nama case telanjang tanpa penentu unik (termasuk scrutinee tanpa pattern penentu/ambigu, receiver/`is`/perbandingan/`Show` ambigu, closure tanpa binder, dan argumen tipe generik yang tidak diikat apa pun) ditolak satu akar `CAT0116` bernama kandidatnya + tutor anotasi (bukan `Undefined variable`, bukan cascade per case bersarang), mismatch antar-choice `CAT0101` menamai kedua sisi, metode/tag tak dikenal pada kandidat tunggal `CAT0103`, salah kapital dinamai ejaan persisnya, variabel lokal se-nama case selalu menang | N | SFI; FFI F-DECL-07; CL24 choice-payloadless (`revise_choice_payloadless_native.cat` exact debug+release + 4 fixture bad bare-variant/carrier) |
| payload choice bernama (deklarasi/pattern/konstruksi) | ditolak + hint bungkus shape | R | SFI; FFI F-DECL-07 |
| payload choice borrowed (`ref`/`Str`/`Span[T]`, termasuk `Maybe[Span[T]]`/`Maybe[Str]`/`Result[ref T, ArenaError]` bersarang dan payload kedua) | payload choice wajib owned seperti field shape biasa; borrow tidak dilacak masuk choice, jadi ditolak `CAT0114` bertutor simpan owned/keep local | R | CL23 choice-span-payload (`revise_bad_choice_span_payload.cat` + 3 fixture sejenis) |
| `contract Name { fn ... }` signature saja | kontrak perilaku; body metode bukan default method; deklarasi contract sendiri bukan bentuk native (dispatch metode implementasinya N di baris `implements ... with Contract`) | C | FFI F-DECL-08 (MIR tanpa representasi deklarasi contract, hanya tag `contract=` pada fn/call; probe `claw mir` 25 Des 2026) |
| body metode di dalam `contract` | implementasi tempatnya di `implements` | R | FFI F-DECL-08 |
| `implements Name { fn ... }` (`self`/`self: ref`/`ref mut`) | metode inherent/contract, dispatch statis | N | SFI; FFI F-DECL-09 |
| `implements Name with Contract { ... }` konkret | implementasi kontrak untuk tipe konkret | N | SFI; STATUS Modules (lintas modul native) |
| `static name: Type = literal` scalar whitelist | konstanta program Bool/Char/Str/Unit/integer/USize/Float | N | SFI; FFI F-DECL-13 |
| `static` `Pool[T, N]` payload tanpa drop + `take()` (termasuk di badan closure) | akses eksklusif sekali seumur program, flag atomik, kedua panic; static tidak ditangkap closure, badan outlined menyebut static modul langsung seperti `fn` bernama, binding lokal se-nama tetap tangkapan normal | N | STATUS Arena final; BM Pool; `revise_static_closure_take_native.cat` exact batch integrasi 29 |
| `static` tipe lain / inisialisasi non-literal / Pool payload drop | static tak pernah di-drop, jadi payload drop tak sah | R | SFI; STATUS Arena final |
| `fn`/metode implements tanpa body di top-level | body-less sah hanya metode contract + `foreign c` | R | FFI F-DECL-02 |
| argumen bernama pada call | call posisional saja, hint bungkus shape | R | SFI; FFI F-DECL-01 |
| nama tipe builtin cadangan dideklarasikan pengguna | Arena/Id/Vec/Result dkk. cadangan | R | FFI F-DECL-22 |
| doc comment `///` di atas deklarasi | data top-level, `claw doc` Markdown satu file | C | SFI; FFI F-LEX-02 (bukan bentuk native) |
| komentar `//`, `/* */` bersarang | komentar leksikal biasa | N | FFI F-LEX-01 |

## 3. Tipe dan generik

Konsep kelompok: tipe eksplisit tanpa lifetime di permukaan; generik
dicek di definisi; monomorphization irisan 1-3 native untuk fn bebas
dan metode generik pada argumen tipe/penerima konkret termasuk
owned/agregat, dan closure yang menyebut parameter tipe
diinstansiasi per argumen tipe konkret (kelompok 8).

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| `Bool`, `Char`, integer Int8..Int128/UInt8..UInt128, `USize`, `Float32`, `Float64` | scalar daftar tertutup, varian kapital ASCII + alias `Int`/`UInt`/`Float` | N | SFI Types; FFI F-TYPE-01, F-LEX-04 |
| nama builtin bebas kapital: `int32`, `string`, `vec[int32]`, `result[int32, string]`, `arena[int32].new()`, `with T: show`, `@derive(show)` | semua tipe/kontrak builtin daftar tertutup sama segala kapitalisasi, satu identitas; `claw fmt` menulis bentuk kecil; tipe buatan tetap PascalCase, import kapital tidak berubah (ratified design decision, 23 Des 2026) | N | CL23 builtin-type-case (`revise_builtin_type_case_all.cat`, `revise_builtin_case_native.cat` exact) |
| `Float128` | nama dikenal, lowering staged v0.4 | R | SFI; FFI F-TYPE-03 (ditolak bernama di admission) |
| `Unit` return + `()` nilai tersimpan (binding/field/elemen koleksi) | Unit nilai satu cara, slot dummy 1 byte di koleksi | N | FFI F-TYPE-02 (native exact 21 Des); STATUS Annotations |
| `Str` borrowed vs `String` owned | literal borrowed statis vs owned move-only, tanpa konversi implisit | N | SFI; FFI F-TYPE-04 |
| `ref T` / `ref mut T` | borrow bersama/eksklusif tanpa lifetime tertulis | N | SFI; FFI F-TYPE-06 |
| `ref[s] T` scoped | borrow terikat scope bernama | N | SFI; FFI F-TYPE-07 |
| `ref mut[s] T` | staged, bukan permukaan v1 | R | SFI; FFI F-TYPE-08 |
| tuple `(A, B)`, singleton `(A,)`, proyeksi `.0` | produk anonim; cleanup owned agregat terbatas | N | SFI; FFI F-TYPE-05 (batas owned disebut) |
| `Result[T, E]`, `Maybe[T]` must-use; `Ok`/`Fail`/`Some`/`None` | error/opsional eksplisit wajib dipakai | N | SFI; FFI F-TYPE-14 |
| `Range[T]` integer/`Char` | rentang endpoint sejenis; float/campuran ditolak | N | SFI; FFI F-TYPE-11 |
| `Anchor[T]` | sel heap owned stabil, payload terbatas | N | SFI; FFI F-TYPE-15 |
| `shape Name[T]`, `choice Name[T]`, `Name[T]` pengguna | instansiasi generik konkret; literal bersarang butuh expected type | N | SFI; FFI F-TYPE-09 (batas expected type) |
| `fn name[T](...) with T: Contract` | bound dicek di definisi; dipanggil pada argumen tipe konkret skalar/owned/agregat/teks + bound builtin maupun kontrak pengguna dimonomorfisasi native, closure yang menyebut parameter tipe diinstansiasi per argumen konkret; return carrier dari dispatch bound: ringkasan definisi generik konservatif semua input bertipe borrow, subset sumber eksak dibuktikan per instansiasi dari persamaan badan implementasi tunggal (mutasi non-sumber sah, mutasi/move sumber `CAT0202`/`CAT0201`, termasuk impl generik/rekursi/operator bound/share lintas modul, dan path field implementasi: carrier yang terbukti meminjam `self.values` meninggalkan field disjoint dan argumen non-sumber bebas dimutasi, alias field yang dipinjam tetap `CAT0202`; batch integrasi 30 `revise_borrow_field_disjoint_native.cat` exact debug+release); return yang hanya mungkin membawa borrow (`T`, `Maybe[T]`) membuktikan sumber persis dari persamaan badan — `first[T](left, _) -> T` mutasi non-sumber sah exact langsung/terbungkus/forward, mutasi sumber `CAT0201`, instansiasi owned tak terjaga ringkasan konservatif (batch integrasi 31, `revise_borrow_generic_return_exact_native.cat` exact debug+release) | N | CL22 monomorph-scalar-native, monomorph-method-owned-native; CL23 monomorph-closure-native; CL25 borrow-return-contract-subset; FFI F-DECL-03 |
| `implements Box[T] with Contract with T: Bound` | orphan rule + overlap ditolak, tanpa specialization; metode dipanggil pada penerima konkret dimonomorfisasi native (termasuk argumen impl tetap `Pair[T, Int32]`) | N | CL22 monomorph-method-owned-native; SFI; FFI F-DECL-10 |
| `T.default()` pada parameter generik | di dalam fn/metode generik yang dimonomorfisasi jadi builtin Default konkret (termasuk `String`/`Vec[T]` hasil substitusi) | N | CL22 monomorph-scalar-native, monomorph-method-owned-native |
| literal shape generik di konteks generik (`Box { value: value }` dengan expected `Box[T]`) | expected type menyebut argumen tipe (return `fn`/`implements` generik, field bersarang, target assignment, argumen panggilan generik eksplisit); dicek terhadap bound di definisi, dimonomorfisasi native per instansiasi konkret termasuk field `T` owned, `Pair[T, U]`, koleksi `T`, share lintas modul; tanpa expected type atau argumen tipe dieja di literal tetap ditolak bernama | N | CL23 generic-shape-literal-native |
| `@constructor` generik | jalan hari ini konstruktor konkret per instansiasi, atau `fn new` generik manual yang membangun literal | R | CL22 tutor-share-import |
| anotasi lokal `val copy: T` / `Box[T]` di konteks generik | ditolak bernama + tutor inferensi | R | CL22 tutor-share-import |
| `Self` di luar contract/implements; nama telanjang `Fn`/`Tuple` | bentuk sah `fn(A) -> R` dan `(A, B)` | R | FFI F-TYPE-20 |
| `Never` ditulis pengguna | tipe internal cabang tak kembali | R | FFI F-TYPE-17 |
| tipe fungsi `fn(A) -> R` | nilai fungsi bertipe, parameter/binding/field | N | SFI closure row; FFI F-TYPE-18 (native sebagian, lihat kelompok 8) |
| `Send`/`Sync` turunan otomatis dari isi | manual implementation ditolak; threading sesudah v1 | C | SFI derive row; STATUS Annotations |

## 4. Ekspresi / operator / auto-deref

Konsep kelompok: ekspresi bertipe ketat, overflow defect semua mode,
akses lewat `ref` tanpa operator `*`.

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| literal Bool/int (desimal/0x/0b/0o, `_`, suffix)/float/Char/string+escape | literal range-checked terhadap tipe target | N | SFI Expressions; FFI F-LEX-05..08 |
| identifier, `self` | nama terikat dengan aturan kapital per kategori | N | FFI F-EXPR-02, F-LEX-03 |
| auto-deref field/method/index lewat `ref`/`ref mut` | borrow terbaca otomatis, satu cara tanpa `*` | N | SPEC Bindings; CL22 auto-deref |
| auto-deref plain: aritmetika/bitwise/unary/perbandingan scalar + copy-out plain (inisialisasi/assignment/return/argumen/field/payload/elemen) | data plain tersalin keluar borrow (scalar semua lebar/Bool/Char/Unit dan agregat plain shape/Array/Tuple/Maybe/choice yang seluruh bagiannya plain), borrow tak tersimpan ke slot plain dan slot hasil salinan bukan carrier borrow | N | CL22 auto-deref (`revise_auto_deref_native.cat` exact); CL25 fieldcopy (`revise_plain_copy_out.cat`, `revise_fieldcopy_native.cat` exact) |
| `*value` deref eksplisit | tidak ada operator deref, tutor auto-deref | R | SPEC Bindings; CL22 auto-deref |
| copy-out agregat owned lewat borrow (`return h.name` via `ref Holder`) | menyalin = move keluar storage pinjaman | R | CL22 auto-deref |
| `+ - * / %` numerik; overflow/`MIN / -1`/bagi nol defect semua mode | `%` integer saja; `MIN % -1` = 0 | N | SFI; FFI F-EXPR-10; STATUS Integer overflow |
| `a + b` teks (`Str`/`String` dua sisi) | `+` tidak menggabung teks: hasil gabungan storage baru tidak bisa jadi view `Str` dari satu dari dua sumber; satu diagnostik akar `CAT0101` menutor f-string `f"{first}{second}"` yang mengalokasi `String` owned (deklarasikan hasil/return `String`), view satu sumber (operand/span-nya), dan `view.to_string()` untuk salinan owned satu view; operator aritmetika lain pada teks menamai operator/tipe + tutor `==`/`!=`, `len()`, f-string | R | batch integrasi 29 (`revise_bad_text_plus_join.cat` satu error; pasangan sah `revise_text_join_native.cat` exact debug+release) |
| aritmetika `Char` | Char scalar Unicode bukan integer; keputusan terbuka | R | SFI; STATUS Maturity pass |
| `== != < <= > >=` non-asosiatif | numerik/Char semua; Bool/Str equality saja; rantai ditolak | N | SFI; FFI F-EXPR-11 |
| `and` / `or` / `not` short-circuit | logika Bool dengan batas ownership | N | SFI; FFI F-EXPR-09/11 |
| unary `-x` numerik | negasi unsigned/Char ditolak | N | SFI; FFI F-EXPR-09 |
| bitwise `& \| ^ ~ << >>` + compound `&= \|= ^= <<= >>=` | presedensi di atas perbandingan; overshift defect runtime semua mode | N | SFI; FFI F-EXPR-19 |
| `value is variant` | uji varian choice → Bool, tanpa binding/konsumsi | N | SFI; FFI F-EXPR-20 |
| `x as Type` cast numerik | target wajib nama numerik polos; `Char` bukan target | N | SFI; FFI F-EXPR-13 |
| `x as ref T` / `x as Int64[Int32]` target non-polos | ditolak bernama menyebut ejaan penuh + tutor | R | FFI F-EXPR-13 |
| `x.to[T]()` konversi integer aman → `Maybe[T]` must-use | `None` di luar rentang; `to[Char]`/float ditolak bernama | N | STATUS Integer overflow; FFI F-BUILTIN-03 |
| `checked_*`/`wrapping_*`/`saturating_*` (add/sub/mul/div/rem/neg) | overflow eksplisit per pilihan pemakai | N | STATUS Integer overflow; FFI F-BUILTIN-09 |
| range `a..b`, `a..=b`, `x in range` | endpoint sejenis, non-asosiatif | N | SFI; FFI F-EXPR-12 |
| call `f(args)`, method `x.m(args)`, `Name.new(...)`, `Ok(v)` | dispatch statis posisional | N | FFI F-EXPR-15 |
| method receiver lewat nama tipe/kontrak `Point.get()` | method receiver hanya pada nilai; associated fn tanpa `self` lewat tipe | R | STATUS Modules; SFI method row |
| field `x.field`, bersarang `x.inner.left` (termasuk lewat borrow) | proyeksi membawa alamat field asli di owner | N | SFI field row; STATUS Maturity pass Fase 1 |
| index `xs[i]` bounds-checked; `text[a..b]` view UTF-8 | index koleksi/Str range byte `Range[Int32]` | N | SFI; FFI F-EXPR-14; BM Str |
| borrow `ref place` / `ref mut place` / `ref[s] place` | borrow tempat, bukan temporary | N | SFI; FFI F-EXPR-08 |
| shape literal `Name { field: value }` modul pendefinisi | konstruksi lengkap dicek sema | N | SFI; FFI F-EXPR-07 |
| `print(x)` / `println(x)` satu argumen scalar/Str/String | output domain terbatas; agregat/Unit/Float128 ditolak di argumen | N | SFI Builtin; FFI F-BUILTIN-01 |
| `Str.len/is_empty/starts_with/ends_with/contains/get(range)` | metode teks byte-based, `get` tak pernah defect; method tak dikenal di `Str`/`String` (termasuk nama posisi byte lama yang hilang total 23 Des 2026) adalah error umum berkode `CAT0103` (typo lokal/builtin; method yang absen dari permukaan `share` tipe impor hari ini berkode `CAT0110` — pilihan `CAT0110` vs `CAT0103` untuk kasus impor itu keputusan terbuka, dicatat apa adanya dan tidak diputuskan di sini) bertutor `starts_with`/`ends_with`/`contains`, `scan byte over text`, dan view range byte — bukan penolakan bernama khusus | N | BM; FFI F-BUILTIN-04; CL23 byte-method-surface-cleanup; CL24 diagnostic-unknown-method-code |
| `String.as_str/clone/len/is_empty/capacity` | owned UTF-8 eksplisit; salinan owned `clone()`, view `as_str()` | N | SFI Builtin; FFI F-BUILTIN-02; CL23 str-string-conversion |
| `String.from(...)` | hanya sumber selain `Str` (ratified design decision, 2026-12-23); argumen `Str`/literal ditolak `CAT0113` bertutor `value.to_string()`, sumber non-`Str` (`Char`/`UInt8`/`Span[UInt8]`/`String`) belum diratifikasi jadi staged bernama, tidak diterima diam-diam | R | CL23 string-from-staged (`revise_bad_string_from_*`); PRD §12 |
| `Str.as_str()` pinjaman identitas, `Str.to_string()` salinan owned | as_str tanpa alokasi terikat sumber sama (mutasi/move owner ditolak); to_string alloc+copy bebas sumber, drop sekali | N | CL23 str-string-conversion (`revise_str_string_conversion.cat` + workspace exact debug+release) |
| `String.to_string()` | bukan ejaan kedua clone; tutor `clone()` / `as_str().to_string()` | R | CL23 str-string-conversion |
| `Char.from(UInt32) -> Maybe[Char]` | `None` untuk surrogate dan > U+10FFFF | N | SFI Builtin; FFI F-BUILTIN-03 |
| postfix `x!` | rewrite/macro staged v1.x, penolakan generik | R | SFI; FFI F-EXPR-21 (generik, bukan bernama — dicatat apa adanya) |
| raw string, multiline string | tidak ada di v1 | R | FFI F-LEX-10; SFI f-string row |
| generic `of` | dikecualikan dalam keputusan desain teratifikasi (20 Des 2026), bentuk penyesuaian generic belum diputuskan; hari ini `of` identifier biasa (`val of = 41` lolos check, probe 24 Des diulang 25 Des 2026) dan tidak ada bentuk generic `of` yang diterima/ditolak bernama (bentuk generic-nya parse error generik `CAT0002`, probe 25 Des 2026) | ? | SFI Keywords; FFI F-LEX-11 |
| semicolon pemisah statement | bukan sintaks Cat | R | SFI Statements |

## 5. Kontrol alur dan pattern

Konsep kelompok: alur eksplisit tanpa pengecualian; `pick` exhaustive
adalah satu-satunya pencocokan pola.

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| `if cond { } else { }` statement dan nilai (else wajib untuk nilai) | cabang Bool, join ownership dicek | N | SFI; FFI F-EXPR-17, F-STMT-15 |
| `loop { }`, `loop cond { }`, `stop`, `skip` | perulangan eksplisit, target stop/skip dicek | N | SFI; FFI F-STMT-10 |
| `scan item over iterable`, `scan item, i over iterable` | iterasi Range/Array/Vec/Span/Str saja; `i: USize` | N | SFI; FFI F-STMT-11 |
| `scope s { ... }` | wilayah borrow ter-scope, escape ditolak | N | SFI; FFI F-STMT-12 |
| `pick value { pattern { ... } }` statement dan nilai | exhaustive, kasus hilang dinamai, cabang unreachable ditolak; scrutinee borrowed (`ref`/`ref mut`) mengikat payload yang mengandung owned sebagai `ref payload` read-only (payload plain copy, wildcard tidak men-drop, owner diguard selama binding hidup lalu utuh sesudahnya), scrutinee owned tetap move/consume; `try` atas borrowed berpayload owned tetap ditolak bernama | N | SFI; FFI F-EXPR-18; `revise_pick_ref_owned_payload_native.cat` exact debug+release + fixture `revise_pick_ref_*`/`revise_bad_pick_ref_*` ; reinisialisasi scrutinee: kasus payload-less/plain tidak memindahkan scrutinee, jadi pick yang kasus mengonsumsinya menulis kembali holder (`Maybe[Wrap[Pool]]`, WrapWrap, statement/ekspresi) sah dibaca lagi exact, tanpa/kondisional write-back dan baca di dalam kasus tetap `CAT0201` (batch integrasi 30, `revise_pick_reinit_native.cat`); bentuk wildcard yang tersisa hanya varian payload-less/plain sama sahnya, wildcard yang masih bisa mengenai payload owned tetap mengonsumsi `CAT0201` (batch integrasi 32) |
| `pick` atas temporary/proyeksi berpayload owned (`pick make()`, `pick table.remove(...)`, `pick run()` Result) | batas staged bernama `CAT0201` sama di check/validate/build: pindahkan choice ke variabel lokal dulu lalu pick lokalnya (pasangan sah exact); payload plain temporary, scrutinee borrowed `ref payload`, dan carrier borrow (`Result[ref mut Maybe[...], ArenaError]` dari `try_get_mut`, `Maybe[ref Payload]` dari `Map.get`) tetap baris pick di atas | R | audit adversarial batch integrasi 29 P2-4 (`revise_bad_pick_temporary_owned_payload.cat`, `revise_bad_pick_remove_temporary_owned_payload.cat`) |
| pattern `_`, binding, varian `Ok(v)`, bersarang `Ok(Some(x))`, tuple `(a, b)` | matriks exhaustiveness rekursif | N | SFI pick patterns; FFI F-PAT-01..05 |
| pattern literal / guard / or-pattern | bukan permukaan Cat, ditolak bernama + hint | R | SFI; FFI F-PAT-06..08 |
| varian di dalam pattern tuple | field tuple belum bisa choice | R | SFI; STATUS Pick patterns |
| `val x = try expr` | propagasi error tipe identik ke fn pengembali `Result` | N | SFI; FFI F-STMT-05 |
| `val x = try expr else err { ... }` | handler wajib mengakhiri jalur | N | SFI; FFI F-STMT-06 |
| `var x = try ...`, `return try ...`, `try` berantai | `try` hanya inisialisasi `val`, satu lapis `Result` | R | SFI Statements |
| `return expr` / `return` | keluar fn bertipe signature | N | SFI; FFI F-STMT-09 |
| rekursi fn langsung/tak langsung; kehabisan stack thread utama | rekursi native tanpa cek per panggilan; stack habis = defect bernama `fatal: stack overflow; ...` di stderr + exit 101 debug dan `--release` (handler SIGSEGV+sigaltstack, keputusan desain teratifikasi 24 Des 2026), tanpa janji kedalaman maksimum/unwinding/cleanup; SIGSEGV bukan-overflow mempertahankan perilaku asal | N | SPEC (paragraf stack exhaustion); STATUS Stack-overflow guard; changelog `2026-12-24-stack-overflow-guard` |
| assignment `place = expr` ident/field/index | statement bukan nilai; eval dan drop lama tepat sekali; field owned lewat owner `ref mut`, field lewat index `hs[0].s = ...`/`view[0].s = ...` pada owner `var`/`ref mut`/Span terbukti-mutabel (RHS boleh membaca field lama, compound place dihitung ulang sesudah RHS yang menumbuhkan Vec; root `val`/shared/Span read-only tetap `CAT0112`/`CAT0202`), dan pointee utuh binding `ref mut` (`a = value`, plain `a = b` bentuk swap) mengganti slot terdeklarasi, `a = ref mut y` rebind ditolak, pointee owned tak copy-out | N | SFI; FFI F-STMT-07; CL25 fieldcopy (`revise_field_setter_ref_mut.cat`, `revise_fieldcopy_native.cat` exact); batch integrasi 29 `revise_index_field_assignment_native.cat` exact |
| compound `+= -= *= /= %=` ident/field/Span index | eval-sekali, overflow defect | N | SFI; FFI F-STMT-08 |
| compound index `a[i] += x` Array/Vec plain numerik | index eval sekali, bounds-check sebelum RHS | N | STATUS Fixed arrays |
| assignment field bersarang `outer.inner.x = ...` | pinjam nilai dalam dulu | R | SFI; FFI F-STMT-07 |
| blok telanjang `{ ... }` sebagai statement | parser tidak menghasilkannya | R | FFI F-STMT-14 (penolakan generik) |
| dead code `CAT0301`: unreachable, binding/parameter/scan/pattern/try tak terpakai, fn privat unreachable, import tak terpakai | warning check/debug, error `--release` | N | SPEC Dead code; SFI dead code row; STATUS Dead code |
| dead code shape/choice/contract/static privat, field tak terbaca, varian tak terkonstruksi | `CAT0301` reachability terpadu; share/view/derive-Show/Default dikecualikan terbukti | N | CL22 dead-code-decls; SPEC Dead code |

## 6. Ownership / borrow / move

Konsep kelompok: kepemilikan tunggal, borrow tanpa lifetime tertulis,
compiler yang membuktikan keamanan dan menutor perbaikan.

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| move nilai owned, use-after-move `CAT0201` | nilai berpindah sekali, pemakaian sesudahnya error tutor | N | STATUS Ownership; FFI F-TYPE-04 |
| borrow bersama `ref` vs eksklusif `ref mut` konflik `CAT0202` | satu eksklusif atau banyak bersama, path-based | N | FFI F-TYPE-06; STATUS Ownership |
| borrow berakhir di last use carrier (dataflow release) | mutasi owner/borrow kedua/`Vec.push` sesudah view terakhir dibaca sah | N | CL22 borrow-last-use (`revise_borrow_last_use.cat` exact debug+release) |
| rebind carrier di semua jalur (kedua cabang `if`, semua cabang `pick`, loop/scan, cabang lain return/stop/mati, swapped-branch) | rebind membunuh borrow lama di jalur itu; mutasi owner sebelumnya sah bila tak ada jalur membaca view lama | N | CL22 borrow-reassign-kill; CL23 borrow-rebind-flow + scan-rebind-downgrade-temporary (`revise_borrow_rebind_flow.cat` + `revise_borrow_rebind_loop_flow.cat` + `revise_borrow_scan_rebind_nested.cat` exact debug+release) |
| carrier disebut di closure / luar loop-scan / token warisan pick-try | tak pernah lepas dini (konservatif) | R | CL22 borrow-last-use |
| shadowed carrier | tetap reject leksikal (residual jujur) | R | CL22 borrow-last-use residual |
| tulis lewat carrier `ref mut` scalar | borrow tetap hidup selama carrier hidup | N | STATUS Ownership (carrier evidence) |
| reborrow carrier lokal untuk satu call | bersarang di bawah borrow-nya sendiri | N | STATUS Ownership |
| return `ref mut` view | ditolak sema `CAT0114` | R | STATUS Fixed arrays; FFI F-TYPE-06 |
| return `ref Array[T, N]` | hasil membawa alamat owner caller (ABI ptr seperti parameter); owner tetap terpinjam selama view hidup, return view lokal ditolak sema, `ref mut` tetap `CAT0114`, temporary downgrade `ref mut`→`ref` bersarang di call lain sah | N | STATUS Fixed arrays; CL23 ref-array-return + scan-rebind-downgrade-temporary (`revise_ref_array_return.cat` + `revise_downgrade_temporary_nested.cat` exact debug+release) |
| discard temporary owned / must-use tak dipakai | ikat atau `val _ = ...`, cegah bocor diam | R | SFI; FFI F-STMT-16 |
| partial move field owned | proyeksi owned tak dipindah sebagian | R | FFI F-EXPR-16 |
| `Span` hasil `ref Vec` menahan owner | ganti owner di bawah span hidup ditolak check | N | STATUS Vec/Span (`revise_vec_span_return.cat`) |
| mutasi owner di dalam `scan` atas koleksi/Str | token borrow owner dipegang scan, `CAT0202` | R | STATUS Span range (tutup use-after-free Str) |
| MIR move/borrow gate (dataflow CFG gerbang kedua) | cek liveness kedua; terlacak: argumen/receiver builtin-foreign-closure, scrutinee pick/try mengonsumsi, scan borrow termasuk root parameter, presisi field-path, carrier + copy-nya, token warisan pick/try, capture closure (multi-root), branch-merge may-set, borrow turunan parameter/static, rebind scan must-enter termasuk bersarang di cabang/pick/loop-scan dalam (liveness kedatangan pertama); borrow hasil call closure terlacak may-set capture+argumen borrow (konflik ganti-owner fixture terpin `revise_bad_closure_call_borrow_conflict.cat` ditolak `claw check` berkode aktual `CAT0201`, probe 25 Des 2026; gerbang MIR ikut jalan di `check` sejak batch integrasi 18), view hasil method ditolak AST `CAT0202`, return statis tidak meminjam owner; proyeksi temporary anonim + scan literal/temporary dilacak ber-root slot temporary (`$anon:%tN`, escape melampaui konstruk tetap definite); residual untracked: sumber tanpa stamp provenance | C | STATUS Ownership (bukan checker utama); CL23 mir-dataflow-tracked-calls-scrutinee + mir-param-root-borrows + mir-borrow-provenance + closure-call-borrow-provenance + CL25 mir-anonymous-temporary-provenance |

## 7. Koleksi: Array/Vec/Span/Set/Map/Queue/Arena/Pool

Konsep kelompok: koleksi elemen bebas termasuk drop; Arena/Pool satu
API identik tujuh metode lewat `Id[T]`; Set/Map/Queue semantiknya
diputuskan dalam keputusan desain teratifikasi 24 Des 2026 (`Hash`+`Equal`, urutan insertion,
permukaan minimal) dan diterima native pada gate integrasi hari
itu juga (fixture exact debug+release + fault-injection OOM).

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| `Array[T, N]` literal `[a, b, c]`, index, scan, store, `len/is_empty` | panjang tetap bagian tipe, elemen plain semua lebar + owned drop + zero-size (`Array[Empty, N]`, keputusan desain teratifikasi 25 Des 2026) | N | STATUS Fixed arrays; BM Array; `revise_zero_size_containers.cat` exact debug+release |
| `Array[T, N]` elemen tak ter-resolve native | frontend terlacak, admission menolak bernama | R | SFI Array rows (batas elemen) |
| `ref Array`/`ref mut Array` parameter (index/len/scan/span/store/replace) | parameter membawa alamat owner | N | STATUS Fixed arrays |
| `vec[a, b, c]`, `vec[]` berkonteks tipe | literal Vec elemen ter-resolve native, satu alokasi heap | N | STATUS Vec; BM `vec[...]` |
| `Vec[T]` `len/is_empty/capacity/span/push/try_push/pop` | tumbuh geometris; `try_push`/`pop` must-use `Maybe`; elemen zero-size sah slot dummy internal 1 byte (25 Des 2026) | N | BM Vec push; STATUS Vec growth + OOM fault-injection; `revise_zero_size_containers.cat` + alloc-fault `Vec[Empty]` |
| `Vec.truncate/clear/reserve/shrink_to_fit/has_capacity` | staged, hint push/try_push/pop; Vec/Set/Map/Queue tanpa nama konstruktor `new`/`from`; Set/Map dibangun literal atau kosong lewat kontrak `Default` (`Set[T].default()`/`Map[K, V].default()`, sama seperti `Vec[T].default()`), nama associated tak dikenal = error generik bertutor literal/default; `Queue` dibangun `Queue[T].default()` + `push` (diputuskan 24 Des 2026), literal `Queue` staged bernama dan `Queue.new()` bukan bentuk Cat | R | BM; SFI Builtin |
| `Span[T]` view, `len/is_empty`, index, scan, store elemen lewat Span terbukti-mutabel dari `ref mut` (termasuk `Span[fn]` dan salinannya, parameter `ref mut Span[fn]`) | view borrow tanpa drop elemen; `Span[Empty]` sah (25 Des 2026); push owner di bawah Span hidup dan store lewat Span shared/plain tetap `CAT0202`/`CAT0112` | N | BM Span; STATUS Vec/Span owned; `revise_zero_size_containers.cat`; batch integrasi 29 `revise_span_fn_writable_native.cat` exact |
| `x.span()` utuh dan `x.span(a, b)`/`x.try_span(a, b)` terbatas | view setengah terbuka; `span(a,b)` trap OOB, `try_span` tak pernah trap | N | BM span(a,b); STATUS Span range (trap = pilihan maintainer belum diratifikasi terpisah) |
| sub-span `Span.span(...)` | sub-span dari owner, bukan dari Span; method tak dikenal lain di Span = error umum bertutor `span(a,b)`/`try_span(a,b)` dari owner | R | BM unknown Span method; STATUS Span range |
| `replace(i, v)` Array/Vec `ref mut` | ambil elemen keluar, bounds-check semua mode | N | BM replace; STATUS Span range |
| index sebagai borrow, move-out elemen owned | elemen owned dibaca lewat borrow, keluar lewat `replace`/`pop` | N | STATUS Span range collection elements |
| elemen borrowed/`Float128` di Vec/Span | ditolak check bernama | R | SFI Vec/Span rows; BM |
| `Set[T]`/`Map[K, V]` tipe + storage + field shape | buffer `{ptr, len, cap}` sama seperti Vec (layout frontend 24 byte, field shape native); kunci wajib `Hash`+`Equal` (builtin skalar/teks/`Unit`, `@derive(Hash, Equal)` shape termasuk berfield `Unit`, manual `implements`), `Float32/64/128` bukan kunci ditolak bertutor (keputusan desain teratifikasi 24 Des 2026); `Unit` kunci sah lewat `Hash` konstanta tetap + `Equal` selalu `true` (keputusan desain teratifikasi 24 Des 2026 menutup konflik PRD/spec-semantics 11): `Set[Unit]` paling banyak satu elemen, `Map[Unit, V]` satu kunci insert ganti value, value `Map[K, Unit]` native | N | `revise_set_map_queue_native.cat` + `revise_smq_unit_hash_equal.cat` exact debug+release (Bag berfield Set/Map/Queue); PRD keputusan Set/Map/Queue + `Unit` `Hash`/`Equal` 24 Des 2026; kunci/elemen/value zero-size (`Set[Empty]` maks satu, `Map[Empty, V]` satu kunci, `Map[K, Empty]`) native 25 Des 2026 `revise_zero_size_containers.cat`; kunci choice berpayload owned (`String`) dengan Hash/Equal manual bisa ditulis sejak pick-ref mengikat `ref payload` (25 Des 2026), `revise_pick_ref_owned_payload_native.cat` exact debug+release, derive choice tetap staged bernama |
| `set(...)`, `map{...}`, `Set[T].default()`/`Map[K, V].default()` kosong, metode Set/Map (`insert/get/get_mut/contains/remove/len/is_empty`, `scan` Set `ref T` / Map `entry: ref (K, V)`) | semantik teratifikasi 24 Des 2026: urutan insertion deterministik bebas hash/collision, duplikat pertahankan kunci+posisi pertama (Map ganti value, kembalikan lama `Maybe[V]` must-use; Set `insert -> Bool`, argumen duplikat di-drop tepat sekali), `get(ref K) -> Maybe[ref V]` meminjam owner, `get_mut(ref K) -> Maybe[ref mut V]` receiver `ref mut` (keputusan desain teratifikasi 26 Des 2026: kunci tetap read-only, borrow eksklusif terikat owner memblokir insert/remove/move/reassign/get/get_mut lain selama hidup (`CAT0202`; move/reassign owner `CAT0201`), absent `None` must-use, urutan+kunci tersimpan tidak berubah, mutasi terlihat get/scan sesudah borrow berakhir; `Set` tetap tanpa `get_mut` karena elemen adalah kunci, ditolak bernama bertutor remove+insert; assignment langsung `get_mut(...) = value` tetap keputusan tertunda terpisah, ditolak bernama bertutor pick/binding), literal = insert berurutan, remove menggeser dan insert ulang masuk akhir, OOM insert abort `fatal: collection allocation failed.` | N | `revise_set_map_queue_native.cat` + `revise_map_get_mut_native.cat` + `revise_map_get_mut_workspace/` exact debug+release; `revise_smq_set_map_queue.cat` check; alloc-fault Set/Map insert abort; changelog `2026-12-24-set-map-queue-hash-equal`, `2026-12-26-map-get-mut` |
| `Queue[T]` tipe, `Queue[T].default()`, `push/try_push/pop/len/is_empty`, `scan` depan-ke-belakang `ref T` | semantik teratifikasi 24 Des 2026 cermin `Vec`: FIFO, `pop -> Maybe[T]` must-use tidak panic, `push` OOM abort, `try_push -> Maybe[T]` kembalikan elemen saat OOM tanpa mengubah antrean; literal `Queue` staged bertutor `Queue[T].default()` + `push`, `Queue.new()` bukan bentuk Cat; `Queue[Unit]` native exact slot dummy seperti `Vec[Unit]` (keputusan desain teratifikasi 24 Des 2026 menutup konflik PRD/spec-semantics 11; `revise_smq_unit_elements.cat`); `Queue[Empty]` zero-size native 25 Des 2026 slot dummy internal yang sama | N | `revise_set_map_queue_native.cat` exact debug+release; `revise_queue_try_push_oom.cat` fault-injection exact + alloc/free report; PRD keputusan 24 Des 2026 |
| `Arena[T].new/alloc/try_alloc/get/get_mut/try_get/try_get_mut/reset/len` | heap homogen, `alloc` → `Id[T]`, OOM abort/`None`, reset drop terbalik tepat sekali; payload `Unit` dan zero-size lain sah stride dummy yang sama (Unit native sejak 21 Des 2026, zero-size umum 25 Des 2026) | N | STATUS Arena final; BM Arena; `revise_unit_collections.cat` (Arena[Unit] alloc/get/get_mut/try_get/try_get_mut/reset exact debug+release) + `revise_zero_size_containers.cat` |
| `Pool[T, N]` API identik Arena, inline tanpa heap | penuh = OOM, tanpa free per slot; payload `Unit` (`Pool[Unit, N]`, native sejak 21 Des 2026) dan zero-size lain (`Pool[Empty, N]`, 25 Des 2026) sah; payload carrier `Maybe[String]`/choice berpayload owned/`Map[...]` alloc di tempat, mutasi lewat carrier ter-bind `val cell = pool.get_mut(id)` lalu `cell = value` mengganti payload utuh (lama di-drop tepat sekali) atau `cell.insert(...)` untuk `Map`, `pick` langsung atas `try_get/try_get_mut` termasuk payload choice (batch integrasi 30) | N | STATUS Arena final Pool; BM Pool; `revise_unit_collections.cat` + `revise_pool_unit_payload.cat` exact + `revise_zero_size_containers.cat` + `revise_pool_carrier_payload_native.cat` exact debug+release |
| `Id[T]` simpan di Array/Vec/Span, `==`/`!=` | self-reference lewat id indeks+generasi+tag | N | STATUS Arena final; FFI F-BUILTIN-06 |
| `ArenaError` pick exhaustive (`StaleId`/`ForeignId`/`OutOfBounds`) | sebab kegagalan `try_get`/`try_get_mut` tanpa panic | N | STATUS Arena final |
| payload Arena/Pool borrowed/nested `Anchor` | payload owned bebas borrow saja; payload `Unit`/zero-size bukan baris ini — sah native di baris Arena/Pool di atas | R | STATUS Arena final; BM Pool |

## 8. Closure / f-string

Konsep kelompok: closure tangkap pinjam secara default, `move` ambil
milik; f-string interpolasi wajib `Show` tanpa mini-bahasa format.

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| `\|x\| expr`, `\|x\| -> { ... }` tangkapan pinjam plain scalar/agregat plain | borrow capture default, owner tetap bisa dipakai | N | SFI closure row; CL22 closure-owned-captures |
| `move \|x\| ...` tangkapan owned/agregat (String, shape owned, Array/Vec owned, Anchor/Arena/Pool, closure lain) | environment heap memiliki tangkapan, drop tepat sekali urutan terbalik | N | CL22 closure-owned-captures (`revise_closure_owned_native.cat` exact + sanitizer) |
| mutasi tangkapan `move` (assign, field, `ref mut self` method, lend `ref mut`) | persisten lewat slot environment antar-call | N | CL22 closure-owned-captures |
| mutasi tangkapan pinjam lewat field/method/lend | error frontend tutor (lubang ditutup slice ini) | R | CL22 closure-owned-captures |
| tangkapan pinjam nilai owned/agregat yang tetap lokal (String, shape owned, Array/Vec owned, Anchor/Arena/Pool, closure bersarang) dan carrier borrowed-bits top-level (`Span` termasuk `Span[fn]`, `Str`, `ref T`, `ref mut T` baca-saja, `Maybe[Span[T]]`/`Maybe[Str]`/`Maybe[ref T]`, `Result[ref T, ArenaError]`) | environment stack melihat bit owner read-only, header drop null, owner tetap bisa dipakai dan drop sekali di akhir scope-nya; guard borrow frontend menahan mutasi owner selagi closure/kontainer/payload-nya hidup dan berakhir di call/last-use closure transient yang tidak escape (immediate/argumen/named/method, hasil carrier diikat), sehingga mutasi owner sesudahnya sah; simpan/return/escape/mutasi selagi hidup tetap `CAT0202`/`CAT0201`/`CAT0114`; ringkasan param-escape frontend membuktikan closure tidak lolos dari owner lewat parameter (admission backstop); tangkapan `move` carrier `Str`/`ref T` sejajar `Span`/`Maybe[Str]` native exact (if/pick merge, binding, argumen call-only, kontainer lokal, loop-store last-use `Str`/`Span[fn]`), sedangkan return/simpan lewat parameter/forward ke helper penyimpan sah exact bila provenance implisit sumber parameter terlacak (batch integrasi 32, keputusan desain teratifikasi 26 Des 2026: tanpa sintaks baru, compiler yang melacak; pemanggil tidak boleh mutasi/move/drop/reassign sumber selagi closure hidup, banyak sumber/cabang union may-set, kontainer/field/generik menyembunyikan provenance tanpa menghilangkannya, store static/global ditolak, `share` lintas modul deterministik dari parameter, sumber lokal/rekursi/ambigu tak terbukti `CAT0202` bertutor owning capture, nol alokasi/salinan diam-diam dan nol lifetime permukaan; `revise_closure_provenance_native.cat` + `revise_closure_provenance_workspace/` exact debug+release, negatif frontend `revise_bad_closure_provenance_*.cat`); tangkapan `move` carrier `ref T`/`ref mut T` berpointee owned (lokal, parameter, generik `ref T`, `Maybe[ref String]`, binding pola `Map.get`/`Pool.try_get`/`try_get_mut`, item scan) tidak pernah men-drop pointee — slot environment snapshot bit carrier, owner drop sekali — dan bentuk tersimpan `Vec[fn]`/`Maybe[fn]`/field/`Queue[fn]`/`Arena[fn]`/`Pool[fn]` menjaga owner selagi kontainer masih mungkin dipanggil dan guard berakhir di last-use kontainer (push/field/index/nested/helper store-effect/metode `self`/alloc, cabang dan loop), sehingga mutasi owner sesudah call terakhir sah tanpa drop kontainer; mutasi/insert/reset owner selagi masih mungkin dipanggil, termasuk lewat alias `ref mut Vec[fn]`/`Span[fn]` writable, `CAT0202`/`CAT0201`, assign/metode mutasi lewat tangkapan carrier `CAT0114` di check; tangkapan `move` view-shape mentransfer guard owner-nya (mutasi selagi hidup `CAT0201`, forward helper penyimpan mengikuti provenance implisit yang sama) (batch integrasi 31, `revise_closure_ref_owned_pointee_native.cat` exact debug+release) | N | CL23 closure-borrow-owned + CL24 closure-param-escape-summary (`revise_closure_borrow_owned_native.cat` exact + sanitizer) + CL25 span-fn-borrow-owner (`revise_span_fn_borrow.cat` exact) |
| closure tangkapan pinjam yang lolos dari owner (disimpan lewat parameter/method/generik/`share`, di-assign ke variabel di luar scope owner lalu dipanggil sesudah owner drop, return/simpan/capture) | ditolak `CAT0202` di `check` (ringkasan param-escape sensitif-instansiasi MIR, termasuk implementasi menyimpan yang hanya terjangkau dispatch bound-contract generik; instansiasi bound yang hanya memanggil tetap sah; simpan langsung `CAT0114`), hint `move` | R | CL24 closure-param-escape-summary + closure-bound-dispatch-escape (fixture param/method/generik/share/bound terpin) |
| closure disimpan di field shape / return literal `move` / parameter `fn(A) -> R` / dibuat di loop / ganti di `var` | nilai closure kelas satu dalam batas itu | N | CL22 closure-owned-captures |
| closure owned (non-capturing/`move`) disimpan di elemen `Vec`/`Array`, dibaca lewat `Span`, payload `Arena`/`Pool`/`Anchor`/`Maybe`/`Result`/choice, koleksi bersarang/generik | fat pointer adalah slot elemen/payload; drop glue koleksi men-drop environment tepat sekali, tangkapan mutasi persisten lewat elemen; closure pinjam yang disimpan tetap R (baris escape di atas) | N | CL23 closure-collection (`revise_closure_collection_native.cat` exact + sanitizer) |
| return binding/parameter closure owned, return elemen `pop`/`replace`, simpan parameter closure ke koleksi | nilai owned berpindah ke pemanggil/koleksi; closure pinjam tak pernah sampai ke return/simpan karena bukti escape di titik pembuatan | N | CL23 closure-collection |
| signature owned/agregat/borrowed/fn bersarang (`fn(String) -> String`, `fn(ref mut Vec[T])`, `fn() -> Box[T]`/`Color`, nested `fn`, `Unit`, `Span`/`Str`, return `ref Array`), closure di field shape/elemen koleksi dengan signature itu, tangkapan borrowed-storage (`Span`, view `Str`, `Maybe[Span]`, carrier `ref T`/`ref mut` plain), tangkapan zero-size terpakai, mutasi tangkapan Tuple/`Id`, salinan closure borrow/static, klaim static Pool lewat tangkapan closure | ABI thunk mencerminkan ABI fn bernama yang diturunkan dari ejaan `fn(A) -> R` saja: owned/agregat indirect lewat slot hasil pemanggil, borrow alamat mencapai storage owner (mutasi terlihat pemanggil), tangkapan borrowed-storage menyalin bit view ke environment dengan guard frontend anti-escape/mutasi owner; signature yang tidak teresolusi native (`Float128`, raw) tetap staged bernama | N | batch integrasi 29 (`revise_closure_signature_native.cat` + fixture carrier/static-copy/generic-literal exact debug+release; changelog `2026-12-26-check-build-parity-closure-signature`) |
| closure owned (`move`-capture/non-capturing) di field tuple | fat pointer field tuple langsung: environment drop tepat sekali bersama tuple, tangkapan mutasi persisten, return tuple closure dan destructure exact debug+release; closure borrow-capture di tuple `CAT0111`, move-out lewat proyeksi `CAT0201` (destructure), tuple closure disematkan ke tipe lain `CAT0113`, field owned lain tetap aturan field plain `CAT0111` | N | batch integrasi 31 (`revise_closure_tuple_field_native.cat` exact debug+release; changelog `2026-12-26-closure-ref-pointee-provenance-tuple`) |
| tangkapan mutasi bersarang (closure `move` di dalam closure `move` memutasi tangkapan plain/copyable outer) | inner menyalin nilai slot environment outer saat dibuat; mutasi inner persisten antar-call inner, slot outer mempertahankan nilainya untuk call outer berikutnya; tangkapan owned bersarang tetap `CAT0201`, mutasi tangkapan pinjam `CAT0114` | N | batch integrasi 30 (`revise_closure_nested_mutated_native.cat` exact debug+release) |
| closure di fn/metode generik menyebut parameter tipe `T` (tangkapan pinjam/`move` nilai `T`, signature `fn(T) -> T`, `T.default()`/bound `Show`/`Default`/kontrak pengguna di badan, closure bersarang, return/simpan/mutasi tangkapan `move`) | satu salinan outlined per set argumen tipe konkret yang disebutnya, dedupe; tangkapan carrier `ref T` dan signature owned pada argumen owned native seperti padanan konkretnya (batch integrasi 29) | N | CL23 monomorph-closure-native (`revise_monomorph_closure.cat` exact + sanitizer, workspace lintas modul) |
| f-string `f"...{expr}..."`, `{{`/`}}`, bersarang | interpolasi wajib `Show`, hasil `String` | N | STATUS Literals + matrix S12 (builtin Show native); SFI f-string row |
| f-string interpolasi tipe `@derive(Show)` | bentuk konstruksi persis, rekursi field/payload tanpa pengutipan | N | CL23 derive-show-native (`revise_derive_show_native.cat` exact + sanitizer) |
| f-string interpolasi tipe `Show` tulisan tangan/kontainer/`ArenaError`/`Anchor` | dispatch metode manual (generik konkret termasuk), kontainer `[elemen, ...]`, dan `Anchor.new(payload)` dari ekspansi, teks sama dengan `value.show()` | N | CL23 container-show-native + anchor-show-native (`revise_container_show_native.cat`, `revise_anchor_show_native.cat` exact + sanitizer) |
| format spec f-string `{x:spec}` | tanpa mini-bahasa format | R | SFI f-string row |

## 9. Foreign / raw

Konsep kelompok: batas unsafe eksplisit dan teraudit; signature hanya
di kode, `claw.toml` hanya penautan.

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| `foreign c { fn ... }` signature scalar, dipanggil di `raw { }` | lowering native lawan libc default lewat external contract | N | SFI foreign row; FFI F-DECL-19; SPEC backend boundary |
| `raw { ... }` berisi panggilan foreign scalar / isi lolos admission biasa | blok unsafe eksplisit ter-lower native dalam batas itu | N | FFI F-STMT-13; SFI raw row |
| `Str.as_c_str()`/`String.as_c_str()` -> `Result[raw CStr, CStrError]`, parameter `foreign c` `raw CStr` | keputusan desain teratifikasi 26 Des 2026: pinjaman tanpa alokasi/salinan berterminator tanpa NUL interior, must-use `pick`/`try`, `Fail(InteriorNul)`/`Fail(NotTerminated)`, scan O(n), payload hanya argumen foreign di `raw { }` selagi owner utuh; `strlen`/`puts` exact debug+release | N | SPEC backend boundary; SFI foreign row; changelog `2026-12-26-foreign-c-as-c-str-link-libraries` |
| `[link] libraries = [...]` di `claw.toml` | penautan non-libc termasuk libm, nama polos tervalidasi anti-injeksi, duplikat dibuang deterministik; `fabs`/`fabsf` exact debug+release; entri signature di `claw.toml` error generik kunci tak dikenal bertutor `foreign c` di kode | N | SPEC backend boundary; FFI F-DECL-19; changelog `2026-12-26-foreign-c-as-c-str-link-libraries` |
| return `raw CStr`, callback `fn(...)`, variadic, konversi teks implisit, Bool/Char/integer kecil/agregat ABI foreign | ditolak bernama bertutor `CAT0115` untuk batas raw/foreign; kepemilikan/nullability hasil asing, callback, variadic belum diputuskan | R | SPEC backend boundary; SFI foreign row; changelog `2026-12-26-foreign-c-as-c-str-link-libraries` |
| `foreign` bahasa selain c / body / `self` / `share` / annotation / blok kosong | ditolak parser bernama | R | FFI F-DECL-19 |
| anotasi `raw CStr` di luar parameter foreign, simpan/return/capture payload `as_c_str`, `Addr`/`RawPtr`/`RawMut`/`OwnedCStr` katalog | payload terkurung argumen foreign di `raw`; bentuk simpan/return/closure/generik/anotasi ditolak bernama `CAT0115`, handle lain ditolak bernama | R | FFI F-TYPE-19 |
| search path penautan (`[link] search_paths`) | belum diputuskan; ditolak bernama staged, pustaka hanya teratasi dari path pencarian default linker | R | SPEC backend boundary; changelog `2026-12-26-foreign-c-as-c-str-link-libraries` |
| raw/FFI luas di luar irisan scalar | staged bernama, bukan lubang diam | R | STATUS Not available; SFI raw row |

## 10. Anotasi / derive

Konsep kelompok: anotasi `@` daftar tertutup; derive dicek per
field/payload, format derive Show bentuk konstruksi (keputusan
keputusan desain teratifikasi 23 Des 2026), bentuk di luar irisan ditolak bernama.

| Bentuk | Konsep | Status | Sumber |
|---|---|---|---|
| `@constructor` shape non-generik → `new` | konstruktor bangkitan modul yang sama, ikut terekspor bila shape share | N | SFI annotations; FFI F-DECL-20; STATUS Modules |
| `@constructor` shape generik/view | ditolak bernama, jalan konstruktor konkret | R | STATUS Annotations; CL22 tutor |
| `@test` fn | root dead-code; signature tanpa parameter, non-generik, return `Unit` (parameter/return nilai termasuk `Bool`/generik/`main` ditolak `CAT0002`, runner belum ada) | C | SFI annotations (bentuk frontend, bukan native); CL23 test-signature |
| `@deprecated` fn/metode | warning di call site | C | SFI annotations; FFI F-DECL-20 |
| `@derive(Default)` shape (termasuk generik argumen konkret, lintas modul share) + `Type.default()` | bangun per field nilai nol/default field-nya | N | CL22 derive-default-native (`revise_derive_default_native.cat` exact + sanitizer) |
| `Default` builtin scalar/teks/Unit + kontainer (`Vec` kosong, `Array` per elemen, `Maybe` `None`) | satu cara `Type.default()` untuk nilai yang sudah dipin kontrak | N | CL22 derive-default-native; STATUS Annotations |
| `@derive(Show)` / `value.show()` derive | bentuk konstruksi: `Point { x: 1, y: 2 }`, `ok(1)`/`none`, String/Char apa adanya, bersarang/generik konkret/tuple/Maybe/Result rekursi | N | CL23 derive-show-native (`revise_derive_show_native.cat` + workspace exact) |
| `Show` kontainer/tulisan tangan/`ArenaError`/`Anchor` (field/payload/elemen/bound/f-string) | `Vec`/`Array`/`Span` sebagai literal koleksi `[elemen, ...]`, `Range` sebagai `1..3`/`1..=3`, dispatch metode manual generik konkret, `ArenaError` nama varian, `Anchor` sebagai konstruksinya `Anchor.new(payload)`; `Set`/`Map`/`Queue` dan `Id`/`Arena`/`Pool` tetap R bernama, ditolak di `claw check` `CAT0109` (Set/Map/Queue belum ada bentuk teks yang diputuskan, tutor `scan`/`len()`; Id opaque tanpa pencetakan PRD §21 butir 2; Arena/Pool tanpa ekspresi konstruksi penama elemen) | N | CL23 container-show-native + anchor-show-native (`revise_container_show_native.cat`, `revise_anchor_show_native.cat` exact + sanitizer, workspace exact) |
| `Show` builtin scalar/teks (lewat interpolasi f-string) | render builtin ke `String` owned | N | STATUS Annotations; FFI F-BUILTIN-09 |
| `@derive(Default)` choice | ditolak by design di frontend pada deklarasi, dipakai atau tidak (keputusan desain teratifikasi 23 Des 2026): varian tidak dipilihkan, tutor konstruksi varian/impl manual | R | CL23 derive-show-native; CL22 derive-default-native |
| `Default` tulisan tangan (field derive/elemen `Array`/impl generik konkret/bound `T: Default`/share lintas modul) | dispatch ke metode `default()` manual tepat sekali per nilai; `Vec`/`Maybe` elemen manual tetap kosong/`None` tanpa dispatch; derive choice `Default` tetap R by design | N | CL23 default-dispatch-native (`revise_default_dispatch_native.cat` exact + sanitizer, workspace exact) |
| anotasi tak dikenal `@sparkle`/`@inline`, tanpa `@`, argumen nyasar, duplikat, target salah | daftar tertutup, error bernama tak diabaikan | R | SFI annotations; FFI F-DECL-20 |

## Hitungan N/C/R per kelompok

Basis hitungan: entri tabel lampiran ini sendiri (satu entri = satu
batas bentuk yang sumbernya menyebut statusnya), dihitung mekanis
dari kolom Status di atas pada basis `adc2d45` 26 Des 2026 —
197 entri 126N/6C/63R/2?; slice integration batch 32 foreign memecah
tiga entri R kelompok 9 lama menjadi dua entri N (`as_c_str`
pinjaman + `[link] libraries`) dan tiga entri R (return/
callback/variadic/ABI, anotasi/simpan payload + katalog raw,
search path), total +2; lane provenance memperluas cakupan
entri carrier closure yang sudah N tanpa entri/status baru;
lane batch integrasi 31 menaikkan entri
field tuple closure owned R→N (kelompok 8) dan memperluas
cakupan entri carrier/generik yang sudah N (tangkapan
`ref T` berpointee owned, guard view-shape, return carrier
generik exact) tanpa entri baru lain;
rantai perubahan hitungan dari basis-basis sebelumnya ada
di bagian Delta status. Ini bukan hitungan 110 baris FFI maupun
112 bentuk SFI seed, dan bukan ledger G2 (509 ID:
101 `[diterima compiler]` / 284 `[diputuskan]` /
124 `[diusulkan]`, dihitung ulang mekanis dari kolom Label baris
tabel ledger pada basis `adc2d45` 26 Des 2026, sama dengan
ringkasan ledger dan tidak berubah sejak Set/Map/Queue) —
granularitas entri di sini dipilih per batas status, jadi
persennya tidak boleh dibaca sebagai persen kelengkapan bahasa.

| Kelompok | N | C | R | ? | Total |
|---|---|---|---|---|---|
| 1 Modul/share/import | 7 | 0 | 9 | 1 | 17 |
| 2 Deklarasi | 16 | 2 | 9 | 0 | 27 |
| 3 Tipe dan generik | 16 | 1 | 6 | 0 | 23 |
| 4 Ekspresi/operator/auto-deref | 24 | 0 | 11 | 1 | 36 |
| 5 Kontrol alur dan pattern | 15 | 0 | 6 | 0 | 21 |
| 6 Ownership/borrow/move | 8 | 1 | 6 | 0 | 15 |
| 7 Koleksi | 15 | 0 | 5 | 0 | 20 |
| 8 Closure/f-string | 14 | 0 | 3 | 0 | 17 |
| 9 Foreign/raw | 4 | 0 | 5 | 0 | 9 |
| 10 Anotasi/derive | 7 | 2 | 3 | 0 | 12 |
| **Total** | **126** | **6** | **63** | **2** | **197** |

Catatan jujur hitungan: R besar karena lampiran sengaja memuat
penolakan bernama sebagai entri kelas satu (frontend-first: bentuk
tercatat = diterima atau ditolak bernama), bukan karena bahasa
gagal; C kecil karena banyak bentuk frontend-only lama sudah naik
native atau memang ditolak bernama, dan entri campuran dipecah.
Dua `?`: visibilitas field view lintas modul dan generic `of` —
keduanya keputusan desain teratifikasi yang masih terbuka, bukan status yang
dikarang; deskripsinya diverifikasi akurat lagi pada
rekonsiliasi 25 Des 2026 (probe di delta terakhir) tanpa
memutuskannya.

## Delta status

### Empat slice integrasi (masuk basis `f774670`, di atas basis uninit)

1. **Dataflow borrow last-use** (`1a3c829`): bukan sintaks baru;
   program yang dulu ditolak leksikal kini check + native — mutasi
   owner, borrow kedua, `Vec.push` sesudah last use carrier
   (kelompok 6 naik cakupan N). Guard konservatif tetap R: carrier
   di closure, carrier luar loop/scan, token warisan pick/try;
   residual swapped-branch/shadowed tetap R leksikal. Gate slice:
   frontend 885, fixture exact debug+release, mir-check definite=0
   (CL22 borrow-last-use). `G2-PLAN-M07` tetap `[diputuskan]`.
2. **Tutor diagnostics share/import/qualified/generic** (`f1d0f09`):
   nol perubahan semantik/status; yang berubah kualitas R —
   penolakan import membedakan sebab (privat/tidak ada/beda
   kapital/`static`/re-export), qualified type dari parse error
   generik menjadi penolakan bernama + tutor impor per nama,
   konstruktor generik menamai jalan konkret yang jalan. Entri
   kelompok 1/3 terkait tetap R, kini bernama penuh.
3. **`@derive(Default)` + container Default native** (`293b7a1`):
   C→N untuk `Type.default()` shape derive (termasuk generik
   konkret dan share lintas modul) dan Default kontainer
   Vec/Array/Maybe (kelompok 10). Tetap R bernama: derived Show,
   derived choice Default, `T.default()` generik, field
   hand-written Default. Probe sebelum: check lolos, admission
   menolak staged. Ledger +1 baris `G2-DERIVE-DEFAULT-NATIVE`
   (501 ID, 86 diterima).
4. **Closure owned/aggregate `move` capture native** (`896cf10`):
   C/R→N untuk tangkapan `move` owned/agregat + mutasi persisten
   lewat slot environment + borrow capture agregat plain
   (kelompok 8). Lubang frontend ditutup: mutasi borrow capture
   lewat field/method/lend dari lolos-check menjadi R bernama.
   Tetap R: borrow capture owned dan daftar still-rejected
   CL22 closure-owned-captures. Label `G2-CLOSURE-NATIVE` sama,
   hitungan ledger tak berubah dari slice ini.

Gate gabungan keempat slice (CL22 batch integrasi 4): frontend 909 counted cases,
ctest product 12/12, no-LLVM 4/4, matrix 28 rows / 102 exact /
18 trap / 34 pinned rejection / 21 sanitizer; build sanitizer
compiler tidak dijalankan lokal (bukti CI).

### Uninit / auto-deref / share-contract (basis main `e0976aa`, PR #83 dan sekitarnya)

- **Uninit definite assignment**: `var` tanpa inisialisasi dan
  `val` deferred tepat sekali naik menjadi bentuk N penuh
  (termasuk drop flag owned parsial, branch literal, `pick`
  exhaustive, early return/stop, must-enter loop, scan Array);
  baca mungkin-belum-terisi R `CAT0200` terpisah dari maybe-moved
  `CAT0201`; tak pernah diisi `CAT0301`. Sumber SPEC Bindings,
  STATUS Ownership, CL22 uninit-definite-assignment.
- **Auto-deref tanpa `*`**: akses field/method/index yang sudah
  jalan dilengkapi copy-out + operator scalar plain lewat borrow
  menjadi N (`revise_auto_deref_native.cat` exact); `*value` dari
  parse error telanjang menjadi R bernama + tutor; copy-out
  agregat owned tetap R. Sumber CL22 auto-deref, SPEC Bindings.
- **Share contract + literal view**: `share contract` dari R
  (`revise_bad_share_contract.cat`) menjadi N ekspor-impor
  beridentitas modul pendefinisi (native lintas modul terbukti);
  literal view lintas modul ditegaskan R outright dengan hint
  factory; `share implements` dan `share fn` di implementasi
  contract tetap R bernama. Residual `?`: visibilitas field view.
  Sumber CL22 share-contract-view-literal; ledger saat itu
  500 ID, 85/291/124.

### Borrow rebind semua jalur (23 Des 2026, basis `01bbd87`)

- **Rebind carrier mengikuti aliran terstruktur**: bukti
  may-live atas event use/kill/exit menggantikan syarat
  konteks-persis-sama slice reassign-kill. Rebind di kedua
  cabang `if`/`else` (Span dan `ref` skalar), semua cabang
  `pick` (statement dan ekspresi), `if` ekspresi, satu
  cabang rebind sementara cabang lain return/stop/tak
  membaca carrier lagi, rebind di badan loop/scan (carrier
  mati sesudah loop kondisional; loop tak-kondisional dan
  scan Array mendominasi bacaan sesudahnya), carrier lokal
  loop, dan bentuk swapped-branch naik menjadi N
  (`revise_borrow_rebind_flow.cat` +
  `revise_borrow_rebind_loop_flow.cat` exact debug+release);
  kelompok 6 bertambah satu entri N (total 103/9/68/2 dari
  182). Guard tetap R: bacaan sebelum rebind di cabang/loop,
  RHS membaca view lama, closure, cabang `pick` yang
  melewatkan rebind, bacaan swapped sesudah join, alias
  hidup, loop kondisional dengan bacaan sesudahnya, cabang
  non-rebind yang membaca view lama sebelum return, dan
  rebind di operand kanan short-circuit yang mungkin tak
  dievaluasi, dan alias hidup di carrier yang tokennya
  hilang di merge. Token aktif carrier yang hilang di
  merge cabang/loop kini ikut lepas lewat kunci binding
  carrier pada token. Residual: shadowed carrier, carrier
  di closure/luar loop. Ledger G2 tak
  berubah; `G2-PLAN-M07` tetap `[diputuskan]`. Sumber CL23
  borrow-rebind-flow.

### Closure di koleksi/payload (23 Des 2026)

- **Simpan closure owned di koleksi/payload + return
  binding/parameter**: elemen `Vec`/`Array`, bacaan `Span`,
  payload `Arena`/`Pool`/`Anchor`/`Maybe`/`Result`/choice,
  koleksi bersarang/generik, return binding/parameter dan elemen
  `pop`/`replace`, serta simpan parameter ke koleksi naik menjadi
  N (`revise_closure_collection_native.cat` exact debug+release +
  sanitizer); kelompok 8 bertambah dua entri N (total
  107/8/68/2 dari 185). Closure tangkapan pinjam yang disimpan
  tetap R bernama hint `move` (literal di sema, rute
  binding/parameter di bukti escape admission); tipe `fn` tetap
  tidak membedakan pinjam/milik di tipenya sendiri, tak ada
  sintaks baru. Tetap R: signature owned/agregat/borrowed/fn
  bersarang, closure owned di field tuple, tangkapan mutasi
  bersarang, tangkapan zero-size. Label `G2-CLOSURE-NATIVE` sama,
  hitungan ledger tak berubah. Sumber CL23 closure-collection.

### Derived Show bentuk konstruksi (23 Des 2026)

- **Keputusan desain teratifikasi 23 Des 2026**: `@derive(Show)` mencetak
  persis bentuk konstruksinya — shape `Point { x: 1, y: 2 }`,
  choice `ok(1)` / `none` (nama varian seperti dideklarasikan),
  field/payload rekursi lewat `Show`-nya sendiri tanpa
  pengutipan khusus (field `String`/`Char` tampil apa adanya).
  `@derive(Default)` pada choice tetap ditolak bernama dengan
  tutor menulis implementasi manual; varian pertama tidak
  dipilihkan.
- **Delta entri**: `@derive(Show)`/`value.show()` R→N dan
  f-string interpolasi derive R→N (entri f-string dipecah:
  derive N, tulisan tangan/kontainer tetap R), kelompok 8
  bertambah satu entri, total 107/8/67/2 dari 184. Bersarang,
  generik argumen konkret, tuple, `Maybe`/`Result`, dan share
  lintas modul rekursi cara yang sama
  (`revise_derive_show_native.cat` exact debug+release +
  sanitizer, `revise_derive_show_workspace/` exact). Tetap R
  bernama saat itu: field kontainer (`Vec`/`Array`/`Span`),
  field `Show` tulisan tangan, parameter generik belum
  terinstansiasi. Ledger +1 baris `G2-DERIVE-SHOW-NATIVE`
  (504 ID, 89 diterima). Sumber CL23 derive-show-native.

### Closure menyebut parameter tipe (23 Des 2026)

- **Monomorphization irisan 3**: closure di dalam fn bebas
  generik maupun metode `implements` generik yang menyebut
  parameter tipe — di tangkapan pinjam/`move`, di signature
  `fn(T) -> T`, atau hanya di badannya (`T.default()`, bound
  `Show`/`Default`/kontrak pengguna, f-string, panggilan
  generik) — diinstansiasi sebagai satu salinan outlined per
  set argumen tipe konkret yang disebutnya, dedupe, closure
  bersarang rekursif, lintas modul `share`. Return/simpan di
  `Vec`/field dan mutasi tangkapan `move` (termasuk method
  bound `ref mut self`) persisten seperti closure konkret;
  method `ref self` pada tangkapan owned kini juga jalan pada
  padanan konkretnya. Kelompok 8 bertambah satu entri N
  (total gabungan batch integrasi 9 112/8/66/2 dari 188). Tetap R bernama seperti
  padanan konkretnya: tangkapan carrier `ref T`/`ref Box[T]`
  (borrowed storage), signature owned pada argumen owned
  (`fn(String) -> String`), anotasi lokal `|x: T|` /
  `val f: fn(T) -> T` ditolak frontend bertutor inferensi.
  Ledger +1 baris `G2-MONOMORPH-CLOSURE-NATIVE` (gabungan batch integrasi 9: 506 ID, 91
  diterima). Sumber CL23 monomorph-closure-native.

### Container/hand-written/ArenaError Show (23 Des 2026)

- **Delta entri**: f-string interpolasi tulisan
  tangan/kontainer R→N (kelompok 8) dan kelompok 10 bertambah
  satu entri N `Show` kontainer/tulisan tangan/`ArenaError`,
  total gabungan batch integrasi 9 112/8/66/2 dari 188. `Vec`/`Array`/`Span` mencetak
  literal koleksi `[elemen, ...]`, `Range` mencetak
  `1..3`/`1..=3`, field/payload/elemen `Show` tulisan tangan
  dispatch ke metodenya (impl generik pada argumen konkret
  termasuk, diinstansiasi scan Show monomorphizer bila hanya
  dicapai lewat derive/kontainer/bound/f-string), dan
  `ArenaError` mencetak nama variannya — semua bentuk
  konstruksi keputusan desain teratifikasi 23 Des 2026, tanpa format baru.
  Bersarang/rekursif/generik konkret/tuple/Maybe/Result/bound
  `T: Show` dan share lintas modul rekursi cara yang sama
  (`revise_container_show_native.cat` exact debug+release +
  sanitizer, `revise_derive_show_workspace/` exact). Tetap R
  bernama: `Set`/`Map`/`Queue`, view, `Id`/`Arena`/`Pool`/
  `Anchor`/closure, parameter generik belum terinstansiasi,
  dispatch field `Default` tulisan tangan. Ledger +1 baris
  `G2-CONTAINER-SHOW-NATIVE` (gabungan batch integrasi 9: 506 ID, 91 diterima). Sumber
  CL23 container-show-native.

### Return `ref Array[T, N]` (23 Des 2026)

- **Delta entri**: return `ref Array[T, N]` R→N (kelompok 6),
  total gabungan batch integrasi 10 114/8/64/2 dari 188. Hasil membawa alamat owner caller
  (ABI ptr seperti parameter `ref Array`), bukan salinan elemen:
  identity/chained/implicit-tail/downgrade `ref mut`→`ref`/
  generik/method field/nested row atas elemen plain dan owned
  jalan exact debug+release + sanitizer
  (`revise_ref_array_return.cat`); owner tetap terpinjam selama
  view hasil return hidup (mutasi/ganti owner ditolak check),
  return view Array lokal ditolak sema, return `ref mut` tetap
  ditolak sema `CAT0114`. Ledger tidak berubah label (irisan
  elemen koleksi yang sama). Sumber CL23 ref-array-return.

### Dispatch Default tulisan tangan (23 Des 2026)

- **Delta entri**: kelompok 10 entri derive shape berfield
  `Default` hand-written R→N (total gabungan batch integrasi 10 114/8/64/2 dari 188).
  Tipe `implements ... with Default` dibangun dengan
  dispatch ke metodenya tepat sekali per nilai dari field
  `@derive(Default)`, elemen `Array`, impl generik pada
  argumen konkret (scan Default monomorphizer), bound
  `T: Default`, dan share lintas modul; `Vec`/`Maybe`
  elemen manual tetap kosong/`None` tanpa dispatch
  (`revise_default_dispatch_native.cat` exact debug+release
  + sanitizer, `revise_default_dispatch_workspace/` exact).
  Tetap R by design: derive choice `Default`. Tetap R
  bernama: `Set`/`Map`/`Queue`, view,
  `Id`/`Arena`/`Pool`/`Anchor`/closure, parameter generik
  belum terinstansiasi. Ledger +1 baris
  `G2-DEFAULT-DISPATCH-NATIVE` (507 ID, 92 diterima).
  Sumber CL23 default-dispatch-native.

### Rebind bersarang di scan must-enter + downgrade temporary (23 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  114/8/64/2 dari 188; ledger G2 tetap 92/507). Dua false-reject
  ditutup: rebind carrier bersarang di badan scan `Array`
  must-enter (kedua cabang, `pick`, loop/scan dalam,
  stop/skip/return sesudah rebind) tak lagi definite palsu di
  gate MIR (liveness header kedatangan pertama), dan temporary
  downgrade `ref mut`→`ref` bersarang di call lain
  (`read_all(downgrade(ref mut other))`) tak lagi `CAT0202`
  (token argumen di-acquire sesudah argumen dievaluasi). Guard
  tetap R/`CAT0202`: skip/stop sebelum rebind, downgrade di bawah
  view bersama yang sudah hidup, downgrade diikuti argumen
  `ref mut` pemilik sama. Sumber CL23
  scan-rebind-downgrade-temporary.

### Literal shape generik di konteks generik (23 Des 2026)

- **Delta entri**: kelompok 3 bertambah satu entri N (total
  115/8/64/2 dari 189); entri `@constructor` generik tetap R
  terpisah. Literal yang expected type-nya menyebut argumen
  tipe (`Box[T]` return `fn`/`implements` generik termasuk
  `Default`/`Show` manual dan konstruktor generik, field
  bersarang, target assignment, cabang `if`, argumen
  panggilan generik eksplisit) dicek terhadap bound di
  definisi dan dimonomorfisasi native per instansiasi
  konkret: field `T` owned pindah masuk dan di-drop sekali,
  `Pair[T, U]`, koleksi `T`, dispatch dari holder derive,
  share lintas modul (literal dibangun di modul pendefinisi)
  exact debug+release
  (`revise_generic_shape_literal_native.cat`,
  `revise_generic_shape_literal_workspace/`). Tetap R
  bernama: literal tanpa expected type (termasuk argumen
  panggilan generik terinferensi implisit), argumen tipe
  dieja di literal, anotasi lokal `Box[T]`, `@constructor`
  generik; literal di closure lolos check dari expected
  `fn() -> Box[T]`, lowering native signature closure
  owned/agregat tetap staged bernama di admission. Ledger
  +1 baris `G2-GENERIC-SHAPE-LITERAL-NATIVE` (508 ID, 93
  diterima). Sumber CL23 generic-shape-literal-native.

### Nama tipe builtin bebas kapital (23 Des 2026)

- **Delta entri**: kelompok 3 bertambah satu entri N (total
  gabungan batch integrasi 12 117/8/65/2 dari 192, dihitung ulang
  dari entri tree gabungan). Keputusan desain teratifikasi 23 Des 2026: hanya tipe
  bawaan bebas kapital (`int32`, `string`, `bool`, `vec`,
  `result`, dan sejenisnya sama persis bentuk kapitalnya di
  semua posisi tipe, bound kontrak builtin, `@derive`, cast,
  `to[T]`, head associated `arena[int32].new()`/
  `string.from(...)`/`int32.default()`); `claw fmt` merapikan
  builtin ke bentuk kecil. Tipe buatan pengguna tetap
  PascalCase (`point` ditolak bertutor), aturan import kapital
  tidak berubah, varian `Ok`/`Fail`/`Some`/`None` tetap kapital.
  Variabel/fungsi senama ejaan kecil builtin (`string`,
  `result`, `show`) tetap sah dan menaungi head associated di
  scope-nya. Ledger: atom `G2-PRD-4-CONSTRUCTOR-CASE` aturan
  lama kapital wajib dibatalkan keputusan ini dan naik
  `[diterima compiler]` (508 ID, 94 diterima / 290 diputuskan /
  124 diusulkan). Sumber CL23 builtin-type-case.

### Perbaikan false-reject audit (23 Des 2026)

- **Delta entri**: tidak ada entri/status baru dari irisan
  ini (total gabungan di atas main `4065597` 117/8/66/2 dari
  193; ledger G2 95/509). Empat
  false-reject audit ditutup tanpa sintaks/semantik baru:
  elemen literal `vec[...]` yang diawali variabel senama tipe
  builtin (`vec[arena.get(id).qty, 1].show()`) tak lagi
  dibaca type arguments (grup bracket hanya type arguments
  bila seluruhnya tepat satu tipe untuk head `vec`);
  `scan` atas literal range yang terbukti tak-kosong
  (`0..3`, `-2..=2`) must-enter seperti `Array` untuk
  definite-assignment dan rebind-kill di checker AST maupun
  gate MIR, sedangkan range mungkin-kosong tetap tak
  membuktikan apa pun; borrow capture closure berakhir di
  last-use binding closure-nya seperti carrier `ref`
  (panggilan langsung, argumen fungsi polos yang tak bisa
  menyimpan closure, copy, dan hasil call yang mungkin
  mengembalikannya), sedangkan closure yang escape
  (disimpan/dikembalikan/dicapture) tetap leksikal; akses
  field menembus hasil call `ref T` (`inner.peek().value`)
  jalan native. Sumber CL23 false-reject-audit-fix.

### Pasangan konversi Str/String (23 Des 2026)

- **Delta entri**: kelompok 4 bertambah satu entri N dan satu
  entri R pada irisan pasangan konversi, lalu entri
  `String.from/...` dipecah jadi entri N `String.as_str/...`
  dan entri R `String.from(...)` staged pada irisan
  `String.from` (total gabungan dengan irisan payload choice
  117/8/67/2 dari 194, dihitung ulang mekanis dari entri
  tree hasil). Keputusan desain teratifikasi
  23 Des 2026: `as_str()` meminjam tanpa alokasi — pada
  `String` view owner, pada `Str` pinjaman identitas terikat
  sumber yang sama (`"".as_str()` sah; mengganti/memindahkan
  owner selagi view identitas hidup ditolak `CAT0201`, escape
  dari owner lokal ditolak) — dan `Str.to_string()` menyalin
  jadi `String` owned dengan alokasi (`"".to_string()` sah,
  bebas dari sumber, drop tepat sekali) lewat jalur
  alloc+copy owned. Penerima
  literal/variabel/parameter `Str`/`ref Str`/`ref mut Str`
  (share, hanya forwarding yang bisa membentuknya hari ini)/
  field `String` lewat `as_str()`/field view-shape/fn generik
  berparameter `Str`/temporary owner/lintas modul exact
  debug+release (`revise_str_string_conversion.cat`,
  `revise_str_string_workspace/`), subset sanitizer matrix.
  `String.to_string()` tetap R bernama bertutor `clone()`
  (satu cara per pekerjaan). Konflik tumpang tindih
  `String.from`/`to_string()` diselesaikan keputusan desain teratifikasi
  23 Des 2026: `String.from` diperluas ke sumber selain
  `Str` saja — argumen `Str` termasuk literal ditolak
  `CAT0113` bertutor `value.to_string()` — dan karena belum
  ada sumber non-`Str` yang diratifikasi (`Char`, byte/
  `UInt8`, `Span[UInt8]` butuh semantik validasi UTF-8/
  bentuk kegagalan; clone `String` sudah `clone()`), hari
  ini ia staged bernama untuk semua sumber
  (`revise_bad_string_from_*`), tanpa tag MIR/jalur backend
  dan tanpa penerimaan diam-diam (PRD §12). Ledger +1 baris
  `G2-PRD-12-STR-STRING-CONVERSION` pada irisan pasangan
  konversi; baris `G2-PRD-12-STRING-FROM` naik
  `[diterima compiler]` pada irisan ini (509 ID, 96
  diterima / 289 diputuskan / 124 diusulkan). Sumber CL23
  str-string-conversion + string-from-staged.

### Payload choice borrowed ditolak (23 Des 2026)

- **Delta entri**: kelompok 2 bertambah satu entri R (total
  gabungan batch integrasi 12 + irisan `String.from` + irisan ini 117/8/67/2 dari 194);
  ledger G2 tidak berubah. Audit borrow
  23 Des membuktikan `Span[T]` di payload choice buatan pengguna
  lolos check dan lolos dari owner-nya (use-after-free baca):
  `analyzeChoiceDecl` hanya menolak view top-level
  (`ref`/`Str`), sedangkan shape biasa sudah menolak semua
  borrowed storage termasuk `Span` bersarang. Sekarang payload
  choice memakai cek yang sama (`typeContainsBorrowedStorage`),
  jadi `Span[T]`, `Maybe[Span[T]]`, `Maybe[Str]`,
  `Result[ref T, ArenaError]`, dan payload kedua borrowed
  ditolak `CAT0114` bertutor di deklarasi. `Span` lokal dan
  `Maybe[Span[T]]` lokal tetap terlacak borrow seperti
  sebelumnya (`CAT0202` saat owner dimutasi). Sumber CL23
  choice-span-payload.

### Penghapusan nama mati Arena/bound + dokumen legacy (23 Des 2026)

- **Delta entri**: di tree gabungan batch integrasi 15 entri R kelompok 7
  untuk nama konstruktor Arena hilang total (total gabungan
  117/8/64/2 dari 191 di atas main `daebbab` 117/8/67/2 dari 194,
  sesudah dua entri R kelompok 4 dihapus lane batch integrasi 13 di
  bawah; dihitung ulang mekanis dari entri tree hasil): nama
  method arena campur tipe dihapus total dari kode khusus
  (registrasi penolakan, cabang associated, pesan bernama) di
  irisan ini dan nama konstruktor mati sisanya dihapus lane
  batch integrasi 13, jadi method tak dikenal di `Arena` adalah error
  generik `does not provide method` bertutor permukaan sah, dan
  nama associated tak dikenal jatuh ke error konstruktor generik
  bertutor `Arena[T].new()`. Ejaan bound di dalam kurung siku
  `[T with Show]` kehilangan cabang parser khususnya: kini parse
  error generik `Expected ']' after type parameters`
  (`bad_bound_in_brackets.cat`), bound sah tetap klausa `with`
  sesudah daftar parameter. Daftar nama kata legacy dihapus dari
  dokumen aktif (SPEC, FFI F-LEX-11, SFI Keywords, invariant P3):
  kata non-keyword adalah identifier biasa, penolakan kontekstual
  generik; entri R sintaks legacy di lampiran ini dihapus lane
  batch integrasi 13, bukan di sini, agar tidak duplikasi. (Signature
  `claw.toml` waktu itu belum dihapus; penghapusannya mendarat
  24 Des 2026, lihat delta terakhir.)
  Ledger G2 tidak berubah oleh irisan ini (509 ID, 96 diterima /
  289 diputuskan / 124 diusulkan di tree gabungan sesudah
  penghapusan baris legacy lane batch integrasi 13). Sumber CL23
  legacy-soft-delete-gapfill.

### Anchor Show; Id/Arena/Pool Show tetap R (23 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  117/8/67/2 dari 194 sesudah batch integrasi 12 + payload choice borrowed + String.from staged); entri `Show` kontainer/tulisan
  tangan/`ArenaError` (kelompok 10) dan entri f-string
  interpolasi (kelompok 8) diperluas ke `Anchor[T]`, yang
  mencetak persis bentuk konstruksinya `Anchor.new(payload)`
  bila payload-nya `Show` — field derive, elemen kontainer,
  payload `Maybe`, payload tulisan tangan/generik konkret,
  bound `T: Show` cara yang sama
  (`revise_anchor_show_native.cat` exact debug+release +
  sanitizer, `anchor_show.cat` check-pass). `Id`/`Arena`/
  `Pool` Show tetap R bernama by design — keputusan desain teratifikasi
  23 Des 2026: ketiganya tidak bisa di-`Show` di posisi
  mana pun (`.show()`, f-string, field derive, bound
  generik), diagnostiknya bertutor mengambil elemen lewat
  `get(id)`/`try_get(id)` lalu men-`Show` elemen itu,
  bukan handle/kontainernya dan bukan `implements` yang
  ditolak orphan (`bad_id_arena_pool_show.cat`,
  `bad_arena_show_fstring.cat`,
  `bad_pool_show_derive_field.cat`,
  `bad_id_show_bound.cat` check-fail). Ini keputusan
  final, bukan residual menunggu keputusan. Ledger +1 baris `G2-ANCHOR-SHOW-NATIVE`
  (510 ID, 97 diterima / 289 diputuskan /
  124 diusulkan pada irisan itu sesudah integrasi di atas batch integrasi 12
  as_str/to_string + docs self-hosting; tree gabungan batch integrasi 15
  509 ID, 96/289/124 sesudah penghapusan baris
  `G2-PRD-14-LEGACY-SLICE` lane batch integrasi 13). Sumber CL23 anchor-show-native.

### Pembersihan permukaan method posisi byte (23 Des 2026)

- **Delta entri**: tidak ada entri/status baru dari irisan ini
  (total gabungan batch integrasi 15 117/8/64/2 dari 191 sesudah
  pembersihan nama mati di bawah dan penghapusan entri R
  kelompok 7 nama konstruktor Arena; 194 di atas main `b18d662`
  sebelum penghapusan dua entri R kelompok 4); entri R kelompok 8 yang dulu memuat nama
  method posisi byte lama kini hanya entri sub-view bernama
  (dihapus total pada pembersihan nama mati di bawah),
  dengan catatan method tak dikenal lain di `Str`/`String` adalah
  error umum bertutor `starts_with`/`ends_with`/`contains`,
  `scan byte over text`, dan view range byte. Nama lama hilang
  dari tabel builtin, cabang diagnostik khusus, docs aktif, dan
  fixture penolakan bernama; penggantinya terbukti native exact
  debug+release (`revise_str_text_walk.cat`: awal/akhir lewat
  starts/ends + range view + scan, cari/hitung lewat scan,
  mengandung lewat `contains`/scan) dan error umum terpin
  (`revise_bad_str_unknown_method.cat`). Ledger tak berubah
  (tanpa label G2 baru; baris `G2-SCALAR-FINAL` hanya dibersihkan
  redaksinya). Sumber CL23 byte-method-surface-cleanup.
### Penghapusan nama metode/konstruktor mati (23 Des 2026)

- **Delta entri**: dua entri R kelompok 4 dihapus total di sini
  dan entri R kelompok 7 nama konstruktor Arena hilang total di
  gabungan batch integrasi 15 (total gabungan di atas main `daebbab`
  117/8/64/2 dari 191, dari 117/8/67/2 dari 194): entri sub-view teks/Span bernama lama
  dan entri sintaks legacy. Nama-nama itu bukan lagi permukaan
  yang ditolak bernama: method tak dikenal di `Str`/`String`
  adalah error umum bertutor search/scan/range view (near-miss
  sub-view di `Vec`/`Array`/`String` tetap bertutor
  `span`/`try_span`/range), method tak dikenal di `Span`
  error umum bertutor `span(a, b)`/`try_span(a, b)` dari
  owner, nama associated tak dikenal di Arena error
  konstruktor generik bertutor `Arena[T].new()` (tidak ada lagi
  nama konstruktor Arena yang ditolak bernama di tree gabungan),
  dan Vec/Set/Map tidak punya nama
  konstruktor `new`/`from` (literal + `default()` kosong;
  `Queue.new()` tetap staged
  bernama). Kata legacy adalah identifier biasa/penolakan
  kontekstual generik; daftar guardrail internal di
  `AGENTS.md` dipertahankan dan tidak lagi dicatat sebagai
  entri sintaks. Entri anotasi kelompok 10 tidak berubah:
  `@inline` tetap anotasi tak dikenal, sedangkan kata polos
  di posisi deklarasi yang bukan nama anotasi builtin adalah
  error deklarasi generik. Ledger -1 baris
  `G2-PRD-14-LEGACY-SLICE` (509 ID, 96 diterima / 289
  diputuskan / 124 diusulkan di tree gabungan di atas main
  `daebbab` 510/97/289/124). Sumber CL23
  dead-name-surface-cleanup.

### Penghapusan signature `claw.toml` (24 Des 2026)

- **Delta entri**: satu entri C kelompok 9 (signature di
  `claw.toml`) dihapus total (total 117/7/64/2 dari 190, dari
  117/8/64/2 dari 191): bentuk itu bukan lagi permukaan yang
  diterima atau ditolak bernama khusus. `claw.toml` hanya
  konfigurasi proyek/dependensi dan penautan (kunci penautan
  belum dipin); entri berbentuk signature adalah error generik
  kunci config tak dikenal yang menutor `foreign c { ... }` di
  kode, dipanggil di `raw { }` di balik wrapper safe.
  Breaking, keputusan desain teratifikasi 24 Des 2026. Ledger G2 tidak
  berubah (tanpa label baru; baris `G2-PRD-22-FOREIGN`
  diperbarui redaksi dan buktinya). Sumber changelog
  `2026-12-24-claw-toml-signature-removal`.

### Rekonsiliasi batch integrasi 17 di basis `941f1e1` (24 Des 2026)

- **Delta entri**: satu entri N baru kelompok 5 (rekursi fn +
  stack guard) — total 118/7/64/2 dari 191, dari 117/7/64/2
  dari 190. Rekursi sebelumnya hanya implisit di entri `fn`
  kelompok 2; guard stack keputusan desain teratifikasi 24 Des 2026
  (handler SIGSEGV+sigaltstack, pesan fatal bernama, exit 101)
  membuatnya batas bentuk yang tercatat eksplisit. Entri lain
  tidak berubah status; yang berubah redaksi/deskripsi agar
  cocok dengan perilaku compiler basis ini.
- **Probe binary build basis ini** (bukan hanya teks dokumen):
  type mismatch `CAT0101` dan nama tak dikenal `CAT0102`
  (taksonomi CAT01xx hidup, bucket lama `CAT0006` dan warning
  signature `CAT0303` pensiun — tidak ada entri lampiran yang
  masih mengutip keduanya); rekursi tak hingga debug dan
  `--release` berakhir `fatal: stack overflow; ...` dengan
  exit 101 pada executable-nya, rekursi dalam sah 50.000 exact
  `1250025000`; entri berbentuk signature di `claw.toml`
  ditolak error generik kunci config tak dikenal bertutor
  `foreign c { ... }` di kode; `String.from` sumber `Str`
  maupun `Char` ditolak `CAT0113` bertutor `value.to_string()`
  / staged bernama; `Id`/`Arena`/`Pool` `.show()` ditolak
  `CAT0109` bertutor `get(id)`/`try_get(id)` lalu `Show`
  elemennya; payload choice `Span[T]` ditolak `CAT0114`;
  `@test` berparameter ditolak `CAT0002`; method posisi byte
  lama dan method tak dikenal lain di `Str` adalah error umum
  yang sama bertutor `starts_with`/`ends_with`/`contains`,
  `scan byte over text`, view range byte (nama lama tidak
  muncul lagi sebagai penolakan bernama khusus).
- **Temuan ketidaksesuaian dokumen vs compiler** (tidak
  diperbaiki di lane dokumen ini): method tak dikenal
  (`Str`/`Vec`/shape pengguna) berkode aktual `CAT0110`,
  sedangkan [diagnostic-codes.md](../compiler/diagnostic-codes.md)
  menaruh unknown field/method/member di `CAT0103` dan
  `CAT0110` untuk visibilitas/`share`; unknown field memang
  `CAT0103` sesuai peta. Jadi entri kelompok 4 mencatat kode
  aktual `CAT0110` apa adanya; menyelaraskan kode compiler
  atau peta kategorinya keputusan di luar lane ini.
- **Dua `?` tetap `?`**: baca field non-`share` `view shape`
  hasil factory lintas modul hari ini lolos `claw check`
  (probe workspace), dan `of` hari ini identifier biasa
  (`val of = 41` lolos check) tanpa bentuk generic yang
  diterima/ditolak bernama. Keduanya dicatat sebagai perilaku
  aktual; ratifikasi/bentuk finalnya tetap keputusan desain teratifikasi,
  tidak diputuskan di rekonsiliasi ini.
- **Ledger G2**: dihitung ulang mekanis dari kolom Label
  baris tabel `| G2-... |` pada basis ini — 509 ID =
  96 `[diterima compiler]` + 289 `[diputuskan]` +
  124 `[diusulkan]`, sama dengan ringkasan ledger (basis
  hitungan kini tertulis eksplisit di ringkasan itu). Tidak
  ada baris/label baru untuk stack guard atau taksonomi
  CAT01xx (batch integrasi 17 juga tidak menambahkannya; keduanya
  bukan irisan semantik G2 tersendiri di ledger hari ini).
  Redaksi baris `G2-PRD-15-CONFIG-LINK` dan
  `G2-PRD-15-CONFIG-DUPLICATE` diselaraskan ke penghapusan
  signature `claw.toml` (konfigurasi + opsi link; entri
  signature = error generik kunci tak dikenal, bukan aturan
  duplikat khusus), dicerminkan di source index.

### Audit legacy lanjutan (24 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  118/7/64/2 dari 191). Audit ulang permukaan aktif menemukan
  sisa soft-delete terakhir di luar tabel: daftar nama lama di
  tutor nama-tak-terdefinisi sema (menekan hint generik) dan
  near-miss sub-view khusus di `Vec`/`Array`/`String` yang masih
  menyebut nama terhapus. Keduanya dihapus total: nama di luar
  kosakata keyword adalah identifier biasa dengan tutor generik
  yang sama, dan method tak dikenal di `Vec`/`Array`/`String`
  adalah error umum bertutor cara sah (`span`/`try_span` dari
  owner; search/`scan byte`/range view di teks) tanpa nama
  terhapus dikhususkan. Jalur bounds-check mati untuk nama
  sub-view lama di LIR/admission/builder/runtime ikut dihapus;
  bounds check LIR kini hanya untuk call bertag builtin
  `span(a, b)`/`replace(i, v)`, jadi method pengguna yang
  kebetulan bernama sama adalah panggilan langsung biasa yang
  terbukti native exact. Banner dua dokumen rencana bertanggal
  yang masih menyebut kode/backend pensiun sebagai hidup
  diselaraskan; isi historisnya tidak ditulis ulang. Yang
  ambigu tetap keputusan desain teratifikasi dan tidak diubah di sini:
  `span()` utuh di samping `span(a, b)`, `@inline` disebut PRD
  §22 butir 7 vs daftar annotation tertutup, aritmetika `Char`,
  permukaan byte scan/range dan `starts_with`/`ends_with`/
  `contains` yang hidup native belum teratifikasi tertulis,
  katalog nama raw `Addr`/`RawPtr`/`RawMut`/`OwnedCStr`
  (di luar daftar builtin teratifikasi PRD/SPEC), serta alias
  CLI `emit-*`/`build-native`. Flag pemilih backend bernilai
  tunggal yang dulu ikut tercatat dihapus 25 Des 2026 (satu
  backend, tanpa flag). Sumber changelog
  `2026-12-24-legacy-audit-slice-hint`.

### Keputusan Set/Map/Queue (24 Des 2026)

- **Delta entri**: tiga entri kelompok 7 naik native (total
  121/6/62/2 dari 191, dari 118/7/64/2; kelompok 7
  15/0/5/0 dari 12/1/7/0): tipe/storage/field `Set`/`Map`
  C→N, literal/metode/scan Set/Map R→N, dan
  tipe/`default()`/metode/scan `Queue` R→N. Keputusan desain teratifikasi menyetujui
  rekomendasi Set/Map/Queue 24 Des 2026 — kontrak builtin `Hash`
  (`hash() -> UInt64`) + `Equal` (`equal(ref Self) -> Bool`),
  builtin skalar/teks + `@derive(Hash, Equal)` shape + manual
  `implements`, `Float` bukan kunci, urutan insertion
  deterministik, duplikat mempertahankan kunci+posisi pertama,
  method minimal `insert/get/contains/remove/len/is_empty`
  + `scan` (`ref T`, Map `entry: ref (K, V)`), `Queue` cermin
  `Vec` (`push/try_push/pop`, konstruksi `Queue[T].default()`,
  literal `Queue` staged bernama). Set/Map kosong juga lewat
  kontrak `Default` yang sama dengan Vec/Queue
  (`Set[T].default()`/`Map[K, V].default()`); tidak ada
  konstruktor `new`/`from`. Bukti gate integrasi:
  `revise_set_map_queue_native.cat` exact debug+release
  (collision Hash konstan manual, Equal beda struktural,
  duplikat literal/insert, remove/reinsert, scan urutan,
  field shape Set/Map/Queue, String owned), frontend counted
  cases, fuzz 628, dan fault-injection OOM (Queue `try_push`
  mengembalikan elemen owned tepat sekali; Set/Map insert dan
  Queue push abort bernama). Ledger G2: lima baris
  `G2-PRD-2-SET/MAP/QUEUE/HASH-EQUALITY/EQUALITY` naik
  `[diputuskan]`→`[diterima compiler]` (509 ID,
  101/284/124). `Show` Set/Map/Queue, `get_mut`, indeks, dan
  literal Queue tetap R/staged bernama.

### `Unit` `Hash`+`Equal` builtin (keputusan desain teratifikasi 24 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  121/6/62/2 dari 191; kelompok 7 tetap 15/0/5/0). Yang berubah
  cakupan di dalam entri `Set[T]`/`Map[K, V]` dan `Queue[T]` yang
  sudah N: konflik posisi `Unit` (PRD/spec-semantics 11) ditutup
  Keputusan desain teratifikasi dengan memberi `Unit` `Hash`+`Equal` builtin — hash satu
  konstanta tetap, equality selalu `true` — sehingga `Set[Unit]`
  (paling banyak satu elemen), kunci `Map[Unit, V]` (satu kunci,
  insert ganti value), `().hash()`/`equal(ref)` langsung, bound
  generik `with T: Hash`/`T: Equal` terinstansiasi `Unit`, dan
  `@derive(Hash, Equal)` shape berfield `Unit` semuanya native
  exact debug+release (`revise_smq_unit_hash_equal.cat`); negatif
  frontend lama `revise_smq_bad_unit_set/map_key` dihapus karena
  bentuknya kini sah. `Float` tetap bukan kunci. Ledger G2: tanpa
  baris/label baru (509 ID, 101/284/124 tetap); teks
  `G2-PRD-2-HASH-EQUALITY`/`G2-PRD-2-EQUALITY` dan celah
  `G2-PRD-22-CHAR-STRING-UNIT` disamakan ke keputusan ini.

### Zero-size di semua kontainer (keputusan desain teratifikasi 25 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  121/6/62/2 dari 191). Yang berubah cakupan di dalam entri
  kontainer yang sudah N (`Array`/`Vec`/`Span`/`Set`/`Map`/
  `Queue`/`Arena`/`Pool`): tipe zero-size non-`Unit` (shape
  kosong, shape semua field zero-size, instansiasi generiknya;
  ukuran 0, alignment 1) yang sebelumnya ditolak bernama di
  admission untuk semua kontainer kecuali `Arena` kini sah di
  semuanya dan di generik fn/metode/shape, atas keputusan
  Keputusan desain teratifikasi 25 Des 2026 "Tetap dummy dulu, buktikan semantik,
  optimasi tanpa alokasi menyusul". `@derive(Hash, Equal)`
  zero-size adalah hash konstanta tetap + equality selalu
  `true` sejajar `Unit` (`Set[Empty]` maks satu elemen,
  `Map[Empty, V]` satu kunci). Representasi awal slot dummy
  internal 1 byte satu sumber stride (`direct_slot_stride`),
  bukan layout/ABI dan alamat unik bukan janji; optimasi
  count-only tanpa alokasi menyusul tanpa ubah semantik.
  `foreign c` zero-size tetap R (`CAT0115`) dan mutasi owner
  di bawah scan borrow zero-size tetap `CAT0202`, keduanya
  terpin fixture penolakan; tangkapan closure zero-size tetap
  R/staged bernama seperti baris closure di atas. Bukti:
  `revise_zero_size_containers.cat` exact debug+release +
  fault-injection OOM `Vec`/`Queue[Empty]`; ledger G2 tanpa
  baris/label baru (509 ID, 101/284/124 tetap), teks
  `G2-PRD-22-COLLECTION-ELEMENTS` dan celah
  `G2-PRD-22-CHAR-STRING-UNIT` disamakan.

### Bare case elemen literal koleksi dari sibling (25 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  121/6/62/2 dari 191). Yang berubah cakupan di dalam entri
  `choice` yang sudah N: bare case sebagai elemen literal
  `vec[...]`/`[...]`/`set(...)` dan sebagai kunci atau nilai
  `map{...}` kini mengambil expected type dari elemen sibling
  yang sudah menentukan tipe elemennya, dua urutan sama
  (`vec[make(), green]` dan `vec[green, make()]`); kunci dan
  nilai Map adalah pool penentu terpisah, jadi sibling nilai
  tidak menentukan kunci bare. Aturan yang sama dengan branch
  tail sibling dan argumen generik (batch integrasi 23): tepat satu
  kandidat sibling yang mendeklarasikan case menentukan,
  semua elemen bare tetap `CAT0116`, sibling salah choice
  adalah mismatch `CAT0101` yang menamai kedua sisi ("the
  other elements produce ..."), variabel lokal se-nama case
  tetap menang. Bukti:
  `revise_bare_case_collection_native.cat` exact
  debug+release + fixture frontend pass dan tiga bad
  (both-bare, mismatch, pool Map). Residual posisi tanpa
  expected type: receiver method (`green.show()`), scrutinee
  `pick`, dan isi closure tetap `CAT0116` bertutor anotasi.
  Ledger G2 tanpa baris/label baru.

### Bare case scrutinee `pick` dari pattern dan operand `try` (25 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  121/6/62/2 dari 191). Yang berubah cakupan di dalam entri
  `choice` yang sudah N: bare case sebagai scrutinee `pick`
  kini mengambil expected type dari pattern cabangnya bila
  tepat satu choice terlihat mendeklarasikan semua pattern
  varian dan case scrutinee (`pick green { green { ... }
  red { ... } blue { ... } }`, bentuk statement dan
  ekspresi); nama ambigu dipilih pattern lain, scrutinee
  payload menentukan choice ambigu dari pattern-nya,
  argumen tipe generik diikat pattern bersarang
  (`on(red)`), payload bare (`on(green)`, `Some(green)`),
  dan payload konkret (`on(7)`), scrutinee
  `if`/`pick` bersarang dan call generik menerima expected
  type yang sama, choice `share` lintas modul ditentukan
  dengan identitas nominalnya. Operand `try` adalah bentuk
  terkait: `try` menentukan `Result`, argumen tipenya dari
  binding terdeklarasi, failure propagasi, dan payload.
  Tanpa pattern penentu, ambigu dua choice, dan argumen
  tipe yang tidak diikat apa pun tetap `CAT0116` bernama +
  tutor anotasi (keunikan nama saja tidak menentukan);
  salah kapital scrutinee melawan pattern `CAT0116`
  menamai ejaan persisnya; scrutinee case choice lain dari
  pattern-nya mismatch `CAT0101` menamai kedua sisi;
  pattern yang tidak sepakat tetap `CAT0108` unknown
  variant terhadap choice jangkar, kini menamai choice
  pemilik pattern konflik; payload borrowed pada tipe
  inferensi (`Flag[Str]`) `CAT0114` seperti tipe ejaan,
  kecuali carrier tercatat. Variabel lokal se-nama case
  tetap menang. Bukti:
  `revise_bare_case_scrutinee_workspace` exact
  debug+release + fixture frontend pass dan sepuluh bad
  (ambigu, tanpa pattern, salah kapital, mismatch,
  konflik pattern, dua argumen tak terikat, borrowed
  payload, dua `try`). Residual posisi tanpa penentu:
  receiver method (`green.show()`) dan isi closure tetap
  `CAT0116` bertutor anotasi; binding payload owned dari
  scrutinee temporary (konstruktor bare maupun call) tetap
  `CAT0201` aturan ownership lama, bind ke lokal dulu.
  Ledger G2 tanpa baris/label baru.

### Bare case receiver method, isi/return closure, operand `is`, dan posisi konteks lain (25 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  121/6/62/2 dari 191). Yang berubah cakupan di dalam entri
  `choice` yang sudah N: aturan expected type yang sama kini
  berlaku di setiap posisi yang konteksnya membuktikan tepat
  satu tipe. Receiver method dipilih metode, arity, tipe
  argumen, bound, mutability, dan expected result
  (`green.show()`, `none.code()` Shape vs `none.code(5)`
  Signal, `none.label()`, `none.equal(other)` vs
  `none.equal(level(1))`, payload `level(3).label()`,
  generik `on(7).show()`/`off.at(green)`, `Some(green).show()`,
  rantai `green.flip().show()`); elemen literal koleksi hanya
  ditentukan bila metode benar-benar mengikat elemen
  (`vec[green].show()` ya, `vec[green].len()` tidak).
  Operand kiri `is` dipilih bersama tag-nya (`none is other`
  vs `none is level`, `on(7) is on`, `Some(green) is Some`).
  Isi/return closure ditentukan expected `fn`, parameter
  `fn`, ikatan generik dua urutan dan expected result
  (`apply(|| green, make())`, `val c: Color =
  apply_only(|| green)`), sibling closure branch/koleksi, dan
  sibling return/tail konkret; return closure yang tidak
  sepakat (termasuk konkret vs konkret, yang sebelumnya lolos
  check) kini satu `CAT0101`. Kedua operand
  perbandingan/operator saling menentukan lewat metode
  `equal`/`compare`/`add` (`green == red`, `none == other`,
  `green + red`, `color + green`); posisi `Show`
  (`println(green)`, f-string) dipilih kontraknya; expected
  type diteruskan lewat index dan call closure
  (`vec[green][0]`, call closure literal langsung). Posisi yang menolak
  semua kandidat (kondisi, `not`, unary, index value, member
  tear-off, borrow, scan, batas range, operand `in`) kini
  menamai tipe kandidat tunggal pada mismatch biasa dan
  ambigu tetap satu akar `CAT0116`; binding tanpa anotasi
  untuk konstruk bare-case tanpa penentu internal
  (`Some(green)`, `Anchor.new(green)`, `vec[green]`,
  `|| green`) satu akar `CAT0116` menamai anotasi penentunya,
  bukan cascade. Keunikan nama case saja tidak pernah
  menentukan tipe; ambigu (`none.equal(none)`, `none is
  none`, `none == none`, `off.show()` tanpa pengikat `T`)
  tetap `CAT0116`, mismatch antar-choice `CAT0101` menamai
  kedua sisi, metode/tag tak dikenal pada kandidat tunggal
  `CAT0103`, variabel lokal/parameter se-nama case selalu
  menang. Bukti: `revise_bare_case_receiver_closure_is.cat`
  frontend + 19 fixture bad +
  `revise_bare_case_receiver_closure_is_workspace` exact
  debug+release (choice `share` lintas modul alias impor,
  generik). Residual jujur: tuple owned choice tetap
  `CAT0111` (anotasi tuple bukan jalan keluar), capture
  shadow owned di closure tetap aturan ownership `CAT0201`,
  dan konstruk yang konteksnya tidak membuktikan satu tipe
  tetap ditolak seperti di atas. Ledger G2 tanpa
  baris/label baru.

### Rekonsiliasi header/hitungan di basis `1d6a88a` (25 Des 2026)

- **Delta entri**: tidak ada entri/status/hitungan baru (total
  tetap 121/6/62/2 dari 191, sama sebelum dan sesudah
  rekonsiliasi ini). Yang basi adalah header: ia masih menyebut
  basis PR #121 padahal isi entri sudah sampai batch integrasi 23 +
  bare-case koleksi, dan paragraf hitungan masih menyebut rantai
  basis lama + ledger terhitung di basis lama itu. Header,
  paragraf hitungan, definisi singkatan sumber (CL24/CL25 kini
  terdefinisi, sebelumnya CL24 dipakai tanpa definisi), dan
  catatan dua `?` disamakan ke basis `1d6a88a`. Dokumen lain di
  luar changelog historis tidak ada yang mengutip hitungan
  lampiran (grep `121/6/62`, `191 entri`, dan sejenisnya di
  `docs/`/`spec/`/`README.md` hanya menemukan lampiran ini dan
  changelog bertanggal, yang isinya catatan saat itu dan tidak
  ditulis ulang), jadi tidak ada kutipan hitungan basi lain yang
  perlu disamakan.
- **Checker diperkuat** (`check_syntax_appendix.py`): sebelum
  perubahan ini checker hanya memeriksa format baris Basis, jadi
  header basi lolos diam-diam. Kini sebutan basis sebelum bagian
  Delta wajib sama dengan baris Basis, dan bila riwayat git
  tersedia basis wajib leluhur HEAD serta setiap commit
  first-parent sesudah basis yang menyentuh lampiran (termasuk
  edit belum ter-commit) wajib mengubah baris Basis di commit
  yang sama; checkout dangkal CI (fetch-depth 1) melewati bagian
  git dan hanya kena aturan konsistensi. Checker baru atas file
  sebelum rekonsiliasi ini gagal persis pada kebasiannya:
  sebutan basis hitungan lama tidak sama dengan header, dan
  tujuh commit sesudah basis lama menyentuh lampiran tanpa
  mengubah baris Basis.
- **Probe ulang entri `?`/`C`** (binary build basis `1d6a88a`,
  bukan hanya teks): dua `?` tetap `?` — baca field non-`share`
  `view shape` hasil factory lintas modul tetap lolos
  `claw check` (kontras field non-`share` shape biasa ditolak
  `CAT0110`), dan `val of = 41` tetap lolos sementara bentuk
  generic `of` tetap parse error generik `CAT0002`, bukan
  penolakan bernama; ratifikasi/bentuk final keduanya tetap
  keputusan desain teratifikasi. Enam `C` tetap `C`: deklarasi `contract`
  signature saja (dispatch implementasinya native exact 42,
  `claw mir` hanya membawa tag `contract=` pada fn/call tanpa
  representasi deklarasi contract), doc comment `///`
  (`claw doc` mencetak Markdown-nya, bukan bentuk native),
  `Send`/`Sync` turunan (bound `with T: Send` lolos check,
  `implements ... with Send` manual ditolak `CAT0109`, threading
  sesudah v1), gerbang MIR (STATUS: cek kedua level liveness,
  checker leksikal tetap utama, residual untracked yang sama;
  satu redaksi entri disamakan ke probe — konflik ganti-owner
  borrow hasil call closure fixture terpin kini ditolak
  `claw check` berkode aktual `CAT0201`, bukan `CAT0202` di
  gerbang MIR saja seperti redaksi lama), `@test` (lolos check,
  `claw test` tetap perintah tak dikenal — runner belum ada),
  dan `@deprecated` (warning `CAT0118` di call site, lolos
  check). Tidak ada status `?`/`C` yang diubah: buktinya
  menunjukkan status lama masih akurat, hanya dua redaksi di
  atas yang disamakan.
- **Ledger G2**: dihitung ulang mekanis dari kolom Label baris
  tabel `| G2-... |` pada basis ini — 509 ID =
  101 `[diterima compiler]` + 284 `[diputuskan]` +
  124 `[diusulkan]`, sama dengan ringkasan ledger; ringkasan itu
  sendiri masih menyebut basis hitungannya di gate Set/Map/Queue
  24 Des 2026, yang tetap benar sebagai catatan kapan hitungan
  terakhir berubah, jadi tidak diubah di lane ini. Sumber
  changelog `2026-12-25-syntax-appendix-basis-reconciliation`.

### Subset sumber carrier dispatch kontrak bound (25 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  121/6/62/2 dari 191; ledger G2 tetap 101/509, tidak ada label
  naik). Yang berubah cakupan di dalam entri bound generik
  kelompok 3 dan ownership kelompok 6: return carrier
  (`Maybe[Span]`/`Str`/sejenisnya) dari dispatch kontrak bound
  tidak lagi mengikat semua input bertipe borrow di call site
  konkret — subset sumber eksaknya dibuktikan per instansiasi
  dari persamaan badan implementasi tunggal yang dipilih
  overlap rule, termasuk impl generik (`Box[T]`/`Pair[T]`
  forward), forwarding generik bersarang, rekursi swap sumber,
  kontrak berargumen, operator bound, temporary non-sumber,
  dan persamaan ekspor `share` lintas modul (sibling privat,
  impl lokal untuk kontrak impor). Di definisi generik
  ringkasannya tetap konservatif semua input; dispatch tak
  teresolusi ke tepat satu impl, impl tak terbukti, closure,
  dan foreign tetap konservatif lengkap. Mutasi/move sumber
  terpilih tetap `CAT0202`/`CAT0201` di `check`, sumber lokal/
  temporary yang terpilih tetap `CAT0114`. Fixture
  `revise_borrow_return_contract_subset.cat` +
  workspace-nya exact debug+release, 13 fixture berbahaya
  berkode persis. Sumber CL25 borrow-return-contract-subset.

### Payload `Unit` Arena/Pool disamakan ke bukti native (25 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  121/6/62/2 dari 191; ledger G2 tetap 101/509). Baris R payload
  Arena/Pool sebelumnya ikut menyebut `Unit`, padahal
  `Arena[Unit]`/`Pool[Unit, N]` native exact debug+release
  sejak 21 Des 2026 (`revise_unit_collections.cat`:
  alloc/get/get_mut/try_get/try_get_mut/reset/len;
  `revise_pool_unit_payload.cat`), sejajar bunyi
  spec/semantics butir 12 dan baris Arena/Pool yang sudah N
  untuk payload zero-size; probe koleksi adversarial
  batch integrasi 28 (66 program sah exact, termasuk Unit
  Arena/Pool) mengonfirmasi perilaku main `01a75566`.
  `Unit` dikeluarkan dari baris R itu dan disebut eksplisit
  di baris Arena/Pool; payload borrowed/nested `Anchor`
  tetap R. Basis header dinaikkan `d291d89` → `01a75566`
  sesuai disiplin basis checker.

### Method tak dikenal typo lokal `CAT0103` (25 Des 2026)

- **Delta entri**: tidak ada entri/status baru (total tetap
  121/6/62/2 dari 191; ledger G2 tetap 101/509). Entri kelompok 4
  `Str`/`String` sebelumnya mencatat kode aktual `CAT0110` dan
  temuan delta lama di atas menyebut ketidaksesuaian itu belum
  diperbaiki; keduanya basi sejak penyelarasan kode method/member
  tak dikenal 24 Des 2026 (CL24
  diagnostic-unknown-method-code): method tak dikenal pada
  receiver yang terlihat penuh — builtin seperti `Str`/`String`/
  `Vec`/`Arena`/`Pool`/`Span` dan shape/choice lokal — berkode
  `CAT0103` (`sema_calls.cpp`: receiver asing `CAT0110`, selain
  itu `CAT0103`; fixture `revise_bad_str_unknown_method.cat`,
  `revise_bad_shape_unknown_method.cat`). Teks delta historis
  itu tidak ditulis ulang; bagian ini yang menutupnya untuk
  typo lokal.
- **Tetap terbuka, tidak diputuskan di sini**: method yang
  absen dari permukaan `share` tipe impor hari ini berkode
  `CAT0110` (tak terbedakan dari method privat dari modul
  pemanggil); apakah kasus impor itu seharusnya `CAT0110`
  (visibilitas/`share`) atau `CAT0103` (method tak dikenal)
  adalah keputusan terbuka. Entri kelompok 4 mencatat perilaku
  aktual itu apa adanya.
- Basis header dinaikkan `01a75566` → `827b2574` sesuai
  disiplin basis checker (edit lampiran sesudah basis wajib
  menaikkan baris Basis di commit yang sama); basis kode yang
  dinilai tidak berubah, main `01a75566`.

### `Map.get_mut` (26 Des 2026)

- **Delta entri**: tidak ada entri/status baru dari lane ini (total
  sesudah union batch integrasi 31 195 entri 124N/6C/63R/2?; ledger G2 tetap 509 ID
  101/284/124, label `G2-PRD-2-MAP` tidak berubah). Yang
  berubah cakupan di dalam entri kelompok 7 metode Set/Map
  yang sudah N: Keputusan desain teratifikasi menyetujui `Map.get_mut(ref K) ->
  Maybe[ref mut V]` receiver `ref mut` persis bentuk itu —
  kunci read-only (owned/`ref mut` key ditolak bernama
  berkode), borrow value eksklusif terikat owner
  (insert/remove/move/reassign dan get/get_mut lain selama
  hidup `CAT0202`, move/reassign `CAT0201`), absent `None` must-use, urutan+kunci
  tersimpan tidak berubah, value owned/carrier/choice/Pool
  exact debug+release, Hash/Equal manual dihormati, generik
  berbatas, method shape berisi Map, lintas modul `share`,
  tangkapan closure, return dari fn `ref mut Map` sah exact.
  `Set` tetap tanpa `get_mut` (elemen adalah kunci; ditolak
  bernama bertutor remove+insert), assignment langsung
  `get_mut(...) = value` tetap keputusan tertunda terpisah
  ditolak bernama bertutor pick/binding. Bukti
  `revise_map_get_mut_native.cat` +
  `revise_map_get_mut_workspace/` exact debug+release,
  changelog `2026-12-26-map-get-mut`.
### Closure ref-pointee/provenance/tuple batch integrasi 31 (26 Des 2026)

- **Delta entri**: field tuple closure owned R→N (kelompok 8),
  total 124/6/63/2 dari 195; ledger G2 tetap 101/509. Entri
  carrier dan generik diperluas cakupannya tanpa status baru:
  tangkapan `move` `ref T` berpointee owned exact tanpa
  double-drop, guard store pick/view-shape, assign lewat
  tangkapan carrier `CAT0114`, return carrier generik exact.
  Provenance `fn` lintas frame (return closure tangkapan
  carrier parameter) tetap `CAT0202` dan keputusan desain teratifikasi —
  bukti + opsi di changelog
  `2026-12-26-closure-ref-pointee-provenance-tuple`, tidak
  diratifikasi di sini. Basis header dinaikkan `990b742e` →
  `305074c7` sesuai disiplin basis checker.

### Provenance fn implisit batch integrasi 32 (26 Des 2026)

- **Delta entri**: tidak ada entri/status baru; total tetap
  124/6/63/2 dari 195, ledger G2 tetap 101/509. Entri
  carrier closure kelompok 8 diperluas: provenance `fn`
  implisit dari parameter sumber (keputusan desain teratifikasi) membuat
  return/store closure `move` tangkapan carrier parameter
  sah lintas frame exact debug+release, dengan guard
  mutasi/move/drop/reassign sumber selagi closure hidup,
  union may-set, provenance tersembunyi
  kontainer/field/generik, penolakan store static/global
  dan sumber tak terbukti `CAT0202` bertutor owning
  capture. Audit P2-1: tangkapan `ref mut String`
  berpointee owned dengan `len()` baca-saja exact.
  `Vec[ref Pool]` tetap ditolak `CAT0114` payload
  borrowed view (`Vec[fn() -> ref Pool]` sah, dikoreksi
  audit P3 batch integrasi 33 di delta terakhir) dan
  `Maybe[fn]` terjaga provenance-nya;
  tidak ada lubang escape static. Bukti fixture frontend
  `revise_closure_provenance_implicit.cat` +
  `revise_bad_closure_provenance_*.cat`, native
  `revise_closure_provenance_native.cat` +
  `revise_closure_provenance_workspace/`, changelog
  `2026-12-26-closure-implicit-provenance`. Basis header
  dinaikkan `305074c7` → `0663d229` sesuai disiplin basis
  checker.
### Foreign `as_c_str` + link libraries batch integrasi 32 (26 Des 2026)

- **Delta entri**: kelompok 9 tiga entri R lama (`raw CStr`
  termasuk `as_c_str`, penautan non-libc, tipe raw katalog)
  dipecah menjadi dua entri N dan tiga entri R: total
  195 → 197 entri, 124N/6C/63R/2? → 126N/6C/63R/2?; ledger
  G2 tetap 509 ID 101/284/124, label `G2-PRD-22-FOREIGN`
  tidak berubah. Keputusan desain teratifikasi persis: "as_c_str pinjaman
  raw/foreign saja, interior NUL Result, return CStr
  ditolak, link libraries di claw.toml." API
  `Str/String.as_c_str() -> Result[raw CStr, CStrError]`
  must-use `pick`/`try`, `Fail(InteriorNul)`/
  `Fail(NotTerminated)`, scan O(n), tanpa alokasi/salinan,
  payload terkurung argumen foreign di `raw` selagi owner
  utuh; `[link] libraries = [...]` nama polos tervalidasi
  anti-injeksi, duplikat deterministik, libm `fabs`/`fabsf`
  exact debug+release. Return `raw CStr`/callback/variadic/
  search path/`OwnedCStr` tetap ditolak bernama. Basis
  header dinaikkan `305074c7` → `0663d229`. Bukti
  `revise_foreign_c_cstr_native.cat` +
  `revise_foreign_c_link_m/` exact debug+release, changelog
  `2026-12-26-foreign-c-as-c-str-link-libraries`.

### Residual batch integrasi 33 + audit P3 (26 Des 2026)

- **Delta entri**: tidak ada entri/status baru; total tetap
  197 entri 126N/6C/63R/2?, ledger G2 tetap 101/509.
  Entri carrier closure kelompok 8 diperluas: closure
  tersimpan kontainer menjaga owner sampai last-use
  kontainer, bukan sampai drop, exact debug+release
  (`revise_closure_container_last_use_native.cat`);
  mutasi lalu call lagi, termasuk lewat alias, tetap
  `CAT0202` (`revise_bad_closure_container_*.cat`).
  Koreksi audit P3: `Vec[fn() -> ref Pool]` sah —
  deklarasi kosong, literal, dan push grabber
  `fn() -> ref mut Pool` exact debug+release
  (`revise_fn_return_downgrade_native.cat`), karena
  return signature diserahkan saat call, bukan storage
  tersimpan; yang tetap `CAT0114` adalah payload
  borrowed view `Vec[ref Pool]`. Downgrade hanya
  melemahkan return `fn` `ref mut` → `ref`; parameter
  dan kontainer `fn` invariant, upgrade `ref` →
  `ref mut` tetap `CAT0101`. Klaim claim sequential
  panic tidak berubah. Basis header dinaikkan
  `c32a3010` → `7c05a054` sesuai disiplin basis checker.
