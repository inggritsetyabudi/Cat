# Desain beku identitas native Cat — 11 Des 2026

> **Banner (diperbarui 24 Des 2026):** dokumen rencana bertanggal ini historis. Runtime C dan jalur legacy `--native-backend=clang` sudah pensiun (flag ditolak sebagai opsi build tak dikenal generik, backend satu-satunya `llvm-direct-lld`); varian tanpa LLVM frontend-only; Fase 4 selesai 20 Des 2026: token `llvm-object`/`llvm-direct`, emitter teks, dan alias perintah IR lama pensiun (sejak 23 Des 2026 opsi/perintah tak dikenal generik), tanpa link `clang` eksternal. Sebutan legacy/runtime C di bawah dibaca sebagai keadaan saat rencana ditulis, bukan kontrak saat ini — lihat `docs/compiler/STATUS.md` dan `docs/getting_started/CLI.md`.


Status: BEKU untuk irisan pertama. Acuan: ide + PRD penulis
(`docs/design/prd/PRD.md`, `PRD-CHANGES-v0.1-to-v1.0.md`, `ROADMAP-v1-plus.md`),
lalu `SPEC.md`, `docs/compiler/native-llvm-migration.md`, matriks v0.1–v0.3.
Baseline Fase A (HEAD 830f4b3) tercatat di `~/workspace/cat-e2e-20261211/`:
build default/object/baseline exit 0; `run_all_tests.sh` 16 suite exit 0
(989 dtk); ctest object 2/2; llvm-object tests exit 0 (30 invokasi tercatat).
Tidak ada konflik sintaks yang mengharuskan perubahan bahasa. Dua hal
dieskalasi dan TIDAK dikerjakan diam-diam: overflow defect debug PRD
(v0.8, emitter saat ini selalu wrapping, "debug" hanya O0) dan `noalias`
untuk `ref mut` (v0.8, butuh bukti borrow dataflow v0.7). Irisan ini
mereplikasi perilaku saat ini persis.

## 1. Direct LIR -> LLVM Module API

LIR (`compiler/claw_ir/lir/lir.h`, 334 baris) tidak tahu LLVM; batas itu dipertahankan.
LIR masih stringly-typed: `LirValue{text,type,isUnit,bindingKey}`, op dan tipe
adalah string, terminator tidak eksplisit, phi hanya penanda Control sintetis,
cleanup direkonstruksi emitter dari string tipe, bindingKey opsional dengan
fallback nama, parameter tanpa bindingKey. Karena itu admission eksplisit
adalah inti desain, bukan tambahan.

Struktur baru (folder nyata per tanggung jawab, ratified structure standard):

- `compiler/claw_backend/codegen/llvm_direct.h` — API publik tanpa tipe LLVM:
  `emitDirectNativeObject(const LirProgram&, output, optimize) -> std::string`
  (IR hasil printer yang terverifikasi; kontrak artefak .ll jalur direct
  memang hasil printer, berbeda dari jalur teks yang mempertahankan ejaan
  asli — dinyatakan eksplisit di sini, bukan efek samping).
- `compiler/claw_backend/codegen/direct/admission.h/.cpp` — validator murni atas
  LirProgram, tanpa header LLVM; menolak di luar admission dengan diagnostik
  yang menyebut fungsi/blok/konstruksi, sebelum artefak ditulis.
- `compiler/claw_backend/codegen/direct/types.h/.cpp` — string tipe admitted -> llvm::Type*.
- `compiler/claw_backend/codegen/direct/builder.h/.cpp` — konstruksi Module/Function/
  BasicBlock/instruksi; state binding per fungsi dikunci bindingKey.
- `compiler/claw_backend/codegen/native_object_internal.h` — titik bersama
  `finishNativeModule(llvm::Module&&, output, optimize)`: triple/DataLayout/
  verify pra+pasca pipeline O2 (bila optimize)/emit object/publikasi staging.
  Jalur parse-teks dan jalur direct sama-sama lewat sini; tidak ada duplikasi
  kontrak target.
- CMake: sumber direct masuk library `claw_native_object` lewat
  `compiler/claw_cmake/NativeObject.cmake`, bukan daftar `claw_frontend`.
  Satu sumber kebenaran daftar source dipertahankan.

### Admission irisan pertama (lengkap di dalam, tolak keras di luar)

