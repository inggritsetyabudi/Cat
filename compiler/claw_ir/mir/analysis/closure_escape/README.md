# compiler/claw_ir/mir/analysis/closure_escape

Ringkasan param-escape closure pinjam di atas program MIR utuh
(`mir_closure_escape.{h,cpp}`, 24 Des 2026): tipe `fn(A) -> R`
tidak membedakan tangkapan pinjam/milik, jadi apakah closure
tangkap-pinjam yang diteruskan ke parameter lolos dari owner-nya
bergantung pada pemakaian parameter itu di callee. Analisis ini
menghitung ringkasan per parameter sebagai fixpoint atas semua
fungsi program — fungsi bebas, method (receiver adalah parameter
0), template generik (parameter tipe bisa terinstansiasi tipe
closure, jadi semua parameter diringkas), dan fungsi `share`
lintas modul yang teresolusi lewat simbol callee berkualifikasi
modul — lalu melaporkan setiap kreasi `Closure.create`
bertangkapan yang nilai turunannya lolos di pembuatnya.

Klasifikasi pemakaian meniru bukti escape admission native
(`admission_closure.cpp`) instruksi demi instruksi: nilai turunan
boleh dipanggil, di-drop/discard, disimpan ke slot lokal, atau
diteruskan ke parameter yang terbukti tidak meloloskan; pemakaian
lain adalah escape. Berjalan di gerbang MIR yang sama untuk
`claw check` dan build, temuan definite-nya menjadi diagnostik
`CAT0202` yang sama dengan admission, sehingga escape lewat
parameter/method/generik/`share` kini ditolak `check`, bukan
hanya build. Admission tetap backstop-nya, termasuk bukti
closure tidak dipanggil sesudah owner tangkapan drop —
reachability yang tidak direstatement ringkasan ini.

Batas jujur: kreasi di dalam template generik hanya dilaporkan
bila template terinstansiasi dari kode terjangkau (meniru
monomorphization membuang template tak terinstansiasi sebelum
admission) dan badan closure ter-outline hanya terjangkau lewat
pembuatnya; fungsi biasa adalah root dipanggil atau tidak,
seperti admission memvalidasi setiap fungsi yang diterima.
Panggilan yang callee-nya tidak teresolusi di dalam program
(builtin/foreign/print) adalah escape bagi argumen turunan,
sama seperti admission; dispatch kontrak lewat bound generik
yang implementasinya tidak bernama di call site tidak
diloloskan maupun ditolak di sini — admission sesudah
monomorphization yang memutuskan, agar program sah yang
implementasi konkretnya hanya memanggil tidak tertolak palsu.
