// Unit tests for MIR CFG construction, structural validation, and
// drop-state dataflow, over hand-built MIR. Valid Cat source cannot
// produce definite findings (the AST ownership pass rejects those
// programs first), so the definite paths are exercised here; the
// shell suite (run_mir_check_tests.sh) covers real programs through
// `claw mir-check` and the pipeline gate.

#include "claw_ir/mir/analysis/borrow_check/mir_borrow_check.h"
#include "claw_ir/mir/analysis/drop_analysis/mir_drop_analysis.h"
#include "claw_ir/mir/analysis/mir_cfg.h"
#include "claw_ir/mir/analysis/move_analysis/mir_move_analysis.h"
#include "claw_ir/mir/validation/mir_validation.h"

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

std::vector<MirFinding> allFindings(
    const MirFunction& f, const MirSignatures& signatures = {}) {
    const MirCfg cfg = buildMirCfg(f);
    std::vector<MirFinding> findings = validateMirFunction("test", f, cfg);
    MirDropAnalysisResult drops = analyzeMirDrops("test", f, cfg);
    findings.insert(findings.end(), drops.findings.begin(),
                    drops.findings.end());
    MirMoveAnalysisResult moves = analyzeMirMoves("test", f, cfg, signatures);
    findings.insert(findings.end(), moves.findings.begin(),
                    moves.findings.end());
    MirBorrowCheckResult borrows = checkMirBorrows("test", f, cfg, signatures);
    findings.insert(findings.end(), borrows.findings.begin(),
                    borrows.findings.end());
    return findings;
}

MirValue owned(const std::string& text, const std::string& key) {
    MirValue v = value(text, key);
    v.placeKind = MirPlaceKind::Owned;
    return v;
}

MirBindingInst bindOwned(const std::string& name, const std::string& key) {
    MirBindingInst inst = bind(name, key);
    inst.placeKind = MirPlaceKind::Owned;
    return inst;
}

// val t = s  (move of an owned place into a new binding)
MirBindingInst moveBind(
    const std::string& name, const std::string& key,
    const std::string& fromName, const std::string& fromKey) {
    MirBindingInst inst;
    inst.name = name;
    inst.type = "String";
    inst.init = owned(fromName, fromKey);
    inst.bindingKey = key;
    inst.placeKind = MirPlaceKind::Owned;
    inst.span = IrSpan{4, 1};
    return inst;
}

// val r = ref x  /  val m = ref mut x
MirBindingInst borrowBind(
    const std::string& name, const std::string& key,
    const std::string& ownerName, const std::string& ownerKey, bool mut) {
    MirBindingInst inst;
    inst.name = name;
    inst.type = mut ? "ref mut String" : "ref String";
    MirValue init = owned(ownerName, ownerKey);
    init.type = inst.type;
    init.useKind = mut ? MirUseKind::BorrowMut : MirUseKind::Borrow;
    inst.init = init;
    inst.bindingKey = key;
    inst.placeKind = mut ? MirPlaceKind::RefMut : MirPlaceKind::Ref;
    inst.span = IrSpan{5, 1};
    return inst;
}

MirValue refValue(
    const std::string& text, const std::string& key, bool mut) {
    MirValue v = value(text, key);
    v.type = mut ? "ref mut String" : "ref String";
    v.placeKind = mut ? MirPlaceKind::RefMut : MirPlaceKind::Ref;
    return v;
}

MirCallInst useRef(const std::string& name, const std::string& key, bool mut) {
    MirCallInst inst;
    inst.callee = "println";
    inst.args = {refValue(name, key, mut)};
    inst.type = "Unit";
    inst.span = IrSpan{6, 1};
    return inst;
}