- Deklarasi: `LirFunction` (linkage Internal/Shared, symbol unik global),
  `LirStatic` hanya Int32/Char/Bool/Float32/Float64/Str. Shape/choice ditolak.
- Tipe: Unit, Bool, Char, Int8/16/32/64/128, UInt8/16/32/64/128, USize,
  Float32, Float64, Str. Param/return hanya passKind yang direct
  (Scalar/Direct/Void sesuai ABI saat ini); Indirect/Borrow/Unknown ditolak.
  `ref`/`ref mut` (scope atau tidak), prefix legacy `look`/`edit`, Float128,
  tipe tak dikenal ditolak.
- Instruksi: Object+Store (lokal skalar/Str), Unary (`-`, `not`),
  Binary aritmetika/perbandingan termasuk guard div/rem persis emitter
  (divisor nol -> `claw.runtime.defect.division_by_zero` noreturn +
  unreachable; MIN/-1 tidak sampai sdiv/srem), Str eq/neq, Branch, Goto,
  Break, Continue, Return, Discard, Defect, Phi hanya Control sintetis,
  Call hanya Direct/ModuleDirect ter-resolve unik dan Runtime print/println
  satu argumen dalam domain saat ini (signext/zeroext, slice by-pointer),
  Drop hanya tipe tanpa owned-drop.
- Ditolak: Field/StoreField/Index/StoreIndex/StrRangeView/ChoiceMake/
  Switch/Try/IterNext/RangeScanInit/BoundsCheck, Call Builtin/External/
  Foreign, safety UnsafeBoundary, rawRegion, externalInfo, drop owned,
  duplikat nama/symbol/label/bindingKey/result, callee ambigu, label
  placeholder `<unresolved-*>`, terminator hilang/ganda/di tengah,
  phi bukan Control, static di luar daftar (termasuk fallback `0` emitter).
- Binding: bindingKey terisi+unik untuk object/store/drop/value lokal;
  param unik dan tidak bertabrakan; result SSA unik; pemakaian ter-resolve
  tepat satu definisi. Alloca di entry block, store di lokasi kontrol asli.
- Kontrol: label unik, target ada, tepat satu terminator di akhir blok atau
  fallthrough sah menurut predecessor (aturan emitter direplikasi),
  phi Control inputs = himpunan predecessor.
- Target: Linux x86_64 ELF + LLVM tepat 23.1.3 saja, sama seperti
  native_object. Windows/macOS/AArch64/cross tidak diklaim.
- Backend opt-in `--native-backend=llvm-direct`; default tetap clang;
  tidak ada fallback direct -> teks/clang. Penolakan admission terjadi
  sebelum .ll/object/executable ditulis atau ditimpa.

Urutan perluasan berikutnya: (a) agregat+choice+try+drop sebagai satu
irisan ownership, (b) iterasi/index/Str-range/bounds, (c) builtin,
(d) external/foreign setelah kontrak raw the author jelas.

### Gate ekuivalensi per fixture admitted (O0 dan O2)
1. IR kanonis: parse .ll teks dan IR direct, samakan triple/DataLayout,
   diff struktural; perbedaan diizinkan hanya yang terdaftar (datalayout,
   urutan string global, ejaan konstanta printer, komentar hilang,
   urutan alloca entry).
2. Object: symbol+relokasi+section, ELF64 x86_64 relocatable.
3. Eksekusi: stdout/stderr/exit exact sama vs jalur teks, termasuk
   div-by-zero, MIN/-1 per lebar, shadowing bindingKey berbeda,
   fallthrough join, static Str, print tiap lebar, defect.
4. Negatif admission: satu fixture per kategori tolak; exit non-nol,
   diagnostik menyebut konstruksi, artefak lama utuh, spy membuktikan
   tidak ada fallback clang.
Label G2 tidak naik karena backend baru.

## 2. Runtime tanpa clang eksternal

Fakta: `compiler/claw_runtime/legacy/native_runtime.c` 460 baris, 46 simbol
`claw.runtime.*`, hanya libc (tanpa pthread/libm/dl), float via
`fprintf("%.9g"/"%.17g")` (locale-dependent), fflush tiap print,
helper i128 implisit, GNU asm-label + __int128 (tidak portabel MSVC).
Cat tidak menyediakan _start/CRT; wrapper `@main` dari codegen, _start
dari CRT platform yang dipilih driver clang saat ini.

