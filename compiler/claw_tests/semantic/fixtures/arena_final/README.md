# Fixture Arena final (`Arena[T]` / `Id[T]`)

Kontrak: [`spec/memory_model/arena.md`](../../../../../spec/memory_model/arena.md);
keputusan: PRD bagian 21. Fixture di folder ini terdaftar di `compiler/claw_tests/semantic/run_frontend_tests.sh`
sebagai check positif/negatif frontend Arena final; fixture negatif wajib
cocok pada isi diagnostiknya, bukan sekadar gagal. Output runtime di bawah
adalah ekspektasi backend. Diagnostik dan pesan panic berbahasa Inggris.

Kontrak yang dibuktikan fixture ini: `alloc` (receiver `ref mut`, abort saat
OOM) → `Id[T]`; `try_alloc` → `Maybe[Id[T]]`; `get` → `ref T` dan
`get_mut` → `ref mut T` langsung, **bukan** `Maybe`; `try_get` →
`Result[ref T, ArenaError]` dan `try_get_mut` →
`Result[ref mut T, ArenaError]` yang tidak pernah panic (`Fail(ArenaError)`
untuk id basi/arena lain, cek generasi+tag semua profil); sebab kegagalan
didiskriminasi dengan `pick` atas `ArenaError` (`StaleId`/`ForeignId`/
`OutOfBounds`, exhaustive; `OutOfBounds` tidak terjangkau permukaan aman);
`reset` (receiver
`ref mut`) men-drop payload owned urutan terbalik, termasuk payload
rekursif `Arena[Node]` tepat sekali per tingkat (payload `Anchor` bersarang tetap ditolak bernama di sema);
`Id[T]` disimpan di `Array[Id[T], N]`/`Vec[Id[T]]`/`Span[Id[T]]`;
payload self-referential
lewat `Id[T]`; `Id` basi/arena lain adalah bug logika — debug panic
generasi+tag, release bounds check saja, tidak pernah `None`, tidak pernah
memory-unsafe. `Pool[T, N]` (revisi 19 Des 2026) API identik termasuk
`try_get_mut`, kapasitas compile-time positif, penuh = OOM, tanpa
`free` per slot; irisan ini frontend saja
(parser/sema/HIR/MIR/LIR), lowering inline ditolak bernama di
admission.

## Positif (wajib lolos `claw check`, output persis bila dijalankan)

| Fixture | Irisan | Membuktikan | Output |
| --- | --- | --- | --- |
| `revise_arena_final_basic.cat` | S1 | `alloc` → `Id[T]`, `get` → `ref T` langsung, `len`, `Id` `==`/`!=` | `2`, `100`, `200`, `different` |
| `revise_arena_final_graph.cat` | S1 | Self-reference `Maybe[Id[Node]]`, siklus lewat `get_mut` langsung, traversal `Id` | `1`, `2` |
| `revise_arena_final_try_alloc.cat` | S1 | `try_alloc` → `Some(id)`, lalu `get` langsung | `42`, `1` |
| `revise_arena_final_reset_stale.cat` | S1 | `reset` → `len` 0, slot terisi ulang, `Id` lama `!=` `Id` baru (generasi beda) | `0`, `2`, `different` |
| `revise_arena_final_wrong_arena.cat` | S1 | Tiap arena membaca `Id`-nya sendiri, `Id` antar arena `!=` | `7`, `9`, `different` |
| `revise_arena_final_owned_payload.cat` | S2 | Payload `String` owned, drop saat `reset`, alokasi ulang dibaca langsung | `3`, `0`, `4` |
| `revise_arena_final_try_get.cat` | S1 | `try_get` Ok, `try_get_mut` mutasi, id basi sesudah `reset` → `Fail(ArenaError)` | `10`, `11`, `stale`, `0` |
| `revise_arena_final_try_get_foreign.cat` | S1 | `try_get` id arena lain → `Fail(ArenaError)`, id sendiri Ok | `foreign`, `9` |
| `revise_arena_final_error_cases.cat` | S1 | `pick` atas `ArenaError` + pola `Fail(StaleId)`/`Fail(ForeignId)`, nilai diteruskan ke fungsi, `try_get_mut` foreign | `10`, `2`, `foreign-mut`, `stale`, `1`, `30` |
| `revise_arena_final_recursive_drop.cat` | S2 | Payload `Node { String, Arena[Node] }` bersarang 3 tingkat, `reset` lalu alokasi ulang; sanitizer native membuktikan tepat-sekali | `grandchild`, `first`, `second`, `parent`, `sibling`, `2`, `0`, `fresh` |
| `revise_arena_final_id_collections.cat` | S1 | `Array[Id[Node], 2]`/`Vec[Id[Node]]`/`Span[Id[Node]]`: literal (teranotasi+terinferensi), index baca/tulis, `scan` (+berindeks), `span()`, field `shape`, move ke fungsi, `vec[]` kosong | `10`, `30`, `same`, `0`, `10`, `1`, `30`, `40`, `30`, `3`, `30`, `30`, `30`, `20`, `30`, `3`, `20`, `30`, `20`, `30`, `0`, `true`, `2`, `30`, `30`, `10` |

## Runtime debug-panic (lolos `claw check`; panic hanya di debug)

Fixture ini memakai `Id` tidak sah dengan sengaja. Ia bukan penolakan
compile dan bukan `None`: debug wajib panic dengan pesan Inggris di bawah,
release hanya bounds check (slot dalam batas membaca payload yang kini di
slot itu — hasil logika salah yang tidak boleh diandalkan, jadi output
release tidak diasertakan).

