# Contributing to C@

Thank you for contributing to C@ and the Claw compiler. This repository is an active language and compiler project: a useful change is one whose design, implementation, tests, diagnostics, and documentation agree about the supported subset.

## Authorship and AI-assisted development

C@ is an author-led project. **Inggrit Setya Budi** is the author and
maintainer: the language design, ratified decisions recorded in the
PRD, supervision of the work, and final review are the author's.
Implementation and audit work in this repository is AI-assisted under
that supervision. That assistance is stated plainly here rather than
hidden, and it changes nothing about the evidence bar:

- Assisted output — code, tests, or documentation — is a proposal
  until it passes the same gates as any other change: build, the
  relevant frontend/native/CLI suites, fuzz and adversarial probes
  where the slice touches ownership or diagnostics, documentation
  guards, and Linux CI.
- A feature is claimed as implemented only where code and tests prove
  it; staged or unproven behavior stays labeled as such, whoever or
  whatever produced the slice.
- Material semantic or syntax changes need maintainer ratification
  recorded as a design decision before implementation; proposals stay
  marked as proposals until then.
- External audit findings are validated independently (reproduced
  before they are fixed, re-probed after) before they are credited.

Contributors are welcome under the same rules, with or without AI
assistance: disclose material assistance in the pull request, keep
the change focused, and bring evidence, not assertions.

## Before you start

Read the repository rules in [`AGENTS.md`](./AGENTS.md) first. The design authority is, in order of practical use:

1. [`docs/design/prd/PRD.md`](docs/design/prd/PRD.md) — approved language-design decisions.
2. [`docs/design/prd/PRD-CHANGES-v0.1-to-v1.0.md`](docs/design/prd/PRD-CHANGES-v0.1-to-v1.0.md) — staged changes and acceptance evidence.
3. [`docs/design/roadmap/ROADMAP-v1-plus.md`](docs/design/roadmap/ROADMAP-v1-plus.md) — explicitly staged post-v1 work.
4. Compiler code, tests, and [`docs/changelog/`](./docs/changelog/) — evidence of what is actually implemented.

The PRD describes intended design; it is not, by itself, proof that a feature is implemented. Do not promote a roadmap item, legacy syntax, or an idea into the current language without an approved decision. If approved documents conflict, follow the latest explicit decision; if the conflict is unresolved, document it as a conflict rather than inventing a third design.

For the public project overview, see [`README.md`](./README.md). The documentation also provides the [language reference](./spec/SPEC.md), [build guide](./docs/getting_started/BUILDING.md), [CLI reference](./docs/getting_started/CLI.md), and [implementation status](./docs/compiler/STATUS.md).

## What makes a good change

- Keep revised syntax and current safety rules intact; do not reintroduce legacy forms.
- Complete a meaningful feature end-to-end where applicable: parser/AST, semantic analysis, ownership and borrowing, IR, native flow, tests, and docs.
- Keep staged or unsupported behavior explicit. Do not describe a feature as complete unless code and tests support the claim.
- Prefer focused changes. Avoid unrelated formatting churn and do not modify generated or intentional test artifacts merely to make a diff quiet.
- Add or update regression tests at the narrowest relevant layer, then run the complete suite when practical.
- Every individual repository change needs its own new Markdown file in `docs/changelog/`. For documentation work, use a separate entry for each changed document. Follow the existing dated format: describe the change, its boundary, and the validation actually run. Do not recursively create changelogs for changelog entries themselves.

## Branches and pull requests

The normal contribution path is a branch with a pull request:

1. Create a focused branch from the current `main`.
2. Make the smallest coherent change, including tests and documentation.
3. Build and test locally using the commands below.
4. Inspect `git diff` and `git status`; confirm that only intended files changed.
5. Open a pull request with a concise summary, design authority, test commands, and any known limitations.
6. Address review comments and keep the branch current enough for CI to be meaningful.
7. Merge only after required review and CI checks are green.

Direct commits to `main` are an exception requiring explicit maintainer authorization for that task. They do not change the normal pull-request workflow. Automated or assisted editing should commit or push only when that action is explicitly authorized.

A useful pull request description should state:

- **Intent:** what problem the change solves.
- **Authority:** the relevant PRD section, accepted decision, issue, or explicit staged boundary.
- **Implementation:** which compiler layers or documents changed.
- **Verification:** exact commands run and their result.
- **Artifacts/limitations:** generated `.ll`/`.exe` outputs, platform differences, or tests not run.

## Local build

[Building Claw](./docs/getting_started/BUILDING.md) is the single canonical build guide — toolchain requirements, the exact LLVM 23.1.3 SDK, and per-platform commands live there and are not copied here. The short version:

- **Product build (CMake default, GNU/Linux x86_64):** configure from the repository root with `-DCLAW_LLVM_CONFIG=/path/to/llvm-23.1.3/bin/llvm-config`; `claw build` then uses the only backend, `llvm-direct-lld`, with no external `clang` and no backend-selection flag.
- **Explicit no-LLVM frontend-only variant:** configure with `-DCLAW_WITHOUT_LLVM=ON`. Check/fmt/doc/mir-check and IR inspection work there; native build/run are rejected honestly (rebuild with the exact LLVM SDK 23.1.3). It is also built by CI on Linux. Windows has no native backend until a product Windows backend exists and Windows CI is parked disabled. The legacy clang backend path and the C runtime were retired on 2026-12-20 (Fase 3); there is no backend-selection flag (unknown options are generic errors). Configuring without either the SDK path or `-DCLAW_WITHOUT_LLVM=ON` fails on purpose — there is no silent fallback.
- Set `CLAW_EXE` to the absolute path of the binary you just built before running tests, so a runner never picks an older binary from another build directory.

CI sets `core.autocrlf=input` before checkout. Prefer a repository-local setting when needed (`git config --local core.autocrlf input`), inspect existing line endings, and avoid unrelated normalization or global configuration changes.

## Tests and evidence

The complete test entry point is [`compiler/claw_tests/run_all_tests.sh`](compiler/claw_tests/run_all_tests.sh). It runs documentation tests, documentation-command tests, frontend tests, OIR golden tests, backend LLVM tests, native executable tests, and CLI build-status tests. Layer-specific commands and artifact handling are documented in [`docs/compiler/TESTING.md`](./docs/compiler/TESTING.md).

Before submitting, run at least the suite relevant to the change and preferably the complete suite. Set `CLAW_EXE` when the compiler is not in the script's default build location. The scripts fail fast and return a non-zero status for missing executables, unexpected diagnostics, output mismatches, or failed assertions.

Backend tests intentionally retain LLVM output in `compiler/claw_tests/codegen/backend/artifacts/`. Native tests intentionally retain LLVM and executable output in `compiler/claw_tests/codegen/native/artifacts/`. These directories are generated locally, not published documentation links. Inspect these files when diagnosing a failure; do not treat their presence as accidental clutter.

## Review checklist

- [ ] The change follows `AGENTS.md` and an approved design source.
- [ ] Current syntax and staged boundaries are preserved.
- [ ] Tests cover both the expected behavior and important rejection/diagnostic cases.
- [ ] Linux commands are applicable, or the platform limitation is explained (Windows has no native backend yet; Windows CI is parked disabled).
- [ ] `CLAW_EXE`, generated artifacts, and environment assumptions are documented where relevant.
- [ ] Documentation links resolve relative to the repository.
- [ ] The diff contains no unrelated source, design-status, or generated changes; each document has its own changelog entry.
- [ ] No commit was made unless explicitly authorized.
