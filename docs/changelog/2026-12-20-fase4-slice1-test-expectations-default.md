# Fase 4 slice 1 — ekspektasi tes ke backend default — 20 Des 2026

Paket Fase 4 (pensiun emitter teks) diratifikasi desain 20 Des 2026.
Slice 1 adalah langkah pertamanya yang tanpa keputusan baru: migrasi
ekspektasi tes ke backend default, membuka jalan slice 2–3 tanpa
menghilangkan oracle probe/sweep.

## Yang berubah

- Tes yang dulu mem-pin token transisi `llvm-direct`
  (`compiler/claw_tests/codegen/native/run_llvm_direct_tests.py`) kini build
  kandidatnya **tanpa flag** `--native-backend`, jadi yang diuji
  persis backend produk default `llvm-direct-lld` seperti yang
  didapat pemakai. Ekspektasi stdout/admission/defect tidak berubah;
  `llvm-object` tetap referensi eksplisit di suite itu.
- Direct sweep (`compiler/claw_tests/codegen/native/run_direct_sweep.py`) kini
  membandingkan **default tanpa flag vs referensi `llvm-object`**
  (sebelumnya `llvm-direct` vs `llvm-object`): mismatch wajib tetap
  0 dan penolakan admission default tetap tidak diizinkan.
- Dokumentasi hidup diselaraskan: STATUS (baris Native tools +
  bagian Fase 4), TESTING, inventaris sintaks frontend (butir 16),
  FEATURE-STATUS (catatan Fase 4 slice 1), AGENTS, CLI, dan
  penutupan `native-llvm-migration`.

## Paket Fase 4 yang diratifikasi (belum dikerjakan di irisan ini)

- Slice 2: pensiun token `llvm-direct` — penolakan berkode tutor
  menunjuk default, pola `error[CAT0302]`, tanpa jeda deprekasi.
- Slice 3: pensiun `llvm-object` + ekor link `clang` eksternal,
  hanya sesudah probe divergensi tetap hijau di slice 1–2.
- Slice 4: `claw llvm` dipertahankan tetapi di atas builder direct
  (inspeksi menampilkan persis yang dibangun default; bentuk staged
  yang admission tolak ikut ditolak dengan diagnostik yang sama),
  lalu emitter teks dihapus dan alias `emit-llvm` ikut pensiun.
  Varian frontend-only kehilangan `claw llvm` pada slice itu;
  `check`/`fmt`/`doc` tetap jalan.

## Batas jujur

- Slice 1 tidak mengubah permukaan pemakai sama sekali: token
  `llvm-direct` dan `llvm-object` masih bekerja, emitter teks masih
  ada, `claw llvm`/`emit-llvm` masih menginspeksi lewat emitter teks
  (termasuk bentuk staged yang admission default tolak), dan varian
  tanpa LLVM masih punya inspeksi IR. Jangan baca irisan ini sebagai
  pensiun token atau penghapusan emitter.
- Klaim tanpa-`clang` tetap hanya milik backend default; jalur
  transisi masih me-link lewat `clang` eksternal sampai slice 3.
- Label G2 **tidak naik** dan hitungan tidak berubah:
  74 `[diterima compiler]` / 297 `[diputuskan]` / 124 `[diusulkan]`,
  495 ID. Tidak ada atom G2 baru untuk slice 1; bukti atom sempit
  yang bersandar pada direct sweep kini bersandar pada kandidat
  default tanpa flag lawan referensi `llvm-object`, tetap bukan
  bukti backend menyeluruh.
- Vonis kesiapan lowering produksi tidak berubah: belum siap
  sempurna. Fase 4 menghilangkan jalur legacy terakhir, bukan
  menyatakan lowering selesai.
- Indeks `docs/changelog/README.md` tidak digenerate ulang di irisan ini.
