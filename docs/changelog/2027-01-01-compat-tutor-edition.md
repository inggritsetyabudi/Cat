# Compatibility tutor example names a known edition

The parser carried two copies of the `@since`/`@deprecated`
tutor example, and they had drifted: the field-validation
diagnostics showed `edition = "0.4"`, while the six
annotation-syntax diagnostics (bare `@since`, `@since()`,
missing/duplicate/non-string fields, and friends) tutored
`edition = "2026"` — an annual name this compiler itself
rejects while Cat is 0.x, where editions are named by
language version and annual names start at 1.0.

Both copies are replaced by one `compatAnnotationForm`
helper in the parser, derived from the compat policy table
(`currentEdition()`, its language version, and
`nextBreakingRelease`), so the example can never again name
an edition or version the compiler rejects. The rendered
forms are unchanged where they were already right:
`@since(version = "0.4.0", edition = "0.4", description =
"...")` and `@deprecated(since = "0.4.0", removed_in =
"0.5.0", replacement = "...", description = "...")`.

The compat CLI suite now pins the tutor text itself for
bare `@since` and `@since()`: the current-edition example
must appear and `edition = "2026"` must not. The legitimate
negative that rejects an annual project edition is
untouched.

Gate (product Release, clang 18.1.3 + LLVM 23.1.3, on top of
the `.chars_count()` union): build rc0, 0 warnings;
frontend 2211 counted cases; compat suite 35 checks; doc
tests 83 OK; ctest 25/25; `run_all_tests.sh` rc0 (27
suites, coverage-fuzz harness skipped loudly as usual).
