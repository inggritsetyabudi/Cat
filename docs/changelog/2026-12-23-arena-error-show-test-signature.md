# ArenaError Show native, `@test` signature, generic-`of` tutor (23 Dec 2026)

Three audit residuals closed without new design: the builtin
`ArenaError` choice joins the native Show surface, a `@test`
signature no runner could call stops passing `check` silently,
and the `Vec of Int32` spelling tutors the bracket form instead
of failing generically.

- **ArenaError Show.** `ArenaError.show()` and f-string
  interpolation render the variant's construction form exactly
  — `StaleId`, `ForeignId`, `OutOfBounds` — consistent with
  Setya's 2026-12-23 construction-form decision for
  `@derive(Show)` (`ok(1)` / `none`, variant name as declared).
  It recurses as a `@derive(Show)` field/payload and inside
  `Maybe`/`Result`, like the builtin Maybe/Result choices, and
  through a `T: Show` bound at the concrete type. The frontend
  already granted the contract (ArenaError sits in the builtin
  scalar Show list); only native admission staged it by name.
  One predicate (`direct_show_supported` /
  `direct_show_blocker`, `admission_show.cpp`) still serves
  admission and builder: the exact unqualified name plus the
  three payload-less cases pin the builtin choice, so a
  same-named choice from another module keeps the ordinary
  derived-Show rule. Discriminating why `try_get`/`try_get_mut`
  failed stays `pick`-only (PRD section 21); Show only names
  the variant, it is not a second discrimination route.
  `ArenaError.default()` stays staged by name: no variant is
  chosen for the programmer, the same rule as derived choice
  `Default` (decided 2026-12-23); whether it should instead
  reject by design, or name a variant, is Setya's call.
- **`@test` signature.** The contract is not ratified beyond
  PRD section 15 (`@test` is a builtin annotation on a
  top-level `fn`, today a dead-code root; `claw test` is a
  roadmap section 2 proposal, no runner exists). What is
  clearly wrong is now rejected by name in sema, beside the
  `main` entry validation: parameters or type parameters
  nobody could supply (`@test fn wrong(x: Int32) -> Int32`,
  `@test fn wrong[T](value: T) -> Bool` both passed `check`
  silently before), and a return type that cannot say pass or
  fail (`-> Int32`). Both return forms in use stay accepted —
  `Bool` (the existing fixtures) and `Unit` / no return type —
  until the runner contract chooses; no runner is invented
  here, and a failing `-> Bool` test still only marks a
  dead-code root today. That choice (Bool vs Unit vs a
  `Result` form, discovery, `claw test` itself) is recorded
  as Setya's open decision.
- **Generic `of` tutor.** `Vec of Int32` failed with three
  generic errors (`Vec` expects 1 type argument, undefined
  variable `of`, `Int32` is not a value). Generic `of` is
  excepted by Setya (2026-12-20) with its adjusted surface
  form still his open decision, so the spelling is not
  accepted and no form is invented: the parser now rejects it
  by name tutoring the one generic spelling Cat has today —
  "write `Vec[Int32]`, not `Vec of Int32`". Guards keep a
  field or parameter actually named `of` (next token is its
  `:`) and a next-line declaration named `of` parsing as
  before; `of` stays an ordinary identifier.
- **Evidence.** Probe before (baseline `9279554`): ArenaError
  `.show()` passed `check` and was rejected at admission
  ("Show on 'ArenaError' is staged"); `@test fn wrong(x: Int32)
  -> Int32` and a generic `@test` passed `check` silently;
  `Vec of Int32` gave the three generic errors above. Fixture
  `revise_arena_error_show.cat` (constructed variants, f-string,
  derive field/payload, Maybe/Result recursion, bound generic,
  real foreign/stale Arena and Pool failures, repeated
  build/drop) is exact in the direct suite debug+release, the
  S22 default-matrix row, and the target sanitizer subset,
  with a frontend check-pass. Frontend fixtures pin the
  `@test` Bool/Unit acceptance, the three signature
  rejections, the `of` tutor, and the field/parameter named
  `of`. New G2 row `G2-ARENA-ERROR-SHOW-NATIVE`
  `[diterima compiler]` (505 ID, 90 accepted); syntax appendix
  187 entries (110 N / 8 C / 67 R / 2 ?). No other label rises;
  the `@test` runner contract and the final `of` form stay
  Setya's decisions.

Gate numbers are recorded in the merge report for this slice.