Keputusan urutan (bukan opsi termudah):
- (a) Embed object runtime per target yang dibangun saat build Claw,
  dengan manifest ABI (triple, PIC/PIE, glibc/musl, UCRT/MSVCRT, hash,
  versi runtime) dan penolakan keras saat mismatch. Jembatan terukur,
  disebut jujur sebagai transisi, bukan self-hosting.
- (c) Port runtime ke Cat/IR langsung, bertahap fungsi demi fungsi,
  menggantikan object C sampai bisa dihapus. Identitas akhir the author.
  Biaya jujur: FFI libc tetap dipakai (wajar), format float round-trip
  adalah pekerjaan serius, bootstrap subset bahasa harus matang.
- (b) Kompilasi in-process via library clang DITOLAK sebagai keadaan
  akhir: memuat frontend clang (libclang arsip 228 MB di SDK),
  mengorbankan identitas Cat, tetap butuh sysroot/header.
Struktur: `compiler/claw_native/src/` untuk manifest/embed/paritas ABI.
Catatan kualitas runtime yang tidak ditutup diam-diam: arena_alloc
overflow check, str_contains O(n*m), cek SIZE_MAX vakum di 64-bit.

## 3. Linker LLD in-process

Fakta SDK 23.1.3: hanya `lld/Common/Driver.h` publik;
`lld::lldMain(args, stdoutOS, stderrOS, drivers) -> {retCode, canRunAgain}`,
flavor Gnu/MinGW/WinLink/Darwin/Wasm, simbol elf/coff/macho::link ada.
Arsip: liblldELF 6,3 MB, Common 405 KB, COFF/MachO masing-masing 2,4 MB.
llvm-config tidak mengenal komponen lld: arsip LLD ditambah manual dengan
validasi eksplisit ala NativeObject.cmake, plus komponen LLVM tambahan
yang harus dibuktikan lewat percobaan link, bukan diklaim dari daftar.
Struktur: `compiler/claw_backend/linker/` (per OS: elf dulu; coff/macho dirancang,
tidak diklaim teruji).
LLD bukan driver: Cat harus mereplikasi penemuan CRT/sysroot yang selama
ini dilakukan clang driver (crt1/crti/crtn, crtbegin/crtend, dynamic
linker, -pie konsisten PIC, --eh-frame-hdr, -z relro/now, build-id,
libgcc/compiler-rt untuk helper i128). Ketergantungan pada instalasi
glibc-dev/gcc di mesin user, bila ada, dinyatakan jujur ke user.
Diagnostik: tangkap retCode+stderr LLD, tampilkan dengan konteks Cat,
pertahankan .ll/.cat.o, link ke staging lalu rename, executable lama
utuh saat gagal, hormati canRunAgain=false, tidak ada fallback clang.
Lisensi Apache-2.0 WITH LLVM-exception, atribusi dari header.
Gate klaim "tanpa clang": build+link dengan PATH tanpa clang dan spy
membuktikan tidak ada proses clang/gcc/ld eksternal; matriks fixture
identik byte-output vs baseline; readelf NEEDED/interpreter diperiksa;
kegagalan link sengaja bersih; klaim dibatasi persis yang teruji
(mis. "Linux x86_64 glibc"), bukan umum.

## 4. Perapian struktur/nama (ratified design decision, ratified structure standard)

Fakta terverifikasi ulang: compiler 46 file, 24.145 baris, folder
analysis/ast/codegen/diagnostics/driver/ir/lexer/parser/workspace.
File terbesar: analysis/sema.cpp 5.077, ownership.cpp 1.792,
ir/mir.cpp 1.783, parser.cpp 1.282, types.cpp 1.253, driver/main.cpp
1.107, ir/lir.cpp 1.090, workspace.cpp 928, codegen/llvm_emit.cpp 914,
llvm_values.cpp 862, llvm_types.cpp 753, llvm_control.cpp 706,
llvm_internal.h 607. CMake: CMakeLists.txt 54 baris (daftar source
claw_frontend di sana), cmake/NativeObject.cmake 87 baris.
Kode native baru lahir rapi (direct/, native/link/, native/runtime/).
Rename/split lama: worktree saja, git mv, semua referensi diperbarui,
split per tanggung jawab nyata, tanpa ubah semantik/sintaks, build
default+object+suite relevan vs baseline, diff perapian terpisah dari
diff fitur. Split sema.cpp 5.077 baris TIDAK digabung irisan native
pertama: slice perapian tersendiri dengan rencana/gate sendiri
(lihat laporan akhir), karena mencampurnya membuat diff tidak bisa
direview maintainer. Utang nama internal LirRealm/look/edit: rename adalah
diff perapian terpisah; diagnostik direct tidak mengekspos "realm".
Artefak tes di tree (backend .ll, native .ll/.exe) adalah perilaku
yang disengaja menurut AGENTS.md untuk inspeksi/debugging, bukan bug:
baseline ini mengubah 55 file artefak tracked + 195 untracked, dan
sudah dibersihkan kembali ke keadaan awal setelah baseline tercatat.
Konsekuensinya untuk maintainer: git status kotor setelah suite adalah
normal di repo ini dan harus dibedakan dari diff fitur/perapian.

