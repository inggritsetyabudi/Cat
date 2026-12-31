# Integrasi70: cross-module Drop may-replace summary — 2026-12-31

Lane on integrasi69 (`b0219c30`). The recorded
residual: an imported helper handed the whole
`ref mut self` inside `drop` was rejected
conservatively even when it only touched fields,
because the may-replace summary was computed per
module only. No syntax, appendix, or ledger change;
the stdlib surface names stay provisional.

## Proven summary across module boundaries

The i69 walker now lives in one shared component
(`drop_replace_summary.cpp`) used by both sides of
a module boundary, so the two can never drift: the
workspace export walk stamps every exported
signature (free `share fn`, exported inherent
method, exported contract implementation) with
`FunctionSignature::mayReplaceParams` and
`mayReplaceProven`, computed to a least fixpoint
over the defining module's bodies plus the proven
summaries of the callees that module imports;
semantic analysis reports `drop` bodies with the
same computation over its own module plus its
imported bindings. Workspace and stdlib modules
travel the identical export path, so a stdlib
helper proves exactly like a workspace helper.

The summary is per parameter (a method receiver is
parameter 0): a generic helper that replaces only
its second parameter is legal handed the whole
value as its first and reports exactly one
`CAT0109` handed it as its second. Import aliases,
module-qualified calls (`helper.sentinel(...)`,
`helper.Janitor.clean(...)`), imported generic
methods, and transitive forwarding through another
module all resolve the same proven summary. Field
mutation and whole field replacement never name a
parameter, so a concrete field sentinel imported
from another module and a generic helper that only
reads through the carrier stay exact, and the
fields still drop after `drop` returns.

A callee with no proven summary stays
conservatively rejected by the same named
diagnostic: a `fn`-valued parameter or binding
whose value is not a tracked closure literal or
closure alias, an imported helper forwarding the
whole value to such a callee (its summary names
the parameter), a bound contract dispatch, and a
foreign or opaque dependency signature. Two
shadowing holes in the i69 walker are closed with
it: a `fn`-valued parameter shadowing a field-only
helper no longer borrows that helper's safe
summary, and a callable binding assigned anywhere
in the body is never tracked by its binding form
alone (a rebound replacing closure reports). An
operator dispatch on the whole `self` whose
implementation replaces its receiver whole also
reports at the operator site. A named `fn` is not
a value (`CAT0116`), so the local alias form is a
closure alias, which is tracked exactly.

## Fixtures

One native legal workspace
(`revise_i70_drop_imported_legal`, 19 stdout
lines, exact debug and `--release`, mir-check
definite=0) covering the generic touch,
per-parameter mark, import alias, closure alias,
module-qualified transitive forwarding, imported
generic method, transitive and direct concrete
field sentinels, plus check-pass closure-alias and
stdlib (`append_show`) neighbours. Nine check-fail
fixtures, each exactly one `error[CAT0109]` and no
other error: transitive imported replace, import
alias replace, module-qualified replace,
second-parameter replace, imported apply-unknown,
imported method replace, shadowed `fn`-value
replace, closure-reassign replace, and operator
replace. The i69 imported-replace fixture now
reports through the proven summary and stays
exactly one.

## Gate

- Toolchain drift found and restored first
  (clang/clang++ 18.1.3 and ninja back after the
  VM reset; `libzstd.a` restored from the local
  deb extract).
- Product build rc=0 with clang++-18 + LLVM SDK
  23.1.3, `build-i70/claw`.
- Frontend suite full: `[frontend/pass] 2191
  counted cases` rc=0 (2179 basis + 12 i70).
- Mir-check suite rc=0, including the i70
  workspace fixture (definite=0).
- `ctest` 21/21 (20 passed in the full run;
  `native-direct-integration` first failed on the
  new fixture's expected stdout -- the touch
  helper's local `Inner` drop line was missing
  from the expectation -- then passed on rerun
  with the corrected 19-line expectation),
  including the i70 fixture exact debug and
  `--release`.
- `run_all_tests.sh` rc=0 full (sanitizer clang
  pinned to the LLVM SDK; the unpinned first run
  failed at the native sanitizer probe because
  the PATH clang has no compiler-rt, an
  environment drift, not a test failure).

## Honest residual

- A bound contract dispatch whose implementation
  only mutates fields is still rejected
  conservatively inside `drop`: the summary is not
  yet an equation re-evaluated per instantiation
  the way the borrow-return may-set is. The same
  holds for a `fn`-valued callee whose actual
  closure only touches fields but is not a tracked
  literal or alias at the call site, and for a
  callable binding reassigned to a field-only
  closure before the call.
- A concrete field sentinel for the `Drop` type
  itself cannot be imported from another module:
  `Drop` is implemented in the type's defining
  module and a helper naming that type would form
  an import cycle, so the exact legal forms are
  the generic/per-parameter helpers and the field
  place sentinel above.
- `File.size()` on a seekable non-regular file
  still returns the end offset until the author
  decides the `stat` form, and the stdlib 0.4
  surface names stay provisional.
