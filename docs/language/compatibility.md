# Compatibility: editions, `@since`, and `@deprecated`

Ratified design decision, 1 January 2027. This page is the user-facing
contract; [SPEC.md](../../spec/SPEC.md) remains the language reference
and the dated changelog records the implementation slice.

## The policy in one paragraph

A project declares the language **edition** it targets in `claw.toml`.
Breaking changes land only in a major release — while Cat is `0.x`,
the minor number is the breaking number (`0.4.0` may break `0.3.x`
code; `0.4.1` may not break `0.4.0` code). An API is deprecated for
exactly one release before it is removed. There is **no ABI promise**:
compiled artifacts are not promised compatible across releases, only
source code is, and only inside the rules below.

## Editions

```toml
[project]
name = "my_project"
version = "0.1.0"
edition = "0.4"
entry = "main.cat"
```

| Edition | Language version it targets |
|---|---|
| `"0.3"` | `0.3.x` |
| `"0.4"` | `0.4.x` (current) |

While Cat is `0.x`, an edition is named by the language version it
targets, so the edition and the version it selects cannot drift
apart. Annual edition names start at `1.0`; a year is not an edition
alias before then.

- `edition` must be one of the known values above. An unknown edition
  is an error that names the known editions; it is never guessed.
- If `edition` is absent, the current edition (`"0.4"`) is assumed,
  so older projects without the field keep working. `claw init`
  writes the current edition explicitly.
- A standalone `.cat` file with no `claw.toml` targets the current
  edition.
- `version` is the project's own package version (Semantic
  Versioning, `MAJOR.MINOR.PATCH`). It is not the language target;
  the edition selects the language version. That separation is why a
  young package at `version = "0.1.0"` can use a `0.4.0` language API
  by declaring `edition = "0.4"`.
- Each package in a dependency graph is checked against its own
  manifest edition.

## `@since`: when an API appeared

```cat
@since(version = "0.4.0", edition = "0.4", description = "buffered reader")
share fn buffered() -> Int32 { return 1 }
```

- Fields: `version`, `edition`, `description` — all string literals,
  each at most once, no other fields. At least one of `version` and
  `edition` is required; `description` alone does not date an API.
- `version` is a Semantic Version (`"0.4.0"`, not `"0.4"`).
  `edition` is a known edition. The two must agree: a version newer
  than the edition's language version is rejected at the declaration.
- Using an API whose `@since` version or edition is newer than the
  using project's edition targets is an error (`CAT0120`) that names
  the API, the version/edition it needs, and the project's edition,
  and tutors raising the edition in `claw.toml` (or avoiding the API).
- `@since` may annotate a `fn`, a method, a `shape`, a `choice`, a
  `contract`, or a `static`. The check runs at call sites, type
  references, shape literals, choice construction, contract bounds
  and implementations, and static reads, including across modules
  through `share` exports and re-exports.

## `@deprecated`: one release of warning, then removal

```cat
@deprecated(since = "0.4.0", removed_in = "0.5.0",
            replacement = "buffered", description = "unbuffered reads")
share fn plain() -> Int32 { return 0 }
```

- Fields: `since`, `removed_in`, `replacement`, `description` — all
  string literals, each at most once, no other fields. The bare form
  `@deprecated` from before this decision stays valid and warns
  without dates.
- When both dates are present, `removed_in` must be exactly the next
  breaking release after `since` (for `0.x`, the next minor; from
  `1.0.0`, the next major). A longer or shorter deprecation window
  is rejected at the declaration: deprecation lasts one release.
- Using a deprecated API warns (`warning[CAT0118]`) and the warning
  names the replacement and the removal version when they are
  declared. The warning is a warning in **every** profile: a
  `--release` build still succeeds with only deprecation warnings.
  (Other warnings, such as dead code, keep their release behaviour;
  deprecation is the exception because the migration window is the
  point of the policy.)
- Once the using project's edition targets `removed_in` or later,
  using the API is an error (`CAT0121`) naming the removal version
  and the replacement. The declaration may still exist in the
  defining package during its window; consumers on a newer edition
  must migrate.

## `claw doc`

`claw doc` renders the compatibility facts with each documented
`share` item, and renders an item that carries `@since` or
`@deprecated` even without a `///` comment, so the migration facts
are never hidden:

```markdown
# plain

Old reader.

**Deprecated** since 0.4.0, removed in 0.5.0. Use `buffered` instead.
```

A share shape/choice/contract renders its public members
under its own heading -- inherent `share fn` methods, contract
methods, contract-implementation methods
(`## Owner.method (Contract)`), `share` fields, and choice
variants -- each `## Owner.member` with the full signature
(a generic or contract `implements` header spells its target
arguments and bound clause), the member's `///` written above
it inside the declaration body, and its dating line. Every
member renders at least its signature, documented or not, so
no part of the public surface is silently hidden; a `///`
above a private field or a member of a non-share
choice/contract warns (`CAT0007`) instead of vanishing, and a
private contract's implementation never renders.

## What is not promised

- No ABI stability across releases, in either direction.
- No promise that a future edition accepts today's code unchanged:
  an edition is exactly the opt-in point where breaking changes are
  allowed, after their one-release deprecation window.
- `@since`/`@deprecated` on a declaration do not rename or alias
  anything; `replacement` is documentation the compiler shows, not a
  rewrite it performs.