## 5. Yang tetap celah setelah irisan pertama
Agregat/choice/try/drop/iterasi/builtin/foreign di direct; runtime embed
+ LLD belum terimplementasi (desain di atas, irisan berikutnya);
Windows/macOS/AArch64/cross nol bukti; sanitizer compiler/target belum
dijalankan pada SHA ini; koleksi/Arena/f-string/closure/bitwise/as-is/
anotasi/rewrite tetap belum lengkap; gate v0.1-v0.3 belum lengkap,
v0.4 NOT PASSED; merge tetap menunggu review independen + suite
Release/sanitizer + Linux+Windows SHA sama + maintainer approval.

## 6. Addendum Fase 2 ownership direct — 11 Des 2026 malam

Atas urutan the author "perapian sampai selesai, lalu ownership", admission
direct diperluas sebagai satu kesatuan: agregat shape/tuple + choice
(termasuk Result/Maybe generik) + try + drop-owned, dengan ABI
indirect (return slot/param ptr) dan borrow (ptr hanya shape/choice,
nilai untuk lainnya) persis emitter teks. Builtin yang dituntut
kesatuan ownership ikut masuk dan dicatat persis: `String.from`,
`String.as_str`, `String.clone`, `Anchor.new`, `Anchor.get`; builtin
lain tetap ditolak. Fixture `revise_string_owner` juga menuntut
`Range[Int32]` + Str range view defect-on-invalid; itu diimplementasikan
dan dicatat di sini, sedangkan safe Str range view, iterasi, index,
bounds check, Array, Arena, view shape, dan external/foreign tetap
ditolak sebelum artefak ditulis. Try auto-propagate ditolak: frontend
menurunkannya menjadi blok fail eksplisit agar cleanup ownership jalan,
jadi jalur sintetis emitter tidak direplikasi. Tipe rekursif by-value
(termasuk lewat Anchor/choice) ditolak karena ekspansi drop emitter
tidak terbatas di sana. Default tetap clang, tanpa fallback, tanpa
push/PR/merge sebelum persetujuan maintainer.

## 7. Addendum iterasi/index/bounds direct — 11 Des 2026 malam

Atas keputusan desain teratifikasi 23:45 WIB, admission direct diperluas sebagai satu
kesatuan iterasi/index/bounds: scan `Range[T]` semua T integer
Int8..Int128/UInt8..UInt128/USize/Char (plain + indexed USize,
inclusive-max tanpa overflow, lompat surrogate Char, nested/shadowing,
skip/stop, drop owned dalam body) dan binary `in`; tipe
`Array[Int32,N]`/`Array[UInt8,N]` (literal field numerik, param/return
Direct/Indirect persis emitter, scan plain+indexed termasuk temporary,
index read, store-index plain, bounds trap defect); Str index byte
read-only, scan Str plain byte UInt8, safe `Str.get(range)` ->
`Maybe[ref Str]` Some/None; `Span[Int32]`/`Span[UInt8]` elemen skalar
(scan plain, index read, store-index, compound index+binary+store
dengan bounds dicek dua kali persis LIR), `ref`/`ref mut Span`
stripped-by-value persis emitter sedangkan `ref Array` digate eksplisit
karena belum ada fixture yang membuktikannya; `BoundsCheck` +
builtin `Str.byte_at`/`first_byte`/`last_byte` persis emitter (cek
ult/non-empty/slice, fail ke blok defect trap tanpa pesan). Validator
baru `admission_iteration.cpp` dan builder baru
`builder_iteration.cpp`, modular di bawah 900 baris per file.

