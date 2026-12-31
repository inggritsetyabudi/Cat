#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"
#include "claw_semantic/type_checking/drop_replace_summary.h"

namespace claw::frontend {

// Indirect whole-value replacement inside `drop`
// (integrasi69 residual, integrasi70 cross-module).
// The direct form `self = ...` inside
// `implements T with Drop` is rejected in
// sema_statements.cpp (CAT0109): the replacement's
// user drop would never run. The same danger through
// a helper, method, generic or transitive helper,
// alias, closure parameter, bound dispatch, or an
// unknown callee is decided by the may-replace
// summary in drop_replace_summary.cpp, computed to a
// fixpoint over this module's bodies plus the proven
// summaries imported callees carry on their
// signatures (workspace and stdlib alike). An
// imported helper that only mutates fields therefore
// proves exact, one that replaces whole reports
// exactly one CAT0109 here, and a `fn`-valued or
// otherwise unproven callee handed the whole
// `ref mut self` stays conservatively rejected by
// the same named diagnostic.

void SemanticAnalyzer::checkDropWholeReplacement(
    const ModuleDecl* module) {
    if (!module) {
        return;
    }
    const DropReplaceContext context =
        dropReplaceContextFromImports(importedBindings);
    const DropReplaceSummaries summaries =
        computeDropReplaceSummaries(module, context);
    forEachDropWholeReplaceSite(
        module, context, summaries,
        [this](const AstNode* site) {
            reportError(
                site,
                "The whole value cannot be replaced "
                "inside its own `drop`: the replacement "
                "would never be dropped. Hint: mutate "
                "the fields to a sentinel instead, for "
                "example `self.fd = -1`, and let the "
                "fields drop after `drop` returns.",
                "CAT0109");
        });
}

} // namespace claw::frontend
