# Body-less and share seal (21 Dec 2026)

Audit slice closing inventory probes P5/P6/P7. Three forms were
accepted silently with no tracked meaning: a regular function or
`implements` method without a body lowered to an empty function
(owned parameters were not even dropped), a `contract` method
body was parsed and then ignored by every later stage, and
`share implements` / `share contract` was consumed by the parser
and dropped with zero effect (identical behaviour with and
without `share`, proven cross-module).

- A regular `fn` or `implements` method without a body is now
  rejected in sema with `error[CAT0006]` and a tutor hint.
  Body-less declarations exist only as contract methods and
  `foreign c` signatures, which stay valid.
- A `contract` method with a body is rejected in the parser with
  `error[CAT0002]`, mirroring the `foreign c` body rejection: a
  contract declares signatures only, and no default-method design
  is invented here. If default methods are decided later, that is
  its own analysis-plus-lowering slice.
- `share implements` is rejected by name (`CAT0002`): an
  implements block is not an importable item. `share contract`
  is rejected by name as not supported yet: contracts are
  module-local today, and cross-module contract export remains
  an open decision, not silently half-supported.

Fixtures: `revise_bad_fn_without_body`,
`revise_bad_implements_method_without_body`,
`revise_bad_contract_method_body`, `revise_bad_share_implements`,
`revise_bad_share_contract` (frontend runner). No existing
fixture, example, or stdlib file used any of these forms.

Gate (local, SDK clang++ 23.1.3 after VM toolchain drift;
`libzstd.a`/`libxml2.a` restored from the local Ubuntu archive
packages; CI runners are the clean clang-18 proof): product and
no-LLVM builds 0 warnings, frontend 803 counted cases, ctest
product 12/12, ctest no-LLVM 4/4.
