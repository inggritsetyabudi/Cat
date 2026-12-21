# Runnable examples + docs seal (21 Dec 2026)

Audit finding: five of the six `src/examples/` folders were README-only
staged markers outside every runner, and `hello_world` was not
verified by CI. Closed without new language surface:

- `src/examples/ownership/main.cat`, `src/examples/borrowing/main.cat`,
  and `src/examples/collections/main.cat` are real programs adapted
  from proven native fixtures (`revise_string_owner`,
  `revise_ref_scalar_borrow`,
  `revise_ref_mut_scalar_write_through`, `revise_vec_push_pop`,
  `revise_span_range`, `revise_replace_owned`,
  `revise_pool_native`): String ownership/move/clone and `Str`
  views; `ref`/`ref mut` borrows including a field borrow (no
  lifetime syntax, errors never discuss lifetimes); Vec
  push/try_push/pop, Array, Span span/try_span, owned-element
  `replace`, and Pool alloc/get/get_mut/try_alloc/try_get/reset
  with stale-id reporting. Each folder README pins the expected
  stdout; `hello_world` gained the same.
- `compiler/claw_tests/docs/run_example_tests.py` now also globs
  `src/examples/*/main.cat` and checks each against an exact-stdout
  manifest, failing both ways (file without manifest entry,
  manifest entry without file), so ctest `public-examples-default`
  guards every example and a new one cannot land unverified.
- `src/examples/lifetimes/` points at `../borrowing/` (philosophy
  marker only). `src/examples/generics/` stays honestly staged with
  no `main.cat`: generic functions/implements/derive are
  frontend-complete, native monomorphization lowering is staged
  and rejected by name at admission (verified: `claw check`
  passes `generic_fn_show.cat`, `claw build` rejects it naming
  the staged boundary). No runnable generics claim.
- Docs seal: `docs/compiler/TESTING.md` suite list synced to
  `compiler/claw_tests/run_all_tests.sh` (19 suites, was a stale 7) and the
  `public-examples-default` description now covers
  `src/examples/*/main.cat`; `frontend-syntax-inventory.md` semantic
  fixture count corrected 521 (405 `revise_bad_*`) to 699 (507),
  matching the recursive audit count at basis `eb4f6e8`.

Gate: product build (LLVM SDK 23.1.3, after restoring the drifted
`libzstd-dev`/`libxml2-dev` apt packages) rc=0; each of the four
examples built on the no-flag default and ran with exact expected
stdout; ctest `public-examples-default`, `syntax-form-inventory`,
and `frontend-inventory-audit` passed; docs suites
(`run_doc_tests.sh`, `run_doc_command_tests.py`) passed. No G2
label rises; generics and Set/Map/Queue stay staged.
