# Closure native scalar slice (PRD section 22, point 10)

Native lowering for closures on the default `llvm-direct-lld`
backend, for the scalar slice only. the ratified design decision stands:
`|x| expr` / `|x, y| -> { ... }`, borrow capture by default,
`move |x| ...` takes ownership, an escaping closure must be
`move`, `fn(A) -> R` parameter/binding types with checked calls,
`return` leaves the closure. No syntax change.

## What executes

- Non-capturing closures, borrow-capture scalar closures, and
  `move`-capture scalar closures (including a mutated move
  capture that accumulates across calls). Captures admitted:
  Bool, Char, integers (including Int64/Int128/USize),
  Float32/Float64.
- Signature admitted: scalar/Str parameters, scalar/Str/Unit
  return.
- Calls: directly on a literal, through a local binding,
  through a `fn(A) -> R` parameter, on a returned closure
  (`make_adder(7)(5)`), and on an if-chosen closure value.
  Nested closures capturing an outer parameter/capture work.
- Fixtures `revise_closure_basic.cat` (stdout
  `12, 12, 10, 101, 5`) and `revise_closure_native.cat`
  (24 exact lines) run exact debug+release; `closure-native`
  is in the default-matrix sanitizer subset.

## Representation

- Closure bodies are outlined as synthetic MIR functions
  (`closure#N`, internal linkage); capture metadata (name,
  type, binding identity, mutation) travels from sema through
  the AST. MIR/LIR carry `Closure.create`/`Closure.create_move`
  for creation and `Closure.call` for indirect calls.
- A closure value is a fat pointer `{code, env}` (16 bytes).
  Non-capturing closures have a null env. Borrow captures use a
  stack environment in the creator (hoisted to the entry block,
  so creation in a loop does not grow the stack) with a null
  drop header. Move captures use a heap environment
  (`claw.runtime.closure.alloc`/`free`) whose header names a
  drop function; dropping a closure value frees a heap env
  exactly once and is a no-op for stack/null envs, so a callee
  dropping a borrowed closure parameter is safe.
- Scalar captures are copied into the environment at creation;
  the lexical borrow rule already forbids mutating or moving
  the owner while the borrow closure is in scope, so the copy
  is observationally a borrow. A mutated move capture is passed
  to the outlined body as `ref mut` into its env slot.
- A `move` closure with any capture is now an owned value
  (previously a move scalar closure was plain/copyable): it
  owns a heap environment, so reuse after move is rejected by
  ownership and discarding it as a bare statement is rejected
  by the frontend; `val _ = ...` drops it exactly once.
- Calling a non-function value (`make()(1)` where `make`
  returns Int32) is now a frontend error instead of passing
  `check` and failing in the backend.

## Still rejected by name at admission (sentinel intact)

- Owned/aggregate captures, borrow or move (`String` capture
  fixtures pinned); nested mutated capture.
- Owned/aggregate/borrowed (`ref fn(...)`)/nested-fn
  signatures, Unit parameters.
- Storing a closure in a shape field, choice payload, or
  collection (`Vec[fn(...)]`, `Maybe[fn(...)]`); casts
  to/from `fn`; equality/print of `fn` values.
- Returning a closure binding or parameter: only a `move`
  literal, a non-capturing literal, or a direct call result
  may be returned. This fences the known frontend escape hole
  (borrow closure assigned to a `var` then returned) at
  admission; full escape tracking through parameters remains
  open because the `fn` type does not distinguish borrow from
  move captures.

## Gate (local, LLVM SDK 23.1.3 clang)

- Product build: 0 warnings.
- Frontend tests: 788 counted cases pass.
- Direct suite: pass (510 recorded commands).
- Default matrix: 27 rows, 97 no-flag exact runs, 17 defect
  traps, 34 pinned rejections, 16 target-sanitizer runs
  (including `closure-native`), spy log empty. New row S22
  (v0.5 slice, no v0.1-v0.3 credit).
- ctest product: 12/12 after pinning the five new rejected
  fixtures in the direct sweep and mentioning `ClosureCapture`
  in the frontend inventory.
- Ledger: new `G2-CLOSURE-NATIVE` `[diterima compiler]`
  (498 ID, 77 accepted, source index + atom manifest in
  sync); parent `G2-PRD-22-CLOSURE` stays `[diputuskan]`
  until owned captures and closure storage land.
- Doc tests: pass (83 tests, PRD fences complete).
- No-LLVM frontend-only build: 0 warnings, closure fixture
  `check` passes, native `build` rejected honestly naming
  the LLVM SDK rebuild. The frontend runner's `claw llvm`
  case cannot pass on a frontend-only binary by construction
  (pre-existing, unrelated to this slice).
