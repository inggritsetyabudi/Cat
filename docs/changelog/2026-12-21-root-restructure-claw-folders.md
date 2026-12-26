# Root restructure: five folders, `claw_*` compiler areas

the ratified design direction (21 Dec 2026): the repository root exposed too many
folders. The root now holds only `stdlib/`, `src/`, `compiler/`,
`spec/`, and `docs/` (plus `.github/` for CI and the standard root
files). Design, changelog, and assets merged into `docs/`
(`docs/design/`, `docs/changelog/`, `docs/assets/`), `ARCHITECTURE.md`
moved to `docs/`, `SPEC.md` to `spec/SPEC.md`, and examples to
`src/examples/`.

Every compiler area is a `claw_*` folder inside `compiler/`:
`claw_frontend`, `claw_semantic`, `claw_ownership`, `claw_ir`,
`claw_backend`, `claw_driver`, `claw_native`, `claw_bootstrap`,
`claw_cmake`, and the former root folders `claw_runtime`,
`claw_tools`, `claw_scripts`, `claw_tests`. Include prefixes, CMake
source lists, test root computation (`parents[N]`, `CLAW_DIR`), CI
workflow paths, `.gitignore`, and documentation links were updated to
the new paths; historical changelog link targets that were already
broken before the move were left as recorded.

No language, syntax, or compiler behavior changed: this is a pure
move plus path-reference update, applied directly on `main` per
the ratified design direction after a full local gate.
