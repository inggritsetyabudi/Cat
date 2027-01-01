# Stdlib 0.4 surface ratification preparation

The 76 public stdlib items and the builtin methods were audited
against `spec/abstraction-surface.md` for author ratification of the
0.4 surface. The decision document
`docs/design/stdlib-surface-ratification-0.4.md` groups the surface
into ready-to-ratify, fix-before-ratifying, and author decisions
(D1–D18) with recommendations and breaking/edition costs. No material
public name was renamed or removed; names remain provisional until
the author ratifies them one decision at a time.

Safe fixes prepared with the audit:

- `///` documentation on all 76 public items. The modules previously
  had none, so `claw doc` on a stdlib module reported no documented
  items; each module now documents its top-level items.
- `StringBuilder.with_capacity`/`reserve` parameter renamed
  `expected_length` to `expected_bytes`: the unit is additional
  bytes and the name says so. Calls are positional-only, so this is
  non-breaking.
- Spec wording for `chars(text)` corrected: it returns the scalars
  of already-valid text (impossible invalid bytes become U+FFFD),
  not a strict decoder that can fail.
- `BufferedReader.read_binary` parameter renamed `count` to
  `byte_count`, stating the unit in the signature.
