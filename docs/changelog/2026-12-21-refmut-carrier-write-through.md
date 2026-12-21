# Ref-mut carrier write-through keeps its borrow; local carrier reborrow (21 Dec 2026)

Audit findings closed without new surface:

- Soundness: assigning through a `ref mut` scalar carrier
  (`cell = 5`, `cell += 1`) released the carrier's lexical
  borrow token unconditionally, as if the binding had been
  rebound. The carrier stayed usable while its borrow was
  gone, so a second `ref mut` of the same owner, an
  Arena/Pool `reset()` after `get_mut`, a field carrier
  borrowed again, and `reset()` inside a `try_get_mut`
  `Ok(cell)` branch after writing through `cell` all passed
  `check` with two live exclusive views (or a view into
  reset storage). Write-through and compound assignment now
  keep the token, using the same scalar predicate as sema
  (`writeThroughRefMutScalar`: `ref mut` over a numeric,
  `Bool`, or `Char`); only a plain `=` rebind of a carrier
  (a read-only `ref`, a Span, a Result carrier) releases the
  old borrow and acquires the new one. Writing through a
  parent carrier while a reborrow of it is live is rejected
  too, like using a parent `ref mut` while its Span is live.
- False reject: reborrowing a local `ref mut` carrier for
  one call (`write(ref mut m)`, `read(ref m)`, including
  `ref mut node.value` from an arena `get_mut` carrier) was
  rejected because the transient borrow conflicted with the
  carrier's own lexical token; the parameter form passed.
  The reborrow now records the carrier's borrow id and its
  ancestors as the exempt nested chain, the Span pattern:
  sibling reborrows and direct owner borrows still
  conflict, and a shared carrier still cannot be upgraded
  to `ref mut`.
- The native write-through fixture scopes its two carriers
  before the next exclusive borrow of the same storage;
  exact stdout is unchanged.

Evidence: 10 new frontend cases (785 counted, up from
775) — `revise_bad_ref_mut_scalar_write_through_alias.cat`,
`revise_bad_ref_mut_scalar_compound_alias.cat`,
`revise_bad_ref_mut_scalar_field_alias.cat`,
`revise_bad_arena_scalar_write_through_reset.cat`,
`revise_bad_pool_scalar_write_through_reset.cat`,
`revise_bad_try_get_mut_scalar_write_through_reset.cat`,
`revise_ref_mut_carrier_reborrow.cat`,
`revise_ref_rebind_release.cat`,
`revise_bad_ref_mut_sibling_reborrow.cat`,
`revise_bad_ref_mut_parent_write_while_reborrow.cat`.
Gate: product and no-LLVM builds 0 warnings (LLVM SDK
23.1.3 clang; the apt clang 18 gate compiler had drifted
off the VM and its restore was blocked by an apt lock, so
the SDK clang built both variants), frontend suite 785
counted cases, product ctest 12/12, no-LLVM ctest 4/4.
No G2 label rises; the checker stays lexical, so a carrier
still blocks exclusive use of its owner until its scope
ends even after its last use.
