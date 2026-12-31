# Cat documentation

Cat (C@) is a systems language in development, built around **Fast, Safe,
Simple**. Claw is the compiler. This documentation separates what you can use
on the current implementation baseline from what the approved design intends
to provide.

## Start here

If you are new to Cat, read the [project overview](../README.md),
[build Claw](getting_started/BUILDING.md), and try the complete first
program. Then use the [language reference](../spec/SPEC.md) for current rules and
the [CLI reference](getting_started/CLI.md) to check, inspect, and compile
your code.

| Goal | Guide |
| --- | --- |
| Understand the project and run a first program | [README](../README.md) |
| Read current syntax, semantics, and restrictions | [SPEC](../spec/SPEC.md) |
| See every syntax form with its native/check/rejected status | [Syntax appendix](language/syntax-appendix.md) |
| Install a toolchain and compile the compiler | [Building](getting_started/BUILDING.md) |
| Use commands, output files, and `claw doc` | [CLI reference](getting_started/CLI.md) |
| Packages, Paw, `paw.lock`, and the `.claw`/`.paw` layout | [Packages](getting_started/PACKAGES.md) |
| See what is implemented and what remains partial | [Implementation status](compiler/STATUS.md) |
| Understand ownership without lifetime jargon | [Ownership](ownership/README.md) |
| Understand compiler layers, ABI, and runtime | [Architecture](ARCHITECTURE.md) |
| Reproduce tests and inspect artifacts | [Testing](compiler/TESTING.md) |
| Contribute a focused, evidence-backed change | [Contributing](../CONTRIBUTING.md) |

## Design versus implementation

The approved design lives in [docs/design/](design/README.md):

1. [PRD.md](design/prd/PRD.md) defines language decisions.
2. [PRD-CHANGES-v0.1-to-v1.0.md](design/prd/PRD-CHANGES-v0.1-to-v1.0.md) defines pre-v1 staging and acceptance evidence.
3. [ROADMAP-v1-plus.md](design/roadmap/ROADMAP-v1-plus.md) defines post-v1 sequencing and deliberately deferred work.

Those sources retain their authority and acceptance markers. This guide does
not amend them. Compiler code, tests, and dated
[changelogs](changelog/README.md) determine implementation status; the
[status page](compiler/STATUS.md) is the one human summary. A ratified
design, a milestone label, or a semantically registered method is not proof
of end-to-end native support.

The former `revise/` summaries are preserved in
[docs/design/archive/](design/archive). The
[ideas archive](archive/ideas/README.md) and legacy summaries provide
historical context; conflicting old syntax or completion labels must not
override the current approved design or compiler evidence.

## Compiler notes

- [Compiler directory map](../compiler/README.md).
- [Builtin method implementation audit](compiler/builtin-methods.md).
- [Diagnostic codes](compiler/diagnostic-codes.md) — the stable
  `CATxxxx` families, including the `CAT01xx` semantic taxonomy.
- [Frontend syntax inventory](compiler/frontend-syntax-inventory.md) and
  [syntax-form inventory](compiler/syntax-form-inventory.md); the
  per-form status summary is the [syntax appendix](language/syntax-appendix.md).
- [Frontend safety status](compiler/frontend-safety-status.md).
- [Memory-safety invariants](design/memory-safety-invariants.md) — the
  safety theorem Cat targets, per-layer invariants, trusted base, and
  the explicit limits and open gaps (a written formal argument, not a
  machine-checked proof).
- [Native LLVM migration notes](compiler/native-llvm-migration.md) and the
  [v0.1–v0.3 acceptance matrix](compiler/v0.1-v0.3-acceptance-matrix.md) —
  dated records; current status is the [status page](compiler/STATUS.md).
- [Contributing](../CONTRIBUTING.md) — how to propose, build, test, and review a change.

Some older compiler notes describe the tested subset or toolchain as of
their own update. Use the current [workflow](../.github/workflows/ci.yml),
compiler driver, and test assertions to resolve implementation questions;
use the canonical design documents to resolve intended language direction.

## Examples and documentation checks

Complete `cat` fences in the public guides (README, SPEC, BUILDING) are
compile-and-run tested on the product default by the
`public-examples-default` ctest in a product build. The `library.cat`
example in the CLI reference is a `claw doc` example, not a runnable
program. Inline snippets illustrate syntax and are not standalone programs.
Shell paths such as `/path/to/hello.cat` are placeholders to replace
locally. The PRD doc-test runner targets the canonical PRD and distinguishes
accepted examples, expected errors, and skipped proposals; it does not scan
every public guide. See [Testing](compiler/TESTING.md) for the exact runner
boundaries.
## Documentation language

Repository documentation is written in English: the README, these guides,
`spec/`, and compiler directory notes. Two bounded exceptions remain, and
neither is a second documentation language:

- Dated files under `docs/changelog/` are historical evidence written at the
  time; they are not silently rewritten. New changelog entries are written
  in English.
- Machine-read markers keep their exact spelling because tools validate
  them: the G2 ledger labels `[diusulkan]` / `[diputuskan]` /
  `[diterima compiler]` ("proposed" / "decided" / "accepted by the
  compiler") and the PRD summary marker `Ringkas:`. Renaming them is a
  coordinated ledger/validator change, not a documentation edit. Link
  anchors into not-yet-translated design documents likewise keep their
  current slugs until those documents are translated.

Large internal design documents that predate this policy were translated
in slices; the last active document, the G2 ledger
`docs/design/FEATURE-STATUS.md`, moved with the ledger slice. What
remains untranslated is historical only: the summaries under
`docs/design/archive/` and `docs/archive/`, which are preserved as
evidence of their time and are not rewritten.
