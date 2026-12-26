# Rekonsiliasi `Unit` di Set/Map/Queue: perilaku dipin, konflik dicatat — 24 Des 2026

Irisan dokumentasi di atas main `6faad5f` (PR #126). Tidak ada
perubahan semantik/compiler: yang dikerjakan memprobe perilaku
aktual posisi `Unit` di `Set`/`Map`/`Queue`, meminnya dengan
fixture, menyamakan teks dokumen yang jelas basi, dan menandai
larangan normatif yang bertentangan perilaku sebagai
**[conflict]** — bukan menghapusnya diam-diam.

## Perilaku aktual vs teks keputusan 24 Des 2026

| Posisi | Teks keputusan | Perilaku aktual |
|---|---|---|
| `Queue[Unit]` | `Unit` staged | check + native exact debug+release: `default`/`push`/`try_push`/`pop`/`scan`/`len`/`is_empty`, pertumbuhan 203 elemen, generik `Queue[T]` pada `T = Unit`, `ref mut` parameter, return by value |
| value `Map[K, Unit]` | `Unit` staged | check + native exact: literal (termasuk kunci duplikat), `get`/`contains`/`insert` (lama `Some`, baru `None`)/`remove`/`scan entry`/`default` |
| `Set[Unit]` | elemen `Unit` ditolak bernama (§22 butir 5) | ditolak di check, tetapi alasannya gerbang `Hash`/`Equal`: `Unit` tidak mengimplementasikan keduanya; tidak ada penolakan staged khusus `Unit` |
| kunci `Map[Unit, V]` | `Unit` staged | sama: ditolak gerbang `Hash`/`Equal` di check |
| shape berfield `Unit` sebagai kunci | tidak disebut | `@derive(Hash, Equal)` ditolak per field (`Unit` tanpa kedua kontrak, termasuk shape yang field-nya hanya `Unit`); sah lewat `implements ... with Hash`/`Equal` manual — dedupe + `contains` + `Map.get` jalan native |
| bound `T: Hash` pada `Unit`, `u.hash()`/`u.equal(...)` | tidak disebut | ditolak di check (tidak ada `Hash`/`Equal` builtin untuk `Unit`) |
| bersarang/drop | tidak disebut | `Holder { q: Queue[Unit], m: Map[Int32, Unit] }`, `Queue[Queue[Unit]]`, `Map[Int32, Queue[Unit]]`, `Vec[Queue[Unit]]` check + native, drop bersih |
| `Show` | `Set`/`Map`/`Queue` Show staged bernama | `Queue[Unit].show()` lolos check, ditolak bernama di admission build (staged); `Unit.default()` dan `Unit.show()` (`()`) jalan native, tetapi interpolasi f-string `Unit` ditolak di check |
| literal `queue[()]` | literal Queue staged | tetap ditolak bernama seperti literal Queue lain |

Sebab mekanisnya: elemen non-kunci memakai slot dummy satu
byte yang sama dengan `Vec[Unit]`/`Array[Unit, N]` (21 Des
2026), konsisten dengan §22 butir 5 (elemen koleksi tidak
dibatasi) dan butir 12 (`Unit` nilai tersimpan); posisi kunci
tersaring gerbang `Hash`/`Equal` di katalog tipe, dan `Unit`
tidak ada di daftar implementasi builtin kontrak itu.

## Konflik yang tersisa (keputusan desain teratifikasi)

Teks staged/ditolak `Unit` di permukaan `Set`/`Map`/`Queue`
(PRD bagian akhir; spec/semantics butir 15) dipertahankan apa
adanya dan ditandai **[conflict]** di kedua tempat, plus
catatan konflik penuh di PRD dan spec/semantics konflik
terbuka 11. Pilihannya: (a) ratifikasi perilaku aktual
(non-kunci bebas, kunci tetap tanpa `Hash`/`Equal`),
(b) tegakkan staged dengan penolakan bernama khusus `Unit`
di `Queue`/value `Map`, atau (c) beri `Unit` `Hash`/`Equal`
builtin sehingga `Set[Unit]`/`Map[Unit, V]` ikut sah.
Fixture di bawah memin perilaku aktual, bukan ratifikasi;
bila Keputusan desain memilih (b)/(c), fixture dan teks berubah bersama
irisannya.

## Teks basi yang disamakan

Deskriptif, bukan normatif: catatan implementasi PRD §22
butir 5/12 dan dua tempat storage `Set`/`Map`/`Queue` "tetap
staged" (sudah native sejak gate integrasi 24 Des 2026;
elemen `Vec[Unit]`/`Span[Unit]`/`Array[Unit, N]` dan lowering
`Unit` tersimpan sudah native sejak 21 Des 2026);
spec/semantics tabel ringkasan butir 5/15, status butir 5/12,
dan konflik terbuka 6 (selesai termasuk implementasinya);
`spec/SPEC.md` paragraf yang bertentangan dengan bagian
Set/Map/Queue-nya sendiri (`Hash`/`Equal` "not yet accepted",
`scan` Set/Map/Queue "rejected by name", `@derive(Hash,
Equal)` staged, elemen `Unit` Array/Vec ditolak, storage
Set/Map ditolak admission); baris STATUS/FEATURE-STATUS
"Unit elements staged"; anotasi baris Set/Map/Queue di
lampiran sintaks (tanpa baris baru, hitungan tetap).

## Fixture

- Native exact debug+release `smq-unit-elements`:
  `compiler/claw_tests/codegen/native/fixtures/revise_smq_unit_elements.cat`
  terdaftar di `run_llvm_direct_tests.py`.
- Negatif frontend `revise_smq_bad_unit_set.cat` dan
  `revise_smq_bad_unit_map_key.cat` terdaftar di
  `run_frontend_tests.sh` dengan substring diagnostik aktual.

## Gate

- Build produk `claw` (LLVM SDK 23.1.3, Release, `TMPDIR` di
  disk): 135/135, 0 warning. VM restart di tengah build
  menghapus ninja/libzstd apt; build dilanjutkan dengan ninja
  `~/workspace/tools/ninja-1.12.1` di worktree yang sama.
- Probe 20 bentuk (dibuat ulang sesudah `/tmp` terhapus
  restart) + manual-implements: check/build/run debug+release
  sesuai tabel di atas, termasuk penolakan `CAT0109`
  `Hash`/`Equal` untuk `Set[Unit]`/kunci `Map[Unit, V]`/bound/
  derive field `Unit`, admission staged `Queue[Unit].show()`,
  dan admission menolak `Queue[Empty]` (zero-size non-`Unit`).
- Doc tests `run_doc_tests.sh`: rc 0 (PRD summary sync,
  feature-status validator + 83 unittest, appendix guard
  191 entri N=121 C=6 R=62 ?=2, diagnostic codes, PRD fences
  4 executable checked). Satu kegagalan awal diperbaiki:
  excerpt `G2-PRD-12-CONTAINER-OWNED` di
  `feature-status-source-index.json` disamakan kalimat PRD baru.
- Frontend `run_frontend_tests.sh`: 1122 counted cases lolos,
  termasuk 2 negatif `Unit` baru dan check fixture native.
- Native relevan exact debug+release (stdout persis, stderr
  kosong): `smq-unit-elements`, `set-map-queue-native`,
  `smq-audit-native`, `smq-cross-module-manual-key`,
  `unit-collections`, `pool-unit-payload`, `unit-value`
  (7 fixture x 2 mode; suite native penuh tidak dijalankan).
