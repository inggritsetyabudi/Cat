# 2026-12-18 Span reborrow from `ref mut`

Bounded scope: ownership-checker reborrow for the existing Span surface.
No new syntax, no Arena/Char/Unit/collections/foreign decision, and no
milestone or bug-free claim.

## Problem

Span element mutation was unreachable from `main`. A Span from a shared
`ref` correctly cannot mutate, but the lawful path was also rejected:
`field_ref.span()` where `field_ref: ref mut Array[Int32, 3]` failed with
CAT0202 ("Cannot create ref view of `box.values` while `box.values` is
still borrowed"), because the new Span borrow conflicted with the parent
`ref mut` borrow instead of reborrowing from it. Creating `ref mut Span`
from such a Span was rejected the same way. That left index
compound-assignment eval-once without a main-executable fixture (the
honest gap in the default-matrix changelog).

## Change

- Lexical borrow tokens carry a unique `borrowId`; a reborrow records the
  exact ancestor borrow ids it is nested under. Only those ancestors are
  exempt from the conflict check — never another borrow that merely
  shares the path. Token equality is unchanged, so branch joins still
  recognize the same borrow from each branch as one token.
- A direct builtin `span()` call reborrows: the Span token inherits the
  receiver carrier's kind, so a Span from `ref mut` is the unique mutable
  view and a Span from a shared `ref` stays shared. The transient
  receiver borrow of `span()` gets the same ancestor exemption.
- `ref mut Span` may be created only from a Span whose own token is the
  unique mutable view; upgrading a shared Span stays a plain conflicting
  borrow and is rejected as before.
- Path mutation authorization now also accepts a Span whose token kind is
  `edit`, exempting exactly its own token plus its ancestors. Member and
  index mutation share one implementation.

## Evidence

- New main-executable fixture
  `compiler/claw_tests/codegen/native/fixtures/revise_span_index_compound_eval_once.cat`:
  `span[idx()] += 5` with a side-effecting index prints the marker exactly
  once, `bump(ref mut span)` mutation reaches the owner, exact stdout
  `99/25/37/25/37` on the default backend (no flag) and on
  `--native-backend=clang`. Registered in the direct suite's `ADMITTED`
  and in the default matrix's section 36 row (now
  identifier/field/index compound), which builds it under a spy PATH.
- Frontend fixtures pin every aliasing direction: shared-Span mutation,
  shared-Span `ref mut` upgrade, owner mutation while a mutable Span is
  live, a second mutable Span from the same `ref mut`, and parent
  `ref mut` use while its Span is live all stay CAT0202; the parameter
  form (`ref mut Array` parameter, Span mutation, `ref mut Span`) passes.
- Gate: product and no-LLVM builds zero warnings, frontend 493 counted
  cases, product ctest 8/8, `run_all` product variant 16 suites.

## Honest boundaries

Copying a mutable Span binding, passing it by value to a `Span`
parameter, and reassigning a Span variable from a fresh `span()` while
the old borrow is live are still rejected conservatively. `span()` on a
projected field of a `ref mut` shape (`box_ref.values.span()`) is still a
sema receiver mismatch. General reborrow for non-Span views is unchanged.