// x = %t9  (redefine an owner place)
MirStoreInst redefine(const std::string& name, const std::string& key) {
    MirStoreInst inst;
    inst.target = name;
    inst.value = value("%t9");
    inst.targetBindingKey = key;
    inst.span = IrSpan{7, 1};
    return inst;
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

    // Assignment through a borrow (a mutated closure capture's
    // environment slot) drops the old pointee and stores the new
    // one: the capture is live again, not used after drop.
    MirStoreInst storeThrough;
    storeThrough.target = "s";
    storeThrough.value = value("%t1");
    storeThrough.targetBindingKey = key;
    storeThrough.throughBorrow = true;
    storeThrough.span = IrSpan{2, 1};
    const MirFunction replaced = fn({block("entry", {
        bind("s", key), drop("s", key), storeThrough, use("s", key),
        drop("s", key), ret(),
    })});
    expect(definite(allFindings(replaced)) == 0,
           "drop then store-through then use passes");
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

void testUseAfterMove() {
    const std::string sKey = "$local.binding.1";
    const std::string tKey = "$local.binding.2";
    const MirFunction bad = fn({block("entry", {
        bindOwned("s", sKey), moveBind("t", tKey, "s", sKey),
        use("s", sKey), ret(),
    })});
    expect(hasCode(allFindings(bad), "use-after-move",
                   MirFindingSeverity::Definite),
           "use after move is definite");

    const MirFunction clean = fn({block("entry", {
        bindOwned("s", sKey), use("s", sKey),
        moveBind("t", tKey, "s", sKey), use("t", tKey), drop("t", tKey),
        ret(),
    })});
    expect(definite(allFindings(clean)) == 0, "move then use target passes");

    // Reassigning a moved place re-initializes it.
    const MirFunction reinit = fn({block("entry", {
        bindOwned("s", sKey), moveBind("t", tKey, "s", sKey),
        redefine("s", sKey), use("s", sKey), drop("s", sKey),
        drop("t", tKey), ret(),
    })});
    expect(definite(allFindings(reinit)) == 0,
           "move then redefine then use passes");

    const MirFunction dropMoved = fn({block("entry", {
        bindOwned("s", sKey), moveBind("t", tKey, "s", sKey),
        drop("s", sKey), ret(),
    })});
    expect(hasCode(allFindings(dropMoved), "drop-after-move",
                   MirFindingSeverity::Definite),
           "drop after move is definite");
}

void testMoveBranchJoins() {
    const std::string sKey = "$local.binding.1";
    const std::string tKey = "$local.binding.2";
    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "then";
    branch.falseLabel = "else";

    const MirFunction maybe = fn({
        block("entry", {bindOwned("s", sKey), branch}),
        block("then", {moveBind("t", tKey, "s", sKey), go("join")}),
        block("else", {go("join")}),
        block("join", {use("s", sKey), ret()}),
    });
    const auto maybeFindings = allFindings(maybe);
    expect(hasCode(maybeFindings, "maybe-use-after-move",
                   MirFindingSeverity::Note),
           "one-path move then join use is a note");
    expect(definite(maybeFindings) == 0, "maybe move has no definite");

    const MirFunction both = fn({
        block("entry", {bindOwned("s", sKey), branch}),
        block("then", {moveBind("t", tKey, "s", sKey), go("join")}),
        block("else", {moveBind("t", tKey, "s", sKey), go("join")}),
        block("join", {use("s", sKey), ret()}),
    });
    expect(hasCode(allFindings(both), "use-after-move",
                   MirFindingSeverity::Definite),
           "both-path move then use is definite");
}

void testMoveLoopCarried() {
    const std::string sKey = "$local.binding.1";
    const std::string tKey = "$local.binding.2";
    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "body";
    branch.falseLabel = "exit";

    // Moved before the loop, used inside: definite.
    const MirFunction bad = fn({
        block("entry", {bindOwned("s", sKey),
                        moveBind("t", tKey, "s", sKey), go("head")}),
        block("head", {branch}),
        block("body", {use("s", sKey), go("head")}),
        block("exit", {ret()}),
    });
    expect(hasCode(allFindings(bad), "use-after-move",
                   MirFindingSeverity::Definite),
           "use in loop after move is definite");

    // Moved inside the loop without rebind: the back edge makes the
    // next iteration's use a possible use-after-move (note), never
    // a definite claim the dataflow cannot prove.
    const MirFunction carried = fn({
        block("entry", {bindOwned("s", sKey), go("head")}),
        block("head", {branch}),
        block("body", {use("s", sKey), moveBind("t", tKey, "s", sKey),
                       go("head")}),
        block("exit", {ret()}),
    });
    const auto carriedFindings = allFindings(carried);
    expect(hasCode(carriedFindings, "maybe-use-after-move",
                   MirFindingSeverity::Note),
           "loop-carried move is a note at the join");
    expect(definite(carriedFindings) == 0,
           "loop-carried move has no definite");

    // Rebound every iteration: clean.
    const MirFunction rebind = fn({
        block("entry", {go("head")}),
        block("head", {branch}),
        block("body", {bindOwned("s", sKey),
                       moveBind("t", tKey, "s", sKey), use("t", tKey),
                       drop("t", tKey), go("head")}),
        block("exit", {ret()}),
    });
    expect(definite(allFindings(rebind)) == 0, "loop rebind move passes");
}

void testCallArgMove() {
    const std::string sKey = "$local.binding.1";
    MirFunction take;
    take.name = "take";
    take.linkage.symbol = "test::take";
    MirParam param;
    param.name = "s";
    param.type = "String";
    param.placeKind = MirPlaceKind::Owned;
    take.params = {param};
    MirSignatures signatures;
    signatures.bySymbol["test::take"] = &take;

    MirCallInst call;
    call.callee = "take";
    call.calleeSymbol = "test::take";
    call.args = {owned("s", sKey)};
    call.type = "Unit";
    call.span = IrSpan{8, 1};
    const MirFunction bad = fn({block("entry", {
        bindOwned("s", sKey), call, use("s", sKey), ret(),
    })});
    expect(hasCode(allFindings(bad, signatures), "use-after-move",
                   MirFindingSeverity::Definite),
           "owned call arg moves");

    // Unresolved callee: argument is a read, counted untracked.
    MirCallInst unknown = call;
    unknown.calleeSymbol.clear();
    const MirFunction unknownFn = fn({block("entry", {
        bindOwned("s", sKey), unknown, use("s", sKey), drop("s", sKey),
        ret(),
    })});
    const MirCfg cfg = buildMirCfg(unknownFn);
    const MirMoveAnalysisResult moves =
        analyzeMirMoves("test", unknownFn, cfg, signatures);
    expect(moves.untrackedCallArgs == 1,
           "unresolved callee arg counted untracked");
    expect(definite(allFindings(unknownFn, signatures)) == 0,
           "unresolved callee does not move");
}

void testBorrowMutateConflict() {
    const std::string xKey = "$local.binding.1";
    const std::string rKey = "$local.binding.2";
    const MirFunction bad = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("r", rKey, "x", xKey, false),
        redefine("x", xKey), useRef("r", rKey, false), ret(),
    })});
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "redefine owner while borrow live is definite");

    const MirFunction clean = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("r", rKey, "x", xKey, false),
        useRef("r", rKey, false), redefine("x", xKey), use("x", xKey),
        drop("x", xKey), ret(),
    })});
    expect(definite(allFindings(clean)) == 0,
           "mutate after last borrow use passes");

    // Plain owner reads while a ref mut borrow is live are allowed.
    const MirFunction readOwner = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("m", rKey, "x", xKey, true),
        use("x", xKey), useRef("m", rKey, true), ret(),
    })});
    expect(definite(allFindings(readOwner)) == 0,
           "owner read while ref mut live passes");

    const std::string tKey = "$local.binding.3";
    const MirFunction moveBad = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("r", rKey, "x", xKey, false),
        moveBind("t", tKey, "x", xKey), useRef("r", rKey, false), ret(),
    })});
    expect(hasCode(allFindings(moveBad), "move-while-borrowed",
                   MirFindingSeverity::Definite),
           "move owner while borrow live is definite");
}

