# Contributing to C@

Thanks for your interest in C@ and the Claw compiler. This is an active
language and compiler project, and useful contributions come in many
sizes: a bug report with a small reproduction, a documentation fix, a
regression test, or a compiler change. Whatever the size, a good change
is one whose design, implementation, tests, diagnostics, and
documentation agree about the supported subset.

If you are new to the project, the [README](./README.md) gives the
overview, the [language reference](./spec/SPEC.md) describes the
current surface, and the [implementation status](./docs/compiler/STATUS.md)
separates what works today from what is still staged.

You do not need to build the compiler to help. The smallest useful
contributions, in roughly increasing effort:

- **Report a bug** with the bug-report issue template: a small complete
  `.cat` program, the exact command, and the full output.
- **Give language feedback** with the language-feedback template: what
  you were trying to do, where it hurt, and which of Fast, Safe, and
  Simple your point touches.
- **Fix documentation.** Repository documentation is written in
  English (see [Documentation language](./docs/README.md#documentation-language)).
  A documentation-only change needs the documentation checks below,
  not a full compiler build.
- **Add a regression test or fix a compiler bug.** This needs a local
  build; see [Build locally](#build-locally).

If you are unsure whether something is a bug, a staged boundary, or a
design question, open an issue first — that is cheaper than building
the wrong change.

## Before you start

Language changes follow the approved design, in this order of
practical use:

1. [`docs/design/prd/PRD.md`](docs/design/prd/PRD.md) — approved language-design decisions.
2. [`docs/design/prd/PRD-CHANGES-v0.1-to-v1.0.md`](docs/design/prd/PRD-CHANGES-v0.1-to-v1.0.md) — staged changes and acceptance evidence.
3. [`docs/design/roadmap/ROADMAP-v1-plus.md`](docs/design/roadmap/ROADMAP-v1-plus.md) — explicitly staged post-v1 work.
4. Compiler code, tests, and [`docs/changelog/`](./docs/changelog/) — evidence of what is actually implemented.

The PRD describes intended design; it is not, by itself, proof that a
feature is implemented. Please do not promote a roadmap item, legacy
syntax, or an idea into the current language without an approved
decision. Material semantic or syntax changes need maintainer
ratification recorded as a design decision before implementation, so
open that discussion first and keep proposals marked as proposals
until then. If approved documents conflict, follow the latest explicit
decision; if the conflict is unresolved, document it as a conflict
rather than inventing a third design.

## Build locally

[Building Claw](./docs/getting_started/BUILDING.md) is the single
canonical build guide — toolchain requirements, the exact LLVM 23.1.3
SDK, and per-platform commands live there and are not copied here. The
short version:

- **Product build (CMake default, GNU/Linux x86_64):** configure from the repository root with `-DCLAW_LLVM_CONFIG=/path/to/llvm-23.1.3/bin/llvm-config`; `claw build` then uses the only backend, `llvm-direct-lld`, with no external `clang` and no backend-selection flag.
- **Explicit no-LLVM frontend-only variant:** configure with `-DCLAW_WITHOUT_LLVM=ON`. Check/fmt/doc/mir-check and IR inspection work there; native build/run are rejected honestly (rebuild with the exact LLVM SDK 23.1.3). It is also built by CI on Linux. Windows has no native backend until a product Windows backend exists and Windows CI is parked disabled. The legacy clang backend path and the C runtime were retired on 2026-12-20 (Phase 3); there is no backend-selection flag (unknown options are generic errors). Configuring without either the SDK path or `-DCLAW_WITHOUT_LLVM=ON` fails on purpose — there is no silent fallback.
- Set `CLAW_EXE` to the absolute path of the binary you just built before running tests, so a runner never picks an older binary from another build directory.

CI sets `core.autocrlf=input` before checkout. Prefer a
repository-local setting when needed
(`git config --local core.autocrlf input`), inspect existing line
endings, and avoid unrelated normalization or global configuration
changes.

## Tests and evidence

The complete test entry point is
[`compiler/claw_tests/run_all_tests.sh`](compiler/claw_tests/run_all_tests.sh).
It runs documentation tests, documentation-command tests, frontend
tests, OIR golden tests, backend LLVM tests, native executable tests,
and CLI build-status tests. Layer-specific commands and artifact
handling are documented in
[`docs/compiler/TESTING.md`](./docs/compiler/TESTING.md).

Before submitting, run at least the suite relevant to your change and
preferably the complete suite. Set `CLAW_EXE` when the compiler is not
in the script's default build location. The scripts fail fast and
return a non-zero status for missing executables, unexpected
diagnostics, output mismatches, or failed assertions.

For a documentation-only change, these checkers need no compiler build
and are the relevant gate (run from the repository root):

```bash
python3 compiler/claw_tests/docs/check_syntax_appendix.py
python3 compiler/claw_tests/docs/check_diagnostic_codes.py
python3 compiler/claw_tests/docs/validate_feature_status.py
```

The last one validates the feature-status ledger and its source index;
it takes about a minute. If you edited a document the ledger quotes,
its anchors and quoted excerpts must move with your edit, and the
validator will say so if they did not.

Backend tests intentionally retain LLVM output in
`compiler/claw_tests/codegen/backend/artifacts/`. Native tests
intentionally retain LLVM and executable output in
`compiler/claw_tests/codegen/native/artifacts/`. These directories are
generated locally, not published documentation links. Inspect these
files when diagnosing a failure; do not treat their presence as
accidental clutter.

## What makes a good change

- Keep revised syntax and current safety rules intact; do not reintroduce legacy forms.
- Complete a meaningful feature end-to-end where applicable: parser/AST, semantic analysis, ownership and borrowing, IR, native flow, tests, and docs.
- Keep staged or unsupported behavior explicit. Do not describe a feature as complete unless code and tests support the claim.
- Prefer focused changes. Avoid unrelated formatting churn and do not modify generated or intentional test artifacts merely to make a diff quiet.
- Add or update regression tests at the narrowest relevant layer, then run the complete suite when practical.
- Every individual repository change needs its own new Markdown file in `docs/changelog/`. For documentation work, use a separate entry for each changed document. Follow the existing dated format: describe the change, its boundary, and the validation actually run. A small fix needs only a short entry — a few lines naming what changed and what you ran is enough; the long entries in that folder are for large slices. Do not recursively create changelogs for changelog entries themselves, and do not rewrite dated entries: they are historical evidence in the language they were written in. New entries are in English.

## Branches and pull requests

The normal contribution path is a branch with a pull request:

1. Create a focused branch from the current `main`.
2. Make the smallest coherent change, including tests and documentation.
3. Build and test locally using the commands above.
4. Inspect `git diff` and `git status`; confirm that only intended files changed.
5. Open a pull request with a concise summary, design authority, test commands, and any known limitations.
6. Address review comments and keep the branch current enough for CI to be meaningful.
7. Merge only after required review and CI checks are green.

Direct commits to `main` are an exception requiring explicit
maintainer authorization for that task. They do not change the normal
pull-request workflow.

A useful pull request description states:

- **Intent:** what problem the change solves.
- **Authority:** the relevant PRD section, accepted decision, issue, or explicit staged boundary.
- **Implementation:** which compiler layers or documents changed.
- **Verification:** exact commands run and their result.
- **Artifacts/limitations:** generated `.ll`/`.exe` outputs, platform differences, or tests not run.

## Review checklist

- [ ] The change follows an approved design source, and staged boundaries are preserved.
- [ ] Current syntax and safety rules are intact; no legacy forms return.
- [ ] Tests cover both the expected behavior and important rejection/diagnostic cases.
- [ ] Linux commands are applicable, or the platform limitation is explained (Windows has no native backend yet; Windows CI is parked disabled).
- [ ] `CLAW_EXE`, generated artifacts, and environment assumptions are documented where relevant.
- [ ] Documentation links resolve relative to the repository.
- [ ] The diff contains no unrelated source, design-status, or generated changes; each document has its own changelog entry.

## Authorship and AI-assisted development

C@ is an author-led project: **Inggrit Setya Budi** is the author and
maintainer, and the language design, ratified decisions recorded in
the PRD, supervision of the work, and final review are the author's.
Implementation and audit work in this repository is AI-assisted under
that supervision. That is stated plainly rather than hidden, and it
changes nothing about the evidence bar: assisted output is a proposal
until it passes the same build, test, fuzz/adversarial, documentation,
and CI gates as any other change, and a feature is claimed as
implemented only where code and tests prove it.

Contributors are welcome under the same rules, with or without AI
assistance: disclose material assistance in the pull request,
understand and cross-check what you submit, keep the change focused,
and bring evidence, not assertions. The full rules are in the
[LLM Usage Policy](./LLM_USAGE_POLICY.md); behavior in project spaces
follows the [Code of Conduct](./CODE_OF_CONDUCT.md), and security
issues are reported privately under the
[Security Policy](./SECURITY.md). External audit findings are
likewise validated independently — reproduced before they are fixed,
re-probed after — before they are credited.

[`AGENTS.md`](./AGENTS.md) holds working instructions for automated
coding agents used in this repository. Human contributors do not need
to read it: this guide, the approved design documents, and the build
and testing guides are the contribution path. If you do use an agent,
point it at that file.
