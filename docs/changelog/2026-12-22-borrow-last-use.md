# Dataflow borrow: last-use release (2026-12-22)

The borrow specification is dataflow: PRD section 9 defines a
borrow as active from its creation until its last use
(liveness), and PRD section 22 point 5 repeats it for `Span`.
The MIR borrow gate already proved that liveness property over
the CFG, but the AST ownership checker was lexical: it rejected
owner mutation, a second borrow, or `Vec.push` after a view's
last read merely because the carrier binding was still in
scope.

This slice makes the AST checker release a lexical borrow at
the carrier binding's last use, at statement granularity
(`compiler/claw_ownership/ownership_liveness.cpp`). Programs
that now check (and run on the default backend): mutating the
owner and borrowing it again after a `ref mut` carrier's last
read, `data.push(...)` after a `Span`'s last read, a
loop-local carrier whose owner changes later in the same
iteration, a view used only in one branch while the owner
changes in the other, and an early return of the view followed
by owner mutation on the fallthrough path
(`revise_borrow_last_use.cat`).

Conservative guards keep every previously rejected unsafe shape
rejected: a carrier used again after the owner change, a
carrier mentioned inside a closure body (it can run at any
later call), a carrier defined outside a loop/scan body and
reused by the next iteration, and a token shared with another
live binding through pick/try carrier inheritance never
release early. Branch joins union active borrows, so releasing
on the path where the carrier is dead cannot hide the borrow
on a path where it is still used after the join. Release is by
exact borrow id, so two shared borrows of one owner cannot drop
each other's token.

Gate (local, Linux x86_64, LLVM SDK 23.1.3): frontend runner
885 counted cases pass (881 before, +4 new); product ctest
11/12 with `native-direct-integration` hitting its 240 s
timeout under parallel-work CPU contention and passing on a
direct rerun of the same script (rc=0); the new fixture runs
exact on the default backend in debug and release, and
`claw mir-check` on it reports definite=0 with 5 tracked
borrows and 0 untracked.

Honest residual: release is statement-granular and name-based.
A carrier whose last use textually follows the conflicting
statement on a disjoint branch (the swapped-branch shape), a
shadowed same-name carrier, and a carrier whose lexical token
was already dropped by a branch merge stay lexical rejects.
Field-path precision and call-returned borrow provenance at MIR
level are unchanged. `G2-PLAN-M07` (dataflow borrow checker)
stays `[diputuskan]`; this is one tested slice of it, not the
completed CFG checker.