void testTwoRefMut() {
    const std::string xKey = "$local.binding.1";
    const std::string aKey = "$local.binding.2";
    const std::string bKey = "$local.binding.3";
    const MirFunction bad = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("a", aKey, "x", xKey, true),
        borrowBind("b", bKey, "x", xKey, true), useRef("a", aKey, true),
        useRef("b", bKey, true), ret(),
    })});
    expect(hasCode(allFindings(bad), "conflicting-borrows",
                   MirFindingSeverity::Definite),
           "two live ref mut borrows conflict");

    const MirFunction sequential = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("a", aKey, "x", xKey, true),
        useRef("a", aKey, true), borrowBind("b", bKey, "x", xKey, true),
        useRef("b", bKey, true), ret(),
    })});
    expect(definite(allFindings(sequential)) == 0,
           "ref mut after previous last use passes");

    const MirFunction sharedPair = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("a", aKey, "x", xKey, false),
        borrowBind("b", bKey, "x", xKey, false), useRef("a", aKey, false),
        useRef("b", bKey, false), ret(),
    })});
    expect(definite(allFindings(sharedPair)) == 0,
           "two shared borrows pass");

    const MirFunction sharedVsMut = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("m", aKey, "x", xKey, true),
        borrowBind("r", bKey, "x", xKey, false), useRef("m", aKey, true),
        useRef("r", bKey, false), ret(),
    })});
    expect(hasCode(allFindings(sharedVsMut), "conflicting-borrows",
                   MirFindingSeverity::Definite),
           "shared borrow while ref mut live conflicts");
}

