# Frontend seal: `@derive(Default)` choice + unused `raw CStr` (23 Dec 2026)

Two false-accepts from the 23 Dec 2026 audit are sealed at the
root, in semantic analysis, instead of only where a later stage
happened to see them:

- `@derive(Default)` on a choice passed `claw check` and
  `claw build` when `default()` was never called, and failed
  only at native admission (no `CATxxxx` code) when it was.
  the ratified design decision of 2026-12-23 is that it is rejected by name
  with a manual-implementation tutor: the compiler chooses no
  variant, not even the first. `registerDerives` now reports
  that rejection at the annotation and registers no derived
  implementation, so `Type.default()` and `T: Default` bound
  checks see no Default fact either; their hints tutor the
  hand-written `implements ... with Default` (never the derive)
  for a choice, as does the derive-field check for a shape field
  of choice type. Payload validation skips the rejected derive
  so it does not cascade, and the dead-code variant exemption
  for such a choice remains only as cascade suppression on top
  of the frontend error. `@derive(Show)` on a choice and
  `@derive(Default)` on a shape are unchanged.
- A `foreign c` signature with a `raw CStr` parameter or return
  that was never called passed check and build, because
  admission only validates reachable calls. The declaration is
  now rejected by name in the frontend, used or not: how a C
  string is produced from Cat text, what an interior NUL does,
  and who owns or may null a returned C string are not decided
  yet (see `2026-12-23-foreign-c-cstr-seal.md` for the seven
  open decisions). No CStr path opens; admission keeps its own
  rejection as a second fence, and scalar foreign signatures
  are unchanged. A bare `CStr` spelling is rejected with the
  same message, noting the `raw CStr` spelling is rejected too.

Fixtures: `generic_contracts/bad_derive_default_choice.cat`
(derive never called), `foreign_c/revise_foreign_c_cstr.cat`
(unused parameter, flipped from check-pass to check-fail) and
`foreign_c/revise_foreign_c_cstr_return.cat` (unused return),
all pinned in `run_frontend_tests.sh`;
`derive_show_default.cat` now derives `Show` only on its choice
and constructs the variant; the native rejection fixtures
`revise_builtin_show_default_rejected.cat` and
`revise_foreign_c_cstr_rejected.cat` now pin the frontend
diagnostic. SPEC, the semantics README, the syntax appendix and
the frontend inventory name the frontend as the rejection site.

Residuals from the same audit are deliberately not this slice:
diagnostic spans pointing at keywords/receivers, the `CAT0006`
bucket, silent runtime out-of-bounds traps, and legacy-spelling
tutors.
