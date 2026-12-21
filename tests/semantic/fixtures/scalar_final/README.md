# Scalar final fixtures (PRD section 22, points 12-13)

Char is one Unicode scalar value, String/Str are UTF-8 and cannot be
indexed by an integer, Unit `()` is a storable value, integer overflow
panics in every mode, and `checked_*` / `wrapping_*` / `saturating_*`
choose the other behaviours explicitly. Stored Unit values and
Unit collection elements lower natively in the default backend
(one-byte dummy slot stride), as do the explicit arithmetic
methods, the safe conversion `x.to[T]()`, and the operator
overflow checks.