void testBorrowAcrossBranch() {
    const std::string xKey = "$local.binding.1";
    const std::string rKey = "$local.binding.2";
    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "then";
    branch.falseLabel = "else";

    // Borrow used after the join: mutating in one branch conflicts.
    const MirFunction bad = fn({
        block("entry", {bindOwned("x", xKey),
                        borrowBind("r", rKey, "x", xKey, false), branch}),
        block("then", {redefine("x", xKey), go("join")}),
        block("else", {go("join")}),
        block("join", {useRef("r", rKey, false), ret()}),
    });
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "branch mutate with borrow used after join conflicts");

    // Borrow used only in the other branch: no path both mutates
    // and later uses the borrow, so no conflict.
    const MirFunction disjoint = fn({
        block("entry", {bindOwned("x", xKey),
                        borrowBind("r", rKey, "x", xKey, false), branch}),
        block("then", {redefine("x", xKey), go("join")}),
        block("else", {useRef("r", rKey, false), go("join")}),
        block("join", {ret()}),
    });
    expect(definite(allFindings(disjoint)) == 0,
           "disjoint branch mutate/use passes");
}

void testReborrow() {
    const std::string xKey = "$local.binding.1";
    const std::string mKey = "$local.binding.2";
    const std::string cKey = "$local.binding.3";
    // val child = m  (ref mut place in consuming position reborrows)
    MirBindingInst child;
    child.name = "child";
    child.type = "ref mut String";
    child.init = refValue("m", mKey, true);
    child.bindingKey = cKey;
    child.placeKind = MirPlaceKind::RefMut;
    child.span = IrSpan{9, 1};

    MirStoreFieldInst throughChild;
    throughChild.object = refValue("child", cKey, true);
    throughChild.field = "value";
    throughChild.value = value("1");
    throughChild.span = IrSpan{10, 1};

    const MirFunction clean = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("m", mKey, "x", xKey, true),
        child, throughChild, useRef("child", cKey, true),
        useRef("m", mKey, true), ret(),
    })});
    expect(definite(allFindings(clean)) == 0,
           "mutate through reborrow while parent live passes");

    MirStoreFieldInst throughParent = throughChild;
    throughParent.object = refValue("m", mKey, true);
    const MirFunction bad = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("m", mKey, "x", xKey, true),
        child, throughParent, useRef("child", cKey, true), ret(),
    })});
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "mutate through parent while reborrow live conflicts");
}


void testPlaceholderFindings() {
    // A placeholder in a static initializer and in a call result
    // type is reported as a note; a quoted string literal spelling
    // the same text is user data, not a placeholder.
    MirModule module;
    module.name = "test";
    MirStatic stat;
    stat.name = "marker";
    stat.type = "Unit";
    stat.value = "<unknown_init>";
    module.decls.push_back(stat);
    MirCallInst call;
    call.callee = "%t1";
    call.type = "<unknown>";
    call.span = IrSpan{4, 5};
    MirCallInst printText;
    printText.callee = "println";
    MirValue text;
    text.text = "\"<unknown>\"";
    text.type = "Str";
    printText.args = {text};
    printText.type = "Unit";
    printText.span = IrSpan{5, 5};
    module.decls.push_back(fn({block("entry", {call, printText, ret()})}));
    const std::vector<MirFinding> findings =
        validateMirModulePlaceholders(module);
    expect(findings.size() == 2, "two placeholder findings");
    expect(hasCode(findings, "placeholder-value",
                   MirFindingSeverity::Note),
           "placeholder finding is a note");
    expect(definite(findings) == 0, "placeholder is never definite");

    MirModule clean;
    clean.name = "test";
    MirStatic unit;
    unit.name = "marker";
    unit.type = "Unit";
    unit.value = "unit";
    clean.decls.push_back(unit);
    clean.decls.push_back(fn({block("entry", {ret()})}));
    expect(validateMirModulePlaceholders(clean).empty(),
           "clean module has no placeholder findings");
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
    testUseAfterMove();
    testMoveBranchJoins();
    testMoveLoopCarried();
    testCallArgMove();
    testBorrowMutateConflict();
    testTwoRefMut();
    testBorrowAcrossBranch();
    testReborrow();
    testEnforceGate();
    testPlaceholderFindings();
    if (failures != 0) {
        std::cerr << failures << " MIR analysis test failure(s)\n";
        return 1;
    }
    std::cout << "mir-analysis tests passed\n";
    return 0;
}
