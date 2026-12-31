#pragma once

#include "claw_semantic/type_checking/types.h"

#include <cstddef>
#include <functional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace claw::frontend {

struct AstNode;
struct FnDecl;
struct ModuleDecl;

// Whole-value may-replace summaries (integrasi69
// residual, integrasi70 cross-module). Replacing the
// whole value inside its own `drop` is CAT0109: the
// replacement's user drop would never run. The direct
// `self = ...` form is reported in sema_statements.cpp;
// the indirect forms -- a helper, method, generic or
// transitive helper, alias, or closure handed the whole
// `ref mut self` -- are decided by a summary of which
// `ref mut` parameters (a method receiver counts as
// parameter 0) a body may replace whole.
//
// One walker computes that summary for a module's own
// bodies to a least fixpoint. Callees in other modules
// (workspace or stdlib) contribute the proven summary
// their export walk stamped on their signature
// (FunctionSignature::mayReplaceParams), so an imported
// helper that only mutates fields proves exact and one
// that replaces whole still reports exactly one
// CAT0109 at the `drop` call site. A callee with no
// proven summary -- a `fn`-valued parameter or binding
// whose value is not a tracked literal/alias, a bound
// contract dispatch, a foreign or opaque dependency
// signature -- may replace any whole value handed to
// it, conservatively. Field mutation and whole field
// replacement never mark a parameter: the fields drop
// after `drop` returns.
//
// The same computation serves both sides of a module
// boundary: the workspace export walk stamps exported
// signatures with it, and semantic analysis reports
// `drop` bodies with it, so the two can never drift.

// Proven summary of one callable defined in another
// module, keyed the way this module writes the call.
struct DropReplaceExternalSummary {
    bool proven = false;
    std::set<size_t> mayReplace;
};

// Everything a module may call that it does not define,
// as written in that module: imported free functions by
// their (possibly aliased) import name, module-qualified
// functions by module binding name then item name, and
// imported methods by `Type.method` with the type as
// written (import alias included).
struct DropReplaceContext {
    std::unordered_map<std::string,
                       DropReplaceExternalSummary>
        importedFns;
    std::unordered_map<
        std::string,
        std::unordered_map<std::string,
                           DropReplaceExternalSummary>>
        moduleFns;
    std::unordered_map<std::string,
                       DropReplaceExternalSummary>
        importedMethods;
    // Module-qualified associated methods, by module
    // binding name then `Type.method` as exported:
    // `helper.Janitor.clean(...)`.
    std::unordered_map<
        std::string,
        std::unordered_map<std::string,
                           DropReplaceExternalSummary>>
        moduleMethods;
};

// Build the context from a module's imported bindings:
// free-function signatures, module items, exported
// inherent methods, and exported contract
// implementations (keyed by the binding's written type
// name). Same-key summaries merge soundly: proven only
// when every contributor is proven, may-replace the
// union.
DropReplaceContext dropReplaceContextFromImports(
    const std::vector<ImportedBinding>& bindings);

// May-replace set per body-bearing declaration of the
// module (free functions and methods, shared or
// private), by declaration identity.
struct DropReplaceSummaries {
    std::unordered_map<const FnDecl*, std::set<size_t>>
        byDecl;
};

DropReplaceSummaries computeDropReplaceSummaries(
    const ModuleDecl* module,
    const DropReplaceContext& context);

// Walk every builtin `Drop` body in the module and
// report each site that may replace the whole `self`
// value, once per site. The direct `self = ...`
// statement is excluded: sema_statements.cpp reports
// it with the same diagnostic.
void forEachDropWholeReplaceSite(
    const ModuleDecl* module,
    const DropReplaceContext& context,
    const DropReplaceSummaries& summaries,
    const std::function<void(const AstNode*)>& report);

} // namespace claw::frontend
