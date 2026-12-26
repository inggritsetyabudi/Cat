# LLVM batch integrasi 28: MergeFunctions + full RELRO aktif, kandidat lain terukur tidak menang — 25 Des 2026

Pengukuran kandidat optimasi berikutnya sesudah whole-program +
internalize + globaldce + O2 + gc-sections (basis `01a75566`),
switch eksperimen sementara env di atas enam program
representatif (hello, loop 20 jt, Vec 200 rb × 200, string/Show
f-string 2 jt, 24 closure thunk identik, rekursi ekor), CPU-time
ter-interleave median 3× compile/5× run, output semua varian
exact. Detail + tabel di `compiler/claw_backend/optimization/README.md`.

Aktif dua: `MergeFunctionsPass` sesudah O2 whole-program release
(closure identik 13.928 → 11.176 B, −19,8%, 24 thunk tetap di
alamat berbeda jadi identitas function-pointer terjaga;
hello/loop/Vec/string byte-identik) dan full RELRO `-z now`
menemani `-z relro` debug+release (+16 B, startup sama,
`BIND_NOW` terbukti; simbol foreign tak dikenal sudah ditolak
LLD saat link, jadi tidak ada semantik lazy-binding yang
hilang).

Tidak diaktifkan dengan angka tercatat: hot-cold splitting
(ukuran +80…+384 B), CodeGenOpt `Aggressive` (byte-identik),
`--icf=safe` (byte-identik), `--icf=all` (−21,1% closure tetapi
mengubah identitas function-pointer; MergeFunctions mengambil
hampir semuanya dengan aman), `GuaranteedTailCallOpt` (tanpa
menang, string +16 B), tuning loop-vectorize/SLP (mematikan
salah satu byte-identik 4/4 — vectorizer belum menghasilkan
apa-apa di bentuk program ini), omit frame pointer (sudah
terjadi, memaksa `none` byte-identik), stack protector
`sspstrong` (+304…+328 B, keputusan permukaan keamanan yang masih terbuka),
function sections debug (executable sama; +gc menghancurkan
kontrak simbol debug 91 → 2), parallel codegen/ThinLTO cache
(satu modul, compile CPU 28–45 ms). JIT/PGO/target CPU tetap
permukaan keputusan desain teratifikasi. Versi tetap 0.3.0 development build.
