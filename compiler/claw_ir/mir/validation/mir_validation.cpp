#include "claw_ir/mir/validation/mir_validation.h"

#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

namespace claw::frontend::mir_analysis {

namespace {

MirFinding makeFinding(
    MirFindingSeverity severity,
    std::string code,
    const std::string& moduleName,
    const MirFunction& fn,
    const MirBlock* block,
    IrSpan span,
    std::string message) {
    MirFinding finding;
    finding.severity = severity;
    finding.code = std::move(code);
    finding.moduleName = moduleName;
    finding.functionName = fn.name;
    finding.blockLabel = block ? block->label : std::string{};
    finding.span = span;
    finding.message = std::move(message);
    return finding;
}

IrSpan instSpan(const MirInst& inst) {
    return std::visit([](const auto& value) { return value.span; }, inst);
}

// Result temporaries (%tN and named results) defined by an
// instruction; empty when it defines none.
std::string instResultName(const MirInst& inst) {
    if (const auto* call = std::get_if<MirCallInst>(&inst)) {
        return call->result.value_or("");
    }
    if (const auto* field = std::get_if<MirFieldInst>(&inst)) {
        return field->result;
    }
    if (const auto* index = std::get_if<MirIndexInst>(&inst)) {
        return index->result;
    }
    if (const auto* unary = std::get_if<MirUnaryInst>(&inst)) {
        return unary->result;
    }
    if (const auto* binary = std::get_if<MirBinaryInst>(&inst)) {
        return binary->result;
    }
    if (const auto* choice = std::get_if<MirChoiceMakeInst>(&inst)) {
        return choice->result;
    }
    return {};
}

} // namespace

std::vector<MirFinding> validateMirFunction(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg) {
    std::vector<MirFinding> findings;
    const auto definite = MirFindingSeverity::Definite;
    const auto note = MirFindingSeverity::Note;

    if (fn.blocks.empty()) {
        findings.push_back(makeFinding(
            definite, "empty-function", moduleName, fn, nullptr,
            IrSpan{fn.spanLine, fn.spanColumn},
            "function has no MIR blocks"));
        return findings;
    }

    std::unordered_set<std::string> seenLabels;
    for (const MirBlock& block : fn.blocks) {
        if (!seenLabels.insert(block.label).second) {
            findings.push_back(makeFinding(
                definite, "duplicate-block-label", moduleName, fn, &block,
                block.span,
                "block label '" + block.label + "' is defined more than once"));
        }
    }

    for (const MirEdge& edge : cfg.edges) {
        if (edge.to.has_value()) {
            continue;
        }
        const MirBlock& from = fn.blocks[edge.from];
        const IrSpan span = edge.instIndex < from.insts.size()
            ? instSpan(from.insts[edge.instIndex])
            : from.span;
        if (edge.targetLabel.empty()) {
            findings.push_back(makeFinding(
                definite, "unresolved-control-target", moduleName, fn, &from,
                span, "control instruction has no resolved target block"));
        } else {
            findings.push_back(makeFinding(
                definite, "missing-jump-target", moduleName, fn, &from, span,
                "jump target '" + edge.targetLabel + "' has no block"));
        }
    }

    std::unordered_map<std::string, std::string> tempDefinedIn;
    for (size_t b = 0; b < fn.blocks.size(); ++b) {
        const MirBlock& block = fn.blocks[b];
        bool terminated = false;
        bool hasTerminator = false;
        for (const MirInst& inst : block.insts) {
            if (terminated) {
                findings.push_back(makeFinding(
                    definite, "inst-after-terminator", moduleName, fn, &block,
                    instSpan(inst),
                    "instruction emitted after the block terminator"));
                break;
            }
            if (const auto* pick = std::get_if<MirPickInst>(&inst);
                pick && pick->cases.empty()) {
                findings.push_back(makeFinding(
                    definite, "empty-pick", moduleName, fn, &block,
                    instSpan(inst), "pick has no cases"));
            }
            if (const auto* tryInst = std::get_if<MirTryInst>(&inst);
                tryInst && tryInst->failLabel.empty() && !tryInst->autoPropagate) {
                findings.push_back(makeFinding(
                    definite, "try-without-fail-target", moduleName, fn, &block,
                    instSpan(inst),
                    "try neither propagates nor names a failure block"));
            }
            const std::string result = instResultName(inst);
            if (!result.empty() && result.front() == '%') {
                const auto [it, inserted] =
                    tempDefinedIn.emplace(result, block.label);
                if (!inserted) {
                    findings.push_back(makeFinding(
                        note, "duplicate-temp-definition", moduleName, fn,
                        &block, instSpan(inst),
                        "temporary '" + result + "' also defined in block '" +
                            it->second + "'"));
                }
            }
            if (mirInstTerminatesBlock(inst)) {
                terminated = true;
                hasTerminator = true;
            }
        }
        if (!hasTerminator && b + 1 == fn.blocks.size()) {
            findings.push_back(makeFinding(
                note, "missing-terminator", moduleName, fn, &block, block.span,
                "last block ends without a terminator"));
        } else if (!hasTerminator) {
            findings.push_back(makeFinding(
                note, "missing-terminator", moduleName, fn, &block, block.span,
                "block ends without a terminator and falls through"));
        }
        if (!cfg.reachable[b]) {
            findings.push_back(makeFinding(
                note, "unreachable-block", moduleName, fn, &block, block.span,
                "block is not reachable from the entry block"));
        }
    }
    return findings;
}

} // namespace claw::frontend::mir_analysis
