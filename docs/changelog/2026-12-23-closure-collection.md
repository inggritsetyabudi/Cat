# Closure collection/payload storage native (23 Dec 2026)

PRD section 22 points 5, 10, and 14, widening the closure slice
(`G2-CLOSURE-NATIVE`, same label; no ledger count changes). No
syntax change and no new design decision: the annotated
`fn(A) -> R` type already spells an owned closure value, a
borrow-capture closure already carries View category in sema,
and collection elements were already unrestricted (point 5).
What was missing was admission of the `fn` element/payload type
itself, plus the frontend paths that had never carried a
signature in that position.

## Probe before the slice

- `Vec[fn(Int32) -> Int32]` push (non-capturing and `move`),
  `Array[fn(...), N]`, `Span[fn(...)]` parameter, `Maybe[fn(...)]`
  payload, `Anchor[fn(...)]`, and a parameter stored into a Vec
  all passed `check` and were rejected by name at admission
  ("storing a closure in a payload or collection are staged").
- `Arena[fn(...)]` / `Pool[fn(...), N]` and an Arena payload
  shape containing a closure field were rejected in sema
  ("cannot be an arena payload"), and the constructor spelling
  `Arena[fn(Int32) -> Int32].new()` additionally decoded as a
  bare `Fn` type argument. `Maybe[fn(...)].default()` did not
  parse as a type-argument call at all.
- Returning a `move` closure binding or a `fn` parameter passed
  `check` and was rejected at admission; only a literal or a
  direct call result could be returned.
- Borrow-capture storage was already rejected on every route
  probed: field literal and binding (sema), Vec literal and
  `Some(...)` payload (admission escape proof), parameter stored
  into a field (escape proof), return binding (sema/admission).

## What executes now

- An owned closure -- non-capturing or `move` capture -- stored
  as a `Vec`/`Array` element (literal, `push`/`try_push`, index
  store, `replace`, `pop`, growth reallocation, scan, `Span`
  read), an `Arena`/`Pool` payload (`alloc`/`try_alloc`/`get`/
  `get_mut`/`try_get`, reset, pool-full payload drop), an
  `Anchor` payload, and a `Maybe`/`Result`/user-choice payload,
  including nested collections, a shape field holding a
  `Vec[fn(...)]`, a generic `Box[fn(...)]` / `Box[Vec[fn(...)]]`,
  a generic instantiation at a closure type, and `ref`/`ref mut`
  collection parameters. The fat pointer is the element/payload
  slot; the existing collection drop glue drops each heap
  environment exactly once, in reverse order, and a mutated
  `move` capture persists through the element across calls and
  reallocations.
- Returning a closure binding or parameter, a popped/replaced
  element, and storing a parameter into a collection. No extra
  return check is needed: the borrow-escape proof at the
  creation site already rejects every derived escape use --
  return, store, capture, and forwarding to a parameter the
  fixpoint proves escaping (which includes a parameter that is
  itself returned or stored) -- so a borrow-capture closure can
  never reach a return or a stored slot.
- Frontend paths for a signature in storage position: the
  Arena/Pool constructor type-argument encoding carries
  `fn(A) -> R` (parser marker, sema decode, MIR callee spelling),
  a bracket type argument may start with `fn`
  (`Maybe[fn(...)].default()`), type-node cloning keeps the
  signature, and the Arena payload rule admits the owned `fn`
  type without recursing into its call-time signature. A
  `static Pool[fn(...), N]` stays rejected: the payload needs
  drop and a static is never dropped.
- A borrowed closure receiver (`arena.get(id)(1)`) no longer
  drops the fat-pointer copy after the call in MIR; the owner
  drops the environment exactly once.
- Fixture `revise_closure_collection_native.cat` runs exact
  debug+release in the direct suite and the default matrix,
  including its sanitizer subset. Borrow-storage fixtures
  `revise_closure_borrow_collection_rejected.cat` (push literal)
  and `revise_closure_borrow_param_store_rejected.cat` (stored
  through a parameter) pin the named rejection with the `move`
  hint in the direct suite, the sweep, and the matrix; the
  frontend fixture `closure_fstring/revise_closure_collection.cat`
  pins the check surface.

## Still rejected by name

- A borrow-capture closure stored anywhere (collection element,
  payload, field, Arena/Pool/Anchor), returned, captured, or
  called after an owner drops; `move` is the spelling for a
  closure that may be stored. The `fn(A) -> R` type still does
  not distinguish borrow from move captures in the type itself:
  sema tracks the borrow literal as View and admission proves
  non-escape for every other route, so no new type syntax was
  invented.
- Owned/aggregate/borrowed/nested-fn signatures (including as a
  collection element), borrow captures of borrowed storage, a
  borrow closure returning `Str` from an owned capture, nested
  mutated captures, zero-size captures, an owned closure in a
  tuple field (only a plain non-capturing closure tuple checks),
  and `Set`/`Map`/`Queue` storage (the staged collection types
  themselves).

Gate numbers are recorded in the merge report for this change.
