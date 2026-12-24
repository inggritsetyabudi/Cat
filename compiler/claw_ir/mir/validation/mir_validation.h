#pragma once

// Structural MIR validation plus the shared finding type for every
// MIR check (validation and the ownership dataflow analyses).
//
// Severity contract:
//   - Definite: the defect holds on every path / by construction.
//     Structural/move/drop definites are compiler bugs; borrow
//     conflicts and borrow-closure parameter escapes are user
//     errors the AST pass could not see and are framed as
//     ownership diagnostics. The pipeline gate at the MIR ->
//     LIR boundary refuses to lower past either.
//   - Note: possible defect, dead code, or a shape lowering tolerates
//     today. Reported by `claw mir-check`, never enforced, so the
//     honest boundary of what is proven stays visible.
//
// Messages are internal diagnostics. They name the binding and the
// problem; they never use lifetime vocabulary, per the language
// contract that lifetimes stay inside the compiler.

#include "claw_ir/mir/analysis/mir_cfg.h"
#include "claw_ir/mir/mir.h"

#include <cstddef>
#include <string>
#include <vector>

namespace claw::frontend::mir_analysis {

enum class MirFindingSeverity {
    Note,
    Definite,
};

struct MirFinding {
    MirFindingSeverity severity = MirFindingSeverity::Note;
    // Stable machine-readable code, e.g. "double-drop".
    std::string code;
    std::string moduleName;
    // Source file of the module the finding came from
    // (MirModule::sourcePath, stamped by checkMirProgram); empty
    // when unknown, and the diagnostic then falls back to the
    // entry file. Carried on the finding itself so no caller has
    // to rebuild a module-name -> path map, and two modules that
    // share a name still point at their own files.
    std::string sourcePath;
    std::string functionName;
    std::string blockLabel;
    IrSpan span;
    // Binding identity ($local.binding.N) when the finding is about
    // one tracked binding; empty for structural findings.
    std::string bindingKey;
    std::string message;
};

struct MirCheckStats {
    size_t functions = 0;
    size_t blocks = 0;
    size_t edges = 0;
    size_t trackedBindings = 0;
    size_t trackedDrops = 0;
    // Drop instructions with no binding identity (temporaries):
    // counted so the untracked share is never silently claimed.
    size_t untrackedDrops = 0;
    // Move/borrow analysis coverage, same honesty contract.
    size_t movesInferred = 0;
    size_t untrackedCallArgs = 0;
    size_t untrackedReceivers = 0;
    // Stamped consuming pick/try scrutinees and scan borrows the
    // dataflow now tracks (coverage, same honesty contract).
    size_t scrutineeConsumes = 0;
    size_t scanBorrows = 0;
    size_t trackedBorrows = 0;
    size_t untrackedBorrowBindings = 0;
};

struct MirCheckResult {
    std::vector<MirFinding> findings;
    MirCheckStats stats;

    size_t definiteCount() const;
    size_t noteCount() const;
};

// Structural checks for one function against its CFG: duplicate or
// missing labels, unresolved targets, instructions after a
// terminator, empty pick, unreachable blocks, duplicate temporary
// definitions.
std::vector<MirFinding> validateMirFunction(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg);

// Placeholder scan over one module: any "<...>" token left in a
// name, type, value, callee, label, or static initializer is a
// lowering placeholder that escaped into MIR ("<unknown>",
// "<unknown_init>", "<unsupported>", "<callee>", ...). Severity is
// Note, never Definite: no sema-accepted program is known to
// reach MIR with a placeholder today (the closure-field call
// result that once typed "<unknown>" now carries the declared
// field signature), so the finding keeps any future placeholder
// visible in `claw mir-check` without inventing a second staged
// diagnostic or blocking the LIR dump. Sealed lowering paths
// throw before producing placeholders; this scan is the safety
// net for the ones that still slip through.
std::vector<MirFinding> validateMirModulePlaceholders(
    const MirModule& module);

// Full check of a program: validation + drop/move dataflow and
// borrow-conflict check per function.
MirCheckResult checkMirProgram(const MirProgram& program);

// One line per finding plus a summary line; the `claw mir-check`
// report format, also used by tests. A finding with a source
// path prints at=<path>:<line>:<col>, the same shape the
// diagnostic formatter uses for check/build, imported modules
// included; a pathless finding (hand-built MIR) keeps bare
// line=/col=.
std::string formatMirCheckReport(const MirCheckResult& result);

// Pipeline gate: throws DiagnosticError when any definite
// finding exists (borrow conflicts as CAT0201/CAT0202 user
// diagnostics, the rest as internal compiler errors). Called at
// the MIR -> LIR boundary so build/lir/llvm all pass through it,
// and by `claw check` so check and build reject the same
// programs; `claw mir` stays a pure inspection dump and
// `claw mir-check` reports instead. Each finding carries its
// module's source path (MirFinding::sourcePath), so a finding
// in an imported module points at that module's file in every
// command, not the entry file.
void enforceMirCheck(const MirProgram& program);

} // namespace claw::frontend::mir_analysis
