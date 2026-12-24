# compiler/claw_ir/mir/analysis/closure_escape

Ringkasan param-escape closure pinjam di atas program MIR utuh
(`mir_closure_escape.{h,cpp}`, 24 Des 2026): tipe `fn(A) -> R`
tidak membedakan tangkapan pinjam/milik, jadi apakah closure
tangkap-pinjam yang diteruskan ke parameter lolos dari owner-nya
bergantung pada pemakaian parameter itu di callee. Analisis ini
menghitung ringkasan per parameter **per instansiasi** sebagai
fixpoint atas instansiasi yang terjangkau — fungsi bebas, method
(receiver adalah parameter 0), template generik pada argumen tipe
yang diberikan call site terjangkau (parameter tipe bisa
terinstansiasi tipe closure, jadi semua parameter diringkas),
method generic-impl pada substitusi yang di-unify receiver-nya,
badan closure ter-outline di bawah substitusi pembuatnya, dan
fungsi `share` lintas modul yang teresolusi lewat simbol callee
berkualifikasi modul — lalu melaporkan setiap kreasi
`Closure.create` bertangkapan yang nilai turunannya lolos di
instansiasi pembuatnya mana pun (satu temuan per situs kreasi).

Sensitif-instansiasi adalah yang menutup dispatch bound-contract:
`run_bound[T](v: ref mut T, f) with T: Runner { return v.run(f) }`
tidak menyebut implementasi di badan template, tetapi instansiasi
`run_bound[Stash]` memilih implementasi penyimpan dan
`run_bound[Caller]` yang hanya memanggil, dalam program yang
sama. Dispatch bound yang belum teresolusi (`Generic.method`
tanpa callee) diresolusi per instansiasi dengan resolusi receiver
monomorphization sendiri — kandidat method dari base tail
receiver + member + identitas kontrak + arity, simbol
berkualifikasi modul persis lebih dulu, kandidat tunggal selain itu, substitusi
generic-impl di-unify dari pola `self` — jadi ringkasan menilai
implementasi yang sama dengan yang akan diinstansiasi
monomorphization, termasuk lintas modul/`share`, generik
bersarang, kontrak generik, dan kreasi di dalam template.
Identitas kontrak adalah modul pendefinisinya
(`src.lib::Runner`) yang dibawa MIR/LIR dari sema, bukan ejaan
di modul pemakai: alias impor (`Runner as Handler`) di sisi
bound maupun implementasi adalah kontrak yang sama, dan
kontrak berejaan sama dari modul lain adalah kontrak berbeda.

Klasifikasi pemakaian meniru bukti escape admission native
(`admission_closure.cpp`) instruksi demi instruksi: nilai turunan
boleh dipanggil, di-drop/discard, disimpan ke slot lokal, atau
diteruskan ke parameter instansiasi yang terbukti tidak
meloloskan; pemakaian lain adalah escape. Berjalan di gerbang MIR
yang sama untuk `claw check` dan build, temuan definite-nya
menjadi diagnostik `CAT0202` yang sama dengan admission,
sehingga escape lewat parameter/method/generik/`share`/dispatch
bound kini ditolak `check`, bukan hanya build. Admission tetap
backstop-nya, termasuk bukti closure tidak dipanggil sesudah
owner tangkapan drop — reachability yang tidak direstatement
ringkasan ini.

Batas jujur: instansiasi hanya ditemukan dari kode terjangkau
(fungsi biasa adalah root dipanggil atau tidak, seperti admission
memvalidasi setiap fungsi yang diterima; template/method
generic-impl/implementasi bound/badan ter-outline hanya lewat
call terjangkau yang menginstansiasinya, meniru monomorphization
membuang yang tak terinstansiasi sebelum admission). Dispatch
bound yang receiver-nya masih abstrak (call site generik tanpa
argumen tipe ter-stamp, fallback substitusi identitas), yang
tidak ada kandidat implementasinya, yang ambigu lintas modul,
atau yang receiver-nya bukan instansiasi pola `self` impl tetap
optimistis di sini: monomorphization/admission menolak bentuk
itu bernama di build, jadi ringkasan tidak mengklaim `CAT0202`
yang tidak bisa dibuktikannya dan tidak false-reject instansiasi
sah. Penemuan instansiasi generik dibatasi 256 (monomorphization
membatasi 128 instansiasi dan menolak bernama di build);
melewati batas itu forwarding optimistis dengan alasan yang sama.
Panggilan yang callee-nya tidak teresolusi di dalam program
(builtin/foreign/print) adalah escape bagi argumen turunan, sama
seperti admission.
