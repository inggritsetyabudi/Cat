// Unit tests for MIR CFG construction, structural validation, and
// drop-state dataflow, over hand-built MIR. Valid Cat source cannot
// produce definite findings (the AST ownership pass rejects those
// programs first), so the definite paths are exercised here; the
// shell suite (run_mir_check_tests.sh) covers real programs through
// `claw mir-check` and the pipeline gate.

#include "ir/mir/analysis/drop_analysis/mir_drop_analysis.h"
#include "ir/mir/analysis/mir_cfg.h"
#include "ir/mir/validation/mir_validation.h"

#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace claw::frontend;
using namespace claw::frontend::mir_analysis;

int failures = 0;

void expect(bool condition, const std::string& label) {
    if (!condition) {
        std::cerr << "FAIL: " << label << "\n";
        ++failures;
    }
}

MirValue value(const std::string& text, const std::string& key = "") {
    MirValue v;
    v.text = text;
    v.type = "String";
    v.bindingKey = key;
    return v;
}

MirBindingInst bind(const std::string& name, const std::string& key) {
    MirBindingInst inst;
    inst.name = name;
    inst.type = "String";
    inst.init = value("%t0");
    inst.bindingKey = key;
    inst.span = IrSpan{1, 1};
    return inst;
}

MirDropInst drop(const std::string& name, const std::string& key) {
    MirDropInst inst;
    inst.name = name;
    inst.type = "String";
    inst.bindingKey = key;
    inst.span = IrSpan{2, 1};
    return inst;
}

MirCallInst use(const std::string& name, const std::string& key) {
    MirCallInst inst;
    inst.callee = "println";
    inst.args = {value(name, key)};
    inst.type = "Unit";
    inst.span = IrSpan{3, 1};
    return inst;
}

MirGotoInst go(const std::string& label) {
    MirGotoInst inst;
    inst.targetLabel = label;
    return inst;
}

MirReturnInst ret() {
    MirReturnInst inst;
    inst.value = value("unit");
    inst.value.isUnit = true;
    return inst;
}

MirFunction fn(std::vector<MirBlock> blocks) {
    MirFunction f;
    f.name = "main";
    f.returnType = "Unit";
    f.blocks = std::move(blocks);
    return f;
}

MirBlock block(const std::string& label, std::vector<MirInst> insts) {
    MirBlock b;
    b.label = label;
    b.insts = std::move(insts);
    return b;
}

bool hasCode(const std::vector<MirFinding>& findings, const std::string& code,
             MirFindingSeverity severity) {
    for (const MirFinding& finding : findings) {
        if (finding.code == code && finding.severity == severity) {
            return true;
        }
    }
    return false;
}

size_t definite(const std::vector<MirFinding>& findings) {
    size_t count = 0;
    for (const MirFinding& finding : findings) {
        if (finding.severity == MirFindingSeverity::Definite) {
            ++count;
        }
    }
    return count;
}

std::vector<MirFinding> allFindings(const MirFunction& f) {
    const MirCfg cfg = buildMirCfg(f);
    std::vector<MirFinding> findings = validateMirFunction("test", f, cfg);
    MirDropAnalysisResult drops = analyzeMirDrops("test", f, cfg);
    findings.insert(findings.end(), drops.findings.begin(),
                    drops.findings.end());
    return findings;
}

void testCfgDiamondAndDominators() {
    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "then";
    branch.falseLabel = "else";
    const MirFunction f = fn({
        block("entry", {branch}),
        block("then", {go("join")}),
        block("else", {go("join")}),
        block("join", {ret()}),
        block("dead", {ret()}),
    });
    const MirCfg cfg = buildMirCfg(f);
    expect(cfg.reversePostOrder.size() == 4, "rpo covers reachable only");
    expect(!cfg.reversePostOrder.empty() && cfg.reversePostOrder[0] == 0,
           "rpo starts at entry");
    expect(cfg.reachable[3] && !cfg.reachable[4], "reachability");
    expect(cfg.immediateDominator[3] == std::optional<size_t>{0},
           "join idom is entry");
    expect(cfg.immediateDominator[1] == std::optional<size_t>{0},
           "then idom is entry");
    expect(!cfg.immediateDominator[4].has_value(), "dead block has no idom");
    const auto findings = allFindings(f);
    expect(hasCode(findings, "unreachable-block", MirFindingSeverity::Note),
           "unreachable block is a note");
    expect(definite(findings) == 0, "diamond has no definite findings");
}

