# 2026-12-18 semantic + legacy audit (jalur E)

Findings were proven by probing `check` + both native backends, then fixed
with fixtures; no new syntax.

- **Silent wrong: `nan != nan` was `false`** in both backends (ordered
  `fcmp one` / `FCMP_ONE`). Now unordered-not-equal (`une` / `FCMP_UNE`),
  so IEEE-754 holds: `nan == nan` is false, `nan != nan` is true.
- **Legacy saturating cast was inexact**: the text backend clamped through
  `llvm.minimum/maximum` with i32/i64 bounds only, so narrow targets
  (UInt8/Int8/…) could overflow `fptoui/fptosi` and Int128/UInt128 were
  clamped to the i64 range. It now emits the same
  `llvm.fptosi.sat` / `llvm.fptoui.sat` intrinsic as the direct backend
  for every width (PRD section 20: clamp, NaN -> 0).
- **`Char.from(n)` implemented** (PRD section 20, previously only named in
  a diagnostic hint and SPEC but rejected as `Undefined variable: Char`):
  `UInt32 -> Maybe[Char]`, `None` for surrogates and values above
  U+10FFFF, in sema, MIR, direct admission/builder, and the legacy text
  backend.
- **Check-pass / backend-fail duplicates rejected in sema**: duplicate
  method definitions (same or separate `implements` blocks) and duplicate
  contract methods used to overwrite silently, pass `check`, then fail in
  both backends as ambiguous. `implements` for an unknown type did the
  same; `implements String { fn clone ... }` was silently shadowed by the
  built-in method. All are now spanned semantic errors with tutor hints.
- **Span shadowing**: `ImplementsDecl`, `ContractDecl`, and `StaticDecl`
  redeclared `span`, hiding `AstNode::span`; every diagnostic reported
  through the base pointer (contract implementation errors, static
  errors, the new implements errors) lost its source location and hint.
  The shadowing members are removed.
- Legacy surface re-audited: `realm`, `hold`, `slot`, `give`, `look`,
  `edit`, `when`, `otherwise`, `Rune`, `Bits`, `Lift`, `Air`, `Oir` are
  rejected and absent from user-facing diagnostics; no diagnostic
  mentions lifetimes (internal `look`/`edit` view kinds never surface).

Evidence: `compiler/claw_tests/codegen/native/fixtures/revise_float_nan_cast_char_from.cat`
(identical stdout on llvm-direct, llvm-object, llvm-direct-lld, and the
legacy clang path; registered in the native runner and frontend check
pass list) and semantic fixtures `revise_bad_duplicate_method`,
`revise_bad_duplicate_contract_method`, `revise_bad_implements_unknown`,
`revise_bad_implements_builtin`, `revise_bad_char_from_arg`.
