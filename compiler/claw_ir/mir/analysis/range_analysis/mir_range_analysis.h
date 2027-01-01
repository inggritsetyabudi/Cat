#pragma once

// Static overflow analysis (stage 1+2): interval ranges over MIR
// integer values. A Panic overflow tag is relaxed to None only
// when the interval proof shows the mathematical result fits the
// result type on every path; the policy itself never changes
// (PRD section 22 point 13: a backend may drop a guard it proves
// unreachable). No surface: no syntax, flag, or annotation.
//
// Stage 1 facts: literals, type ranges, widening casts, modulo
// bounds, len/capacity non-negativity, branch refinement from
// comparisons. Stage 2 facts: scan induction ranges (range and
// container element intervals) and bounded accumulation over a
// scan whose iteration count and element interval are both
// proven (container facts from literal + push construction).
// Anything unproven keeps the full type range, so foreign/raw
// results, checked_*/wrapping_*/saturating_* builtins, and
// unknown calls never lose their guard by accident.

#include "claw_ir/mir/mir.h"

namespace claw::frontend::mir_analysis {

// Relax proven-unreachable overflow guards in place.
void relaxProvenOverflowChecks(MirProgram& program);

} // namespace claw::frontend::mir_analysis
