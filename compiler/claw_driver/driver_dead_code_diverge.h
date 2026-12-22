#pragma once

// Shared divergence facts for the CAT0301 dead-code analyses
// (driver_dead_code.cpp and driver_dead_code_decls.cpp): which
// statements/blocks provably leave their block, from the AST
// alone. Both analyses prune the same dead branches and
// unreachable tails, so a use written only there keeps nothing
// alive in either.

#include "claw_frontend/ast/ast.h"

#include <optional>

namespace claw::driver::driver_detail {

// The value of a Bool literal condition (`true`, `false`, `not`
// of one); empty for anything that needs evaluation.
std::optional<bool> literalBool(const claw::frontend::Expr* expr);

bool exprDiverges(const claw::frontend::Expr* expr);
bool stmtDiverges(const claw::frontend::Stmt* stmt);
bool blockDiverges(const claw::frontend::BlockStmt* block);

} // namespace claw::driver::driver_detail
