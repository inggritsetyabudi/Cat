# Builtin Show/Default native lowering (21 Dec 2026)

Audit slice: `value.show()` and `Type.default()` for builtin
scalar/text types were frontend-complete (PRD section 22 point 3)
but rejected at admission as staged, even though the same values
already rendered natively through f-string interpolation and the
zero initial values need no runtime support. `@derive`d and
container Show/Default have no ratified derived format yet, so
they stay staged by name; no format is invented here.

- Builtin `Show` lowers natively on the default backend for every
  integer width, `USize`, `Bool`, `Char` (as itself, as in
  f-strings), `Float32`/`Float64` (rendered as print renders
  them), and borrowed `Str`/`String`, through the same expansion
  and runtime show helpers as f-string interpolation. The result
  is an owned `String` the caller drops exactly once; borrowed
  owners stay usable. Receivers may be values, temporaries, or
  `ref`/`ref mut` parameters.
- Builtin `Default` lowers natively to the zero initial value:
  `0` for every integer width and `USize`, `0.0` for floats,
  `false`, `'\0'`, empty `Str`, empty owned `String` (one
  freeable byte, like `String.from("")`), and `Unit`.
- Boundaries kept, rejected by name at admission with sentinels
  intact: `@derive`d shape/choice Show/Default, container
  Show/Default (`Vec`, `Maybe`, `Array`, tuples, ...), generic
  parameters (monomorphization still staged), `ArenaError`, and
  `Unit` Show. Hand-written contract methods still lower as
  ordinary methods, and f-string interpolation of a user or
  derived Show type stays rejected by name.

Fixture: `revise_builtin_show_default` (exact stdout in the
direct suite, debug and `--release`, plus the default-matrix
S22 row and its target-sanitizer subset) and
`revise_builtin_show_default_rejected` (container Default
rejection pinned in the direct suite and the sweep build-fail
set). The former `builtin-default-staged` matrix rejection now
executes; `admission_derive_show.cat` remains the pinned derived
rejection.

Gate (local, SDK clang++ 23.1.3 because `/usr/bin/clang` is
23.1.8 and ninja is missing after VM drift; `libzstd.a` restored
from the local Ubuntu archive package and a `libxml2.so` symlink
added so the SDK link succeeds; CI runners are the clean
clang-18 proof): product and no-LLVM builds 0 warnings, frontend
798 counted cases, ctest product 12/12 (including default-matrix
and direct sweep), ctest no-LLVM 4/4.
