# collections

`Vec` (`push`/`try_push`/`pop`), `Array` ukuran tetap, `Span`
sebagai jendela pinjaman (`span`/`try_span`), `replace` untuk
elemen owned, dan `Pool[T, N]` dengan handle `Id[T]`
(`alloc`/`get`/`get_mut`/`try_alloc`/`try_get`/`reset`).
Diadaptasi dari fixture native `revise_vec_push_pop.cat`,
`revise_span_range.cat`, `revise_replace_owned.cat`, dan
`revise_pool_native.cat`. `Set`/`Map`/`Queue` masih staged.

Compile+run dari root repo:
`claw build src/examples/collections/main.cat /tmp/collections.exe && /tmp/collections.exe`

Output diharapkan (dijaga exact oleh ctest `public-examples-default`):

```text
0
true
5
15
5
stored
99
3
60
out of range
a
z
bb
2
101
200
full
0
stale
```