void testStructuralDefinite() {
    const MirFunction missing = fn({block("entry", {go("nowhere")})});
    expect(hasCode(allFindings(missing), "missing-jump-target",
                   MirFindingSeverity::Definite),
           "missing target is definite");

    const MirFunction dup = fn({
        block("entry", {go("entry")}),
        block("entry", {ret()}),
    });
    expect(hasCode(allFindings(dup), "duplicate-block-label",
                   MirFindingSeverity::Definite),
           "duplicate label is definite");

    const MirFunction afterTerm = fn({
        block("entry", {go("join"), use("x", "$local.binding.1")}),
        block("join", {ret()}),
    });
    expect(hasCode(allFindings(afterTerm), "inst-after-terminator",
                   MirFindingSeverity::Definite),
           "inst after terminator is definite");

    MirStopInst stop; // empty target: unresolved
    const MirFunction unresolved = fn({block("entry", {stop})});
    expect(hasCode(allFindings(unresolved), "unresolved-control-target",
                   MirFindingSeverity::Definite),
           "unresolved stop is definite");
}

void testDoubleDropAndUseAfterDrop() {
    const std::string key = "$local.binding.1";
    const MirFunction straight = fn({block("entry", {
        bind("s", key), drop("s", key), drop("s", key), ret(),
    })});
    expect(hasCode(allFindings(straight), "double-drop",
                   MirFindingSeverity::Definite),
           "straight-line double drop is definite");

    const MirFunction useAfter = fn({block("entry", {
        bind("s", key), drop("s", key), use("s", key), ret(),
    })});
    expect(hasCode(allFindings(useAfter), "use-after-drop",
                   MirFindingSeverity::Definite),
           "use after drop is definite");

    const MirFunction clean = fn({block("entry", {
        bind("s", key), use("s", key), drop("s", key), ret(),
    })});
    expect(definite(allFindings(clean)) == 0, "clean sequence passes");
}

void testBranchJoins() {
    const std::string key = "$local.binding.1";
    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "then";
    branch.falseLabel = "else";

    // Dropped on one path only, dropped again after the join:
    // possible double drop, not definite.
    const MirFunction maybe = fn({
        block("entry", {bind("s", key), branch}),
        block("then", {drop("s", key), go("join")}),
        block("else", {go("join")}),
        block("join", {drop("s", key), ret()}),
    });
    const auto maybeFindings = allFindings(maybe);
    expect(hasCode(maybeFindings, "maybe-double-drop",
                   MirFindingSeverity::Note),
           "one-path drop then join drop is a note");
    expect(definite(maybeFindings) == 0, "maybe case has no definite");

    // Dropped on both paths, used after the join: definite.
    const MirFunction both = fn({
        block("entry", {bind("s", key), branch}),
        block("then", {drop("s", key), go("join")}),
        block("else", {drop("s", key), go("join")}),
        block("join", {use("s", key), ret()}),
    });
    expect(hasCode(allFindings(both), "use-after-drop",
                   MirFindingSeverity::Definite),
           "both-path drop then use is definite");
}

void testLoopRebind() {
    const std::string key = "$local.binding.1";
    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "body";
    branch.falseLabel = "exit";
    // Binding created and dropped inside the loop body each
    // iteration: the back edge must not manufacture a double drop.
    const MirFunction loop = fn({
        block("entry", {go("head")}),
        block("head", {branch}),
        block("body", {bind("s", key), use("s", key), drop("s", key),
                       go("head")}),
        block("exit", {ret()}),
    });
    expect(definite(allFindings(loop)) == 0, "loop rebind passes");

    // Dropped before the loop, used inside: definite on every path
    // that reaches the use.
    const MirFunction badLoop = fn({
        block("entry", {bind("s", key), drop("s", key), go("head")}),
        block("head", {branch}),
        block("body", {use("s", key), go("head")}),
        block("exit", {ret()}),
    });
    expect(hasCode(allFindings(badLoop), "use-after-drop",
                   MirFindingSeverity::Definite),
           "use in loop after drop is definite");
}