| Fixture | Irisan | Panic debug yang dituju |
| --- | --- | --- |
| `revise_arena_final_stale_debug_panic.cat` | S1 | `panic: arena id is invalid for this arena: it is stale (issued before the last \`reset()\`), belongs to a different arena, or is out of bounds; use \`try_get\` or \`try_get_mut\` to handle an invalid id` (pesan gabungan yang sama dicetak bounds check release) |
| `revise_arena_final_foreign_debug_panic.cat` | S1 | `panic: arena id belongs to a different arena` |

## Negatif (wajib ditolak, isi diagnostik setara, Inggris)

| Fixture | Penolakan yang dituju |
| --- | --- |
| `revise_bad_arena_final_untyped.cat` | ``error: `Arena` needs a payload type, for example `Arena[Node]` `` |
| `revise_bad_arena_final_alloc_type.cat` | ``error: `alloc` needs `Node`, but got `Int32` `` |
| `revise_bad_arena_final_get_type.cat` | ``error: this arena's `get` needs `Id[Node]`, but got `Id[Edge]` `` |
| `revise_bad_arena_final_borrowed_payload.cat` | ``error: arena payloads must be owned and cannot borrow (`Str`); use `String` for owned text or `Id[...]` to link payloads`` |
| `revise_bad_arena_final_id_construct.cat` | ``error: `Id[Node]` cannot be constructed directly; handles only come from `arena.alloc(...)` or `arena.try_alloc(...)` `` |
| `revise_bad_arena_final_reset_borrowed.cat` | ``error: `arena` is changed by `reset()` while the borrow from `get` is still in use``, plus the right way |
| `revise_bad_arena_final_discard_try_alloc.cat` | ``error: the `Maybe` from `try_alloc` must be used; handle `None` for allocation failure`` |
| `revise_bad_arena_final_immutable_alloc.cat` | ``error: `alloc` needs a mutable arena (`var` or `ref mut`), not `val` `` |
| `revise_bad_arena_final_discard_try_get.cat` | ``error: the `Result` from `try_get` must be used; handle `Fail(ArenaError)` `` |
| `revise_bad_arena_final_try_get_borrowed.cat` | Borrow checker: `reset` selagi borrow Ok `try_get` hidup |
| `revise_bad_arena_final_try_get_mut_borrowed.cat` | Borrow checker: `alloc` selagi hasil `try_get_mut` hidup |
| `revise_bad_arena_final_get_mut_borrowed.cat` | Borrow checker: `get_mut` selagi borrow `get` hidup |
| `revise_bad_arena_final_alloc_borrowed.cat` | Borrow checker: `alloc` selagi borrow `get` hidup |
| `revise_bad_arena_final_unknown_constructor.cat` | ``error: `Arena[Node]` has no constructor `Arena[Node].frobnicate(...)` `` + hint `Arena[T].new()` |
| `revise_bad_arena_final_unknown_method.cat` | ``error[CAT0103]: Type 'Arena' does not provide method 'frobnicate'`` (method tak dikenal generik) |
| `revise_pool_basic.cat` / `revise_pool_field_param.cat` | Positif Pool end-to-end: frontend (check/HIR/MIR/LIR) dan lowering native inline backend default; output exact dipin runner native |
| `revise_bad_pool_zero_capacity.cat` | ``error: Pool capacity must be a positive integer literal`` |
| `revise_bad_pool_missing_capacity.cat` | ``error: `Pool` needs a payload type and a compile-time capacity`` |
| `revise_bad_pool_borrowed_payload.cat` | ``error: arena payloads must be owned and cannot borrow`` |
| `revise_bad_pool_alloc_borrowed.cat` | Borrow checker: `alloc` selagi borrow `get` hidup |
| `revise_bad_pool_immutable_alloc.cat` | ``error: `alloc` needs a mutable pool (`var` or `ref mut`), not `val` `` |
| `revise_bad_pool_free.cat` | ``error[CAT0103]: Type 'Pool' does not provide method 'free'`` |
| `revise_bad_pool_layout_cycle.cat` | ``error: Owned type layout cycle requires indirection`` (slot inline) |
| `revise_bad_arena_final_id_order.cat` | ``error: `Id[Node]` handles support `==` and `!=` only`` |
| `revise_bad_arena_final_index.cat` | ``error: indexing `arena[id]` is not supported; read the payload with `arena.get(id)` `` |
| `revise_bad_arena_final_id_name.cat` | ``error: 'Id' is a built-in type name and cannot be redeclared`` |
| `revise_bad_arena_final_error_non_exhaustive.cat` | ``error: Non-exhaustive pick for choice type 'ArenaError'. Missing case: `OutOfBounds` `` |
| `revise_bad_arena_final_error_unknown_case.cat` | ``error: Unknown choice variant 'Stale' for type 'ArenaError'`` |
| `revise_bad_arena_final_error_redeclare.cat` | ``error: 'ArenaError' is a built-in type name and cannot be redeclared`` |
| `revise_bad_arena_final_id_vec_mismatch.cat` | ``error: Vec literal elements must have one matching element type; expected Id[Node], got Id[Edge]`` |

Tidak ada diagnostik di atas yang boleh menyebut lifetime
(`spec/ownership/`). Fixture heap lama (`revise_arena.cat`,
`revise_arena_heap.cat`, `arena_rejected/`) adalah permukaan lama yang
dihapus; pendaftaran check-nya di runner frontend digantikan fixture ini,
dan file codegen-nya menunggu pembaruan backend.