Bug re-entry scan Array/Span/Str diperbaiki bersama di MIR/LIR +
emitter teks + direct, bukan direplikasi: `RangeScanInit` digeneralisasi
menjadi `ScanInit` (`scan_init` di format MIR/LIR, golden diperbarui)
yang diemit untuk semua iterable dan mereset index/visible-index tiap
masuk scan; Range tetap mereset start/end/inclusive/index/finished.
Fixture baru `revise_scan_reentry` membuktikan scan Str/Array/indexed
dalam loop dan nested scan berulang penuh, dan `revise_span_update`
membuktikan admission+codegen Span (index/store/compound/scan
re-entry) — eksekusi Span lewat main belum bisa diklaim karena
konstruksi Span belum ada di bahasa native (`Array.span()` ditolak
sema, `Vec` belum native). Indexed scan Str/Span tetap ditolak
frontend (celah PRD bagian 7 vs SPEC dicatat, tidak diubah diam-diam
di irisan direct ini). Tetap ditolak sebelum artefak ditulis:
Vec/Set/Map/Queue, Arena, view shape/`ref[s]`, builtin lain termasuk
`Str.len`/`is_empty`/`slice` dan `Span.slice` (emitter teks throw
sesudah bounds check untuk Span.slice, celah PRD/SPEC dinyatakan),
foreign/external/unsafe/raw, Array elemen selain Int32/UInt8, try
auto-propagate, borrowed field, static non-skalar. Default tetap
clang, tanpa fallback, tanpa push/PR/merge sebelum persetujuan maintainer.

## 8. Addendum builtin direct — 12 Des 2026

Atas keputusan desain teratifikasi 08:00 WIB, admission direct diperluas hanya ke
keluarga builtin yang terbukti native di jalur teks: `Str.len/is_empty`,
`String.len/is_empty/capacity`, `Span.len/is_empty` (eksekusi Span
lewat main tetap tidak diklaim), dan `Str.starts_with/ends_with/
contains` via runtime `claw.runtime.str.*` (ptr slice, ptr slice)
-> i1 byte-exact UTF-8. Validator/builder builtin dipindah ke file
modular `admission_builtin.cpp`/`builder_builtin.cpp`. Tetap ditolak
sentinel utuh: `find_byte/count_byte/contains_byte`, `Span.slice`,
`Str.slice`, `has_capacity/reserve/shrink_to_fit/clear`, builtin
koleksi Vec/Map/Set/Queue (tipe/konstruksi belum native), Arena,
view, foreign. Tidak ada builtin numerik/Char/Range/Array di sema.

Bug bersama print Int128/UInt128 diperbaiki, bukan direplikasi:
emitter teks dan direct sebelumnya mendeklarasikan
`claw.runtime.print.i128(ptr)` dan mengirim alamat, sedangkan
runtime mendefinisikan `print_i128(__int128 value)` — ABI mismatch
yang mencetak sampah pointer; UInt128 juga dipetakan ke simbol
signed. Sekarang i128 by-value di kedua jalur dan simbol baru
`claw.runtime.print.u128/println.u128` untuk UInt128, dengan fixture
regresi `revise_print_wide_integers` (desimal exact termasuk max
UInt128 > 2^127) wired di native runner dan tes direct.
Audit G2: sebagian besar method builtin tidak punya atom G2 sendiri
di FEATURE-STATUS dan PRD kanonis tidak memuat inventaris method;
label G2 tidak naik karena irisan direct ini.

## 9. Addendum foreign direct — 12 Des 2026

Atas keputusan desain teratifikasi 10:09 WIB, audit dulu, bukan mengarang sintaks.
Hasil audit untuk maintainer: sintaks resmi PRD `foreign c { fn strlen(s:
raw CStr) -> USize }` dengan panggilan hanya di `raw { }` dibungkus
fungsi safe adalah [diputuskan] K v0.6 (G2-PRD-15-FFI/-CONTRACT/
-RAW/-SAFE-WRAPPER, G2-PRD-15-CONFIG-LINK/-DUPLICATE,
G2-PLAN-M06/-FFI-NEGATIVE), belum diterima compiler: parser menolak
`foreign c` di top level (probe terbukti), `raw CStr` dan
`Str.as_c_str()` belum punya kontrak kepemilikan/NUL/lifetime.

