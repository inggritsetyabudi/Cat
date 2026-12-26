# Cleanup presentasi publik: atribusi keputusan dinetralkan — 26 Des 2026

Irisan presentasi sebelum publikasi luas. Tidak ada perubahan
semantik, sintaks, diagnostik, atau perilaku compiler; yang berubah
hanya redaksi atribusi di komentar kode, test, fixture, PRD, README,
spec, ledger, lampiran, dan changelog historis.

## Yang diubah

- Atribusi keputusan personal (nama tengah penulis sebagai penanda
  keputusan bertanggal) diganti redaksi netral yang mempertahankan
  fakta dan tanggalnya: "keputusan desain teratifikasi" /
  "ratified design decision" + tanggal dan/atau rujukan bagian PRD
  yang sudah ada. Keputusan yang masih terbuka tetap dinyatakan
  terbuka, tidak dinaikkan menjadi teratifikasi; pilihan implementasi
  yang belum diratifikasi terpisah tetap dinyatakan begitu.
- Nama peninjau eksternal dan sebutan proses internal (koordinator,
  lane, kode batch integrasi tanpa spasi, nama branch kerja) diganti
  istilah publik: audit/peninjau eksternal independen, maintainer,
  irisan/slice, batch integrasi N / integration batch N.
- Kredit yang sah dipertahankan: copyright LICENSE atas nama lengkap
  Inggrit Setya Budi, URL repositori GitHub, dan nama berkas changelog
  historis (tautan stabil; judul di dalamnya dinetralkan).
- Ditambah pernyataan authorship jujur: C@ adalah proyek
  author-led — desain, keputusan teratifikasi, supervisi, dan review
  akhir oleh penulis; implementasi dan audit dibantu AI di bawah
  supervisi itu, dengan klaim hanya sejauh bukti gate/test/audit
  adversarial/CI. Lihat `CONTRIBUTING.md`
  (#authorship-and-ai-assisted-development), README (#authorship),
  dan `AGENTS.md` (#authorship-and-review). Riwayat git tidak
  ditulis ulang.

## Validasi

Gate irisan ini dicatat di laporan integrasi: build produk LLVM
23.1.3, doc tests (termasuk validator ledger G2, source index,
lampiran sintaks 197 entri 126N/6C/63R/2?), frontend, diagnostik,
dan `git diff --check`.
