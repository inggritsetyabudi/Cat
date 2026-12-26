# Review fixes for the LLVM-default milestone (13 Dec 2026)

Independent review of the combined milestone found two source-reachable
silent miscompiles and a set of hardening gaps. the ratified design direction:
fix everything; Cat from v0.1 to current is LLVM-based and compiles
itself, not dependent on clang. No syntax or ratified semantics
changed; no G2 label rose.

## Critical

- Spill-address cache is now path-aware in both the direct builder and
  the text emitter: a spill is reused only within the block that
  stored it, and the SSA value is never erased, so a payload binding
  used in both `if` arms spills on its own path. Regression fixture
  `revise_spill_branch_payload.cat` (was garbage output + segfault).
- Static `Str` escapes decode exactly like string literals (the shared
  OIR root cause stored raw inner content), and string interning is
  keyed by decoded bytes in both backends. Fixture
  `revise_static_string_escapes.cat`.

## Hardening

- Staging files are unique and created exclusively in the output
  directory on every backend; publish is rename-only-on-success,
  symlink destinations are replaced not followed, prior executable
  mode is preserved, admission rejection creates no output directory,
  and only admission rejections get the boundary/rerun wording.
  Duplicate `--native-backend`/`--release` flags are errors.
- Admission verifies declared shape/choice layouts against the natural
  layout, CFG initialization/ownership state (double drop,
  use-after-drop, uninitialized use, moved-then-dropped),
  mutability/address rules for field/index stores and drops, entry
  pass kind, binding-identity collisions, `Maybe` structure for Str
  range views, and finite size/depth/expansion caps on types.
- Foreign boundary narrowed to the proven contract: `abi = "c"` with
  Int32/Int64/UInt32/UInt64/USize/Float32/Float64 scalars.
- CRT discovery covers Fedora/RHEL and Arch layouts and dotted GCC
  versions, requires a complete GCC installation (including libgcc_s),
  and keeps Debian/Ubuntu first. Fedora/Arch paths are implemented
  from documented install layouts, not yet proven on those distros.
- Gate claims made true: direct sweep harness committed and registered
  in product ctest, no-LLVM rejection executed by its own ctest, CI
  product + product-sanitizer jobs with pinned-SHA SDK provisioning,
  frontend runner counts its cases, rejection fixtures pin specific
  diagnostics, defect fixtures pin the trap signal, Span construction
  bound pinned by rejection fixture. Test artifacts are gitignored
  generated outputs; the on-disk inspection workflow is unchanged.
