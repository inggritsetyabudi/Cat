# Receiver methods through the type path rejected (22 Dec 2026)

Frontend-first slice closing the type-path receiver hole found
by audit:

- **The hole.** `Point.get()` — a method with `self` called
  through the type name with no receiver — passed `claw check`
  with no diagnostic, produced malformed MIR (a call passing 0
  arguments to a function taking 1), and `claw run` then failed
  with the misleading "outside that subset" admission message.
  It applied to every receiver kind (by-value `self`,
  `self: ref`, `self: ref mut`), choice methods, manual
  contract methods (`Point.measure()`), shared methods across
  modules (`Vault.reveal()` after importing `Vault`, alias
  included), a hand-written receiver `default`, and a generic
  `implements` method whose type parameter could be inferred
  from the arguments. `Point.get(point)` was already rejected
  ("expects 0 arguments"), so there was no legal spelling —
  purely a hole. The contract name had the same defect in a
  second form: `Measurable.measure()` (and even an undeclared
  `Measurable.nope()`) passed check as an opaque call.
- **The rule (Simple: one way).** A receiver method is called
  on a value (`point.get()`); the type path is only for
  associated functions without `self` — `Point.new(...)`,
  factories, `Type.default()` — which keep working, including
  shared factories across modules and native lowering. The
  rejection is `error[CAT0006]` with an English tutor hint
  naming the value spelling; no lifetime vocabulary. A call
  through a contract name is rejected the same way (receiver
  method: call it on a value implementing the contract;
  associated function: call it through the implementing type;
  undeclared name: the contract declares no such method).
  Implementation: `sema_typepath_calls.cpp` checks
  `FunctionSignature::receiverType` on the type-path signature
  lookup (the field already distinguished receiver methods
  from associated functions) and handles the contract-name
  path beside it, called from `sema_calls.cpp`.
- **Evidence.** Probe before: `check` rc=0 for all forms above,
  `run` rc=1 with the admission message; after: `check`/`run`
  rc=1 with the tutor diagnostic, and the associated-function
  program (`Point.new`, `Point.origin`, `Int32.default`,
  value method) still runs natively. Fixtures
  `revise_bad_typepath_receiver_method.cat`,
  `revise_bad_typepath_receiver_method_kinds.cat` (by-value,
  `ref mut`, choice), `revise_bad_typepath_contract_method.cat`
  (type and contract names), and
  `revise_bad_typepath_share_method/` (workspace, shared
  method; the shared factory in the same file stays legal) are
  registered in the frontend suite;
  `revise_typepath_associated.cat` pins the positive path in
  the native suite. A corpus grep over every `.cat` file found
  no legal receiver-method-through-type use to false-reject
  (only associated `new`/`from`/`origin`/`default` forms and
  comments). No G2 label is promoted by this slice.

Gate numbers are recorded in the merge report for this slice.
