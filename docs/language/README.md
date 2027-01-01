# Language guide

Staged. The current language reference is [`SPEC.md`](../../spec/SPEC.md) under
`spec/`; approved design is in
[`docs/design/prd/PRD.md`](../design/prd/PRD.md). Ownership without
lifetime jargon: [`docs/ownership/`](../ownership/README.md).

- [`compatibility.md`](compatibility.md) — compatibility editions in
  `claw.toml`, `@since`/`@deprecated` API dating, the one-release
  deprecation window, and the no-ABI-promise policy (ratified
  2027-01-01).
- [`syntax-appendix.md`](syntax-appendix.md) — the canonical syntax
  appendix: every syntax form with its status on the recorded basis
  (N native / C check-staged / R rejected by name / ? unverified),
  grouped, with sources. It summarizes implementation status per
  form; SPEC remains the language reference.
- [`../../spec/abstraction-surface.md`](../../spec/abstraction-surface.md) —
  the abstraction surface: bytes as the representation foundation,
  `String`/`File`/buffers as abstractions over it, and the explicit
  per-method units, failure channels, and side effects (author
  direction 2027-01-01).