Permukaan yang benar-benar terbukti native hari ini sempit dan
legacy: kontrak dependensi `claw.toml`
`libc = { abi = "c", abs = "safe fn abs(value: Int32) -> Int32" }`
+ `import libc.{ abs }` lolos check, emitter teks mendeklarasikan
`declare i32 @"abs"(i32)`, link clang menemukan simbol libc, dan
eksekusi exact (probe abs/labs/isalpha/toupper). Kontrak `raw fn`
lolos check di dalam `raw { }` tetapi lowering teks menolak
raw-only/opaque; panggilan opaque tanpa deklarasi ditolak sema;
`fabs` gagal link karena driver tidak punya opsi link `-lm`
(konfigurasi link PRD belum ada). Ini bertentangan dengan PRD final
yang melarang signature di claw.toml — [conflict] legacy vs PRD,
keputusan migrasi milik penulis.

Admission direct irisan ini hanya keluarga terbukti itu: external
call safe (bukan rawOnly/opaque, safety proven-safe), linkage name
identifier bersih tanpa tabrakan simbol Cat/runtime/main, signature
konsisten per simbol, parameter+return skalar FFI-stable
(Bool/Char/Int8..128/UInt8..128/USize/Float32/Float64) atau Unit,
by-value persis emitter tanpa atribut ekstensi. File modular
`admission_foreign.cpp`/`builder_foreign.cpp`. Tetap ditolak
sentinel utuh: raw-only/opaque, agregat/String/Str/Span/shape/
tuple/choice/Range/Array/Anchor/ref/view, Float128, CStr/pointer.
Label G2 foreign tidak naik: ini paritas direct untuk legacy safe
contract, bukan penerimaan `foreign c`.

Eskalasi untuk maintainer sebelum foreign penuh: (1) irisan K v0.6
pertama sekecil apa; (2) kontrak CStr/as_c_str (borrowed/owned,
NUL tertanam, pembebasan); (3) operasi apa saja sah di raw {};
(4) penegakan safe wrapper oleh compiler; (5) tipe/ABI/target
pertama (Bool/Char/128-bit/struct/callback/variadic, SysV vs
Win64); (6) sintaks opsi link claw.toml (library/path/static/
dynamic/rename, kegagalan link); (7) ekspor Cat ke C masuk v1
atau ditunda; (8) nasib legacy kontrak TOML (hapus/migrasi/
transisi); (9) kontrak thread/effect/callback/unwind. Urutan
implementasi sesudah keputusan: parser/AST foreign c -> sema
external contract yang sama -> ownership/raw boundary -> MIR/LIR
-> emitter teks + direct paritas -> link options driver ->
fixture positif link pustaka C kecil + suite negatif FFI.

## 10. Addendum runtime embed + LLD ELF — 12 Des 2026

Atas keputusan desain teratifikasi 19:54 WIB, langkah (a) Bagian 2 dan Bagian 3
diimplementasikan sebagai backend opt-in `--native-backend=llvm-direct-lld`
(default tetap clang, tanpa fallback): LIR -> LLVM API direct (admission
sama persis llvm-direct) -> object -> runtime object ter-embed -> LLD ELF
in-process via `lld::lldMain` (flavor Gnu, arsip liblldELF/liblldCommon
SDK 23.1.3 divalidasi eksplisit di NativeObject.cmake). Tidak ada proses
clang/gcc/ld eksternal; gate-nya PATH berisi spy wrapper saja.

Runtime: `compiler/claw_runtime/legacy/native_runtime.c` dikompilasi saat build Claw
(-O2 -fPIC -std=c11) menjadi object x86_64-unknown-linux-gnu, di-embed
byte array + manifest (target, ABI gnu, versi native-runtime-1, SHA-256
object dan source, ukuran) oleh `compiler/claw_cmake/EmbedRuntimeObject.cmake`;
`compiler/claw_native/src/embedded_runtime.*` memvalidasi manifest dan
header ELF (ELF64 LE, ET_REL, EM_X86_64) sebelum menulis staging, mismatch
ditolak keras. Runtime masih C ter-embed = transisi jujur; port Cat/IR
adalah tahap (c) berikutnya, bukan klaim di sini.

