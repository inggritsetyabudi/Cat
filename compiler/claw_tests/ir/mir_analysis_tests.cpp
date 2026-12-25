// Unit tests for MIR CFG construction, structural validation, and
// drop-state dataflow, over hand-built MIR. Structural definite
// findings cannot come from valid Cat source, so those paths are
// exercised here; borrow-conflict definites are user errors the
// AST pass cannot always see. The shell suite
// (run_mir_check_tests.sh) covers real programs through
// `claw mir-check` and the pipeline gate. Borrow-conflict tests
// live in mir_borrow_analysis_tests.cpp.

#include "mir_analysis_test_helpers.h"

#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_ir/mir/analysis/closure_escape/mir_closure_escape.h"

namespace {

using namespace claw::frontend;
using namespace claw::frontend::mir_analysis;
using namespace claw::frontend::mir_analysis_tests;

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

// Whole-program param-escape summary: a borrow-capture creation
// handed to a storing parameter (directly or through a
// forwarding parameter) is a definite borrow-closure-escape;
// call-only, `move`, and an uninstantiated generic template's
// creation are not.
void testClosureEscapeSummary() {
    const auto closureParam = [] {
        MirParam param;
        param.name = "f";
        param.type = "fn(Int32) -> Int32";
        return param;
    };
    const auto namedFn = [](const std::string& name,
                            std::vector<MirInst> insts) {
        MirFunction f = fn({block("entry", std::move(insts))});
        f.name = name;
        f.linkage.symbol = "test::" + name;
        return f;
    };
    const auto callTo = [](const std::string& callee,
                           const std::string& arg) {
        MirCallInst call;
        call.callee = callee;
        call.calleeSymbol = "test::" + callee;
        call.args = {value(arg)};
        call.type = "Unit";
        return call;
    };
    const auto create = [](const std::string& result, bool move,
                           size_t line) {
        MirCallInst call;
        call.result = result;
        call.callee = "closure#0";
        call.calleeSymbol = "test::closure#0";
        call.args = {value("base")};
        call.type = "fn(Int32) -> Int32";
        call.builtinTag =
            move ? "Closure.create_move" : "Closure.create";
        call.span = IrSpan{line, 5};
        return call;
    };

    MirCallInst push;
    push.callee = "fs.push";
    push.builtinTag = "Vec.push";
    push.builtinReceiver = value("fs");
    push.args = {value("f")};
    push.type = "Unit";
    MirFunction store = namedFn("store", {push, ret()});
    store.params = {closureParam()};

    MirCallInst closureCall;
    closureCall.result = "%t0";
    closureCall.callee = "f";
    closureCall.builtinTag = "Closure.call";
    closureCall.builtinReceiver = value("f");
    closureCall.args = {value("1")};
    closureCall.type = "Int32";
    MirFunction apply = namedFn("apply", {closureCall, ret()});
    apply.params = {closureParam()};

    MirFunction forward = namedFn("forward", {callTo("store", "f"), ret()});
    forward.params = {closureParam()};

    // Uninstantiated template: monomorphization drops it before
    // admission, so its creation is not reported.
    MirFunction wrap = namedFn(
        "wrap", {create("%t0", false, 40), callTo("store", "%t0"), ret()});
    wrap.typeParams = {"T"};

    MirFunction main = namedFn("main", {
        create("%t0", false, 10), callTo("store", "%t0"),
        create("%t1", false, 11), callTo("apply", "%t1"),
        create("%t2", false, 12), callTo("forward", "%t2"),
        create("%t3", true, 13), callTo("store", "%t3"),
        ret(),
    });

    MirProgram program;
    program.entryModule = "test";
    MirModule module;
    module.name = "test";
    module.sourcePath = "src/test.cat";
    module.decls.push_back(store);
    module.decls.push_back(apply);
    module.decls.push_back(forward);
    module.decls.push_back(wrap);
    module.decls.push_back(main);
    program.modules.push_back(module);

    const MirSignatures signatures = buildMirSignatures(program);
    const std::vector<MirFinding> findings =
        checkMirClosureEscapes(program, signatures);
    expect(findings.size() == 2,
           "storing and forwarding params escape, call-only/move/"
           "dead-template do not");
    expect(hasCode(findings, "borrow-closure-escape",
                   MirFindingSeverity::Definite),
           "closure escape is definite");
    expect(findings.size() == 2 && findings[0].span.line == 10 &&
               findings[1].span.line == 12,
           "escape spans point at the creations");
    expect(findings.size() == 2 &&
               findings[0].sourcePath == "src/test.cat",
           "escape finding carries the module source path");
}



// Per-literal flow precision: the derived set is a may-set over
// the CFG, killed when a slot is rebound to a value that is
// not derived. A borrow literal called and then rebound away
// does not poison the `move` literal stored after it; one
// branch keeping the borrow literal, an alias taken before
// the rebind, a loop back edge carrying the borrow literal
// into the next iteration's store, and an index store of the
// rebound borrow literal all still prove the escape. A
// parameter rebound to a `move` literal before storing is
// clean; conditionally rebound, it escapes.
void testClosureEscapePerLiteralRebind() {
    const auto closureParam = [] {
        MirParam param;
        param.name = "f";
        param.type = "fn(Int32) -> Int32";
        return param;
    };
    const auto namedFn = [](const std::string& name,
                            std::vector<MirBlock> blocks) {
        MirFunction f = fn(std::move(blocks));
        f.name = name;
        f.linkage.symbol = "test::" + name;
        return f;
    };
    const auto callTo = [](const std::string& callee,
                           const std::string& arg,
                           const std::string& key = "") {
        MirCallInst call;
        call.callee = callee;
        call.calleeSymbol = "test::" + callee;
        call.args = {value(arg, key)};
        call.type = "Unit";
        return call;
    };
    const auto create = [](const std::string& result, bool move,
                           size_t line) {
        MirCallInst call;
        call.result = result;
        call.callee = "closure#0";
        call.calleeSymbol = "test::closure#0";
        call.args = {value("base")};
        call.type = "fn(Int32) -> Int32";
        call.builtinTag =
            move ? "Closure.create_move" : "Closure.create";
        call.span = IrSpan{line, 5};
        return call;
    };
    const auto bindSlot = [](const std::string& name,
                             const std::string& key,
                             const std::string& init,
                             const std::string& initKey = "") {
        MirBindingInst inst;
        inst.isMutable = true;
        inst.name = name;
        inst.type = "fn(Int32) -> Int32";
        inst.init = value(init, initKey);
        inst.bindingKey = key;
        return inst;
    };
    const auto storeSlot = [](const std::string& name,
                              const std::string& key,
                              const std::string& stored) {
        MirStoreInst inst;
        inst.target = name;
        inst.value = value(stored);
        inst.targetBindingKey = key;
        return inst;
    };
    const auto branchTo = [](const std::string& thenLabel,
                             const std::string& elseLabel) {
        MirBranchInst branch;
        branch.condition = value("flag");
        branch.trueLabel = thenLabel;
        branch.falseLabel = elseLabel;
        return branch;
    };
    const std::string slotKey = "$local.binding.1";
    const std::string aliasKey = "$local.binding.2";

    MirCallInst push;
    push.callee = "fs.push";
    push.builtinTag = "Vec.push";
    push.builtinReceiver = value("fs");
    push.args = {value("f")};
    push.type = "Unit";
    MirFunction store =
        namedFn("store", {block("entry", {push, ret()})});
    store.params = {closureParam()};

    MirCallInst closureCall;
    closureCall.result = "%t9";
    closureCall.callee = "f";
    closureCall.builtinTag = "Closure.call";
    closureCall.builtinReceiver = value("f");
    closureCall.args = {value("1")};
    closureCall.type = "Int32";
    MirFunction apply =
        namedFn("apply", {block("entry", {closureCall, ret()})});
    apply.params = {closureParam()};

    const auto findingsFor = [&](std::vector<MirFunction> extra) {
        MirProgram program;
        program.entryModule = "test";
        MirModule module;
        module.name = "test";
        module.sourcePath = "src/test.cat";
        module.decls.push_back(store);
        module.decls.push_back(apply);
        for (MirFunction& f : extra) {
            module.decls.push_back(std::move(f));
        }
        program.modules.push_back(module);
        return checkMirClosureEscapes(
            program, buildMirSignatures(program));
    };

    // Straight-line rebind: borrow called, slot rebound to the
    // `move` literal, `move` literal stored. No finding.
    {
        MirFunction main = namedFn("main", {block("entry", {
            create("%t0", false, 10),
            bindSlot("f", slotKey, "%t0"),
            callTo("apply", "f", slotKey),
            create("%t1", true, 11),
            storeSlot("f", slotKey, "%t1"),
            callTo("store", "f", slotKey),
            ret(),
        })});
        expect(findingsFor({main}).empty(),
               "rebound slot stores the move literal, not the "
               "borrow literal");
    }
    // One branch rebinds to `move`, the other keeps the borrow
    // literal: the merge may hold the borrow literal.
    {
        MirFunction main = namedFn("main", {
            block("entry", {
                create("%t0", false, 10),
                bindSlot("f", slotKey, "%t0"),
                branchTo("then", "else"),
            }),
            block("then", {
                create("%t1", true, 11),
                storeSlot("f", slotKey, "%t1"),
                go("join"),
            }),
            block("else", {go("join")}),
            block("join", {callTo("store", "f", slotKey), ret()}),
        });
        const auto findings = findingsFor({main});
        expect(findings.size() == 1 &&
                   findings[0].span.line == 10,
               "one branch keeping the borrow literal escapes "
               "at the merge store");
    }
    // Both branches rebind to `move`: nothing derived reaches
    // the merge.
    {
        MirFunction main = namedFn("main", {
            block("entry", {
                create("%t0", false, 10),
                bindSlot("f", slotKey, "%t0"),
                branchTo("then", "else"),
            }),
            block("then", {
                create("%t1", true, 11),
                storeSlot("f", slotKey, "%t1"),
                go("join"),
            }),
            block("else", {
                create("%t2", true, 12),
                storeSlot("f", slotKey, "%t2"),
                go("join"),
            }),
            block("join", {callTo("store", "f", slotKey), ret()}),
        });
        expect(findingsFor({main}).empty(),
               "both branches rebinding to move leaves the "
               "merge clean");
    }
    // Parameter rebound to a `move` literal before storing:
    // the caller's borrow literal is only called.
    {
        MirFunction clean = namedFn("clean", {block("entry", {
            callTo("apply", "f"),
            create("%t0", true, 20),
            storeSlot("f", "", "%t0"),
            callTo("store", "f"),
            ret(),
        })});
        clean.params = {closureParam()};
        MirFunction main = namedFn("main", {block("entry", {
            create("%t0", false, 10),
            callTo("clean", "%t0"),
            ret(),
        })});
        expect(findingsFor({clean, main}).empty(),
               "parameter rebound to move before storing is "
               "call-only for the borrow literal");
    }
    // Parameter conditionally rebound: one path stores the
    // caller's borrow literal.
    {
        MirFunction maybe = namedFn("maybe", {
            block("entry", {branchTo("then", "join")}),
            block("then", {
                create("%t0", true, 20),
                storeSlot("f", "", "%t0"),
                go("join"),
            }),
            block("join", {callTo("store", "f"), ret()}),
        });
        maybe.params = {closureParam()};
        MirFunction main = namedFn("main", {block("entry", {
            create("%t0", false, 10),
            callTo("maybe", "%t0"),
            ret(),
        })});
        const auto findings = findingsFor({maybe, main});
        expect(findings.size() == 1 &&
                   findings[0].span.line == 10,
               "conditionally rebound parameter may store the "
               "borrow literal");
    }
    // Alias taken before the rebind keeps the borrow literal:
    // storing the rebound slot is legal, storing the alias is
    // the escape.
    {
        MirFunction main = namedFn("main", {block("entry", {
            create("%t0", false, 10),
            bindSlot("f", slotKey, "%t0"),
            bindSlot("alias", aliasKey, "f", slotKey),
            create("%t1", true, 11),
            storeSlot("f", slotKey, "%t1"),
            callTo("store", "f", slotKey),
            callTo("store", "alias", aliasKey),
            ret(),
        })});
        const auto findings = findingsFor({main});
        expect(findings.size() == 1 &&
                   findings[0].span.line == 10,
               "alias still holds the borrow literal after "
               "the slot rebind");
    }
    // Loop back edge: the store receives the `move` literal
    // on the first iteration and the borrow literal rebound
    // at the tail on the second.
    {
        MirFunction main = namedFn("main", {
            block("entry", {
                create("%t0", true, 9),
                bindSlot("f", slotKey, "%t0"),
                go("head"),
            }),
            block("head", {branchTo("body", "exit")}),
            block("body", {
                callTo("store", "f", slotKey),
                create("%t1", false, 20),
                storeSlot("f", slotKey, "%t1"),
                go("head"),
            }),
            block("exit", {ret()}),
        });
        const auto findings = findingsFor({main});
        expect(findings.size() == 1 &&
                   findings[0].span.line == 20,
               "loop back edge carries the borrow literal "
               "into the next iteration's store");
    }
    // Index store of the rebound borrow literal: the stored
    // value itself escapes into the element.
    {
        MirStoreIndexInst indexStore;
        indexStore.object = value("fs");
        indexStore.index = value("0");
        indexStore.value = value("f", slotKey);
        MirFunction main = namedFn("main", {block("entry", {
            create("%t0", true, 9),
            bindSlot("f", slotKey, "%t0"),
            create("%t1", false, 20),
            storeSlot("f", slotKey, "%t1"),
            indexStore,
            ret(),
        })});
        const auto findings = findingsFor({main});
        expect(findings.size() == 1 &&
                   findings[0].span.line == 20,
               "index-assigned borrow literal escapes into "
               "the element");
    }
}


// Instantiation-sensitive bound dispatch: `run_bound[T]`
// forwards its closure parameter through the unresolved
// Generic.method `v.run(f)`. The same template instantiated at
// the call-only `Caller` implementation is clean and at the
// storing `Stash` implementation escapes, in one program; a
// program with only the call-only instantiation (the storing
// implementation still present) has no finding.
void testClosureEscapeBoundDispatch() {
    const auto param = [](const std::string& name,
                          const std::string& type) {
        MirParam p;
        p.name = name;
        p.type = type;
        return p;
    };
    const auto namedFn = [](const std::string& name,
                            std::vector<MirInst> insts) {
        MirFunction f = fn({block("entry", std::move(insts))});
        f.name = name;
        f.linkage.symbol = "test::" + name;
        return f;
    };
    const auto create = [](const std::string& result, size_t line) {
        MirCallInst call;
        call.result = result;
        call.callee = "closure#0";
        call.calleeSymbol = "test::closure#0";
        call.args = {value("base")};
        call.type = "fn(Int32) -> Int32";
        call.builtinTag = "Closure.create";
        call.span = IrSpan{line, 5};
        return call;
    };
    const auto runBoundCall = [](const std::string& receiverType,
                                 const std::string& arg) {
        MirCallInst call;
        call.result = "%r";
        call.callee = "run_bound";
        call.calleeSymbol = "test::run_bound";
        call.builtinTag = "Generic.call";
        call.typeArgs = {receiverType};
        MirValue receiver = value("v");
        receiver.type = "ref mut " + receiverType;
        call.args = {receiver, value(arg)};
        call.type = "Int32";
        return call;
    };

    MirCallInst closureCall;
    closureCall.result = "%t0";
    closureCall.callee = "f";
    closureCall.builtinTag = "Closure.call";
    closureCall.builtinReceiver = value("f");
    closureCall.args = {value("1")};
    closureCall.type = "Int32";
    MirFunction callerRun = namedFn("Caller.run", {closureCall, ret()});
    callerRun.contractName = "Runner";
    callerRun.params = {param("self", "ref mut Caller"),
                        param("f", "fn(Int32) -> Int32")};

    MirCallInst push;
    push.callee = "fs.push";
    push.builtinTag = "Vec.push";
    push.builtinReceiver = value("fs");
    push.args = {value("f")};
    push.type = "Unit";
    MirFunction stashRun = namedFn("Stash.run", {push, ret()});
    stashRun.contractName = "Runner";
    stashRun.params = {param("self", "ref mut Stash"),
                       param("f", "fn(Int32) -> Int32")};

    MirCallInst dispatch;
    dispatch.result = "%t0";
    dispatch.callee = "v.run";
    dispatch.builtinTag = "Generic.method";
    dispatch.contractName = "Runner";
    MirValue receiver = value("v");
    receiver.type = "ref mut T";
    dispatch.builtinReceiver = receiver;
    dispatch.args = {value("f")};
    dispatch.type = "Int32";
    MirFunction runBound = namedFn("run_bound", {dispatch, ret()});
    runBound.typeParams = {"T"};
    runBound.params = {param("v", "ref mut T"),
                       param("f", "fn(Int32) -> Int32")};

    const auto programWith = [&](std::vector<MirInst> mainInsts) {
        MirFunction main = namedFn("main", std::move(mainInsts));
        MirProgram program;
        program.entryModule = "test";
        MirModule module;
        module.name = "test";
        module.sourcePath = "src/test.cat";
        module.decls.push_back(callerRun);
        module.decls.push_back(stashRun);
        module.decls.push_back(runBound);
        module.decls.push_back(main);
        program.modules.push_back(module);
        return program;
    };

    const MirProgram both = programWith({
        create("%t0", 10), runBoundCall("Caller", "%t0"),
        create("%t1", 11), runBoundCall("Stash", "%t1"),
        ret(),
    });
    const std::vector<MirFinding> bothFindings =
        checkMirClosureEscapes(both, buildMirSignatures(both));
    expect(bothFindings.size() == 1 &&
               bothFindings[0].code == "borrow-closure-escape" &&
               bothFindings[0].span.line == 11,
           "bound dispatch escapes only at the storing "
           "instantiation");

    const MirProgram callOnly = programWith({
        create("%t0", 10), runBoundCall("Caller", "%t0"), ret(),
    });
    expect(checkMirClosureEscapes(
               callOnly, buildMirSignatures(callOnly))
               .empty(),
           "call-only bound instantiation is clean with a "
           "storing implementation present");

    // Contract identity is the defining module, not the import
    // alias spelling: the implementations spell the contract
    // `Handler` (the alias they were written through) while the
    // bound dispatch spells it `Runner`, and both carry the
    // identity `src.lib::Runner`. Resolution must still select
    // the storing instantiation and only that one.
    callerRun.contractName = "Handler";
    callerRun.contractIdentity = "src.lib::Runner";
    stashRun.contractName = "Handler";
    stashRun.contractIdentity = "src.lib::Runner";
    dispatch.contractName = "Runner";
    dispatch.contractIdentity = "src.lib::Runner";
    runBound = namedFn("run_bound", {dispatch, ret()});
    runBound.typeParams = {"T"};
    runBound.params = {param("v", "ref mut T"),
                       param("f", "fn(Int32) -> Int32")};
    const MirProgram aliasBoth = programWith({
        create("%t0", 10), runBoundCall("Caller", "%t0"),
        create("%t1", 11), runBoundCall("Stash", "%t1"),
        ret(),
    });
    const std::vector<MirFinding> aliasFindings =
        checkMirClosureEscapes(aliasBoth,
                               buildMirSignatures(aliasBoth));
    expect(aliasFindings.size() == 1 &&
               aliasFindings[0].code == "borrow-closure-escape" &&
               aliasFindings[0].span.line == 11,
           "aliased bound dispatch escapes only at the storing "
           "instantiation");
    const MirProgram aliasCallOnly = programWith({
        create("%t0", 10), runBoundCall("Caller", "%t0"), ret(),
    });
    expect(checkMirClosureEscapes(
               aliasCallOnly, buildMirSignatures(aliasCallOnly))
               .empty(),
           "aliased call-only bound instantiation is clean");

    // A same-spelled contract from another module is a different
    // contract: with the dispatch identity pointing at
    // `src.other::Runner`, neither implementation above is a
    // candidate, so the summary stays optimistic (sema rejects
    // the bound itself; the summary claims no escape it cannot
    // prove) instead of resolving by spelling.
    dispatch.contractIdentity = "src.other::Runner";
    runBound = namedFn("run_bound", {dispatch, ret()});
    runBound.typeParams = {"T"};
    runBound.params = {param("v", "ref mut T"),
                       param("f", "fn(Int32) -> Int32")};
    const MirProgram otherContract = programWith({
        create("%t1", 11), runBoundCall("Stash", "%t1"), ret(),
    });
    expect(checkMirClosureEscapes(
               otherContract, buildMirSignatures(otherContract))
               .empty(),
           "same-spelled contract of another module does not "
           "resolve by spelling");
}


// Bound dispatch that names no single implementation --
// ambiguous same-tailed candidates, an abstract receiver (the
// identity-substitution fallback), or a receiver with no
// candidate -- is judged against every implementation that
// could be selected: the escape is proven exactly when all of
// them store, and one call-only implementation keeps the
// summary optimistic. A creation inside a merely possible
// (summary-only) implementation is not reported, and a dead
// template's creation stays unreported however its dispatch
// would resolve.
void testClosureEscapeBoundAbstractAmbiguous() {
    const auto param = [](const std::string& name,
                          const std::string& type) {
        MirParam p;
        p.name = name;
        p.type = type;
        return p;
    };
    const auto namedFn = [](const std::string& name,
                            const std::string& symbol,
                            std::vector<MirInst> insts) {
        MirFunction f = fn({block("entry", std::move(insts))});
        f.name = name;
        f.linkage.symbol = symbol;
        return f;
    };
    const auto create = [](const std::string& result, size_t line) {
        MirCallInst call;
        call.result = result;
        call.callee = "closure#0";
        call.calleeSymbol = "test::closure#0";
        call.args = {value("base")};
        call.type = "fn(Int32) -> Int32";
        call.builtinTag = "Closure.create";
        call.span = IrSpan{line, 5};
        return call;
    };
    const auto pushF = [] {
        MirCallInst push;
        push.callee = "fs.push";
        push.builtinTag = "Vec.push";
        push.builtinReceiver = value("fs");
        push.args = {value("f")};
        push.type = "Unit";
        return push;
    };
    const auto callF = [] {
        MirCallInst call;
        call.result = "%t0";
        call.callee = "f";
        call.builtinTag = "Closure.call";
        call.builtinReceiver = value("f");
        call.args = {value("1")};
        call.type = "Int32";
        return call;
    };
    // One `Runner.run` implementation for `typeName`, storing or
    // only calling, under an explicit linkage symbol.
    const auto impl = [&](const std::string& typeName,
                          const std::string& symbol, bool stores) {
        MirFunction f = namedFn(
            typeName + ".run", symbol,
            {stores ? MirInst(pushF()) : MirInst(callF()), ret()});
        f.contractName = "Runner";
        f.contractIdentity = "src.lib::Runner";
        f.params = {param("self", "ref mut " + typeName),
                    param("f", "fn(Int32) -> Int32")};
        return f;
    };
    MirCallInst dispatch;
    dispatch.result = "%t0";
    dispatch.callee = "v.run";
    dispatch.builtinTag = "Generic.method";
    dispatch.contractName = "Runner";
    dispatch.contractIdentity = "src.lib::Runner";
    MirValue receiver = value("v");
    receiver.type = "ref mut T";
    dispatch.builtinReceiver = receiver;
    dispatch.args = {value("f")};
    dispatch.type = "Int32";
    MirFunction runBound = namedFn(
        "run_bound", "test::run_bound", {dispatch, ret()});
    runBound.typeParams = {"T"};
    runBound.params = {param("v", "ref mut T"),
                       param("f", "fn(Int32) -> Int32")};
    // `run_bound` instantiated at `receiverType`, or with no
    // type arguments stamped (the identity fallback: the
    // dispatch receiver stays abstract).
    const auto runBoundCall = [](
                                  const std::string& receiverType,
                                  const std::string& arg) {
        MirCallInst call;
        call.result = "%r";
        call.callee = "run_bound";
        call.calleeSymbol = "test::run_bound";
        call.builtinTag = "Generic.call";
        if (!receiverType.empty()) {
            call.typeArgs = {receiverType};
        }
        MirValue v = value("v");
        v.type = "ref mut " + receiverType;
        call.args = {v, value(arg)};
        call.type = "Int32";
        return call;
    };
    const auto programWith = [&](
                                 std::vector<MirFunction> impls,
                                 std::vector<MirInst> mainInsts) {
        MirFunction main =
            namedFn("main", "test::main", std::move(mainInsts));
        MirProgram program;
        program.entryModule = "test";
        MirModule module;
        module.name = "test";
        module.sourcePath = "src/test.cat";
        for (MirFunction& f : impls) {
            module.decls.push_back(std::move(f));
        }
        module.decls.push_back(runBound);
        module.decls.push_back(main);
        program.modules.push_back(module);
        return program;
    };
    const auto findingsOf = [](const MirProgram& program) {
        return checkMirClosureEscapes(
            program, buildMirSignatures(program));
    };

    // Ambiguous: two same-tailed `Stash.run` implementations
    // under different module symbols and an unqualified
    // receiver, so neither exact symbol selects. Both store --
    // and a call-only `Caller` implementation elsewhere does
    // not save it, because the receiver tail already excludes
    // it -- so the escape is proven.
    const MirProgram ambigBothStore = programWith(
        {impl("Stash", "src.left::Stash.run", true),
         impl("Stash", "src.right::Stash.run", true),
         impl("Caller", "test::Caller.run", false)},
        {create("%t0", 10), runBoundCall("Stash", "%t0"), ret()});
    const std::vector<MirFinding> ambigFindings =
        findingsOf(ambigBothStore);
    expect(ambigFindings.size() == 1 &&
               ambigFindings[0].code == "borrow-closure-escape" &&
               ambigFindings[0].span.line == 10,
           "ambiguous dispatch escapes when every candidate "
           "stores");

    // Ambiguous with one call-only candidate: that candidate
    // may be the selected one, so no escape is proven.
    const MirProgram ambigOneCall = programWith(
        {impl("Stash", "src.left::Stash.run", true),
         impl("Stash", "src.right::Stash.run", false)},
        {create("%t0", 10), runBoundCall("Stash", "%t0"), ret()});
    expect(findingsOf(ambigOneCall).empty(),
           "ambiguous dispatch with a call-only candidate is "
           "optimistic");

    // Ambiguous precision: a concrete candidate whose `self`
    // type this receiver is not (`Pair[Int32, Bool]` against a
    // `Pair[Bool, Int32]` receiver) cannot be selected, so its
    // call-only body does not keep the summary optimistic when
    // the applicable candidate stores.
    const auto concretePairImpl = [&](
                                      const std::string& selfType,
                                      const std::string& symbol,
                                      bool stores) {
        MirFunction f = namedFn(
            "Pair.run", symbol,
            {stores ? MirInst(pushF()) : MirInst(callF()), ret()});
        f.contractName = "Runner";
        f.contractIdentity = "src.lib::Runner";
        f.params = {param("self", "ref mut " + selfType),
                    param("f", "fn(Int32) -> Int32")};
        return f;
    };
    const MirProgram ambigApplicableOnly = programWith(
        {concretePairImpl(
             "Pair[Int32, Bool]", "src.left::Pair.run", false),
         concretePairImpl(
             "Pair[Bool, Int32]", "src.right::Pair.run", true)},
        {create("%t0", 10),
         runBoundCall("Pair[Bool, Int32]", "%t0"), ret()});
    expect(findingsOf(ambigApplicableOnly).size() == 1,
           "ambiguous dispatch ignores candidates whose self "
           "type the receiver is not");

    // Abstract receiver: no type arguments stamped, so the
    // dispatch could select any `Runner` implementation. All
    // store: proven. One only calls: optimistic, because the
    // eventual instantiation may be that one.
    const MirProgram abstractAllStore = programWith(
        {impl("Stash", "test::Stash.run", true),
         impl("Vault", "test::Vault.run", true)},
        {create("%t0", 10), runBoundCall("", "%t0"), ret()});
    expect(findingsOf(abstractAllStore).size() == 1,
           "abstract dispatch escapes when every implementation "
           "stores");
    const MirProgram abstractOneCall = programWith(
        {impl("Stash", "test::Stash.run", true),
         impl("Caller", "test::Caller.run", false)},
        {create("%t0", 10), runBoundCall("", "%t0"), ret()});
    expect(findingsOf(abstractOneCall).empty(),
           "abstract dispatch with a call-only implementation "
           "is optimistic");

    // No candidate for the receiver head: judged against every
    // contract implementation the same way. (Sema rejects the
    // unsatisfied bound in source; this is the MIR-level proof
    // for a dispatch that reaches the summary unresolved.)
    const MirProgram noCandidateAllStore = programWith(
        {impl("Stash", "test::Stash.run", true),
         impl("Vault", "test::Vault.run", true)},
        {create("%t0", 10), runBoundCall("Plain", "%t0"), ret()});
    expect(findingsOf(noCandidateAllStore).size() == 1,
           "candidate-less dispatch escapes when every "
           "implementation stores");
    const MirProgram noCandidateOneCall = programWith(
        {impl("Stash", "test::Stash.run", true),
         impl("Caller", "test::Caller.run", false)},
        {create("%t0", 10), runBoundCall("Plain", "%t0"), ret()});
    expect(findingsOf(noCandidateOneCall).empty(),
           "candidate-less dispatch with a call-only "
           "implementation is optimistic");
    // No implementation at all: nothing could store, so no
    // escape is proven.
    const MirProgram noImpl = programWith(
        {}, {create("%t0", 10), runBoundCall("Plain", "%t0"),
             ret()});
    expect(findingsOf(noImpl).empty(),
           "dispatch with no implementation is optimistic");

    // A creation inside a merely possible implementation is
    // not reported: the left generic `Box[T]` candidate creates
    // a borrow closure and stores it, the right candidate only
    // calls, and the ambiguous dispatch may select the right
    // one -- neither the candidate's creation nor the forwarded
    // creation in `main` is a proven escape.
    const auto genericBoxImpl = [&](
                                    const std::string& symbol,
                                    bool createsAndStores) {
        std::vector<MirInst> insts;
        if (createsAndStores) {
            insts.push_back(create("%t1", 30));
            MirCallInst push = pushF();
            push.args = {value("%t1")};
            insts.push_back(push);
        } else {
            insts.push_back(callF());
        }
        insts.push_back(ret());
        MirFunction f =
            namedFn("Box.run", symbol, std::move(insts));
        f.contractName = "Runner";
        f.contractIdentity = "src.lib::Runner";
        f.typeParams = {"T"};
        f.params = {param("self", "ref mut Box[T]"),
                    param("f", "fn(Int32) -> Int32")};
        return f;
    };
    const MirProgram summaryOnlyCreation = programWith(
        {genericBoxImpl("src.left::Box.run", true),
         genericBoxImpl("src.right::Box.run", false)},
        {create("%t0", 10), runBoundCall("Box[Int32]", "%t0"),
         ret()});
    expect(findingsOf(summaryOnlyCreation).empty(),
           "creation inside a summary-only candidate is not "
           "reported");

    // Dead template: the creation and its dispatch sit in a
    // template no call instantiates, with only storing
    // implementations in the program. Monomorphization drops
    // it, so the summary reports nothing.
    MirCallInst deadDispatch = dispatch;
    deadDispatch.args = {value("%t0")};
    MirFunction makeAndRun = namedFn(
        "make_and_run", "test::make_and_run",
        {create("%t0", 40), deadDispatch, ret()});
    makeAndRun.typeParams = {"T"};
    makeAndRun.params = {param("v", "ref mut T")};
    MirProgram deadTemplate;
    deadTemplate.entryModule = "test";
    MirModule deadModule;
    deadModule.name = "test";
    deadModule.sourcePath = "src/test.cat";
    deadModule.decls.push_back(impl("Stash", "test::Stash.run", true));
    deadModule.decls.push_back(makeAndRun);
    deadModule.decls.push_back(
        namedFn("main", "test::main", {ret()}));
    deadTemplate.modules.push_back(deadModule);
    expect(findingsOf(deadTemplate).empty(),
           "dead template creation is not reported");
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

    // A definite borrow conflict is a user error, not an
    // internal error: the gate frames it as an ownership
    // diagnostic (CAT0202) with tutor help.
    MirProgram borrowBad;
    borrowBad.entryModule = "test";
    MirModule borrowModule;
    borrowModule.name = "test";
    const std::string xKey = "$local.binding.1";
    const std::string rKey = "$local.binding.2";
    borrowModule.decls.push_back(fn({block("entry", {
        bindOwned("x", xKey), borrowBind("r", rKey, "x", xKey, false),
        redefine("x", xKey), useRef("r", rKey, false), ret(),
    })}));
    borrowBad.modules.push_back(borrowModule);
    bool borrowFramed = false;
    try {
        enforceMirCheck(borrowBad);
    } catch (const DiagnosticError& error) {
        const std::string formatted =
            error.diagnostics().empty()
                ? std::string{}
                : formatDiagnostic(error.diagnostics().front(),
                                   "test.cat", "");
        borrowFramed =
            std::string(error.what()).find("internal") ==
                std::string::npos &&
            formatted.find("error[CAT0202]") != std::string::npos &&
            formatted.find("internal error") == std::string::npos &&
            formatted.find("compiler bug") == std::string::npos &&
            formatted.find("help:") != std::string::npos;
        if (!borrowFramed) {
            std::cerr << "enforce framing: " << error.what() << "\n"
                      << formatted << "\n";
        }
    }
    if (!borrowFramed) {
        const MirCheckResult borrowResult = checkMirProgram(borrowBad);
        std::cerr << formatMirCheckReport(borrowResult);
    }
    expect(borrowFramed,
           "borrow definite is a CAT0202 user diagnostic, not internal");

    const MirCheckResult result = checkMirProgram(clean);
    expect(result.definiteCount() == 0 && result.stats.functions == 1,
           "check stats count functions");
    expect(formatMirCheckReport(result).find("result=ok") !=
               std::string::npos,
           "report says ok");

    // The mir-check report prints at=<path>:<line>:<col> for a
    // finding carrying its module's source path (the check/build
    // diagnostic shape, imported modules included); a pathless
    // hand-built finding keeps bare line=/col=.
    MirCheckResult located;
    MirFinding imported;
    imported.severity = MirFindingSeverity::Definite;
    imported.code = "temporary-borrow-escape";
    imported.moduleName = "src.lib";
    imported.sourcePath = "src/lib.cat";
    imported.functionName = "leak_len";
    imported.span = IrSpan{17, 5};
    imported.message = "borrows a temporary";
    located.findings.push_back(imported);
    MirFinding pathless = imported;
    pathless.sourcePath.clear();
    located.findings.push_back(pathless);
    const std::string locatedReport = formatMirCheckReport(located);
    expect(locatedReport.find("at=src/lib.cat:17:5") !=
               std::string::npos,
           "report finding carries path:line:col");
    expect(locatedReport.find("line=17 col=5") != std::string::npos,
           "pathless finding keeps bare line/col");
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

void testStampedCallArgMove() {
    const std::string sKey = "$local.binding.1";
    // Builtin call with a stamped owned parameter (Vec.push /
    // Anchor.new shape): the argument moves even though no
    // MirFunction resolves, and it is no longer untracked.
    MirCallInst push;
    push.callee = "names.push";
    push.builtinTag = std::string("Vec.push");
    push.args = {owned("s", sKey)};
    push.argParamKinds = {MirPlaceKind::Owned};
    push.type = "Unit";
    push.span = IrSpan{8, 1};
    const MirFunction bad = fn({block("entry", {
        bindOwned("s", sKey), push, use("s", sKey), ret(),
    })});
    expect(hasCode(allFindings(bad), "use-after-move",
                   MirFindingSeverity::Definite),
           "stamped owned builtin arg moves");
    const MirCfg cfg = buildMirCfg(bad);
    const MirMoveAnalysisResult moves =
        analyzeMirMoves("test", bad, cfg, {});
    expect(moves.untrackedCallArgs == 0,
           "stamped builtin arg is tracked");
    expect(moves.movesInferred == 1, "builtin arg move counted");

    // Stamped plain parameter (println / f-string shape): a read,
    // tracked, never a move.
    MirCallInst print = push;
    print.callee = "println";
    print.builtinTag.reset();
    print.argParamKinds = {MirPlaceKind::Plain};
    const MirFunction clean = fn({block("entry", {
        bindOwned("s", sKey), print, use("s", sKey), drop("s", sKey),
        ret(),
    })});
    expect(definite(allFindings(clean)) == 0,
           "stamped plain arg does not move");
    const MirCfg cleanCfg = buildMirCfg(clean);
    expect(analyzeMirMoves("test", clean, cleanCfg, {})
                   .untrackedCallArgs == 0,
           "stamped plain arg is tracked");

    // Stamped ref parameter (foreign/builtin borrow): no move,
    // and a second stamped call after a real move still sees the
    // moved state.
    MirCallInst borrowArg = push;
    borrowArg.argParamKinds = {MirPlaceKind::Ref};
    const MirFunction borrowClean = fn({block("entry", {
        bindOwned("s", sKey), borrowArg, use("s", sKey),
        drop("s", sKey), ret(),
    })});
    expect(definite(allFindings(borrowClean)) == 0,
           "stamped ref arg does not move");
}

void testScrutineeConsume() {
    const std::string mKey = "$local.binding.1";
    const std::string xKey = "$local.binding.2";
    // Consuming pick: scrutinee moves, payload binding owns.
    MirPickInst pick;
    pick.value = owned("m", mKey);
    pick.cases = {
        MirPickCase{"Some", {"x"}, "some", {xKey}},
        MirPickCase{"None", {}, "none", {}},
    };
    pick.consumesScrutinee = true;
    pick.span = IrSpan{8, 1};
    const MirFunction bad = fn({
        block("entry", {bindOwned("m", mKey), pick}),
        block("some", {use("x", xKey), drop("x", xKey), go("join")}),
        block("none", {go("join")}),
        block("join", {use("m", mKey), ret()}),
    });
    expect(hasCode(allFindings(bad), "use-after-move",
                   MirFindingSeverity::Definite),
           "use after consuming pick is definite");

    const MirFunction clean = fn({
        block("entry", {bindOwned("m", mKey), pick}),
        block("some", {use("x", xKey), drop("x", xKey), go("join")}),
        block("none", {go("join")}),
        block("join", {ret()}),
    });
    expect(definite(allFindings(clean)) == 0,
           "consuming pick with payload drop passes");

    // Wildcard leaf disposal drop of the consumed scrutinee is
    // the exactly-once drop, not drop-after-move.
    MirDropInst disposal = drop("m", mKey);
    disposal.afterConsume = true;
    const MirFunction wildcard = fn({
        block("entry", {bindOwned("m", mKey), pick}),
        block("some", {use("x", xKey), drop("x", xKey), go("join")}),
        block("none", {disposal, go("join")}),
        block("join", {ret()}),
    });
    expect(definite(allFindings(wildcard)) == 0,
           "wildcard disposal drop after pick passes");

    // Plain pick (no stamp): scrutinee is only read and may be
    // used and dropped after the join.
    MirPickInst plainPick = pick;
    plainPick.consumesScrutinee = false;
    const MirFunction plain = fn({
        block("entry", {bindOwned("m", mKey), plainPick}),
        block("some", {use("x", xKey), go("join")}),
        block("none", {go("join")}),
        block("join", {use("m", mKey), drop("m", mKey), ret()}),
    });
    expect(definite(allFindings(plain)) == 0,
           "plain pick does not consume scrutinee");

    // Consuming try: scrutinee moves on both edges.
    const std::string rKey = "$local.binding.3";
    const std::string okKey = "$local.binding.4";
    const std::string failKey = "$local.binding.5";
    MirTryInst tryInst;
    tryInst.value = owned("r", rKey);
    tryInst.okName = "v";
    tryInst.failName = "err";
    tryInst.failLabel = "fail";
    tryInst.okBindingKey = okKey;
    tryInst.failBindingKey = failKey;
    tryInst.consumesScrutinee = true;
    tryInst.span = IrSpan{9, 1};
    const MirFunction tryBad = fn({
        block("entry", {bindOwned("r", rKey), tryInst,
                        use("r", rKey), ret()}),
        block("fail", {use("err", failKey), drop("err", failKey),
                       ret()}),
    });
    expect(hasCode(allFindings(tryBad), "use-after-move",
                   MirFindingSeverity::Definite),
           "use after consuming try is definite");
    const MirFunction tryClean = fn({
        block("entry", {bindOwned("r", rKey), tryInst,
                        use("v", okKey), drop("v", okKey), ret()}),
        block("fail", {use("err", failKey), drop("err", failKey),
                       ret()}),
    });
    expect(definite(allFindings(tryClean)) == 0,
           "consuming try with payload drops passes");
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
    testStampedCallArgMove();
    testScrutineeConsume();
    claw::frontend::mir_analysis_tests::testScanBorrowConflict();
    claw::frontend::mir_analysis_tests::testStampedReceiverBorrow();
    claw::frontend::mir_analysis_tests::testFieldPathPrecision();
    claw::frontend::mir_analysis_tests::testParamRootBorrows();
    claw::frontend::mir_analysis_tests::testBorrowMutateConflict();
    claw::frontend::mir_analysis_tests::testTwoRefMut();
    claw::frontend::mir_analysis_tests::testBorrowAcrossBranch();
    claw::frontend::mir_analysis_tests::testBorrowRebindKill();
    claw::frontend::mir_analysis_tests::testReborrow();
    claw::frontend::mir_analysis_tests::testCarrierProvenance();
    claw::frontend::mir_analysis_tests::testCarrierRebindPayloadlessFlow();
    claw::frontend::mir_analysis_tests::testCarrierRebindCandidateCallFlow();
    claw::frontend::mir_analysis_tests::testPickTryTokenInheritance();
    claw::frontend::mir_analysis_tests::testClosureCaptureProvenance();
    claw::frontend::mir_analysis_tests::testBranchTempProvenance();
    claw::frontend::mir_analysis_tests::testStaticAndParamProvenance();
    claw::frontend::mir_analysis_tests::testMustEnterScanRebind();
    claw::frontend::mir_analysis_tests::testClosureCallProvenance();
    claw::frontend::mir_analysis_tests::testTemporaryBorrowEscape();
    claw::frontend::mir_analysis_tests::testAnonymousTemporaryProvenance();
    claw::frontend::mir_analysis_tests::testStampedProvenanceSources();
    testClosureEscapeSummary();
    testClosureEscapePerLiteralRebind();
    testClosureEscapeBoundDispatch();
    testClosureEscapeBoundAbstractAmbiguous();
    testEnforceGate();
    testPlaceholderFindings();
    if (claw::frontend::mir_analysis_tests::failures != 0) {
        std::cerr << claw::frontend::mir_analysis_tests::failures
                  << " MIR analysis test failure(s)\n";
        return 1;
    }
    std::cout << "mir-analysis tests passed\n";
    return 0;
}
