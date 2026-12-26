#include "claw_ir/mir/analysis/mir_cfg.h"

#include <algorithm>
#include <utility>
#include <variant>

namespace claw::frontend::mir_analysis {

bool mirInstTerminatesBlock(const MirInst& inst) {
    return std::holds_alternative<MirReturnInst>(inst) ||
        std::holds_alternative<MirBranchInst>(inst) ||
        std::holds_alternative<MirGotoInst>(inst) ||
        std::holds_alternative<MirScanInst>(inst) ||
        std::holds_alternative<MirPickInst>(inst) ||
        std::holds_alternative<MirStopInst>(inst) ||
        std::holds_alternative<MirSkipInst>(inst);
}

namespace {

void addEdge(MirCfg& cfg, MirEdge edge) {
    const auto found = cfg.blockIndexByLabel.find(edge.targetLabel);
    if (found != cfg.blockIndexByLabel.end()) {
        edge.to = found->second;
    }
    const size_t edgeIndex = cfg.edges.size();
    cfg.successors[edge.from].push_back(edgeIndex);
    if (edge.to.has_value()) {
        cfg.predecessors[*edge.to].push_back(edgeIndex);
    }
    cfg.edges.push_back(std::move(edge));
}

// Literal branch conditions (including `not` of a literal via
// a temp) take only one edge. Definite assignment (ratified design decision,
// 2026-12-22) depends on it: `if true { x = 1 }` initializes
// `x`, so the dead edge must not join the merge in any MIR
// analysis. The dead block stays in the IR; it is simply
// unreachable in this CFG.
std::optional<bool> literalBranchCondition(
    const MirFunction& fn, const MirValue& condition) {
    if (condition.text == "true") return true;
    if (condition.text == "false") return false;
    for (const MirBlock& block : fn.blocks) {
        for (const MirInst& inst : block.insts) {
            if (const auto* unary = std::get_if<MirUnaryInst>(&inst)) {
                if (unary->result == condition.text && unary->op == "not" &&
                    (unary->operand.text == "true" ||
                     unary->operand.text == "false")) {
                    return unary->operand.text == "false";
                }
            }
        }
    }
    return std::nullopt;
}

void collectBlockEdges(MirCfg& cfg, const MirFunction& fn, size_t blockIndex) {
    const MirBlock& block = fn.blocks[blockIndex];
    bool terminated = false;
    for (size_t i = 0; i < block.insts.size(); ++i) {
        const MirInst& inst = block.insts[i];
        if (const auto* branch = std::get_if<MirBranchInst>(&inst)) {
            const auto literal = literalBranchCondition(fn, branch->condition);
            if (literal != std::optional<bool>(false)) {
                addEdge(cfg, MirEdge{blockIndex, std::nullopt, branch->trueLabel,
                                     MirEdgeKind::BranchTrue, i, 0});
            }
            if (literal != std::optional<bool>(true)) {
                addEdge(cfg, MirEdge{blockIndex, std::nullopt, branch->falseLabel,
                                     MirEdgeKind::BranchFalse, i, 0});
            }
        } else if (const auto* go = std::get_if<MirGotoInst>(&inst)) {
            addEdge(cfg, MirEdge{blockIndex, std::nullopt, go->targetLabel,
                                 MirEdgeKind::Goto, i, 0});
        } else if (const auto* pick = std::get_if<MirPickInst>(&inst)) {
            for (size_t c = 0; c < pick->cases.size(); ++c) {
                addEdge(cfg, MirEdge{blockIndex, std::nullopt,
                                     pick->cases[c].targetLabel,
                                     MirEdgeKind::PickCase, i, c});
            }
        } else if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
            addEdge(cfg, MirEdge{blockIndex, std::nullopt, scan->bodyLabel,
                                 MirEdgeKind::ScanBody, i, 0});
            addEdge(cfg, MirEdge{blockIndex, std::nullopt, scan->exitLabel,
                                 MirEdgeKind::ScanExit, i, 0});
        } else if (const auto* tryInst = std::get_if<MirTryInst>(&inst)) {
            // Mid-block split; an empty fail label is the
            // auto-propagate form and produces no edge here.
            if (!tryInst->failLabel.empty()) {
                addEdge(cfg, MirEdge{blockIndex, std::nullopt,
                                     tryInst->failLabel,
                                     MirEdgeKind::TryFail, i, 0});
            }
        } else if (const auto* stop = std::get_if<MirStopInst>(&inst)) {
            addEdge(cfg, MirEdge{blockIndex, std::nullopt, stop->targetLabel,
                                 MirEdgeKind::Stop, i, 0});
        } else if (const auto* skip = std::get_if<MirSkipInst>(&inst)) {
            addEdge(cfg, MirEdge{blockIndex, std::nullopt, skip->targetLabel,
                                 MirEdgeKind::Skip, i, 0});
        }
        if (mirInstTerminatesBlock(inst)) {
            terminated = true;
            break; // anything after is validation's problem, not CFG's
        }
    }
    if (!terminated && blockIndex + 1 < fn.blocks.size()) {
        addEdge(cfg, MirEdge{blockIndex, std::nullopt,
                             fn.blocks[blockIndex + 1].label,
                             MirEdgeKind::Fallthrough, block.insts.size(), 0});
    }
}

void computeReachabilityAndOrder(MirCfg& cfg, const MirFunction& fn) {
    const size_t count = fn.blocks.size();
    cfg.reachable.assign(count, false);
    if (count == 0) {
        return;
    }
    // Iterative DFS from entry (block 0) recording postorder.
    std::vector<size_t> postOrder;
    std::vector<std::pair<size_t, size_t>> stack{{0, 0}};
    cfg.reachable[0] = true;
    while (!stack.empty()) {
        auto& [block, nextEdge] = stack.back();
        if (nextEdge < cfg.successors[block].size()) {
            const MirEdge& edge = cfg.edges[cfg.successors[block][nextEdge++]];
            if (edge.to.has_value() && !cfg.reachable[*edge.to]) {
                cfg.reachable[*edge.to] = true;
                stack.emplace_back(*edge.to, 0);
            }
        } else {
            postOrder.push_back(block);
            stack.pop_back();
        }
    }
    cfg.reversePostOrder.assign(postOrder.rbegin(), postOrder.rend());
}

void computeDominators(MirCfg& cfg, const MirFunction& fn) {
    const size_t count = fn.blocks.size();
    cfg.immediateDominator.assign(count, std::nullopt);
    if (count == 0 || cfg.reversePostOrder.empty()) {
        return;
    }
    // Cooper et al. iterative algorithm over reverse postorder.
    std::vector<size_t> rpoIndex(count, count);
    for (size_t i = 0; i < cfg.reversePostOrder.size(); ++i) {
        rpoIndex[cfg.reversePostOrder[i]] = i;
    }
    const auto intersect = [&](size_t a, size_t b) {
        while (a != b) {
            while (rpoIndex[a] > rpoIndex[b]) {
                a = *cfg.immediateDominator[a];
            }
            while (rpoIndex[b] > rpoIndex[a]) {
                b = *cfg.immediateDominator[b];
            }
        }
        return a;
    };
    cfg.immediateDominator[0] = 0;
    bool changed = true;
    while (changed) {
        changed = false;
        for (const size_t block : cfg.reversePostOrder) {
            if (block == 0) {
                continue;
            }
            std::optional<size_t> newIdom;
            for (const size_t edgeIndex : cfg.predecessors[block]) {
                const size_t pred = cfg.edges[edgeIndex].from;
                if (!cfg.reachable[pred] ||
                    !cfg.immediateDominator[pred].has_value()) {
                    continue;
                }
                newIdom = newIdom.has_value() ? intersect(pred, *newIdom) : pred;
            }
            if (newIdom.has_value() && cfg.immediateDominator[block] != newIdom) {
                cfg.immediateDominator[block] = newIdom;
                changed = true;
            }
        }
    }
}

} // namespace

MirCfg buildMirCfg(const MirFunction& fn) {
    MirCfg cfg;
    const size_t count = fn.blocks.size();
    cfg.successors.assign(count, {});
    cfg.predecessors.assign(count, {});
    for (size_t i = 0; i < count; ++i) {
        // First definition wins; duplicates are a validation finding.
        cfg.blockIndexByLabel.emplace(fn.blocks[i].label, i);
    }
    for (size_t i = 0; i < count; ++i) {
        collectBlockEdges(cfg, fn, i);
    }
    computeReachabilityAndOrder(cfg, fn);
    computeDominators(cfg, fn);
    return cfg;
}

} // namespace claw::frontend::mir_analysis
