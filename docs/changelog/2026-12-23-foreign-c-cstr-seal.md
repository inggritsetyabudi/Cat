# `foreign c` CStr boundary sealed by name (2026-12-23)

Probe of the `raw CStr` surface on top of the scalar `foreign c`
slice (2026-12-21), against PRD section 15/22.6 and
`spec/semantics/README.md` section 6. Verdict: **no native CStr
slice is ratified yet**, so none was invented. The PRD section 15
example (`fn strlen(s: raw CStr) -> USize`, `strlen(s.as_c_str())`)
is a `cat proposal` illustration; it does not decide how NUL
termination is guaranteed, what an interior NUL does, who owns a
produced or returned C string, whether C may write through it, or
whether it may be null. Implementing `strlen` from a literal or
`Str` today would silently pick those answers, so this slice seals
every generic hole around the boundary with a named, tutored
rejection instead. The proven scalar boundary is unchanged.

## Probe results (before this slice)

- `strlen("cat")`, `strlen(string_value)`, `strlen(ref_str)`:
  generic `Call argument type mismatch: expected CStr, got ...`
  with no tutor.
- `s.as_c_str()` on `Str` and on `String`: generic
  `Type '...' does not provide method 'as_c_str'`.
- `val s: OwnedCStr = "cat"`: `OwnedCStr` resolved as an ordinary
  storable type; only an initializer mismatch fired.
- Callback parameter `fn(Int32, Int32) -> Int32`: rejected by name,
  but with the wrong tutor ("pass an Int32 length").
- Variadic `...`: generic parser `Expected parameter name`.
- Guessed linking syntax (`[link] libraries = ["m"]`,
  `libraries = "m"` in `[project]`, `m = { link = "m" }`):
  generic unsupported-section / unknown-key / legacy-contract
  errors, none naming the unpinned linking keys.
- `sqrt` (libm) and any non-libc symbol: check passes, build fails
  at the in-process LLD link naming the undefined symbol. That
  stays the honest behavior until linking keys are pinned; it is
  not an admission error and no link syntax was invented.
- `raw CStr` parameter/return calls: already rejected by name at
  admission; the messages now also name the undecided ownership /
  nullability / interior-NUL boundary and tutor the scalar
  alternative.

## What landed

- `Str.as_c_str(...)` / `String.as_c_str(...)` registered as staged
  builtin methods: sema rejects by name, naming the undecided NUL
  guarantee (copy vs storage guarantee), interior-NUL policy, and
  result ownership/mutability.
- A call argument where `raw CStr` is expected now tutors: Cat text
  does not convert implicitly, `as_c_str()` is staged, pass scalars
  today.
- Bare `CStr` / `OwnedCStr` outside a `foreign c` signature is
  rejected by name as not-a-Cat-type-yet (catalog names without
  ratified semantics, `spec/semantics` conflict 9); only the
  `raw CStr` spelling inside `foreign c` exists.
- A `fn(...)` callback parameter/return in `foreign c` tutors the
  staged callback boundary (trampoline, capture environment,
  reentrancy, panic-unwind across C) instead of the length hint.
- Variadic `...` in a parameter list is rejected by name: fixed
  arity until the C variadic ABI is decided.
- Guessed `claw.toml` linking sections/keys (`[link]`, `[linking]`,
  `libraries`, `link`, `link_libraries`, `search_paths`, and
  friends, in TOML and YAML, project and dependency inline table)
  are rejected by name: signatures in code, `claw.toml` linking
  only, but the linking keys are not pinned yet, so only the
  default libc resolves (libm included in the not-yet list). One
  diagnostic per section; its entries do not cascade.
- Admission `raw CStr` parameter/return rejections keep their
  pinned prefixes and add the ownership/nullability/interior-NUL
  tutor.

## Evidence

- Frontend fixtures under
  `compiler/claw_tests/semantic/fixtures/foreign_c/`:
  `revise_foreign_c_as_c_str.cat`,
  `revise_foreign_c_as_c_str_string.cat`,
  `revise_foreign_c_literal_arg.cat`,
  `revise_foreign_c_string_arg.cat`,
  `revise_foreign_c_callback.cat`,
  `revise_foreign_c_variadic.cat`,
  `revise_foreign_c_owned_cstr.cat`, and the workspace fixture
  `revise_foreign_c_link_keys/`; all pinned in
  `run_frontend_tests.sh`.
- Gates (2026-12-23, product Release build, LLVM SDK 23.1.3):
  build 0 warnings; no-LLVM build 0 warnings (staged `as_c_str`
  rejected, scalar foreign fixture checks clean); frontend suite
  946 counted cases pass (938 + 8 new foreign_c cases); product
  ctest 12/12 (10 passed, then `native-object-api` +
  `native-default-matrix` rerun passed after building the test
  binary the first run lacked); syntax appendix guard ok
  (183 entries, N=105 C=8 R=68 ?=2, unchanged counts).
- The existing native rejection fixture
  `revise_foreign_c_cstr_rejected.cat` still rejects by name at
  admission (pinned substring unchanged), and the scalar fixture
  `revise_foreign_c_scalar.cat` is untouched.

## Decisions needed from Setya before any native CStr slice

1. Production: does `as_c_str` copy into a NUL-terminated buffer,
   or does Cat text storage guarantee a trailing NUL? What type
   does it return, who owns it, and how long may C hold it?
2. Interior NUL: panic, truncate, or a fallible result
   (`Maybe`/`Result`)? One way only (Simple).
3. Mutability: is `raw CStr` `const char*`, `char*`, or two types?
   May C write through a pointer produced from `Str`/`String`?
4. Return: may a foreign function return `raw CStr` at all? If so,
   nullability, ownership (who frees, with what), and how it
   converts back to `Str`/`String` without dangling.
5. Callback: trampoline shape, capture environment (borrow vs
   `move`), reentrancy, and what a Cat panic does across C frames.
6. Variadic: is `printf`-style `...` in v1 at all, and which
   argument promotions/arity checks apply at the call site?
7. Linking keys: the exact `claw.toml` spelling for library names
   and search paths (section, key, value shape, per-dependency vs
   project-wide), which then also unlocks libm float symbols.

Until those are ratified, `raw CStr` stays declaration-only in
`foreign c` signatures and every use rejects by name.
