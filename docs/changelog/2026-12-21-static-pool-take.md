# Static Pool + `take()` (21 Dec 2026)

the ratified design decision (2026-12-21) resolving the PRD section 22 point 14
fixed-address conflict: a `static` Pool is admitted in the `take()`
form, without weakening the static drop rule.

- `static pool: Pool[Node, 64] = Pool[Node, 64].new()` is admitted
  only when the payload `T` needs no drop. Pool's drop need follows
  `T` (classification follows the API, not the implementation: Pool
  has no interior mutability at the language level because every
  change needs exclusive access), so a plain `Node` passes while
  `Pool[String, N]` in a `static` stays rejected by name. The old
  rule stands: a static never has a drop effect, because an
  exit-drop guarantee cannot be kept (panic/abort skip it and an
  embedded program never ends).
- Exclusive access is only through `var taken = pool.take()`.
  `take()` is the general rule for every static whose type has
  mutating methods, not a Pool exception: a static is shared by
  default, so nobody can call `alloc` directly. `take()` claims
  the one exclusive `ref mut` handle for the whole program through
  one atomic flag per static; a second `take()` panics in every
  mode (`panic: static value was already taken; ...`); afterwards
  the pool is ordinary with no per-call overhead. Direct use of a
  static pool (method call, borrow, or value) is rejected by name
  with a `take()` hint. Scalar/text statics have no mutating
  methods, are read directly, and have no `take()`; `take()` on a
  local pool is rejected because it is already exclusively owned.
- Lowering: zeroed inline storage at a fixed address, no heap. The
  winning `take()` mints the identity tag from the shared
  Arena/Pool counter and initializes generation/len; ids stay
  foreign to local pools and stale after `reset`, discriminated
  through `ArenaError` in every mode. The admitted static types
  remain the scalar/text whitelist plus no-drop `Pool[T, N]`;
  `static` Vec/shape are not admitted by this slice.
- `G2-STATIC-TAKE` carries the accepted slice; `G2-PRD-22-POOL`
  stays `[diputuskan]`.

Evidence: `revise_pool_static_take.cat` executes exact on the
default backend in debug and release (two independent statics,
ref-mut parameter, foreign/stale discrimination, reset reuse,
pool-full `try_alloc`); `revise_pool_static_take_twice.cat` pins
SIGABRT plus diagnostic in debug and release;
`revise_pool_static_rejected.cat` now pins the drop-payload
rejection. Frontend fixtures pin check/HIR/MIR/LIR (`Pool.take`
tag) and the direct-use, local-`take()`, scalar-`take()` and
drop-payload rejections. The default-matrix gate relinks the
static-take fixture under target ASan/UBSan/LSan.

Gate numbers are recorded in the slice report; CI Linux on the
same head is the merge gate.
