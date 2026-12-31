# Integrasi69 residual: indirect Drop whole replacement, bound-extraction reassign one diagnostic — 2026-12-31

Lane residual on integrasi68 (`95f032d8`). Two
recorded residuals closed: replacing the whole
value inside `drop` through a `ref mut` helper
was not rejected (only the direct `self = ...`
form reported `CAT0109`), and a bound extraction
whose container was reassigned while the carrier
lived reported two `CAT0202` for one guarded
element (the Koda i60 n05/n06 exactness shape).
Probing the basis binary first confirmed both:
nine indirect replacement forms passed `check`,
and each bound-extraction reassign form reported
exactly two `CAT0202` (four for two makers). No
syntax, appendix, or ledger change; the stdlib
surface names stay provisional, and `File.size()`
on a seekable non-regular file stays the end
offset until the `stat` form is decided.

## Indirect whole replacement inside `drop`

A new sema pass (`sema_drop_replace.cpp`)
computes, to a least fixpoint over the module's
own bodies, which `ref mut` parameters (a method
receiver counts as parameter 0) a body may
replace whole: assigning a whole value to the
parameter or an alias of it (plain carrier copy,
if/pick tail, shadowing tracked lexically),
forwarding it to a callee whose matching
parameter may be replaced, calling a method on
it whose receiver may be replaced, or handing
it to a callee this module cannot prove
non-replacing (an imported or `fn`-valued
callee, an unresolved bound dispatch). A `Drop`
body is then walked with a reporter: every site
that may replace the whole `self` value reports
the direct form's `CAT0109`, once per site —
helper, method, transitive, generic, conditional,
and recursive helpers, alias assignment, closure
parameter, bound dispatch, unknown apply, and an
imported generic helper are each exactly one.

Field mutation and whole field replacement never
mark a parameter, because the fields drop after
`drop` returns: a sentinel helper
(`guard.id = -1`), a transitive sentinel, a
sentinel method, a closure-parameter sentinel,
and `replace_inner(ref mut self.inner)` (the old
field drops, the replacement field drops after
the user drop) stay exact, as does whole
replacement through a helper outside `drop` and
replacing a shadowing alias of a disjoint local
inside `drop`. Alias laundering through
aggregates needed no tracking: storing a
`ref mut` carrier in a shape field, tuple, Vec
element, or `Maybe` payload, returning a
`ref mut` view from a safe function, and
assigning through a captured alias in a closure
were already rejected by the type rules on the
basis. `spec/SPEC.md` now states the indirect
forms beside the direct one.

## One diagnostic per guarded element

A bound extraction splits one guarded element
between its container and the keeping place, so
reassigning the container and dropping, consuming,
assigning over, or helper-clearing the keeping
place before the carrier's last use are the same
danger in either order. The stored-element guard
report is now claimed once per carrier across
the root-assign, place-assign, move, helper-drop,
provenance-parameter, and scope-exit sites: the
first site reports and records the carrier, later
restatements of the same element are suppressed,
and a second guarded element (a second maker, in
the same or a sibling container) still reports
at its own site — two makers are exactly two
`CAT0202`, never four and never one. The legal
neighbours stay exact: an emptied extraction may
reassign its container while the carrier lives,
and a two-element extraction may reassign and
drop the keeping place once the carrier is
finished.

The integrasi62 scan/`try_span` residual family
named beside these was re-probed on the basis
and is already exact (closed at integrasi63):
a side scan or branch scan over a `ref Vec`
parameter before an unconditional store passes
at an empty and at an unknown-count call site.

## Fixtures

One native legal fixture
(`revise_i69_residual_native.cat`, 40 stdout
lines, exact debug and `--release`, mir-check
definite=0) covering the sentinel helper/method/
transitive/closure forms, whole field replacement,
whole replacement outside `drop`, and the emptied
and finished-carrier extraction reassigns, plus a
check-pass shadowing-alias fixture. Twenty-one
check-fail fixtures: thirteen exactly one
`error[CAT0109]` (including the imported-helper
workspace), seven exactly one `error[CAT0202]`,
and the two-makers fixture exactly two
`error[CAT0202]`, enforced by exact-one and
exact-count harness forms.

## Gate

- Toolchain drift found and restored first
  (`restore-toolchain.sh` rc=0: clang/clang++
  18.1.3, ninja, GL headers; `libzstd.a` restored
  from the local deb extract).
- Product build rc=0 with clang++-18 + LLVM SDK
  23.1.3, `build-i69/claw`.
- Frontend suite full: `[frontend/pass] 2179
  counted cases` rc=0 (2156 basis + 23 i69).
- Mir-check suite rc=0, including the i69
  fixture (definite=0).
- `ctest` 21/21 (20 passed in the full run;
  `native-object-api` was Not Run because only
  the `claw` target was built, then passed on
  rerun after building all targets), including
  `native-direct-integration` with the i69
  fixture exact debug and `--release`.
- `run_all_tests.sh` rc=0 full (sanitizer clang
  pinned to the LLVM SDK, runtime IR pinned to
  the build helper).

## Honest residual

- An imported helper handed the whole
  `ref mut self` inside `drop` is rejected
  conservatively even when it only touches
  fields: its body is not visible at the call
  site and no cross-module may-replace summary
  exists yet. The same holds for a `fn`-valued
  callee and an unresolved bound dispatch whose
  implementation only mutates fields.
- A derived/builtin contract method name
  (`show`, `hash`, `equal`, `default`, `clone`)
  on a concrete receiver inside `drop` is
  exempt as derived; a hand-written local
  implementation of the same name is judged by
  its body, and the same names on a type
  parameter mark as bound dispatch.
- `File.size()` on a seekable non-regular file
  still returns the end offset until the author
  decides the `stat` form, and the stdlib 0.4
  surface names stay provisional.
