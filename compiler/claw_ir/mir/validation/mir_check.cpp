#include "claw_ir/mir/analysis/borrow_check/mir_borrow_check.h"
#include "claw_ir/mir/analysis/closure_escape/mir_closure_escape.h"
#include "claw_ir/mir/analysis/drop_analysis/mir_drop_analysis.h"
#include "claw_ir/mir/analysis/move_analysis/mir_move_analysis.h"
#include "claw_ir/mir/validation/mir_validation.h"

#include "claw_frontend/diagnostics/diagnostics.h"

#include <sstream>
#include <utility>
#include <variant>

namespace claw::frontend::mir_analysis {

size_t MirCheckResult::definiteCount() const {
    size_t count = 0;
    for (const MirFinding& finding : findings) {
        if (finding.severity == MirFindingSeverity::Definite) {
            ++count;
        }
    }
    return count;
}

size_t MirCheckResult::noteCount() const {
    return findings.size() - definiteCount();
}

MirCheckResult checkMirProgram(const MirProgram& program) {
    MirCheckResult result;
    const MirSignatures signatures = buildMirSignatures(program);
    for (const MirModule& module : program.modules) {
        // Every finding from this module carries the module's own
        // source file, so the enforced diagnostic points at the
        // defining file even when the module was imported.
        const auto appendFindings =
            [&result, &module](std::vector<MirFinding> findings) {
                for (MirFinding& finding : findings) {
                    if (finding.sourcePath.empty()) {
                        finding.sourcePath = module.sourcePath;
                    }
                    result.findings.push_back(std::move(finding));
                }
            };
        appendFindings(validateMirModulePlaceholders(module));
        for (const MirDecl& decl : module.decls) {
            const auto* fn = std::get_if<MirFunction>(&decl);
            if (!fn) {
                continue;
            }
            const MirCfg cfg = buildMirCfg(*fn);
            ++result.stats.functions;
            result.stats.blocks += fn->blocks.size();
            result.stats.edges += cfg.edges.size();
            appendFindings(validateMirFunction(module.name, *fn, cfg));
            MirDropAnalysisResult drops = analyzeMirDrops(module.name, *fn, cfg);
            result.stats.trackedBindings += drops.trackedBindings;
            result.stats.trackedDrops += drops.trackedDrops;
            result.stats.untrackedDrops += drops.untrackedDrops;
            appendFindings(std::move(drops.findings));
            MirMoveAnalysisResult moves =
                analyzeMirMoves(module.name, *fn, cfg, signatures);
            result.stats.movesInferred += moves.movesInferred;
            result.stats.untrackedCallArgs += moves.untrackedCallArgs;
            result.stats.untrackedReceivers += moves.untrackedReceivers;
            result.stats.scrutineeConsumes += moves.scrutineeConsumes;
            result.stats.scanBorrows += moves.scanBorrows;
            appendFindings(std::move(moves.findings));
            MirBorrowCheckResult borrows =
                checkMirBorrows(module.name, *fn, cfg, signatures);
            result.stats.trackedBorrows += borrows.trackedBorrows;
            result.stats.untrackedBorrowBindings +=
                borrows.untrackedBorrowBindings;
            appendFindings(std::move(borrows.findings));
        }
    }
    // Whole-program borrow-closure param-escape summary: the
    // callee that stores/returns/forwards-to-storage a closure
    // parameter may live in another module, so this runs once
    // over the program, not per function. Findings carry their
    // defining module's path already.
    for (MirFinding& finding :
         checkMirClosureEscapes(program, signatures)) {
        result.findings.push_back(std::move(finding));
    }
    return result;
}

namespace {

std::string formatFinding(const MirFinding& finding) {
    std::ostringstream out;
    out << "finding "
        << (finding.severity == MirFindingSeverity::Definite ? "definite"
                                                             : "note")
        << " code=" << finding.code << " module=" << finding.moduleName
        << " fn=" << finding.functionName;
    if (!finding.blockLabel.empty()) {
        out << " block=" << finding.blockLabel;
    }
    if (!finding.sourcePath.empty()) {
        // Same path:line:col shape the diagnostic formatter prints
        // for check/build (diagnostics.cpp), so a finding in an
        // imported module names its defining file here too, not
        // just a line number in an unnamed file.
        out << " at=" << finding.sourcePath;
        if (finding.span.line != 0) {
            out << ":" << finding.span.line << ":" << finding.span.column;
        }
    } else if (finding.span.line != 0) {
        // Hand-built MIR with no source file (unit tests): keep
        // the bare span rather than inventing a path.
        out << " line=" << finding.span.line << " col=" << finding.span.column;
    }
    if (!finding.bindingKey.empty()) {
        out << " binding=" << finding.bindingKey;
    }
    out << " message=\"" << finding.message << "\"\n";
    return out.str();
}

} // namespace

std::string formatMirCheckReport(const MirCheckResult& result) {
    std::ostringstream out;
    out << "mir-check functions=" << result.stats.functions
        << " blocks=" << result.stats.blocks
        << " edges=" << result.stats.edges
        << " tracked-bindings=" << result.stats.trackedBindings
        << " tracked-drops=" << result.stats.trackedDrops
        << " untracked-drops=" << result.stats.untrackedDrops
        << " moves=" << result.stats.movesInferred
        << " untracked-call-args=" << result.stats.untrackedCallArgs
        << " untracked-receivers=" << result.stats.untrackedReceivers
        << " scrutinee-consumes=" << result.stats.scrutineeConsumes
        << " scan-borrows=" << result.stats.scanBorrows
        << " tracked-borrows=" << result.stats.trackedBorrows
        << " untracked-borrow-bindings="
        << result.stats.untrackedBorrowBindings << "\n";
    for (const MirFinding& finding : result.findings) {
        out << formatFinding(finding);
    }
    out << "mir-check result="
        << (result.definiteCount() == 0 ? "ok" : "failed")
        << " definite=" << result.definiteCount()
        << " notes=" << result.noteCount() << "\n";
    return out.str();
}

namespace {

// Borrow conflicts are user errors the AST pass could not see
// (a view returned from a method or a closure call): they get
// the ownership diagnostic framing (CAT0202, tutor help), not
// the internal-error framing structural findings keep.
bool isBorrowConflict(const std::string& code) {
    return code == "mutate-while-borrowed" ||
        code == "move-while-borrowed" ||
        code == "drop-while-borrowed" ||
        code == "conflicting-borrows" ||
        code == "temporary-borrow-escape" ||
        // A borrow-capture closure escaping through a parameter
        // is the same CAT0202 user error admission gives it;
        // the summary at this gate rejects it at `check` too.
        code == "borrow-closure-escape";
}

std::string borrowDiagnosticMessage(const std::string& message) {
    // "'box' is changed while 'view' still borrows it; finish
    // using 'view' first, ..." -> statement plus Hint help line.
    const size_t split = message.find("; ");
    if (split == std::string::npos) {
        return message;
    }
    std::string help = message.substr(split + 2);
    if (!help.empty() && help.front() >= 'a' && help.front() <= 'z') {
        help.front() = static_cast<char>(help.front() - 'a' + 'A');
    }
    return message.substr(0, split) + ". Hint: " + help;
}

} // namespace

void enforceMirCheck(const MirProgram& program) {
    const MirCheckResult result = checkMirProgram(program);
    if (result.definiteCount() == 0) {
        return;
    }
    std::vector<Diagnostic> diagnostics;
    bool allBorrowConflicts = true;
    for (const MirFinding& finding : result.findings) {
        if (finding.severity != MirFindingSeverity::Definite) {
            continue;
        }
        // The finding carries its defining module's file; empty
        // only for hand-built MIR, where the driver falls back to
        // the entry file.
        const std::string& path = finding.sourcePath;
        if (isBorrowConflict(finding.code)) {
            // Explicit code, chosen here where the finding kind is
            // known: moving an owner under a live borrow is the
            // CAT0201 ownership-transfer family, every other
            // borrow conflict is CAT0202. This matches what the
            // stage heuristic in diagnostics.cpp derived from the
            // message text before, without depending on wording.
            diagnostics.emplace_back(
                "ownership", borrowDiagnosticMessage(finding.message),
                SourceSpan{finding.span.line, finding.span.column, 1},
                path, DiagnosticSeverity::Error, std::string{},
                std::vector<DiagnosticLabel>{},
                finding.code == "move-while-borrowed" ? "CAT0201"
                                                      : "CAT0202");
        } else {
            allBorrowConflicts = false;
            diagnostics.emplace_back(
                "mir-check",
                "internal error: MIR check failed (" + finding.code +
                    ") in " + finding.moduleName + "::" +
                    finding.functionName +
                    (finding.blockLabel.empty()
                         ? std::string{}
                         : " block " + finding.blockLabel) +
                    ": " + finding.message +
                    ". This is a compiler bug, not a problem in your "
                    "code; please report it with the source that "
                    "triggered it.",
                SourceSpan{finding.span.line, finding.span.column, 1},
                path);
        }
        if (diagnostics.size() >= 8) {
            break;
        }
    }
    throw DiagnosticError(
        allBorrowConflicts ? "borrow check failed"
                           : "internal error: MIR check failed",
        diagnostics);
}

} // namespace claw::frontend::mir_analysis
