# Batch integrasi 30: empat irisan di atas batch integrasi 29 — 26 Des 2026

Union empat irisan di atas tree batch integrasi 29 (main `4c557362`
merge PR #135, tree `9fb584e5` identik basis slice lokal
`3d1db962`). Saat catatan ditulis belum di-push/PR/merge; menunggu persetujuan maintainer.

- Pool/Arena carrier payload Maybe/choice/Map: pick langsung
  `try_get_mut`/`Map.get` sah, tutor assignment jujur, dan
  double-free write-through carrier owned sesudah `reset()`
  ditutup `CAT0202` (liveness write-through = use carrier).
- CLI keputusan desain teratifikasi 26 Des 2026: output eksplisit boleh
  menimpa file biasa yang ditunjuk user, tidak pernah
  source/input; symlink root eksplisit init/fmt sah ke target
  asli dan dinyatakan di help. Guard implisit anti header ELF
  palsu (marker `.claw.artifact` + bukti legacy), staging
  `O_EXCL` + publish atomik anti-TOCTOU, `TERM` kosong polos,
  `claw llvm --release` input hilang `CAT0003`, sanitizer
  atas IR gabungan `--release` exact.
- Closure/paritas: move-capture carrier `Str`/`ref` native,
  escape frame carrier parameter ditolak `CAT0202` (UAF
  tertutup), last-use loop carrier, tangkapan mutasi bersarang
  native, field-disjoint provenance, reinisialisasi pick
  `Maybe[Wrap[Pool]]` sah dibaca lagi.
- Perf/generik: check Wrap bersarang polinomial (kedalaman 32
  ~0,01 dtk, sebelumnya eksponensial), identitas generik
  `Str` exact.

Audit adversarial i30 (80 probe bahasa, 45 CLI, 8 guard ELF):
temuan P2 Wrap eksponensial + generik `Str` dan P3 ELF
palsu/`TERM` tertutup irisan di atas. Id Pool/Arena release
bounds-only adalah kontrak teratifikasi, bukan bug.
`Map.get_mut` tidak ditambah: permukaan baru menunggu
keputusan desain teratifikasi.
