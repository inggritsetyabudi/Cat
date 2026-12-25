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
meloloskan; pemakaian lain adalah escape. Pelacakan nilai
turunan flow-sensitive per literal (25 Des 2026): may-set di
atas CFG, digenerate di instruksi kreasi (atau entry untuk
ringkasan parameter), dipropagasi lewat initializer binding dan
store slot lokal, dan di-kill saat slot direbind ke nilai yang
bukan turunan. Dua literal yang berbagi satu slot berurutan —
literal pinjam yang hanya dipanggil dan literal `move` yang
disimpan, urutan mana pun — tidak saling meracuni atau saling
meloloskan; merge cabang mengunion may-set (satu cabang yang
mempertahankan literal pinjam membuktikan escape di store
merge, dua cabang rebind ke `move` bersih), back-edge loop
membawanya ke iterasi berikutnya, alias yang diambil sebelum
rebind mempertahankan identitasnya sendiri, dan blok yang tidak
terjangkau jalur CFG tidak dinilai. Sema menstamp provenance
per-literal yang sama sebagai kategori Fn slot (View/Owned/
Plain, di-join di merge), jadi push/index-assign/return langsung
atas nilai hasil rebind adalah CAT0114 persis saat slot mungkin
memegang literal pinjam, dan bukti LIR admission melacak flow
yang sama (input phi dinilai per edge predecessor). Berjalan di gerbang MIR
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
bound yang tidak menyebut satu implementasi (receiver masih
abstrak di fallback substitusi identitas, ambigu lintas modul,
tanpa kandidat, atau receiver bukan instansiasi pola `self`
kandidat tunggal) dinilai terhadap setiap implementasi yang
mungkin terpilih: escape terbukti hanya bila semuanya menyimpan,
dan satu kandidat call-only membuat ringkasan optimistis karena
instansiasi bisa memilih yang itu. Kreasi di dalam kandidat
summary-only tidak dilaporkan kecuali call terjangkau benar-benar
memilihnya. Penemuan instansiasi generik dibatasi lebar jauh di
atas program yang bisa dielaborasi (8192; escape terbukti tidak
boleh terlolos hanya karena ratusan instansiasi mendahului yang
berbahaya — terprobe di cap lama 256) dan kedalaman substitusi
64, supaya rekursi polimorfik `poly[T]` -> `poly[Vec[T]]` tidak
mengembang tanpa batas; forwarding melewati batas mana pun
optimistis dan monomorphization menolak program itu bernama di
build (cap-nya sendiri 128 instansiasi berbeda). Fixpoint
parameter berbentuk worklist, jadi rantai forwarding sepanjang
apa pun berbiaya satu evaluasi ulang per flip, bukan rescan per
hop.
Panggilan yang callee-nya tidak teresolusi di dalam program
(builtin/foreign/print) adalah escape bagi argumen turunan, sama
seperti admission.
