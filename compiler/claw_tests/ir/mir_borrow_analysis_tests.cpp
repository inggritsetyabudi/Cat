// Borrow-conflict unit tests for the MIR CFG gate, over
// hand-built MIR (see mir_analysis_tests.cpp for the CFG,
// drop, and move suites sharing these helpers).

#include "mir_analysis_test_helpers.h"

namespace claw::frontend::mir_analysis_tests {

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

void testBorrowRebindKill() {
    const std::string xKey = "$local.binding.1";
    const std::string rKey = "$local.binding.2";

    // Rebinding the carrier kills the old borrow: mutating the
    // owner between the old view's last read and the rebind is
    // legal, and the use after the rebind reads the new borrow.
    const MirFunction clean = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("r", rKey, "x", xKey, false),
        useRef("r", rKey, false), redefine("x", xKey),
        borrowStore("r", rKey, "x", xKey, false),
        useRef("r", rKey, false), ret(),
    })});
    expect(definite(allFindings(clean)) == 0,
           "owner mutate before carrier rebind passes");

    // A conditional rebind does not kill on the path that skips
    // it: the join use may still read the old borrow.
    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "then";
    branch.falseLabel = "else";
    const MirFunction conditional = fn({
        block("entry", {bindOwned("x", xKey),
                        borrowBind("r", rKey, "x", xKey, false),
                        useRef("r", rKey, false), redefine("x", xKey),
                        branch}),
        block("then", {borrowStore("r", rKey, "x", xKey, false),
                       go("join")}),
        block("else", {go("join")}),
        block("join", {useRef("r", rKey, false), ret()}),
    });
    expect(hasCode(allFindings(conditional), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "conditional carrier rebind still conflicts");

    // Writing through a ref mut carrier is a use, not a kill: a
    // second ref mut created before the write-through conflicts.
    const std::string bKey = "$local.binding.3";
    MirStoreInst writeThrough;
    writeThrough.target = "r";
    writeThrough.value = value("5");
    writeThrough.targetBindingKey = rKey;
    writeThrough.throughBorrow = true;
    writeThrough.span = IrSpan{9, 1};
    const MirFunction through = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("r", rKey, "x", xKey, true),
        useRef("r", rKey, true), borrowBind("b", bKey, "x", xKey, true),
        writeThrough, useRef("r", rKey, true), useRef("b", bKey, true),
        ret(),
    })});
    expect(hasCode(allFindings(through), "conflicting-borrows",
                   MirFindingSeverity::Definite),
           "write-through does not kill carrier liveness");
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



} // namespace claw::frontend::mir_analysis_tests
