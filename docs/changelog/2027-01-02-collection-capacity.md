# Collection capacity family: `clear`/`reserve`/`try_reserve`/`shrink_to_fit`/`truncate` (D5)

D5 of the 0.4 stdlib-surface ratification (2027-01-01) is
implemented end to end (2027-01-02), frontend-first: sema,
ownership claim summary, HIR/MIR/LIR and native lowering on
the sole `llvm-direct-lld` backend. Before this slice every
one of these calls was rejected by name as staged
(`error[CAT0103]: ... is not available in Cat yet`); the
probe programs now check, build and run natively with exact
output in debug and release.

The surface, all on a `ref mut` receiver:

- `clear()` on `Vec`/`Set`/`Map`/`Queue`: keeps the
  allocation and capacity, publishes the empty state first
  (Set/Map index zeroed), then drops each live element or
  entry exactly once in reverse insertion order, holes
  skipped, so `Drop` code observes the post-clear
  container. The container is reusable immediately.
- `reserve(additional)` on all four: additive — after it
  returns, `additional` more appends/inserts fit without
  reallocating (for `Vec`, `capacity() >= len() +
  additional`). It promises room, so allocation failure
  aborts deterministically like `push`/`insert`
  (`fatal: collection allocation failed.`), and an
  unreasonable request such as `reserve(18446744073709551615)`
  (USize maximum) fails immediately — measured 0.004 s,
  exit 134 — never a hang or a wild allocation attempt.
  This deliberately differs from `StringBuilder.reserve`,
  which stays a bounded hint that returns normally (i68):
  a hint may under-deliver, a promise may not.
- `try_reserve(additional) -> Maybe[Unit]` on all four,
  the failure channel mirroring `try_push`: `Some(())`
  when the room is reserved, `None` when it cannot be,
  with the container strictly unchanged on failure. The
  result is must-use (`CAT0106` when discarded), so a
  failed reservation cannot pass silently. The ratification
  named the channel but not its signature; `Maybe[Unit]`
  was chosen over `Bool` precisely for the must-use
  guarantee.
- `shrink_to_fit()` on all four: may reallocate and move
  elements, no exact capacity is promised afterwards, and
  a failed shrink keeps the old allocation and capacity —
  shrinking is never fatal.
- `truncate(n)` on `Vec` and `Queue` only: keeps the
  first `n` elements, publishes the new length first, then
  drops the tail exactly once in reverse order; `n` at or
  past `len()` (including USize maximum) is a no-op.
  `Map`/`Set` deliberately have no `truncate` — they are
  not an ordered tail to cut — and the rejection tutors
  `remove(ref key)`/`clear()`.

Explicit contract: `spec/abstraction-surface.md`. Builtin
methods have no `@since` stamp mechanism (the same is true
of `chars_count`), so this family is dated by the spec
contract and this changelog — 0.4.0/edition `"0.4"` — not
by a stamp. D13 builder symmetry (`StringBuilder`
`chars_count`/`as_str`/`capacity`/`Default`/`Show`, `Vec`
clone) remains a future additive candidate and was not
added. Internally, `StringBuilder.reserve`/`clear` now
dogfood the family through `try_reserve`/`clear` on the
chunk `Vec`, replacing the push/pop placeholder; the
bounded-hint contract is unchanged and a failed hint
leaves the builder untouched.

Evidence: `revise_collection_capacity_native.cat` exact
debug+release (Drop-order clear/truncate on all four
containers including a Set hole and a Queue head offset,
clear-then-reuse, reserve capacity, USize-maximum
`try_reserve` refused on all four, shrink then push,
field/`ref mut`/generic receivers, nested and zero-size
elements, Set/Map growth-clear-reuse order); frontend
check-pass plus HIR/MIR/LIR builtin tags for all 17
receiver/method pairs, and named negatives for a `val`
receiver, `Map.truncate`, a discarded `try_reserve`, and
clear under a live span/scan borrow; alloc-fault
`try_reserve` returning `None` with the Vec unchanged and
retrying cleanly, and `reserve` aborting, both executed
by fault injection.

Judged against Fast, Safe, Simple together: Fast —
clear/truncate are O(removed) with no scan of what stays,
reserve is one checked growth, shrink is opt-in; Safe —
the empty/shortened state is published before any `Drop`
runs, so no element can be dropped twice or observed
half-removed, and every size computation is checked
before allocating; Simple — one capacity vocabulary for
all four containers, one failure channel mirroring
`try_push`, and no `truncate` where the concept does not
apply.

Ledger: `G2-PRD-2-COLLECTION-CAPACITY` added
`[diterima compiler]` (522 IDs, 114 accepted); syntax
appendix basis raised to `4ae61239` plus this lane, the
group 7 capacity entry rises R→N, 203 entries
133N/7C/61R/2?.
