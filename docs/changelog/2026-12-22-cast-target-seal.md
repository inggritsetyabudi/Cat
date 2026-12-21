# Cast-target seal (22 Dec 2026)

Audit slice closing frontend-inventory probe P10. The parser kept
only the bare type name of an `as` cast target
(`UnaryExpr` op `as:<name>`), so the rest of the parsed type was
dropped silently: `value as ref Int64`, `value as ref mut Float64`,
`value as ref[s] Int64`, and `value as Int64[Int32]` all passed
`claw check` as plain numeric casts, and a non-numeric target was
named by its head only (`xs as Vec[Int32]` reported `Vec`).

- The parser now stores the full parsed target `TypeNode` on
  `UnaryExpr::castTarget`; the `as:<name>` op encoding downstream
  (HIR/MIR/LIR/backend) is unchanged for admitted casts.
- Sema requires a plain numeric type name: a borrow view, type
  arguments, or a tuple/fn/raw spelling is rejected with
  `error[CAT0006]` naming the full written target, with a tutor
  hint (`as` never creates a borrow; numeric types take no type
  arguments). Plain casts, including a grouped target
  (`value as (Int64)`), are unchanged end to end.
- No design decision is taken here: `as` was already the numeric
  casting operator (PRD section 20.2, SPEC); this only stops the
  compiler from silently reading a different type than written.

Fixtures: `revise_bad_cast_ref_target`,
`revise_bad_cast_ref_mut_target`,
`revise_bad_cast_scoped_ref_target`,
`revise_bad_cast_generic_target` (frontend runner; all four passed
check before this slice). No existing fixture, example, or stdlib
file used any of these forms.

Gate (local, SDK clang++ 23.1.3 after VM toolchain drift — apt
clang 18/ninja missing, `libzstd.a` restored from the Ubuntu
archive package; CI runners are the clean clang-18 proof):
product and no-LLVM builds 0 warnings, frontend 812 counted
cases, ctest product 12/12, ctest no-LLVM 4/4.