Link: `compiler/claw_backend/linker/crt_discovery.*` menemukan sendiri
Scrt1/crti/crtn (glibc dirs), crtbeginS/crtendS/libgcc (GCC version dir
tertinggi), dynamic linker; `elf_linker.*` mereplikasi link line clang
teraudit (-z relro, --hash-style=gnu, --build-id, --eh-frame-hdr,
-m elf_x86_64, -pie, urutan -lgcc/--as-needed -lgcc_s/-lc). Ketergantungan
glibc-dev + GCC CRT di mesin user dinyatakan jujur di diagnostik
discovery. Link ke staging + rename hanya saat sukses; kegagalan link dan
penolakan admission meninggalkan executable lama byte-identik, diagnostik
LLD diteruskan dengan konteks Cat. Scope terbukti hanya ELF Linux x86_64
glibc; COFF/MachO/Windows/macOS/AArch64 dirancang tidak diklaim. Default
switch, sanitizer, dan port runtime adalah keputusan desain teratifikasi berikutnya.

## 11. Addendum slim X86-only + runtime IR — 13 Des 2026

Atas keputusan desain teratifikasi 13 Des 14:10 WIB (lanjut rekomendasi stub, jangan
tunda capability Cat compile kodenya ke mesin dengan LLVM, C runtime
tidak guna lagi, identitas Cat, urut tidak terburu-buru):

Fase 1: komponen all-targets dibuang dari NativeObject.cmake; 92 simbol
LLVMInitialize* non-X86 yang dituntut driver LLD SDK 23.1.3 dipenuhi
stub kosong compiler/claw_backend/linker/target_stubs.cpp yang masuk link final
unconditionally, plus --gc-sections untuk claw. Non-X86 tetap tidak
terdaftar; object arsitektur lain ditolak LLD bersih (tes API AArch64).

Fase 2: tahap (c) Bagian 2 dilaksanakan untuk jalur LLVM. Ke-48 simbol
claw.runtime.* (print/println 34, string 3, anchor 2, arena 4, str
search/eq 4, defect division_by_zero 1) didefinisikan sebagai LLVM IR
oleh compiler/claw_native/src/runtime_*.cpp dan memanggil libc saja
(malloc/free/memcpy/memcmp/fwrite/fputc/fputs/fprintf/fflush/abort,
stdout/stderr). Libc adalah pustaka platform, bukan C runtime Cat.
Manifest versi native-runtime-ir-1, target mismatch ditolak keras.
llvm-direct-lld mengemit runtime object dari IR lalu LLD in-process;
llvm-direct/llvm-object memakai object IR yang sama sebagai input link
clang legacy. Tidak ada compile C saat build Claw, tidak ada embed
object hasil compile C, tidak ada locate native_runtime.c di jalur
LLVM. Jalur default clang (claw tanpa LLVM) tetap legacy memakai
native_runtime.c sampai keputusan default/merge penulis; klaim pensiun
C runtime dibatasi jalur LLVM dan dinyatakan begitu. Hardening
disengaja vs C lama hanya pada input tidak valid: slice negatif/null
pada str.eq tidak mencapai memcmp, overflow arena_alloc fatal bersih.
Default switch tidak dilakukan di irisan ini; rekomendasi dilaporkan
dengan angka REJECTED tersisa untuk keputusan desain teratifikasi.

## 12. Addendum tutup REJECTED murah — 13 Des 2026

Atas keputusan desain teratifikasi 13 Des 15:35 WIB, lima fixture REJECTED murah
ditutup; Arena/view shape/ref[s] tetap ditolak menunggu desain the author.

Duplicate binding: akar di sema, bukan admission. backendBindingKey
hanya diberikan bila binding men-shadow nama yang sedang terlihat,
sehingga nama sama di cabang disjoint sama-sama beridentitas nama dan
bertabrakan di konsumen MIR/LIR. Sekarang setiap binding lokal yang
mencapai backend menerima identitas unik $local.binding.N.

Literal float eksponen: 0e9999_Float64 salah diklasifikasi direct
sebagai teks integer (alfanumerik) sehingga tidak pernah mencapai
parser float. Semantik PRD: nol dengan eksponen berapa pun diterima,
overflow nonzero dan nonzero yang membulat ke nol ditolak sema.
Klasifikasi direct kini mengandalkan isValidFloatLiteralText yang
memang menuntut fraksi atau eksponen.

Ref skalar: object ref Int32 dan keluarga skalar (Bool/Char/integer/
float) admitted persis emitter teks, nilai skalar disimpan by-value
di alloca tipe inner tanpa drop. Borrowed agregat tetap ditolak:
identitas dan mutasinya bukan salinan by-value.

