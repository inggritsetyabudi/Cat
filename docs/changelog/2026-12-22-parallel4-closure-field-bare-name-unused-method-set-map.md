# Closure fields native, bare-name seal, unused private methods, Set/Map boundary (22 Dec 2026)

Four parallel frontend-first slices, integrated together. No G2
label is promoted by this change; the ledger stays
85/500 [diterima compiler], 291 [diputuskan], 124 [diusulkan].

- **Closure fields admitted natively.** A scalar-signature closure
  stored in a shape field now lowers on the default backend for
  every receiver form. Before, `make().f(41)` typed its MIR result
  `<unknown>` (flagged by mir-check, rejected at admission), the
  field copy was dropped instead of the temporary owner, and a
  wrong argument type or arity passed `check` silently. Sema now
  resolves the callee from the declared field signature, the
  temporary owner is dropped exactly once, and argument errors are
  ordinary coded diagnostics. Owned captures, owned/aggregate
  signatures, and closure payload/collection storage stay staged
  and rejected by name.
- **Bare names sealed.** A choice, contract, module, function, or
  qualified case used as a value (`val s = Signal`, `Signal.on`,
  `Signal()`, `val f = double_it`) passed `check` and failed later
  with misleading native errors. All are now
  `error[CAT0006]` with a tutor hint naming the correct spelling
  (construct a case where the expected type is known, call the
  function, write a closure). Guards prove variant constructors,
  `Point.new`, statics, closure values, and module calls still
  work. A named function is not a value; making it one would be a
  new feature, not a hole fix.
- **Unused private methods reported.** `CAT0301` now covers
  private inherent methods and associated functions unreachable
  from `main`, `share` entry points, or other roots, in one
  reachability graph with private functions (transitivity both
  ways). Contract implementation methods are exempt (dispatch can
  arrive through bounds, operators, f-string `Show`, or another
  module), as are `share` methods; operator methods count as used
  when a reachable operator of that kind appears. The analysis is
  conservative toward false negatives because release turns
  `CAT0301` into an error.
- **Set/Map/Queue staged boundary named in check.** Probing about
  ninety forms found no Set/Map/Queue value that runs natively,
  but several that passed check and failed later or with generic
  messages: the type used as a value, unregistered methods,
  member access, `Map[k]` index, `scan` over a Set, and `in`
  membership. All now carry the staged `CAT0006` diagnostic with
  a tutor hint. Hash/equality, iteration order, and the method
  surface remain unratified; no storage semantics were invented.

Gate numbers are recorded in the merge report for this change.