void testTryEdges() {
    const std::string okKey = "$local.binding.1";
    const std::string failKey = "$local.binding.2";
    MirTryInst tryInst;
    tryInst.value = value("%t0");
    tryInst.okName = "value";
    tryInst.failName = "err";
    tryInst.failLabel = "fail";
    tryInst.okBindingKey = okKey;
    tryInst.failBindingKey = failKey;

    const MirFunction clean = fn({
        block("entry", {tryInst, use("value", okKey), drop("value", okKey),
                        ret()}),
        block("fail", {use("err", failKey), drop("err", failKey), ret()}),
    });
    expect(definite(allFindings(clean)) == 0,
           "try ok/fail bindings are live on their own paths");

    // The ok binding does not exist on the failure path.
    const MirFunction bad = fn({
        block("entry", {tryInst, ret()}),
        block("fail", {drop("value", okKey), ret()}),
    });
    expect(hasCode(allFindings(bad), "drop-of-uninitialized",
                   MirFindingSeverity::Definite),
           "ok binding dropped on fail path is definite");
}

void testPickEdges() {
    const std::string key = "$local.binding.1";
    MirPickInst pick;
    pick.value = value("%t0");
    pick.cases = {
        MirPickCase{"Some", {"item"}, "some", {key}},
        MirPickCase{"None", {}, "none", {}},
    };
    const MirFunction clean = fn({
        block("entry", {pick}),
        block("some", {use("item", key), drop("item", key), ret()}),
        block("none", {ret()}),
    });
    expect(definite(allFindings(clean)) == 0,
           "pick binding live in its case block");

    const MirFunction bad = fn({
        block("entry", {pick}),
        block("some", {ret()}),
        block("none", {use("item", key), ret()}),
    });
    expect(hasCode(allFindings(bad), "use-of-uninitialized",
                   MirFindingSeverity::Definite),
           "pick binding used in wrong case is definite");
}

void testParamLikeBinding() {
    // Never defined in the function: assumed live at entry
    // (parameter), so one drop is clean and two are definite.
    const std::string key = "$local.binding.9";
    const MirFunction once = fn({block("entry", {
        use("p", key), drop("p", key), ret(),
    })});
    expect(definite(allFindings(once)) == 0, "param drop once passes");
    const MirFunction twice = fn({block("entry", {
        drop("p", key), drop("p", key), ret(),
    })});
    expect(hasCode(allFindings(twice), "double-drop",
                   MirFindingSeverity::Definite),
           "param double drop is definite");
}

void testEnforceGate() {
    MirProgram program;
    program.entryModule = "test";
    MirModule module;
    module.name = "test";
    module.decls.push_back(fn({block("entry", {go("nowhere")})}));
    program.modules.push_back(module);
    bool threw = false;
    try {
        enforceMirCheck(program);
    } catch (const std::exception&) {
        threw = true;
    }
    expect(threw, "enforce throws on definite findings");

    MirProgram clean;
    clean.entryModule = "test";
    MirModule cleanModule;
    cleanModule.name = "test";
    cleanModule.decls.push_back(fn({block("entry", {ret()})}));
    clean.modules.push_back(cleanModule);
    bool cleanThrew = false;
    try {
        enforceMirCheck(clean);
    } catch (const std::exception&) {
        cleanThrew = true;
    }
    expect(!cleanThrew, "enforce passes clean program");

    const MirCheckResult result = checkMirProgram(clean);
    expect(result.definiteCount() == 0 && result.stats.functions == 1,
           "check stats count functions");
    expect(formatMirCheckReport(result).find("result=ok") !=
               std::string::npos,
           "report says ok");
}

} // namespace

int main() {
    testCfgDiamondAndDominators();
    testStructuralDefinite();
    testDoubleDropAndUseAfterDrop();
    testBranchJoins();
    testLoopRebind();
    testTryEdges();
    testPickEdges();
    testParamLikeBinding();
    testEnforceGate();
    if (failures != 0) {
        std::cerr << failures << " MIR analysis test failure(s)\n";
        return 1;
    }
    std::cout << "mir-analysis tests passed\n";
    return 0;
}
