# Standard library

Staged. The standard library will be written in Cat itself as the 0.4
prerequisite for self-hosting (ratified design decision, 23 Dec 2026; this supersedes the
earlier "near a major version" staging of 18 Dec 2026): file I/O, a string
builder, `Vec`, and `Set`/`Map` sufficient for the compiler, with `foreign`
access where needed, before the lexer/parser move into Cat at 0.5 and
sema/ownership/backend follow toward a fully self-hosted 1.0. It is not
written now, and no stdlib API is claimed here. What exists today is the
compiler's builtin surface — see [implementation status](../compiler/STATUS.md)
and the [builtin audit](../compiler/builtin-methods.md). Canonical staging:
[PRD decision, 23 Dec 2026](../design/prd/PRD.md#keputusan-self-hosting-23-des-2026-mulai-05-penuh-menuju-10).
