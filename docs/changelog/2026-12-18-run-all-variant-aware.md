# run_all variant-aware + Windows python package (2026-12-18)

CI PR #39: product LLVM jobs green; legacy no-LLVM jobs failed because
`compiler/claw_tests/run_all_tests.sh` suites assumed the product default backend.
Fix: run_all detects the variant from `claw --version`; the composition
product-default assertion runs only for product (and is now also product
ctest `composition-default`), with a recorded skip on no-LLVM. Every other
native build in the suite pins `--native-backend=clang` explicitly
(lexer-comment, pattern oracle, negative composition, inline value errors,
float target, terminal contract, build UX, Windows stack probe for the
no-LLVM fixed compiler).
Windows workflows install `mingw-w64-ucrt-x86_64-python` instead of the
MSYS `python` package (file-evidence fix for exit 127; not yet proven on
a runner).
Gate: both variants build with zero warnings; no-LLVM ctest 1/1 and
run_all pass; product ctest (excluding sweep) 6/6 including
composition-default and run_all pass with 8/8 default assertions.
