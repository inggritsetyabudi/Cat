# spec/memory_model

Memory model today: [`SPEC.md`](../../spec/SPEC.md) /
[`docs/design/prd/PRD.md`](../../docs/design/prd/PRD.md); ownership contract in
[`spec/ownership/`](../ownership/README.md). The final Arena contract
is decided and accepted, not staged: `Arena[T]`/`Id[T]` per PRD
section 21 and the `Pool[T, N]` revision (identical API, inline
fixed-capacity storage, native lowering on the default backend, plus
`static` Pool with a no-drop payload through `take()`) per PRD
section 22 point 14. Normative contract: [`arena.md`](arena.md);
implementation state: [`docs/compiler/STATUS.md`](../../docs/compiler/STATUS.md).