## 13. Addendum view shape + ref[s] — 13 Des 2026

Atas keputusan desain teratifikasi 13 Des 16:18 WIB, view shape dan ref[s] admitted
sebagai kesatuan; Arena tetap ditolak (self-reference ditunda penulis).

ABI dibuktikan emitter teks/LIR, bukan ditebak: ref[s] Str adalah slice
{ptr, i64} by value identik Str; ref[s] skalar adalah nilai skalar
by value; ref[s] shape adalah salinan struct by value untuk objek
lokal, ptr untuk parameter borrow, struct by value untuk return.
View shape adalah named struct berisi tipe inner field-nya (slice,
skalar, atau shape yang dipinjam); parameter/return indirect untuk
view besar dan direct untuk view kecil, persis passKind LIR. Layout
LIR mencatat slot 8 byte untuk field ref[s] non-Str, tetapi struct
LLVM emitter adalah kebenaran ABI, jadi admission memakai layout
field hasil resolusi untuk view shape. Nama scope (s/actual/borrow)
dikanonikalisasi di admission karena scope adalah fakta checker
(PRD Bagian 9), bukan fakta ABI; ref mut[s] tetap ditolak parser dan
borrowed field normal shape tetap ditolak sema.

Bug bersama emitter ditemukan fixture tepi: typeHasOwnedDrop dan
emitOwnedDropAtAddress menganggap argumen scope view shape sebagai
type argument, sehingga view ber-field owned (String) tidak masuk
tracking uninitialized aggregate (konstruksi men-drop memori belum
init, segfault jalur teks) dan drop-nya bocor. Diperbaiki di sumber
bersama dengan fixture regresi revise_view_refs_edge. Drop view hanya
men-drop field owned; borrow tidak pernah di-drop.

## 14. Addendum Arena heap polos — 14 Des 2026

Atas keputusan desain teratifikasi 14 Des 05:40 WIB (rekomendasi terbaik audit Arena
13 Des): Arena profil heap-tumbuh historis diratifikasi sebagai irisan
admission pertama, dinyatakan eksperimental. Fixed-pool v1.6
(buffer pemakai, `ref[a]`, pool penuh `Maybe`) dan self-reference
(`Maybe[ref Node]`) tetap keputusan terpisah penulis, tidak dikerjakan;
fixture negatif membuktikan keduanya tetap ditolak.

Kontrak terkunci: `Arena.new()` tanpa argumen; `alloc(ref Arena,
payload polos) -> ref T` langsung read-only; `reset(ref mut Arena)`
leksikal seperti checker hari ini; gagal alloc abort. Payload polos =
scalar/Char/Bool/float dan shape/tuple/choice/array berisi polos
rekursif; String/Str/Anchor/Arena/Vec/Set/Map/Queue/ref/view/Span/
Range/Unit/generik tak teresolusi ditolak sema karena reset/free tidak
pernah men-drop isi. Receiver alloc/reset harus place (binding/field),
temporary ditolak; membuang Arena sebagai statement ditolak.

Dua lubang emitter audit diputuskan dari probe: alloc literal skalar
adalah permukaan sah, diperbaiki di sema (literal integer -> Int32
dengan cek range, float -> Float64, persis Anchor.new). Reset sebagai
nilai bukan permukaan sah: binding Unit tidak didukung backend mana
pun (emitter teks alloca void, admission menolak object Unit), jadi
`Arena.reset(...)` sebagai nilai ditolak sema diagnostik; celah umum
binding Unit fungsi user dicatat, bukan diperbaiki diam-diam di irisan
ini.

Admission direct: tipe Arena handle ptr 8 byte owned-drop, builtin
Arena.new/alloc/reset persis ABI emitter teks dan runtime IR
(`claw.runtime.arena.new/alloc(ptr,i64,i64)/reset/free`, size/align
payload, alamat stabil saat grow). Admission memverifikasi ulang
payload polos dari LIR. Drop Arena rekursif lewat shape/tuple/choice
di kedua emitter; sebelumnya field Arena bocor di jalur teks karena
typeHasOwnedDrop tidak mengenal Arena. Pick/try atas ref choice dan
object/scan ref Array diadmit karena fixture alloc membuktikannya;
parameter/return ref Array tetap ditolak. Label G2 naik hanya untuk
irisan heap polos terbukti ini (G2-ARENA-HEAP-PLAIN).
