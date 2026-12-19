# Scalar final fixtures (PRD section 22, points 12-13)

Char is one Unicode scalar value, String/Str are UTF-8 and cannot be
indexed by an integer, Unit `()` is a storable value, integer overflow
panics in every mode, and `checked_*` / `wrapping_*` / `saturating_*`
choose the other behaviours explicitly. Native lowering of stored
Unit values is staged by name at direct admission; the explicit
arithmetic methods and the operator overflow checks lower in the
default backend.
