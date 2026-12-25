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




void testScanBorrowConflict() {
    const std::string valuesKey = "$local.binding.1";
    const std::string itemKey = "$local.binding.2";
    MirScanInst scan;
    scan.itemName = "item";
    scan.itemType = "ref Int32";
    scan.iterable = owned("values", valuesKey);
    scan.bodyLabel = "body";
    scan.exitLabel = "exit";
    scan.itemBindingKey = itemKey;
    scan.borrowsIterable = true;
    scan.span = IrSpan{8, 1};

    // Mutating the owner in the body while the item is still
    // used afterwards conflicts with the scan borrow.
    const MirFunction bad = fn({
        block("entry", {bindOwned("values", valuesKey), go("head")}),
        block("head", {scan}),
        block("body", {redefine("values", valuesKey),
                       useRef("item", itemKey, false), go("head")}),
        block("exit", {drop("values", valuesKey), ret()}),
    });
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "owner mutate during scan borrow conflicts");

    // Reading the item, then mutating the owner after the scan
    // has ended, is clean.
    const MirFunction clean = fn({
        block("entry", {bindOwned("values", valuesKey), go("head")}),
        block("head", {scan}),
        block("body", {useRef("item", itemKey, false), go("head")}),
        block("exit", {redefine("values", valuesKey),
                       use("values", valuesKey),
                       drop("values", valuesKey), ret()}),
    });
    expect(definite(allFindings(clean)) == 0,
           "owner mutate after scan passes");
}

void testStampedReceiverBorrow() {
    const std::string xKey = "$local.binding.1";
    const std::string mKey = "$local.binding.2";
    // Builtin receiver stamped ref (String.len shape): creating
    // that shared borrow while a ref mut borrow is still used
    // conflicts, exactly like an explicit ref.
    MirCallInst len;
    len.callee = "x.len";
    len.builtinTag = std::string("String.len");
    len.builtinReceiver = owned("x", xKey);
    len.receiverParamKind = MirPlaceKind::Ref;
    len.result = std::string("%t1");
    len.type = "USize";
    len.span = IrSpan{8, 1};
    const MirFunction bad = fn({block("entry", {
        bindOwned("x", xKey), borrowBind("m", mKey, "x", xKey, true),
        len, useRef("m", mKey, true), ret(),
    })});
    expect(hasCode(allFindings(bad), "conflicting-borrows",
                   MirFindingSeverity::Definite),
           "stamped ref receiver vs live ref mut conflicts");

    // Stamped owned receiver (consuming method): the receiver
    // place moves.
    MirCallInst consume = len;
    consume.receiverParamKind = MirPlaceKind::Owned;
    const MirFunction moved = fn({block("entry", {
        bindOwned("x", xKey), consume, use("x", xKey), ret(),
    })});
    expect(hasCode(allFindings(moved), "use-after-move",
                   MirFindingSeverity::Definite),
           "stamped owned receiver moves");
}


void testFieldPathPrecision() {
    const std::string holderKey = "$local.binding.1";
    const std::string itemKey = "$local.binding.2";
    MirScanInst scan;
    scan.itemName = "value";
    scan.itemType = "ref Int32";
    scan.iterable = value("%t2");
    scan.bodyLabel = "body";
    scan.exitLabel = "exit";
    scan.itemBindingKey = itemKey;
    scan.borrowsIterable = true;
    scan.iterableRootKey = holderKey;
    scan.iterableRootName = "holder";
    scan.iterablePath = "values";
    scan.span = IrSpan{8, 1};

    const auto storeField = [&](const std::string& field) {
        MirStoreFieldInst store;
        store.object = owned("holder", holderKey);
        store.field = field;
        store.value = value("7");
        store.span = IrSpan{9, 1};
        return store;
    };

    // Mutating a disjoint field while the scan item (borrowing
    // holder.values) is still used is legal.
    const MirFunction disjoint = fn({
        block("entry", {bindOwned("holder", holderKey), go("head")}),
        block("head", {scan}),
        block("body", {storeField("other"),
                       useRef("value", itemKey, false), go("head")}),
        block("exit", {drop("holder", holderKey), ret()}),
    });
    expect(definite(allFindings(disjoint)) == 0,
           "disjoint field mutate during scan passes");

    // Mutating the scanned field itself conflicts.
    const MirFunction same = fn({
        block("entry", {bindOwned("holder", holderKey), go("head")}),
        block("head", {scan}),
        block("body", {storeField("values"),
                       useRef("value", itemKey, false), go("head")}),
        block("exit", {drop("holder", holderKey), ret()}),
    });
    expect(hasCode(allFindings(same), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "same field mutate during scan conflicts");
}


void testParamRootBorrows() {
    // Ordinary fn parameters carry no backend binding key (their
    // identity is the name), so a scan item or reborrow rooted at
    // a parameter used to be untracked: the scan root stamp was
    // empty and keyless parameter events were skipped. Lowering
    // now stamps the scan root as "$place.<name>" and the borrow
    // check maps keyless parameter events to the same identity.
    const std::string itemKey = "$local.binding.2";
    const auto paramFn = [](std::vector<MirBlock> blocks, bool mut) {
        MirFunction f = fn(std::move(blocks));
        MirParam param;
        param.name = "values";
        param.type = mut ? "ref mut Vec[Int32]" : "ref Vec[Int32]";
        param.placeKind = mut ? MirPlaceKind::RefMut : MirPlaceKind::Ref;
        f.params = {param};
        return f;
    };
    const auto pushParam = [](bool mut) {
        MirCallInst push;
        push.callee = "values.push";
        push.builtinTag = "Vec.push";
        push.builtinReceiver = refValue("values", "", mut);
        push.args = {value("9")};
        push.type = "Unit";
        push.span = IrSpan{9, 1};
        return push;
    };

    MirScanInst scan;
    scan.itemName = "item";
    scan.itemType = "Int32";
    scan.iterable = refValue("values", "", true);
    scan.bodyLabel = "body";
    scan.exitLabel = "exit";
    scan.itemBindingKey = itemKey;
    scan.borrowsIterable = true;
    scan.iterableRootKey = "$place.values";
    scan.iterableRootName = "values";
    scan.span = IrSpan{8, 1};

    // Pushing through the ref mut parameter inside the scan body
    // while the item is still used conflicts with the scan borrow.
    const MirFunction bad = paramFn({
        block("entry", {go("head")}),
        block("head", {scan}),
        block("body", {pushParam(true), useRef("item", itemKey, false),
                       go("head")}),
        block("exit", {ret()}),
    }, true);
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "push through scan parameter root conflicts");
    const MirBorrowCheckResult badBorrows =
        checkMirBorrows("test", bad, buildMirCfg(bad), {});
    expect(badBorrows.untrackedBorrowBindings == 0 &&
               badBorrows.trackedBorrows == 2,
           "scan over parameter is tracked, not untracked");

    // The same push after the scan has ended is clean.
    const MirFunction clean = paramFn({
        block("entry", {go("head")}),
        block("head", {scan}),
        block("body", {useRef("item", itemKey, false), go("head")}),
        block("exit", {pushParam(true), ret()}),
    }, true);
    expect(definite(allFindings(clean)) == 0,
           "push through parameter after scan passes");

    // A reborrow of a ref parameter is tracked under the
    // parameter root, and mutating the parameter place while the
    // reborrow is live conflicts.
    const std::string viewKey = "$local.binding.3";
    MirBindingInst view = borrowBind("view", viewKey, "values", "", false);
    view.init->placeKind = MirPlaceKind::Ref;
    const MirFunction reborrow = paramFn({
        block("entry", {view, pushParam(false),
                        useRef("view", viewKey, false), ret()}),
    }, false);
    expect(hasCode(allFindings(reborrow), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "mutate parameter while its reborrow live conflicts");
    const MirBorrowCheckResult reborrowBorrows =
        checkMirBorrows("test", reborrow, buildMirCfg(reborrow), {});
    expect(reborrowBorrows.untrackedBorrowBindings == 0 &&
               reborrowBorrows.trackedBorrows == 2,
           "reborrow of parameter is tracked, not untracked");
}

namespace {

// Call whose result temp carries a stamped borrow source
// (`values.span()`, `arena.try_get(id)` shape).
MirCallInst borrowCall(
    const std::string& result, const std::string& ownerName,
    const std::string& ownerKey, const std::string& type) {
    MirCallInst call;
    call.result = result;
    call.callee = ownerName + ".view";
    call.builtinReceiver = owned(ownerName, ownerKey);
    call.receiverParamKind = MirPlaceKind::Ref;
    call.borrowFromReceiver = true;
    call.type = type;
    call.span = IrSpan{8, 1};
    return call;
}

MirBindingInst carrierBind(
    const std::string& name, const std::string& key,
    const std::string& temp, const std::string& type) {
    MirBindingInst inst;
    inst.name = name;
    inst.type = type;
    inst.init = value(temp);
    inst.init->type = type;
    inst.bindingKey = key;
    inst.placeKind = MirPlaceKind::Carrier;
    inst.span = IrSpan{9, 1};
    return inst;
}

MirCallInst useCarrier(const std::string& name, const std::string& key) {
    MirCallInst inst;
    inst.callee = "println";
    MirValue arg = value(name, key);
    arg.placeKind = MirPlaceKind::Carrier;
    inst.args = {arg};
    inst.type = "Unit";
    inst.span = IrSpan{10, 1};
    return inst;
}

MirValue carrierValue(const std::string& text, const std::string& type) {
    MirValue v = value(text);
    v.type = type;
    v.placeKind = MirPlaceKind::Carrier;
    return v;
}

MirChoiceMakeInst choiceMake(
    const std::string& result, const std::string& type,
    const std::string& variant, std::vector<MirValue> payloads) {
    MirChoiceMakeInst inst;
    inst.result = result;
    inst.type = type;
    inst.variantName = variant;
    inst.payloads = std::move(payloads);
    inst.span = IrSpan{13, 1};
    return inst;
}

// c = %t9  (plain store rebinding a carrier binding)
MirStoreInst carrierStore(
    const std::string& name, const std::string& key,
    const std::string& temp, const std::string& type) {
    MirStoreInst inst;
    inst.target = name;
    inst.value = carrierValue(temp, type);
    inst.targetBindingKey = key;
    inst.span = IrSpan{14, 1};
    return inst;
}

size_t untrackedOf(const MirFunction& f) {
    const MirCfg cfg = buildMirCfg(f);
    return checkMirBorrows("test", f, cfg, {}).untrackedBorrowBindings;
}

} // namespace

void testCarrierProvenance() {
    const std::string xKey = "$local.binding.1";
    const std::string viewKey = "$local.binding.2";
    // val view = values.span(); mutate owner; use view: the
    // carrier binding adopts the call temp's borrow provenance.
    const MirFunction bad = fn({block("entry", {
        bindOwned("values", xKey),
        borrowCall("%t0", "values", xKey, "Span[Int32]"),
        carrierBind("view", viewKey, "%t0", "Span[Int32]"),
        redefine("values", xKey), useCarrier("view", viewKey), ret(),
    })});
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "carrier span provenance conflicts with owner mutate");
    expect(untrackedOf(bad) == 0, "carrier span binding tracked");

    // Carrier copy inherits the same root.
    const std::string copyKey = "$local.binding.3";
    MirBindingInst copy;
    copy.name = "again";
    copy.type = "Span[Int32]";
    MirValue copyInit = value("view", viewKey);
    copyInit.placeKind = MirPlaceKind::Carrier;
    copy.init = copyInit;
    copy.bindingKey = copyKey;
    copy.placeKind = MirPlaceKind::Carrier;
    copy.span = IrSpan{11, 1};
    const MirFunction copyBad = fn({block("entry", {
        bindOwned("values", xKey),
        borrowCall("%t0", "values", xKey, "Span[Int32]"),
        carrierBind("view", viewKey, "%t0", "Span[Int32]"), copy,
        redefine("values", xKey), useCarrier("again", copyKey), ret(),
    })});
    expect(hasCode(allFindings(copyBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "carrier copy provenance conflicts with owner mutate");

    // Mutate after the carrier's last use stays clean.
    const MirFunction clean = fn({block("entry", {
        bindOwned("values", xKey),
        borrowCall("%t0", "values", xKey, "Span[Int32]"),
        carrierBind("view", viewKey, "%t0", "Span[Int32]"),
        useCarrier("view", viewKey), redefine("values", xKey),
        use("values", xKey), drop("values", xKey), ret(),
    })});
    expect(definite(allFindings(clean)) == 0,
           "owner mutate after carrier last use passes");

    // Span[fn] over a Vec[fn] owner whose fn payload proved
    // no capture roots (the empty/default owner state roots
    // only the static set): the span provenance roots at the
    // owner place itself, so mutating the owner while the
    // span is live is definite and mutating after its last
    // use is clean. Without the owner-place root the forward
    // state followed the owner's empty capture set and push
    // under a live Span[fn] passed this gate.
    const std::string fnVec = "Vec[fn(Int32) -> Int32]";
    const std::string fnSpan = "Span[fn(Int32) -> Int32]";
    MirCallInst emptyVec;
    emptyVec.result = "%t9";
    emptyVec.callee = "Vec.default";
    emptyVec.builtinTag = "Vec.default";
    emptyVec.type = fnVec;
    emptyVec.span = IrSpan{7, 1};
    MirBindingInst fnOwner = bindOwned("fs", xKey);
    fnOwner.type = fnVec;
    fnOwner.init = value("%t9");
    fnOwner.init->type = fnVec;
    MirCallInst fnSpanCall = borrowCall("%t0", "fs", xKey, fnSpan);
    fnSpanCall.builtinReceiver->type = fnVec;
    const MirFunction fnSpanBad = fn({block("entry", {
        emptyVec, fnOwner, fnSpanCall,
        carrierBind("view", viewKey, "%t0", fnSpan),
        redefine("fs", xKey), useCarrier("view", viewKey), ret(),
    })});
    expect(hasCode(allFindings(fnSpanBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "Span[fn] provenance roots at the Vec[fn] owner place");
    const MirFunction fnSpanClean = fn({block("entry", {
        emptyVec, fnOwner, fnSpanCall,
        carrierBind("view", viewKey, "%t0", fnSpan),
        useCarrier("view", viewKey), redefine("fs", xKey),
        use("fs", xKey), drop("fs", xKey), ret(),
    })});
    expect(definite(allFindings(fnSpanClean)) == 0,
           "Vec[fn] owner mutate after Span[fn] last use passes");

    // A user method returning a borrow of its receiver
    // (`box.view() -> ref Array[Int32, 3]`): lowering puts the
    // receiver in args[0], not builtinReceiver, so the stamped
    // borrowFromReceiver source is that first argument.
    MirCallInst methodCall;
    methodCall.result = "%t0";
    methodCall.callee = "Box.view";
    MirValue receiver = owned("box", xKey);
    methodCall.args = {receiver};
    methodCall.argParamKinds = {MirPlaceKind::Ref};
    methodCall.borrowFromReceiver = true;
    methodCall.type = "ref Array[Int32, 3]";
    methodCall.span = IrSpan{8, 1};
    const MirFunction methodBad = fn({block("entry", {
        bindOwned("box", xKey), methodCall,
        carrierBind("view", viewKey, "%t0", "ref Array[Int32, 3]"),
        redefine("box", xKey), useCarrier("view", viewKey), ret(),
    })});
    expect(hasCode(allFindings(methodBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "method receiver borrow provenance conflicts with mutate");
    expect(untrackedOf(methodBad) == 0,
           "method receiver borrow binding tracked");
}

void testCarrierRebindPayloadlessFlow() {
    const std::string xKey = "$local.binding.1";
    const std::string cKey = "$local.binding.2";
    const std::string maybeSpan = "Maybe[Span[Int32]]";
    const auto someSpan = [&](const std::string& spanTemp,
                              const std::string& resultTemp,
                              const std::string& ownerName,
                              const std::string& ownerKey) {
        return std::vector<MirInst>{
            borrowCall(spanTemp, ownerName, ownerKey, "Span[Int32]"),
            choiceMake(resultTemp, maybeSpan, "Some",
                       {carrierValue(spanTemp, "Span[Int32]")})};
    };
    const auto append = [](std::vector<MirInst>& insts,
                           std::vector<MirInst> more) {
        insts.insert(insts.end(), more.begin(), more.end());
    };

    // Straight rebind to None, then mutate the old owner while
    // the carrier is still used afterwards: the held value is
    // payload-less at the mutation, so no conflict. Rebinding
    // back to Some(view) before the mutation conflicts again.
    {
        std::vector<MirInst> insts{bindOwned("values", xKey)};
        append(insts, someSpan("%t0", "%t1", "values", xKey));
        insts.push_back(carrierBind("c", cKey, "%t1", maybeSpan));
        insts.push_back(choiceMake("%t2", maybeSpan, "None", {}));
        insts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        insts.push_back(redefine("values", xKey));
        insts.push_back(useCarrier("c", cKey));
        insts.push_back(ret());
        const MirFunction clean = fn({block("entry", insts)});
        expect(definite(allFindings(clean)) == 0,
               "rebind carrier to None releases old owner at mutate");
        expect(untrackedOf(clean) == 0,
               "payload-less carrier rebind is tracked");

        std::vector<MirInst> badInsts{bindOwned("values", xKey)};
        append(badInsts, someSpan("%t0", "%t1", "values", xKey));
        badInsts.push_back(carrierBind("c", cKey, "%t1", maybeSpan));
        badInsts.push_back(choiceMake("%t2", maybeSpan, "None", {}));
        badInsts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        append(badInsts, someSpan("%t3", "%t4", "values", xKey));
        badInsts.push_back(carrierStore("c", cKey, "%t4", maybeSpan));
        badInsts.push_back(redefine("values", xKey));
        badInsts.push_back(useCarrier("c", cKey));
        badInsts.push_back(ret());
        const MirFunction bad = fn({block("entry", badInsts)});
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "rebind back to Some(view) keeps owner borrowed");
    }

    // Result carrier rebound to Fail(...) releases the owner
    // the same way.
    {
        const std::string resultRef = "Result[ref Int32, ArenaError]";
        MirValue stale = value("StaleId");
        stale.type = "ArenaError";
        const MirFunction clean = fn({block("entry", {
            bindOwned("holder", xKey),
            borrowCall("%t0", "holder", xKey, resultRef),
            carrierBind("r", cKey, "%t0", resultRef),
            choiceMake("%t1", resultRef, "Fail", {stale}),
            carrierStore("r", cKey, "%t1", resultRef),
            redefine("holder", xKey), useCarrier("r", cKey), ret(),
        })});
        expect(definite(allFindings(clean)) == 0,
               "rebind Result carrier to Fail releases old owner");
    }

    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "then";
    branch.falseLabel = "else";
    branch.span = IrSpan{11, 1};

    // Mutate in the branch where the carrier is None while
    // the other branch assigns Some(view): clean inside the
    // None branch, definite after the join where the carrier
    // may hold the view.
    {
        std::vector<MirInst> entry{bindOwned("values", xKey),
            choiceMake("%t0", maybeSpan, "None", {}),
            carrierBind("c", cKey, "%t0", maybeSpan), branch};
        std::vector<MirInst> thenInsts;
        append(thenInsts, someSpan("%t1", "%t2", "values", xKey));
        thenInsts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        thenInsts.push_back(go("join"));
        const MirFunction clean = fn({
            block("entry", entry),
            block("then", thenInsts),
            block("else", {redefine("values", xKey), go("join")}),
            block("join", {useCarrier("c", cKey), ret()}),
        });
        expect(definite(allFindings(clean)) == 0,
               "mutate owner in None branch passes");

        const MirFunction bad = fn({
            block("entry", entry),
            block("then", thenInsts),
            block("else", {go("join")}),
            block("join", {redefine("values", xKey),
                           useCarrier("c", cKey), ret()}),
        });
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "mutate owner after Some/None join conflicts");
    }

    // Both branches rebind to None: the join state is
    // payload-less, so mutating after the join passes.
    {
        std::vector<MirInst> entry{bindOwned("values", xKey)};
        append(entry, someSpan("%t0", "%t1", "values", xKey));
        entry.push_back(carrierBind("c", cKey, "%t1", maybeSpan));
        entry.push_back(branch);
        const auto noneBranch = [&](const std::string& temp) {
            return std::vector<MirInst>{
                choiceMake(temp, maybeSpan, "None", {}),
                carrierStore("c", cKey, temp, maybeSpan), go("join")};
        };
        const MirFunction clean = fn({
            block("entry", entry),
            block("then", noneBranch("%t2")),
            block("else", noneBranch("%t3")),
            block("join", {redefine("values", xKey),
                           useCarrier("c", cKey), ret()}),
        });
        expect(definite(allFindings(clean)) == 0,
               "both branches rebind None releases owner at join");
    }

    // Branch rebind to another owner's view: after the join
    // the carrier may borrow either owner, so mutating either
    // conflicts; a straight rebind releases the old owner.
    {
        const std::string bKey = "$local.binding.3";
        std::vector<MirInst> entry{bindOwned("first", xKey),
                                   bindOwned("second", bKey)};
        append(entry, someSpan("%t0", "%t1", "first", xKey));
        entry.push_back(carrierBind("c", cKey, "%t1", maybeSpan));
        std::vector<MirInst> thenInsts;
        append(thenInsts, someSpan("%t2", "%t3", "second", bKey));
        thenInsts.push_back(carrierStore("c", cKey, "%t3", maybeSpan));
        thenInsts.push_back(go("join"));
        std::vector<MirInst> branchEntry = entry;
        branchEntry.push_back(branch);
        for (const auto& owner :
             {std::pair{"first", xKey}, std::pair{"second", bKey}}) {
            const MirFunction bad = fn({
                block("entry", branchEntry),
                block("then", thenInsts),
                block("else", {go("join")}),
                block("join", {redefine(owner.first, owner.second),
                               useCarrier("c", cKey), ret()}),
            });
            expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                           MirFindingSeverity::Definite),
                   "branch-retargeted carrier keeps both owners");
        }
        std::vector<MirInst> straight = entry;
        append(straight, someSpan("%t2", "%t3", "second", bKey));
        straight.push_back(carrierStore("c", cKey, "%t3", maybeSpan));
        straight.push_back(redefine("first", xKey));
        straight.push_back(useCarrier("c", cKey));
        straight.push_back(ret());
        const MirFunction clean = fn({block("entry", straight)});
        expect(definite(allFindings(clean)) == 0,
               "straight rebind to other view releases old owner");
    }

    // Loop back edge: the carrier assigned Some(view) at the
    // end of the body may hold the view at the mutation near
    // the top of the next iteration, even though it starts
    // as None. Rebinding to None before the mutation on every
    // iteration releases it.
    {
        MirBranchInst loopBranch = branch;
        loopBranch.trueLabel = "body";
        loopBranch.falseLabel = "exit";
        const std::vector<MirInst> entry{
            bindOwned("values", xKey),
            choiceMake("%t0", maybeSpan, "None", {}),
            carrierBind("c", cKey, "%t0", maybeSpan), go("head")};
        const auto body = [&](bool rebindNoneFirst) {
            std::vector<MirInst> insts;
            if (rebindNoneFirst) {
                insts.push_back(
                    choiceMake("%t1", maybeSpan, "None", {}));
                insts.push_back(
                    carrierStore("c", cKey, "%t1", maybeSpan));
            }
            insts.push_back(redefine("values", xKey));
            insts.push_back(useCarrier("c", cKey));
            append(insts, someSpan("%t2", "%t3", "values", xKey));
            insts.push_back(carrierStore("c", cKey, "%t3", maybeSpan));
            insts.push_back(go("head"));
            return insts;
        };
        const MirFunction bad = fn({
            block("entry", entry),
            block("head", {loopBranch}),
            block("body", body(false)),
            block("exit", {useCarrier("c", cKey), ret()}),
        });
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "loop back-edge Some(view) conflicts at mutate");
        const MirFunction clean = fn({
            block("entry", entry),
            block("head", {loopBranch}),
            block("body", body(true)),
            block("exit", {useCarrier("c", cKey), ret()}),
        });
        expect(definite(allFindings(clean)) == 0,
               "loop rebind None before mutate releases owner");
    }

    // A copy snapshots the provenance: rebinding the original
    // to None does not release the owner while the copy is
    // still used.
    {
        const std::string copyKey = "$local.binding.3";
        MirBindingInst copy;
        copy.name = "again";
        copy.type = maybeSpan;
        copy.init = carrierValue("c", maybeSpan);
        copy.init->bindingKey = cKey;
        copy.bindingKey = copyKey;
        copy.placeKind = MirPlaceKind::Carrier;
        copy.span = IrSpan{12, 1};
        std::vector<MirInst> insts{bindOwned("values", xKey)};
        append(insts, someSpan("%t0", "%t1", "values", xKey));
        insts.push_back(carrierBind("c", cKey, "%t1", maybeSpan));
        insts.push_back(copy);
        insts.push_back(choiceMake("%t2", maybeSpan, "None", {}));
        insts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        insts.push_back(redefine("values", xKey));
        insts.push_back(useCarrier("again", copyKey));
        insts.push_back(ret());
        const MirFunction bad = fn({block("entry", insts)});
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "carrier copy keeps owner after original rebind None");
    }
}

void testCarrierRebindCandidateCallFlow() {
    // A carrier result whose borrow source is not body-proven
    // (contract/generic-bound method, unproven export summary)
    // carries the candidate may-set stamp: provenance is the
    // borrow-typed inputs, so rebinding from such a call
    // replaces the carrier's previous roots with exactly the
    // candidate roots. An owner outside the candidate set is
    // released; every candidate owner stays borrowed; an
    // unstamped (unknown) call result stays conservative and
    // keeps the previous roots.
    const std::string localKey = "$local.binding.1";
    const std::string aKey = "$local.binding.2";
    const std::string bKey = "$local.binding.3";
    const std::string cKey = "$local.binding.4";
    const std::string hKey = "$local.binding.5";
    const std::string maybeSpan = "Maybe[Span[Int32]]";
    const auto someSpan = [&](const std::string& spanTemp,
                              const std::string& resultTemp,
                              const std::string& ownerName,
                              const std::string& ownerKey) {
        return std::vector<MirInst>{
            borrowCall(spanTemp, ownerName, ownerKey, "Span[Int32]"),
            choiceMake(resultTemp, maybeSpan, "Some",
                       {carrierValue(spanTemp, "Span[Int32]")})};
    };
    const auto append = [](std::vector<MirInst>& insts,
                           std::vector<MirInst> more) {
        insts.insert(insts.end(), more.begin(), more.end());
    };
    const auto refArg = [](const std::string& name,
                           const std::string& key) {
        MirValue arg = owned(name, key);
        arg.type = "Vec[Int32]";
        arg.useKind = MirUseKind::Borrow;
        return arg;
    };
    // h.pick_view(a, b) through a generic bound: owned
    // receiver in builtinReceiver, two ref arguments, result
    // stamped with the candidate may-set (or, with
    // `stamped` false, the unknown foreign/builtin shape).
    const auto candidateCall = [&](const std::string& result,
                                   const std::string& firstName,
                                   const std::string& firstKey,
                                   const std::string& secondName,
                                   const std::string& secondKey,
                                   bool stamped) {
        MirCallInst call;
        call.result = result;
        call.callee = "h.pick_view";
        call.builtinTag = std::string("Generic.method");
        call.builtinReceiver = owned("h", hKey);
        call.receiverParamKind = MirPlaceKind::Owned;
        call.args = {refArg(firstName, firstKey),
                     refArg(secondName, secondKey)};
        call.argParamKinds = {MirPlaceKind::Ref, MirPlaceKind::Ref};
        call.borrowFromCandidateInputs = stamped;
        call.type = maybeSpan;
        call.span = IrSpan{15, 1};
        return call;
    };
    const auto entryWithCarrier = [&]() {
        std::vector<MirInst> insts{bindOwned("local", localKey),
                                   bindOwned("a", aKey),
                                   bindOwned("b", bKey),
                                   bindOwned("h", hKey)};
        append(insts, someSpan("%t0", "%t1", "local", localKey));
        insts.push_back(carrierBind("c", cKey, "%t1", maybeSpan));
        return insts;
    };

    // Straight rebind from a candidate call over other owners:
    // mutating the previous owner while the carrier is still
    // used passes, and the carrier is tracked. Mutating a
    // candidate owner conflicts: the result may borrow it.
    {
        std::vector<MirInst> insts = entryWithCarrier();
        insts.push_back(
            candidateCall("%t2", "a", aKey, "b", bKey, true));
        insts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        insts.push_back(redefine("local", localKey));
        insts.push_back(useCarrier("c", cKey));
        insts.push_back(ret());
        const MirFunction clean = fn({block("entry", insts)});
        expect(definite(allFindings(clean)) == 0,
               "rebind from candidate call releases previous owner");
        expect(untrackedOf(clean) == 0,
               "candidate call carrier rebind is tracked");

        for (const auto& owner :
             {std::pair{"a", aKey}, std::pair{"b", bKey}}) {
            std::vector<MirInst> badInsts = entryWithCarrier();
            badInsts.push_back(
                candidateCall("%t2", "a", aKey, "b", bKey, true));
            badInsts.push_back(
                carrierStore("c", cKey, "%t2", maybeSpan));
            badInsts.push_back(redefine(owner.first, owner.second));
            badInsts.push_back(useCarrier("c", cKey));
            badInsts.push_back(ret());
            const MirFunction bad = fn({block("entry", badInsts)});
            expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                           MirFindingSeverity::Definite),
                   "candidate owner stays borrowed after rebind");
        }

        // The call really may borrow the mutated owner when
        // that owner is one of its candidate inputs.
        std::vector<MirInst> badInsts = entryWithCarrier();
        badInsts.push_back(
            candidateCall("%t2", "local", localKey, "b", bKey, true));
        badInsts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        badInsts.push_back(redefine("local", localKey));
        badInsts.push_back(useCarrier("c", cKey));
        badInsts.push_back(ret());
        const MirFunction bad = fn({block("entry", badInsts)});
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "candidate call borrowing mutated owner conflicts");
    }

    // An unstamped call result is unknown provenance: the
    // rebind keeps the previous roots (the conservative
    // foreign/builtin boundary), so the same shape conflicts.
    {
        std::vector<MirInst> insts = entryWithCarrier();
        insts.push_back(
            candidateCall("%t2", "a", aKey, "b", bKey, false));
        insts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        insts.push_back(redefine("local", localKey));
        insts.push_back(useCarrier("c", cKey));
        insts.push_back(ret());
        const MirFunction bad = fn({block("entry", insts)});
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "unknown call rebind keeps previous owner");
    }

    // An unproven derived source (borrowSourceArg) beside the
    // candidate stamp: every candidate stays borrowed, not
    // only the derived one, and the previous owner is released.
    {
        const auto unprovenCall = [&]() {
            MirCallInst call =
                candidateCall("%t2", "a", aKey, "b", bKey, true);
            call.borrowSourceArg = 0;
            return call;
        };
        std::vector<MirInst> cleanInsts = entryWithCarrier();
        cleanInsts.push_back(unprovenCall());
        cleanInsts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        cleanInsts.push_back(redefine("local", localKey));
        cleanInsts.push_back(useCarrier("c", cKey));
        cleanInsts.push_back(ret());
        const MirFunction clean = fn({block("entry", cleanInsts)});
        expect(definite(allFindings(clean)) == 0,
               "unproven call rebind releases previous owner");

        std::vector<MirInst> badInsts = entryWithCarrier();
        badInsts.push_back(unprovenCall());
        badInsts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        badInsts.push_back(redefine("b", bKey));
        badInsts.push_back(useCarrier("c", cKey));
        badInsts.push_back(ret());
        const MirFunction bad = fn({block("entry", badInsts)});
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "unproven call keeps non-derived candidate borrowed");
    }

    // A proven multi-source return stamps every source in
    // borrowSourceArgs (pick2(a, b, c) returning a view of
    // a or b): both named owners stay borrowed after the
    // rebind, the non-source argument and the previous
    // owner are released, and no candidate stamp is needed.
    {
        const std::string cOwnerKey = "$local.binding.8";
        const auto provenCall = [&]() {
            MirCallInst call;
            call.result = "%t2";
            call.callee = "pick2";
            call.args = {refArg("a", aKey), refArg("b", bKey),
                         refArg("other", cOwnerKey)};
            call.argParamKinds = {MirPlaceKind::Ref,
                                  MirPlaceKind::Ref,
                                  MirPlaceKind::Ref};
            call.borrowSourceArg = 0;
            call.borrowSourceArgs = {0, 1};
            call.type = maybeSpan;
            call.span = IrSpan{23, 1};
            return call;
        };
        const auto build = [&](const std::string& mutateName,
                               const std::string& mutateKey) {
            std::vector<MirInst> insts = entryWithCarrier();
            insts.push_back(bindOwned("other", cOwnerKey));
            insts.push_back(provenCall());
            insts.push_back(
                carrierStore("c", cKey, "%t2", maybeSpan));
            insts.push_back(redefine(mutateName, mutateKey));
            insts.push_back(useCarrier("c", cKey));
            insts.push_back(ret());
            return fn({block("entry", insts)});
        };
        expect(definite(allFindings(build("local", localKey))) == 0,
               "proven multi-source rebind releases previous owner");
        expect(definite(allFindings(build("other", cOwnerKey))) == 0,
               "proven multi-source return releases non-source input");
        for (const auto& owner :
             {std::pair{"a", aKey}, std::pair{"b", bKey}}) {
            expect(hasCode(allFindings(build(owner.first, owner.second)),
                           "mutate-while-borrowed",
                           MirFindingSeverity::Definite),
                   "proven multi-source return keeps every source borrowed");
        }
        expect(untrackedOf(build("other", cOwnerKey)) == 0,
               "proven multi-source carrier is tracked");
    }

    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "then";
    branch.falseLabel = "else";
    branch.span = IrSpan{16, 1};

    // Conditional candidate rebind: one path still holds
    // Some(local view), so mutating after the join conflicts.
    // Rebinding in both branches releases the previous owner.
    {
        std::vector<MirInst> entry = entryWithCarrier();
        entry.push_back(branch);
        const auto rebindBranch = [&](const std::string& temp) {
            return std::vector<MirInst>{
                candidateCall(temp, "a", aKey, "b", bKey, true),
                carrierStore("c", cKey, temp, maybeSpan),
                go("join")};
        };
        const MirFunction bad = fn({
            block("entry", entry),
            block("then", rebindBranch("%t2")),
            block("else", {go("join")}),
            block("join", {redefine("local", localKey),
                           useCarrier("c", cKey), ret()}),
        });
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "conditional candidate rebind keeps previous owner");
        const MirFunction clean = fn({
            block("entry", entry),
            block("then", rebindBranch("%t2")),
            block("else", rebindBranch("%t3")),
            block("join", {redefine("local", localKey),
                           useCarrier("c", cKey), ret()}),
        });
        expect(definite(allFindings(clean)) == 0,
               "both branches candidate rebind releases owner");
    }

    // A copy snapshots the old provenance: rebinding the
    // original from a candidate call does not release the
    // previous owner while the copy is still used.
    {
        const std::string copyKey = "$local.binding.6";
        MirBindingInst copy;
        copy.name = "again";
        copy.type = maybeSpan;
        copy.init = carrierValue("c", maybeSpan);
        copy.init->bindingKey = cKey;
        copy.bindingKey = copyKey;
        copy.placeKind = MirPlaceKind::Carrier;
        copy.span = IrSpan{17, 1};
        std::vector<MirInst> insts = entryWithCarrier();
        insts.push_back(copy);
        insts.push_back(
            candidateCall("%t2", "a", aKey, "b", bKey, true));
        insts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        insts.push_back(redefine("local", localKey));
        insts.push_back(useCarrier("again", copyKey));
        insts.push_back(useCarrier("c", cKey));
        insts.push_back(ret());
        const MirFunction bad = fn({block("entry", insts)});
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "carrier copy keeps owner after candidate rebind");
    }

    // A carrier-typed candidate argument contributes its own
    // roots: Some(a view) as an argument keeps `a` borrowed
    // and releases the previous owner.
    {
        const auto carrierArgCall = [&]() {
            MirCallInst call;
            call.result = "%t4";
            call.callee = "h.pick_carrier";
            call.builtinTag = std::string("Generic.method");
            call.builtinReceiver = owned("h", hKey);
            call.receiverParamKind = MirPlaceKind::Owned;
            call.args = {carrierValue("%t3", maybeSpan),
                         carrierValue("%t5", maybeSpan)};
            call.argParamKinds = {MirPlaceKind::Carrier,
                                  MirPlaceKind::Carrier};
            call.borrowFromCandidateInputs = true;
            call.type = maybeSpan;
            call.span = IrSpan{18, 1};
            return call;
        };
        const auto build = [&](const std::string& mutateName,
                               const std::string& mutateKey) {
            std::vector<MirInst> insts = entryWithCarrier();
            append(insts, someSpan("%t2", "%t3", "a", aKey));
            insts.push_back(
                choiceMake("%t5", maybeSpan, "None", {}));
            insts.push_back(carrierArgCall());
            insts.push_back(
                carrierStore("c", cKey, "%t4", maybeSpan));
            insts.push_back(redefine(mutateName, mutateKey));
            insts.push_back(useCarrier("c", cKey));
            insts.push_back(ret());
            return fn({block("entry", insts)});
        };
        expect(definite(allFindings(build("local", localKey))) == 0,
               "carrier candidate argument releases previous owner");
        expect(hasCode(allFindings(build("a", aKey)),
                       "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "carrier candidate argument keeps its owner borrowed");
    }

    // An Fn-typed candidate argument contributes its captures:
    // a closure capturing `local` keeps `local` borrowed after
    // the rebind, even with a plain parameter kind stamp.
    {
        const std::string fKey = "$local.binding.7";
        MirCallInst create;
        create.result = std::string("%t2");
        create.callee = "closure#0";
        create.builtinTag = std::string("Closure.create");
        create.args = {owned("local", localKey)};
        create.argParamKinds = {MirPlaceKind::Ref};
        create.type = "fn() -> Maybe[Span[Int32]]";
        create.span = IrSpan{19, 1};
        MirBindingInst fBind;
        fBind.name = "make";
        fBind.type = "fn() -> Maybe[Span[Int32]]";
        fBind.init = value("%t2");
        fBind.init->placeKind = MirPlaceKind::Ref;
        fBind.bindingKey = fKey;
        fBind.placeKind = MirPlaceKind::Ref;
        fBind.span = IrSpan{20, 1};
        MirCallInst call;
        call.result = "%t3";
        call.callee = "h.pick_with";
        call.builtinTag = std::string("Generic.method");
        call.builtinReceiver = owned("h", hKey);
        call.receiverParamKind = MirPlaceKind::Owned;
        MirValue fnArg = value("make", fKey);
        fnArg.type = "fn() -> Maybe[Span[Int32]]";
        fnArg.placeKind = MirPlaceKind::Plain;
        call.args = {fnArg, refArg("a", aKey)};
        call.argParamKinds = {MirPlaceKind::Plain, MirPlaceKind::Ref};
        call.borrowFromCandidateInputs = true;
        call.type = maybeSpan;
        call.span = IrSpan{21, 1};
        std::vector<MirInst> insts = entryWithCarrier();
        insts.push_back(create);
        insts.push_back(fBind);
        insts.push_back(call);
        insts.push_back(carrierStore("c", cKey, "%t3", maybeSpan));
        insts.push_back(redefine("local", localKey));
        insts.push_back(useCarrier("c", cKey));
        insts.push_back(ret());
        const MirFunction bad = fn({block("entry", insts)});
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "Fn candidate argument keeps captured owner borrowed");
    }

    // A stamped candidate call with no candidate input at all
    // (`make[Maybe[Span[T]]]()` over a `T: Default` bound):
    // the may-set is empty, so the result is static/None and
    // the rebind releases the previous owner. The same call
    // without the stamp (the foreign/builtin unknown shape)
    // stays conservative and keeps it.
    for (const bool stamped : {true, false}) {
        MirCallInst call;
        call.result = "%t2";
        call.callee = "make";
        call.builtinTag = std::string("Generic.call");
        call.borrowFromCandidateInputs = stamped;
        call.type = maybeSpan;
        call.span = IrSpan{22, 1};
        std::vector<MirInst> insts = entryWithCarrier();
        insts.push_back(call);
        insts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        insts.push_back(redefine("local", localKey));
        insts.push_back(useCarrier("c", cKey));
        insts.push_back(ret());
        const MirFunction flow = fn({block("entry", insts)});
        if (stamped) {
            expect(definite(allFindings(flow)) == 0,
                   "zero-candidate call rebind releases previous owner");
            expect(untrackedOf(flow) == 0,
                   "zero-candidate call carrier rebind is tracked");
        } else {
            expect(hasCode(allFindings(flow), "mutate-while-borrowed",
                           MirFindingSeverity::Definite),
                   "unstamped zero-input call keeps previous owner");
        }
    }

    // An exact derived source beside the stamp with no other
    // candidate input keeps exactly that source borrowed: the
    // empty may-set must not wash the exact root away.
    {
        MirCallInst call;
        call.result = "%t2";
        call.callee = "pick_one";
        call.args = {owned("a", aKey)};
        call.argParamKinds = {MirPlaceKind::Owned};
        call.borrowSourceArg = 0;
        call.borrowFromCandidateInputs = true;
        call.type = maybeSpan;
        call.span = IrSpan{23, 1};
        const auto build = [&](const std::string& mutateName,
                               const std::string& mutateKey) {
            std::vector<MirInst> insts = entryWithCarrier();
            insts.push_back(call);
            insts.push_back(
                carrierStore("c", cKey, "%t2", maybeSpan));
            insts.push_back(redefine(mutateName, mutateKey));
            insts.push_back(useCarrier("c", cKey));
            insts.push_back(ret());
            return fn({block("entry", insts)});
        };
        expect(definite(allFindings(build("local", localKey))) == 0,
               "exact-source call rebind releases previous owner");
        expect(hasCode(allFindings(build("a", aKey)),
                       "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "exact source stays borrowed beside empty may-set");
    }

    // `Maybe[Span[T]].default()` is the builtin None (the
    // orphan rule keeps a user Default impl off the carrier),
    // so its result borrows no owner and the rebind releases
    // the previous owner like a payload-less `None`.
    {
        MirCallInst call;
        call.result = "%t2";
        call.callee = "Maybe[Span[Int32]].default";
        call.builtinTag = std::string("Default.default");
        call.type = maybeSpan;
        call.span = IrSpan{24, 1};
        std::vector<MirInst> insts = entryWithCarrier();
        insts.push_back(call);
        insts.push_back(carrierStore("c", cKey, "%t2", maybeSpan));
        insts.push_back(redefine("local", localKey));
        insts.push_back(useCarrier("c", cKey));
        insts.push_back(ret());
        const MirFunction clean = fn({block("entry", insts)});
        expect(definite(allFindings(clean)) == 0,
               "carrier Default rebind releases previous owner");
        expect(untrackedOf(clean) == 0,
               "carrier Default rebind is tracked");
    }
}

void testPickTryTokenInheritance() {
    const std::string arenaKey = "$local.binding.1";
    const std::string nodeKey = "$local.binding.2";
    MirPickInst pick;
    pick.value = value("%t0");
    pick.value.type = "Result[ref Node, ArenaError]";
    MirPickCase ok;
    ok.tag = "Ok";
    ok.bindings = {"node"};
    ok.targetLabel = "ok";
    ok.bindingKeys = {nodeKey};
    ok.bindingPlaceKinds = {MirPlaceKind::Ref};
    MirPickCase fail;
    fail.tag = "Fail";
    fail.targetLabel = "fail";
    pick.cases = {ok, fail};
    pick.span = IrSpan{8, 1};
    // pick arena.try_get(id) { Ok(node) { reset; use node } }
    const MirFunction bad = fn({
        block("entry", {
            bindOwned("arena", arenaKey),
            borrowCall("%t0", "arena", arenaKey,
                       "Result[ref Node, ArenaError]"),
            pick}),
        block("ok", {redefine("arena", arenaKey),
                     useRef("node", nodeKey, false), go("join")}),
        block("fail", {go("join")}),
        block("join", {ret()}),
    });
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "pick payload inherits scrutinee borrow token");

    // An owned payload owns its data: mutating the scrutinee
    // owner while the payload is used is legal.
    MirPickInst ownedPick = pick;
    ownedPick.cases[0].bindingPlaceKinds = {MirPlaceKind::Owned};
    const MirFunction ownedClean = fn({
        block("entry", {
            bindOwned("arena", arenaKey),
            borrowCall("%t0", "arena", arenaKey,
                       "Result[ref Node, ArenaError]"),
            ownedPick}),
        block("ok", {redefine("arena", arenaKey),
                     use("node", nodeKey), go("join")}),
        block("fail", {go("join")}),
        block("join", {ret()}),
    });
    expect(definite(allFindings(ownedClean)) == 0,
           "owned pick payload inherits no borrow");

    // try ok payload inherits the same way.
    MirTryInst tryInst;
    tryInst.value = value("%t0");
    tryInst.value.type = "Result[ref Node, ArenaError]";
    tryInst.okName = "node";
    tryInst.failName = "error";
    tryInst.failLabel = "fail";
    tryInst.okBindingKey = nodeKey;
    tryInst.consumesScrutinee = true;
    tryInst.okPlaceKind = MirPlaceKind::Ref;
    tryInst.span = IrSpan{8, 1};
    const MirFunction tryBad = fn({
        block("entry", {
            bindOwned("arena", arenaKey),
            borrowCall("%t0", "arena", arenaKey,
                       "Result[ref Node, ArenaError]"),
            tryInst, redefine("arena", arenaKey),
            useRef("node", nodeKey, false), ret()}),
        block("fail", {ret()}),
    });
    expect(hasCode(allFindings(tryBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "try payload inherits scrutinee borrow token");
}

void testClosureCaptureProvenance() {
    const std::string aKey = "$local.binding.1";
    const std::string bKey = "$local.binding.2";
    const std::string fKey = "$local.binding.3";
    MirCallInst create;
    create.result = std::string("%t0");
    create.callee = "closure#0";
    create.builtinTag = std::string("Closure.create");
    create.args = {owned("first", aKey), owned("second", bKey)};
    create.argParamKinds = {MirPlaceKind::Ref, MirPlaceKind::Ref};
    create.type = "fn() -> USize";
    create.span = IrSpan{8, 1};
    MirBindingInst fBind;
    fBind.name = "measure";
    fBind.type = "fn() -> USize";
    fBind.init = value("%t0");
    fBind.init->placeKind = MirPlaceKind::Ref;
    fBind.bindingKey = fKey;
    fBind.placeKind = MirPlaceKind::Ref;
    fBind.span = IrSpan{9, 1};
    // Mutating either capture while the closure is still used
    // conflicts; the closure holds both roots.
    for (const auto& owner : {std::pair{"first", aKey},
                              std::pair{"second", bKey}}) {
        const MirFunction bad = fn({block("entry", {
            bindOwned("first", aKey), bindOwned("second", bKey),
            create, fBind, redefine(owner.first, owner.second),
            useRef("measure", fKey, false), ret(),
        })});
        expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
               "closure capture provenance conflicts with owner mutate");
        expect(untrackedOf(bad) == 0, "closure binding tracked");
    }
    const MirFunction clean = fn({block("entry", {
        bindOwned("first", aKey), bindOwned("second", bKey),
        create, fBind, useRef("measure", fKey, false),
        redefine("first", aKey), use("first", aKey),
        drop("first", aKey), ret(),
    })});
    expect(definite(allFindings(clean)) == 0,
           "capture mutate after closure last use passes");
}

void testBranchTempProvenance() {
    const std::string aKey = "$local.binding.1";
    const std::string bKey = "$local.binding.2";
    const std::string viewKey = "$local.binding.3";
    // Branch result slot stored from two owners: the merged
    // carrier may borrow either, so mutating either while it is
    // used conflicts (may-analysis over both roots).
    const auto storeTemp = [](const std::string& temp) {
        MirStoreInst store;
        store.target = "%t2";
        store.value = value(temp);
        store.span = IrSpan{8, 1};
        return store;
    };
    MirBindingInst slot;
    slot.isMutable = true;
    slot.name = "%t2";
    slot.type = "ref Str";
    slot.span = IrSpan{7, 1};
    const MirFunction bad = fn({block("entry", {
        bindOwned("first", aKey), bindOwned("second", bKey), slot,
        borrowCall("%t0", "first", aKey, "ref Str"), storeTemp("%t0"),
        borrowCall("%t1", "second", bKey, "ref Str"), storeTemp("%t1"),
        carrierBind("view", viewKey, "%t2", "ref Str"),
        redefine("second", bKey), useCarrier("view", viewKey), ret(),
    })});
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "branch-merged carrier tracks both owners");
    expect(untrackedOf(bad) == 0, "branch-merged carrier tracked");
}

void testStaticAndParamProvenance() {
    // A literal Str binding borrows static text: no owner, not
    // untracked, never a conflict.
    MirBindingInst literal;
    literal.name = "greeting";
    literal.type = "ref Str";
    literal.init = value("\"hello\"");
    literal.init->placeKind = MirPlaceKind::Ref;
    literal.bindingKey = "$local.binding.1";
    literal.placeKind = MirPlaceKind::Ref;
    literal.span = IrSpan{5, 1};
    const MirFunction staticFn = fn({block("entry", {
        literal, useRef("greeting", "$local.binding.1", false), ret(),
    })});
    expect(definite(allFindings(staticFn)) == 0,
           "static literal view passes");
    expect(untrackedOf(staticFn) == 0,
           "static literal view is not untracked");

    // A borrow derived from a ref mut parameter (no binding key
    // in MIR; the parameter name is its identity) conflicts with
    // mutating through the parameter while the child is live.
    const std::string childKey = "$local.binding.2";
    MirBindingInst child;
    child.name = "child";
    child.type = "ref mut String";
    child.init = refValue("cfg", "", true);
    child.bindingKey = childKey;
    child.placeKind = MirPlaceKind::RefMut;
    child.span = IrSpan{6, 1};
    MirStoreFieldInst throughParam;
    throughParam.object = refValue("cfg", "", true);
    throughParam.field = "port";
    throughParam.value = value("1");
    throughParam.span = IrSpan{7, 1};
    const MirFunction paramBad = fn({block("entry", {
        child, throughParam, useRef("child", childKey, true), ret(),
    })});
    expect(hasCode(allFindings(paramBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "param-derived borrow conflicts with param mutate");
    expect(untrackedOf(paramBad) == 0, "param-derived borrow tracked");
}


void testMustEnterScanRebind() {
    const std::string dataKey = "$local.binding.1";
    const std::string viewKey = "$local.binding.2";
    const std::string fixedKey = "$local.binding.3";
    const std::string itemKey = "$local.binding.4";
    MirScanInst scan;
    scan.itemName = "n";
    scan.itemType = "ref Int32";
    scan.iterable = owned("fixed", fixedKey);
    scan.iterable.type = "Array[Int32, 2]";
    scan.bodyLabel = "body";
    scan.exitLabel = "exit";
    scan.itemBindingKey = itemKey;
    scan.borrowsIterable = true;
    scan.span = IrSpan{8, 1};
    MirStoreInst rebind;
    rebind.target = "view";
    rebind.value = value("%t1");
    rebind.targetBindingKey = viewKey;
    rebind.span = IrSpan{9, 1};
    // Owner mutated before a must-enter scan whose body rebinds
    // the carrier read after the scan: the old borrow is dead.
    const MirFunction clean = fn({
        block("entry", {
            bindOwned("data", dataKey),
            borrowCall("%t0", "data", dataKey, "Span[Int32]"),
            carrierBind("view", viewKey, "%t0", "Span[Int32]"),
            useCarrier("view", viewKey), redefine("data", dataKey),
            bindOwned("fixed", fixedKey), go("head")}),
        block("head", {scan}),
        block("body", {borrowCall("%t1", "data", dataKey, "Span[Int32]"),
                       rebind, go("head")}),
        block("exit", {useCarrier("view", viewKey), ret()}),
    });
    expect(definite(allFindings(clean)) == 0,
           "must-enter scan rebind kills old carrier borrow");
    // The same shape over a Vec (may enter zero times) keeps
    // the old borrow possibly live at the mutation.
    MirScanInst vecScan = scan;
    vecScan.iterable.type = "Vec[Int32]";
    MirFunction bad = clean;
    bad.blocks[1].insts = {vecScan};
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "may-enter scan rebind keeps old carrier borrow live");
    // A scan over a provably non-empty range literal is
    // must-enter the same way (lowering stamps mustEnter from
    // the AST predicate); without the stamp it may be empty.
    MirScanInst rangeScan = scan;
    rangeScan.iterable.type = "Range[Int32]";
    rangeScan.mustEnter = true;
    MirFunction rangeClean = clean;
    rangeClean.blocks[1].insts = {rangeScan};
    expect(definite(allFindings(rangeClean)) == 0,
           "must-enter range scan rebind kills old carrier borrow");
    rangeScan.mustEnter = false;
    MirFunction rangeBad = clean;
    rangeBad.blocks[1].insts = {rangeScan};
    expect(hasCode(allFindings(rangeBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "maybe-empty range scan rebind keeps old carrier borrow live");

    // Rebind nested in both branches of the scan body: no
    // top-level body kill, but the first iteration always
    // rebinds before the exit read, so the old borrow is dead
    // at the mutation before the scan.
    MirBranchInst branch;
    branch.condition = value("flag");
    branch.trueLabel = "then";
    branch.falseLabel = "else";
    branch.span = IrSpan{11, 1};
    const MirFunction branchClean = fn({
        block("entry", {
            bindOwned("data", dataKey),
            borrowCall("%t0", "data", dataKey, "Span[Int32]"),
            carrierBind("view", viewKey, "%t0", "Span[Int32]"),
            useCarrier("view", viewKey), redefine("data", dataKey),
            bindOwned("fixed", fixedKey), go("head")}),
        block("head", {scan}),
        block("body", {branch}),
        block("then", {borrowCall("%t1", "data", dataKey, "Span[Int32]"),
                       rebind, go("join")}),
        block("else", {borrowCall("%t2", "data", dataKey, "Span[Int32]"),
                       rebind, go("join")}),
        block("join", {go("head")}),
        block("exit", {useCarrier("view", viewKey), ret()}),
    });
    expect(definite(allFindings(branchClean)) == 0,
           "must-enter scan branch rebind kills old carrier borrow");

    // A skip path that returns to the header without
    // rebinding may repeat until the exit read, so the old
    // borrow stays live at the mutation.
    MirSkipInst skip;
    skip.targetLabel = "head";
    skip.span = IrSpan{12, 1};
    MirBranchInst skipBranch = branch;
    skipBranch.trueLabel = "skipBlock";
    skipBranch.falseLabel = "rebindBlock";
    const MirFunction skipBad = fn({
        block("entry", {
            bindOwned("data", dataKey),
            borrowCall("%t0", "data", dataKey, "Span[Int32]"),
            carrierBind("view", viewKey, "%t0", "Span[Int32]"),
            useCarrier("view", viewKey), redefine("data", dataKey),
            bindOwned("fixed", fixedKey), go("head")}),
        block("head", {scan}),
        block("body", {skipBranch}),
        block("skipBlock", {skip}),
        block("rebindBlock",
              {borrowCall("%t1", "data", dataKey, "Span[Int32]"), rebind,
               go("head")}),
        block("exit", {useCarrier("view", viewKey), ret()}),
    });
    expect(hasCode(allFindings(skipBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "must-enter scan skip before rebind keeps old borrow live");

    // A stop path that leaves the scan without rebinding
    // reaches the exit read with the old borrow.
    MirStopInst stop;
    stop.targetLabel = "exit";
    stop.span = IrSpan{13, 1};
    MirBranchInst stopBranch = branch;
    stopBranch.trueLabel = "rebindBlock";
    stopBranch.falseLabel = "stopBlock";
    const MirFunction stopBad = fn({
        block("entry", {
            bindOwned("data", dataKey),
            borrowCall("%t0", "data", dataKey, "Span[Int32]"),
            carrierBind("view", viewKey, "%t0", "Span[Int32]"),
            useCarrier("view", viewKey), redefine("data", dataKey),
            bindOwned("fixed", fixedKey), go("head")}),
        block("head", {scan}),
        block("body", {stopBranch}),
        block("rebindBlock",
              {borrowCall("%t1", "data", dataKey, "Span[Int32]"), rebind,
               go("head")}),
        block("stopBlock", {stop}),
        block("exit", {useCarrier("view", viewKey), ret()}),
    });
    expect(hasCode(allFindings(stopBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "must-enter scan stop before rebind keeps old borrow live");
}

void testClosureCallProvenance() {
    const std::string textKey = "$local.binding.1";
    const std::string identKey = "$local.binding.2";
    const std::string partKey = "$local.binding.3";
    // val part = ident(text.as_str()); text = ...; use part:
    // the fn type cannot say whether the returned borrow came
    // from the argument or a capture, so both are may-sources.
    MirCallInst call;
    call.result = "%t0";
    call.callee = "ident";
    call.builtinTag = "Closure.call";
    call.builtinReceiver = owned("ident", identKey);
    MirValue arg = value("%t1");
    arg.type = "ref Str";
    arg.borrowRootKey = textKey;
    arg.borrowRootName = "text";
    arg.borrowRootKind = MirPlaceKind::Owned;
    call.args = {arg};
    call.argParamKinds = {MirPlaceKind::Carrier};
    call.borrowFromClosureInputs = true;
    call.type = "ref Str";
    call.span = IrSpan{8, 1};
    const MirFunction bad = fn({block("entry", {
        bindOwned("text", textKey), bindOwned("ident", identKey), call,
        carrierBind("part", partKey, "%t0", "ref Str"),
        redefine("text", textKey), useCarrier("part", partKey), ret(),
    })});
    expect(hasCode(allFindings(bad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "closure call borrow conflicts with argument owner mutate");
    expect(untrackedOf(bad) == 0,
           "closure call borrow binding tracked, not untracked");

    const MirFunction clean = fn({block("entry", {
        bindOwned("text", textKey), bindOwned("ident", identKey), call,
        carrierBind("part", partKey, "%t0", "ref Str"),
        useCarrier("part", partKey), redefine("text", textKey),
        use("text", textKey), drop("text", textKey), ret(),
    })});
    expect(definite(allFindings(clean)) == 0,
           "owner mutate after closure result last use passes");

    // Capture source: the closure binding holds the capture
    // borrow, and the call result inherits it through the
    // receiver even with no borrow-typed argument.
    MirCallInst create;
    create.result = "%t0";
    create.callee = "closure";
    create.builtinTag = "Closure.create";
    create.args = {owned("text", textKey)};
    create.type = "fn() -> ref Str";
    create.span = IrSpan{8, 1};
    MirCallInst captureCall = call;
    captureCall.result = "%t2";
    captureCall.args.clear();
    captureCall.argParamKinds.clear();
    const MirFunction captureBad = fn({block("entry", {
        bindOwned("text", textKey), create,
        carrierBind("ident", identKey, "%t0", "fn() -> ref Str"),
        captureCall,
        carrierBind("part", partKey, "%t2", "ref Str"),
        redefine("text", textKey), useCarrier("part", partKey), ret(),
    })});
    expect(hasCode(allFindings(captureBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "closure call borrow conflicts with captured owner mutate");
    expect(untrackedOf(captureBad) == 0,
           "closure capture call borrow binding tracked");

    // A static-borrow result borrows no owner: mutating the
    // receiver owner while it is live is not a conflict, and
    // the binding is tracked as static, not untracked.
    MirCallInst staticCall;
    staticCall.result = "%t0";
    staticCall.callee = "Box.greeting";
    staticCall.args = {owned("text", textKey)};
    staticCall.argParamKinds = {MirPlaceKind::Ref};
    staticCall.borrowStaticResult = true;
    staticCall.type = "ref Str";
    staticCall.span = IrSpan{8, 1};
    const MirFunction staticClean = fn({block("entry", {
        bindOwned("text", textKey), staticCall,
        carrierBind("part", partKey, "%t0", "ref Str"),
        redefine("text", textKey), useCarrier("part", partKey),
        use("text", textKey), drop("text", textKey), ret(),
    })});
    expect(definite(allFindings(staticClean)) == 0,
           "static borrow result does not conflict with owner mutate");
    expect(untrackedOf(staticClean) == 0,
           "static borrow binding tracked, not untracked");
}

void testTemporaryBorrowEscape() {
    const std::string partKey = "$local.binding.1";
    const std::string outKey = "$local.binding.2";
    const std::string sliceKey = "$local.binding.3";
    // val part = make().view(): a user method returns a borrow
    // of its receiver, and the receiver is an anonymous
    // temporary. Storing that borrow in a named binding lets it
    // outlive the temporary owner, so the gate rejects it even
    // though no named root exists to conflict with.
    MirCallInst methodCall;
    methodCall.result = "%t1";
    methodCall.callee = "Box.view";
    methodCall.args = {owned("%t0", "")};
    methodCall.argParamKinds = {MirPlaceKind::Ref};
    methodCall.borrowFromReceiver = true;
    methodCall.type = "ref Str";
    methodCall.span = IrSpan{8, 1};
    const MirFunction bound = fn({block("entry", {
        methodCall, carrierBind("part", partKey, "%t1", "ref Str"),
        useCarrier("part", partKey), ret(),
    })});
    expect(hasCode(allFindings(bound), "temporary-borrow-escape",
                   MirFindingSeverity::Definite),
           "borrow of anonymous temporary stored in a binding escapes");

    // The same borrow used only inside the statement that
    // created the temporary is transient and legal:
    // println(make().view()).
    const MirFunction transient = fn({block("entry", {
        methodCall, useRef("%t1", "", false), ret(),
    })});
    expect(definite(allFindings(transient)) == 0,
           "transient borrow of anonymous temporary passes");

    // Returning the borrow is an escape too (a closure literal
    // returning make().view() reaches MIR in this shape).
    MirReturnInst escapeReturn;
    escapeReturn.value = refValue("%t1", "", false);
    escapeReturn.span = IrSpan{9, 1};
    const MirFunction returned = fn({block("entry", {
        methodCall, escapeReturn,
    })});
    expect(hasCode(allFindings(returned), "temporary-borrow-escape",
                   MirFindingSeverity::Definite),
           "returned borrow of anonymous temporary escapes");

    // Returning a keyless named root (a parameter downgrade
    // `return ref xs`, a static `return ref version`) or a
    // projection temp rooted at one (`return ref xs[0]`) is
    // not a temporary escape: parameters and statics carry
    // their identity in the name.
    MirReturnInst paramReturn;
    paramReturn.value = refValue("xs", "", false);
    paramReturn.value.useKind = MirUseKind::Borrow;
    paramReturn.span = IrSpan{9, 1};
    const MirFunction paramReturned = fn({block("entry", {
        paramReturn,
    })});
    expect(definite(allFindings(paramReturned)) == 0,
           "returned parameter borrow passes");
    MirReturnInst projectionReturn;
    projectionReturn.value = refValue("%t0", "", false);
    projectionReturn.value.useKind = MirUseKind::Borrow;
    projectionReturn.value.borrowRootName = "xs";
    projectionReturn.span = IrSpan{9, 1};
    const MirFunction projectionReturned = fn({block("entry", {
        projectionReturn,
    })});
    expect(definite(allFindings(projectionReturned)) == 0,
           "returned projection of parameter passes");

    // A pick payload over a temporary scrutinee carrier is a
    // scoped carrier: using it (or copying it into a fresh
    // binding) inside the pick is legal, while assigning it to
    // a binding declared before the pick lets it escape.
    MirPickInst pick;
    pick.value = value("%t2");
    pick.value.type = "Maybe[ref Str]";
    MirPickCase some;
    some.tag = "Some";
    some.bindings = {"slice"};
    some.targetLabel = "some";
    some.bindingKeys = {sliceKey};
    some.bindingPlaceKinds = {MirPlaceKind::Ref};
    MirPickCase none;
    none.tag = "None";
    none.targetLabel = "none";
    pick.cases = {some, none};
    pick.span = IrSpan{10, 1};
    MirBindingInst copy;
    copy.name = "again";
    copy.type = "ref Str";
    copy.init = refValue("slice", sliceKey, false);
    copy.bindingKey = partKey;
    copy.placeKind = MirPlaceKind::Ref;
    copy.span = IrSpan{11, 1};
    const MirFunction scoped = fn({
        block("entry", {pick}),
        block("some", {copy, useRef("again", partKey, false),
                       go("join")}),
        block("none", {go("join")}),
        block("join", {ret()}),
    });
    expect(definite(allFindings(scoped)) == 0,
           "pick payload over temporary used inside pick passes");

    MirStoreInst assignOut;
    assignOut.target = "out";
    assignOut.value = refValue("slice", sliceKey, false);
    assignOut.targetBindingKey = outKey;
    assignOut.span = IrSpan{12, 1};
    const MirFunction escaped = fn({
        block("entry", {
            carrierBind("out", outKey, "\"static\"", "ref Str"), pick}),
        block("some", {assignOut, go("join")}),
        block("none", {go("join")}),
        block("join", {useCarrier("out", outKey), ret()}),
    });
    expect(hasCode(allFindings(escaped), "temporary-borrow-escape",
                   MirFindingSeverity::Definite),
           "pick payload over temporary assigned to outer binding escapes");
}

void testAnonymousTemporaryProvenance() {
    const std::string itemKey = "$local.binding.1";
    const std::string outKey = "$local.binding.2";
    const std::string sliceKey = "$local.binding.3";
    const std::string savedKey = "$local.binding.4";

    // Scan item over an anonymous temporary iterable
    // (`scan item over make()`): the item borrow roots at the
    // temporary slot itself, so it is tracked (scan-borrows
    // counted, untracked 0) and using it inside the scan --
    // with the temporary dropping at scan exit -- is clean.
    MirScanInst scan;
    scan.itemName = "item";
    scan.itemType = "ref String";
    scan.iterable = owned("%t0", "");
    scan.iterable.type = "Vec[String]";
    scan.bodyLabel = "body";
    scan.exitLabel = "exit";
    scan.itemBindingKey = itemKey;
    scan.borrowsIterable = true;
    scan.span = IrSpan{8, 1};
    const MirFunction scanClean = fn({
        block("entry", {go("head")}),
        block("head", {scan}),
        block("body", {useRef("item", itemKey, false), go("head")}),
        block("exit", {drop("%t0", ""), ret()}),
    });
    expect(definite(allFindings(scanClean)) == 0,
           "scan item over temporary used inside scan passes");
    expect(untrackedOf(scanClean) == 0,
           "scan item over temporary is tracked, not untracked");
    {
        const MirCfg cfg = buildMirCfg(scanClean);
        expect(analyzeMirMoves("test", scanClean, cfg, {}).scanBorrows ==
                   1,
               "scan over temporary counts as a scan borrow");
    }

    // Assigning that item to a binding declared before the
    // scan lets it escape the temporary owner, which drops at
    // scan exit: definite temporary-borrow-escape, exactly
    // like the pick payload form. Before the temporary root
    // was tracked, the item rooted at itself and this passed
    // the MIR gate silently.
    MirStoreInst assignItem;
    assignItem.target = "out";
    assignItem.value = refValue("item", itemKey, false);
    assignItem.targetBindingKey = outKey;
    assignItem.span = IrSpan{9, 1};
    const MirFunction scanEscaped = fn({
        block("entry", {carrierBind("out", outKey, "\"static\"",
                                    "ref Str"),
                        go("head")}),
        block("head", {scan}),
        block("body", {assignItem, go("head")}),
        block("exit", {drop("%t0", ""), useCarrier("out", outKey),
                       ret()}),
    });
    expect(hasCode(allFindings(scanEscaped),
                   "temporary-borrow-escape",
                   MirFindingSeverity::Definite),
           "scan item over temporary assigned to outer binding escapes");
    expect(untrackedOf(scanEscaped) == 0,
           "escaped scan item provenance is tracked, not untracked");

    // Pick payload over a temporary scrutinee carrier
    // (`pick make().view().get(..)` Some(slice)): the slice
    // roots at the temporary owner slot, so a scoped copy is
    // tracked and clean instead of counted untracked.
    MirPickInst pick;
    pick.value = value("%t2");
    pick.value.type = "Maybe[ref Str]";
    MirPickCase some;
    some.tag = "Some";
    some.bindings = {"slice"};
    some.targetLabel = "some";
    some.bindingKeys = {sliceKey};
    some.bindingPlaceKinds = {MirPlaceKind::Ref};
    MirPickCase none;
    none.tag = "None";
    none.targetLabel = "none";
    pick.cases = {some, none};
    pick.span = IrSpan{10, 1};
    MirBindingInst copy;
    copy.name = "again";
    copy.type = "ref Str";
    copy.init = refValue("slice", sliceKey, false);
    copy.bindingKey = outKey;
    copy.placeKind = MirPlaceKind::Ref;
    copy.span = IrSpan{11, 1};
    const MirFunction pickScoped = fn({
        block("entry", {pick}),
        block("some", {copy, useRef("again", outKey, false),
                       go("join")}),
        block("none", {go("join")}),
        block("join", {ret()}),
    });
    expect(definite(allFindings(pickScoped)) == 0,
           "pick payload over temporary used inside pick passes");
    expect(untrackedOf(pickScoped) == 0,
           "pick payload over temporary is tracked, not untracked");

    // The dangerous pair stays definite: storing a temporary
    // projection borrow into a Maybe carrier
    // (`saved = Some(make().view())`) escapes, even though
    // its provenance root (the temporary slot) is now tracked
    // instead of counted untracked.
    MirCallInst methodCall;
    methodCall.result = "%t1";
    methodCall.callee = "Box.view";
    methodCall.args = {owned("%t0", "")};
    methodCall.argParamKinds = {MirPlaceKind::Ref};
    methodCall.borrowFromReceiver = true;
    methodCall.type = "ref Str";
    methodCall.span = IrSpan{12, 1};
    const MirFunction maybeEscaped = fn({block("entry", {
        methodCall,
        choiceMake("%t2", "Maybe[ref Str]", "Some",
                   {refValue("%t1", "", false)}),
        carrierBind("saved", savedKey, "%t2", "Maybe[ref Str]"),
        useCarrier("saved", savedKey), ret(),
    })});
    expect(hasCode(allFindings(maybeEscaped),
                   "temporary-borrow-escape",
                   MirFindingSeverity::Definite),
           "temporary projection stored in Maybe carrier escapes");
    expect(untrackedOf(maybeEscaped) == 0,
           "escaped Maybe carrier provenance is tracked, not untracked");
}

void testStampedProvenanceSources() {
    const std::string sourceKey = "$local.binding.1";
    const std::string carrierKey = "$local.binding.2";
    const std::string outKey = "$local.binding.3";
    const std::string otherKey = "$local.binding.4";

    // Scoped field projection (`parser.current -> ref[s] Str`):
    // the field stamp makes the extracted view tracked under
    // the parser's root, so mutating the source owner while
    // the view is live conflicts and the binding is not
    // untracked. Before the stamp the `ref[s]` spelling fell
    // through every provenance path.
    MirFieldInst field;
    field.result = "%t1";
    field.object = carrierValue("parser", "Parser[borrow]");
    field.object.bindingKey = carrierKey;
    field.field = "current";
    field.type = "ref[borrow] Str";
    field.borrowResult = true;
    field.span = IrSpan{20, 1};
    MirBindingInst cur = carrierBind("cur", outKey, "%t1",
                                     "ref[borrow] Str");
    cur.placeKind = MirPlaceKind::Ref;
    const MirFunction fieldBad = fn({block("entry", {
        bindOwned("source", sourceKey),
        borrowCall("%t0", "source", sourceKey, "Parser[borrow]"),
        carrierBind("parser", carrierKey, "%t0", "Parser[borrow]"),
        field, cur, redefine("source", sourceKey),
        useCarrier("cur", outKey), ret(),
    })});
    expect(hasCode(allFindings(fieldBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "mutate source while scoped field view live conflicts");
    expect(untrackedOf(fieldBad) == 0,
           "scoped field view binding is tracked, not untracked");
    const MirFunction fieldClean = fn({block("entry", {
        bindOwned("source", sourceKey),
        borrowCall("%t0", "source", sourceKey, "Parser[borrow]"),
        carrierBind("parser", carrierKey, "%t0", "Parser[borrow]"),
        field, cur, useCarrier("cur", outKey),
        redefine("source", sourceKey), use("source", sourceKey),
        ret(),
    })});
    expect(definite(allFindings(fieldClean)) == 0,
           "mutate source after scoped field view last use passes");

    // Carrier index projection (`span[0] -> ref Int32`): the
    // index stamp roots the element borrow at the span's
    // owner the same way.
    MirIndexInst index;
    index.result = "%t1";
    index.object = carrierValue("view", "Span[Int32]");
    index.object.bindingKey = carrierKey;
    index.index = value("0");
    index.index.type = "Int32";
    index.type = "ref Int32";
    index.borrowResult = true;
    index.span = IrSpan{21, 1};
    MirBindingInst elem = carrierBind("elem", outKey, "%t1",
                                      "ref Int32");
    elem.placeKind = MirPlaceKind::Ref;
    const MirFunction indexBad = fn({block("entry", {
        bindOwned("values", sourceKey),
        borrowCall("%t0", "values", sourceKey, "Span[Int32]"),
        carrierBind("view", carrierKey, "%t0", "Span[Int32]"),
        index, elem, redefine("values", sourceKey),
        useCarrier("elem", outKey), ret(),
    })});
    expect(hasCode(allFindings(indexBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "mutate owner while indexed element borrow live conflicts");
    expect(untrackedOf(indexBad) == 0,
           "indexed element borrow binding is tracked, not untracked");

    // Payload-less scoped carrier (`None` of
    // `Maybe[Name[s]]`): the choice stamp records static
    // provenance even though the scoped spelling names no
    // carrier the gate recognizes, so rebinding releases the
    // previous owner.
    MirChoiceMakeInst none = choiceMake("%t1", "Maybe[Name[s]]",
                                        "None", {});
    none.borrowCarrierResult = true;
    const MirFunction noneRebind = fn({block("entry", {
        bindOwned("source", sourceKey),
        borrowCall("%t0", "source", sourceKey, "Maybe[Name[s]]"),
        carrierBind("m", carrierKey, "%t0", "Maybe[Name[s]]"),
        none,
        carrierStore("m", carrierKey, "%t1", "Maybe[Name[s]]"),
        redefine("source", sourceKey),
        useCarrier("m", carrierKey), ret(),
    })});
    expect(definite(allFindings(noneRebind)) == 0,
           "rebind scoped carrier to None releases previous owner");
    expect(untrackedOf(noneRebind) == 0,
           "scoped carrier None rebind is tracked, not untracked");

    // Move-capture closure over a carrier (`move || view[0]`):
    // the create_move stamp records the capture's roots on
    // the closure binding, so mutating the captured owner
    // while the closure is live conflicts.
    MirCallInst createMove;
    createMove.result = "%t1";
    createMove.callee = "closure";
    createMove.builtinTag = "Closure.create_move";
    MirValue capture = carrierValue("view", "Span[Int32]");
    capture.bindingKey = carrierKey;
    createMove.args = {capture};
    createMove.type = "fn() -> Int32";
    createMove.span = IrSpan{22, 1};
    MirBindingInst closure = carrierBind("f", outKey, "%t1",
                                         "fn() -> Int32");
    closure.placeKind = MirPlaceKind::Owned;
    const MirFunction moveCaptureBad = fn({block("entry", {
        bindOwned("values", sourceKey),
        borrowCall("%t0", "values", sourceKey, "Span[Int32]"),
        carrierBind("view", carrierKey, "%t0", "Span[Int32]"),
        createMove, closure, redefine("values", sourceKey),
        useCarrier("f", outKey), ret(),
    })});
    expect(hasCode(allFindings(moveCaptureBad),
                   "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "mutate owner while move-captured carrier closure live conflicts");
    expect(untrackedOf(moveCaptureBad) == 0,
           "move-capture closure binding is tracked, not untracked");

    // Zero-capture closure call result: static provenance, so
    // rebinding a carrier to it releases the previous owner
    // instead of keeping the unknown root alive.
    MirCallInst createEmpty;
    createEmpty.result = "%t1";
    createEmpty.callee = "closure";
    createEmpty.builtinTag = "Closure.create_move";
    createEmpty.type = "fn() -> Maybe[Span[Int32]]";
    createEmpty.span = IrSpan{23, 1};
    MirBindingInst emptyClosure = carrierBind(
        "g", outKey, "%t1", "fn() -> Maybe[Span[Int32]]");
    emptyClosure.placeKind = MirPlaceKind::Owned;
    MirCallInst closureCall;
    closureCall.result = "%t2";
    closureCall.callee = "g";
    closureCall.builtinTag = "Closure.call";
    MirValue callee = value("g", outKey);
    callee.type = "fn() -> Maybe[Span[Int32]]";
    closureCall.builtinReceiver = callee;
    closureCall.borrowFromClosureInputs = true;
    closureCall.type = "Maybe[Span[Int32]]";
    closureCall.span = IrSpan{24, 1};
    const MirFunction zeroCaptureRebind = fn({block("entry", {
        bindOwned("values", sourceKey),
        borrowCall("%t0", "values", sourceKey, "Maybe[Span[Int32]]"),
        carrierBind("m", carrierKey, "%t0", "Maybe[Span[Int32]]"),
        createEmpty, emptyClosure, closureCall,
        carrierStore("m", carrierKey, "%t2", "Maybe[Span[Int32]]"),
        redefine("values", sourceKey),
        useCarrier("m", carrierKey), ret(),
    })});
    expect(definite(allFindings(zeroCaptureRebind)) == 0,
           "rebind carrier to zero-capture closure result releases owner");
    expect(untrackedOf(zeroCaptureRebind) == 0,
           "zero-capture closure result is tracked, not untracked");

    // Operator candidate stamp (`a + b -> Str`, unproven
    // source): the result may borrow either operand, so
    // mutating one while the result is live conflicts, and
    // rebinding to a static literal releases both.
    MirCallInst add;
    add.result = "%t0";
    add.callee = "Holder.add";
    MirValue leftArg = owned("a", sourceKey);
    leftArg.type = "Holder";
    leftArg.useKind = MirUseKind::Borrow;
    MirValue rightArg = owned("b", otherKey);
    rightArg.type = "Holder";
    rightArg.useKind = MirUseKind::Borrow;
    add.args = {leftArg, rightArg};
    add.argParamKinds = {MirPlaceKind::Ref, MirPlaceKind::Ref};
    add.borrowFromCandidateInputs = true;
    add.type = "Str";
    add.span = IrSpan{25, 1};
    const MirFunction operatorBad = fn({block("entry", {
        bindOwned("a", sourceKey), bindOwned("b", otherKey), add,
        carrierBind("s", carrierKey, "%t0", "Str"),
        redefine("a", sourceKey), useCarrier("s", carrierKey),
        ret(),
    })});
    expect(hasCode(allFindings(operatorBad), "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "mutate operand while operator result live conflicts");
    expect(untrackedOf(operatorBad) == 0,
           "operator result binding is tracked, not untracked");
    const MirFunction operatorRebind = fn({block("entry", {
        bindOwned("a", sourceKey), bindOwned("b", otherKey), add,
        carrierBind("s", carrierKey, "%t0", "Str"),
        carrierStore("s", carrierKey, "\"static\"", "Str"),
        redefine("a", sourceKey), redefine("b", otherKey),
        useCarrier("s", carrierKey), ret(),
    })});
    expect(definite(allFindings(operatorRebind)) == 0,
           "rebind operator result to static releases operands");
    expect(untrackedOf(operatorRebind) == 0,
           "operator static rebind is tracked, not untracked");

    // Closure-environment provenance: a move capture of owned
    // storage lives in the environment, so the call result
    // roots at the closure slot and dropping/rebinding the
    // slot under the live result conflicts. A zero-capture
    // (proven no-environment) closure result does not root at
    // the slot, so the same rebind is clean. An unknown
    // receiver (parameter/payload shape, no creation) roots
    // at the slot conservatively.
    const auto envClosureCall = [&](const std::string& result,
                                    const std::string& calleeName,
                                    const std::string& calleeKey) {
        MirCallInst call;
        call.result = result;
        call.callee = calleeName;
        call.builtinTag = "Closure.call";
        MirValue receiver = value(calleeName, calleeKey);
        receiver.type = "fn() -> Str";
        receiver.placeKind = MirPlaceKind::Owned;
        call.builtinReceiver = receiver;
        call.borrowFromClosureInputs = true;
        call.type = "Str";
        call.span = IrSpan{26, 1};
        return call;
    };
    MirCallInst createEnv;
    createEnv.result = "%t1";
    createEnv.callee = "closure";
    createEnv.builtinTag = "Closure.create_move";
    MirValue ownedCapture = owned("text", sourceKey);
    ownedCapture.type = "String";
    createEnv.args = {ownedCapture};
    createEnv.type = "fn() -> Str";
    createEnv.span = IrSpan{27, 1};
    MirBindingInst envClosure = carrierBind("f", outKey, "%t1",
                                            "fn() -> Str");
    envClosure.placeKind = MirPlaceKind::Owned;
    const MirFunction envBad = fn({block("entry", {
        bindOwned("text", sourceKey), createEnv, envClosure,
        envClosureCall("%t2", "f", outKey),
        carrierBind("part", carrierKey, "%t2", "Str"),
        drop("f", outKey), redefine("f", outKey),
        useCarrier("part", carrierKey), ret(),
    })});
    expect(hasCode(allFindings(envBad), "drop-while-borrowed",
                   MirFindingSeverity::Definite) ||
               hasCode(allFindings(envBad), "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
           "rebind move-env closure slot under live result conflicts");
    expect(untrackedOf(envBad) == 0,
           "move-env closure result is tracked, not untracked");
    const MirFunction envClean = fn({block("entry", {
        bindOwned("text", sourceKey), createEnv, envClosure,
        envClosureCall("%t2", "f", outKey),
        carrierBind("part", carrierKey, "%t2", "Str"),
        useCarrier("part", carrierKey),
        drop("f", outKey), redefine("f", outKey),
        useCarrier("f", outKey), ret(),
    })});
    expect(definite(allFindings(envClean)) == 0,
           "move-env result used before slot rebind passes");

    MirCallInst createStatic;
    createStatic.result = "%t1";
    createStatic.callee = "closure";
    createStatic.builtinTag = "Closure.create_move";
    createStatic.type = "fn() -> Str";
    createStatic.span = IrSpan{28, 1};
    const MirFunction staticClean = fn({block("entry", {
        createStatic, envClosure,
        envClosureCall("%t2", "f", outKey),
        carrierBind("part", carrierKey, "%t2", "Str"),
        drop("f", outKey), redefine("f", outKey),
        useCarrier("part", carrierKey), ret(),
    })});
    expect(definite(allFindings(staticClean)) == 0,
           "static closure result survives slot rebind");
    expect(untrackedOf(staticClean) == 0,
           "static closure result is tracked, not untracked");

    MirBindingInst unknownClosure = carrierBind(
        "f", outKey, "%t0", "fn() -> Str");
    unknownClosure.placeKind = MirPlaceKind::Owned;
    const MirFunction unknownBad = fn({block("entry", {
        unknownClosure, envClosureCall("%t2", "f", outKey),
        carrierBind("part", carrierKey, "%t2", "Str"),
        drop("f", outKey), redefine("f", outKey),
        useCarrier("part", carrierKey), ret(),
    })});
    expect(hasCode(allFindings(unknownBad), "drop-while-borrowed",
                   MirFindingSeverity::Definite) ||
               hasCode(allFindings(unknownBad),
                       "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
           "rebind unknown closure slot under live result conflicts");

    // Immediate move-env literal: binding the result escapes
    // the temporary environment.
    const MirFunction immediateBad = fn({block("entry", {
        bindOwned("text", sourceKey), createEnv,
        envClosureCall("%t2", "%t1", ""),
        carrierBind("part", carrierKey, "%t2", "Str"),
        useCarrier("part", carrierKey), ret(),
    })});
    expect(hasCode(allFindings(immediateBad),
                   "temporary-borrow-escape",
                   MirFindingSeverity::Definite),
           "binding immediate move-env result escapes environment");

    // Builtin element move-out and Fn-carrier Default: the
    // environment transfers to the adopting binding (pop) or
    // is payload-less static (Default), so rebinding releases
    // the previous owner instead of keeping it bound.
    MirCallInst pop;
    pop.result = "%t1";
    pop.callee = "fs.pop";
    pop.builtinTag = "Vec.pop";
    pop.builtinReceiver = owned("fs", otherKey);
    pop.borrowEnvResult = true;
    pop.type = "Maybe[fn() -> Int32]";
    pop.span = IrSpan{29, 1};
    const MirFunction popRelease = fn({block("entry", {
        bindOwned("source", sourceKey), bindOwned("fs", otherKey),
        borrowCall("%t0", "source", sourceKey,
                   "Maybe[fn() -> Int32]"),
        carrierBind("part", carrierKey, "%t0",
                    "Maybe[fn() -> Int32]"),
        pop,
        carrierStore("part", carrierKey, "%t1",
                     "Maybe[fn() -> Int32]"),
        redefine("source", sourceKey),
        useCarrier("part", carrierKey), ret(),
    })});
    expect(definite(allFindings(popRelease)) == 0,
           "rebind Fn carrier from pop releases previous owner");
    expect(untrackedOf(popRelease) == 0,
           "pop Fn carrier is tracked, not untracked");

    MirCallInst fnDefault;
    fnDefault.result = "%t1";
    fnDefault.callee = "Maybe.default";
    fnDefault.builtinTag = "Default.default";
    fnDefault.type = "Maybe[fn() -> Int32]";
    fnDefault.span = IrSpan{30, 1};
    const MirFunction defaultRelease = fn({block("entry", {
        bindOwned("source", sourceKey),
        borrowCall("%t0", "source", sourceKey,
                   "Maybe[fn() -> Int32]"),
        carrierBind("part", carrierKey, "%t0",
                    "Maybe[fn() -> Int32]"),
        fnDefault,
        carrierStore("part", carrierKey, "%t1",
                     "Maybe[fn() -> Int32]"),
        redefine("source", sourceKey),
        useCarrier("part", carrierKey), ret(),
    })});
    expect(definite(allFindings(defaultRelease)) == 0,
           "rebind Fn carrier from Default releases previous owner");
    expect(untrackedOf(defaultRelease) == 0,
           "Default Fn carrier is tracked, not untracked");

    // Fn ownership transfer (`var owned = fs` for a parameter
    // Vec[fn(..)], `var g = f` for a parameter closure): the
    // move transfers the environment provenance to the new
    // binding instead of borrowing the source slot, so the
    // transfer itself is clean, pop-then-push on the new
    // container stays legal while the popped element is live,
    // and rebinding/moving the new slot under a live call
    // result still conflicts at the new slot.
    const std::string transferKey = "$local.binding.5";
    MirBindingInst containerTransfer =
        moveBind("owned", outKey, "fs", otherKey);
    containerTransfer.type = "Vec[fn() -> Int32]";
    containerTransfer.init->type = "Vec[fn() -> Int32]";
    MirCallInst popOwned;
    popOwned.result = "%t3";
    popOwned.callee = "owned.pop";
    popOwned.builtinTag = "Vec.pop";
    popOwned.builtinReceiver = owned("owned", outKey);
    popOwned.borrowEnvResult = true;
    popOwned.type = "Maybe[fn() -> Int32]";
    popOwned.span = IrSpan{31, 1};
    MirCallInst pushOwned;
    pushOwned.callee = "owned.push";
    pushOwned.builtinTag = "Vec.push";
    pushOwned.builtinReceiver = owned("owned", outKey);
    pushOwned.type = "Unit";
    pushOwned.span = IrSpan{32, 1};
    const MirFunction transferPopPush = fn({block("entry", {
        bindOwned("fs", otherKey), containerTransfer, popOwned,
        carrierBind("popped", carrierKey, "%t3",
                    "Maybe[fn() -> Int32]"),
        pushOwned, useCarrier("popped", carrierKey),
        useCarrier("owned", outKey), ret(),
    })});
    expect(definite(allFindings(transferPopPush)) == 0,
           "parameter Fn container transfer, pop, then push passes");
    expect(untrackedOf(transferPopPush) == 0,
           "transferred Fn container is tracked, not untracked");

    MirBindingInst bareTransfer =
        moveBind("g", outKey, "f", otherKey);
    bareTransfer.type = "fn() -> Str";
    bareTransfer.init->type = "fn() -> Str";
    const MirFunction transferRebindBad = fn({block("entry", {
        bindOwned("f", otherKey), bareTransfer,
        envClosureCall("%t2", "g", outKey),
        carrierBind("part", carrierKey, "%t2", "Str"),
        drop("g", outKey), redefine("g", outKey),
        useCarrier("part", carrierKey), ret(),
    })});
    expect(hasCode(allFindings(transferRebindBad),
                   "drop-while-borrowed",
                   MirFindingSeverity::Definite) ||
               hasCode(allFindings(transferRebindBad),
                       "mutate-while-borrowed",
                       MirFindingSeverity::Definite),
           "rebind transferred closure slot under live result conflicts");
    expect(!hasCode(allFindings(transferRebindBad),
                    "move-while-borrowed",
                    MirFindingSeverity::Definite),
           "Fn transfer itself is not a move while borrowed");
    const MirFunction transferRebindClean = fn({block("entry", {
        bindOwned("f", otherKey), bareTransfer,
        envClosureCall("%t2", "g", outKey),
        carrierBind("part", carrierKey, "%t2", "Str"),
        useCarrier("part", carrierKey),
        drop("g", outKey), redefine("g", outKey),
        useCarrier("g", outKey), ret(),
    })});
    expect(definite(allFindings(transferRebindClean)) == 0,
           "transferred closure result used before slot rebind passes");

    MirBindingInst slotMove =
        moveBind("h", transferKey, "g", outKey);
    slotMove.type = "fn() -> Str";
    slotMove.init->type = "fn() -> Str";
    const MirFunction transferMoveBad = fn({block("entry", {
        bindOwned("f", otherKey), bareTransfer,
        envClosureCall("%t2", "g", outKey),
        carrierBind("part", carrierKey, "%t2", "Str"),
        slotMove, useCarrier("part", carrierKey),
        useCarrier("h", transferKey), ret(),
    })});
    expect(hasCode(allFindings(transferMoveBad),
                   "move-while-borrowed",
                   MirFindingSeverity::Definite),
           "move transferred closure slot under live result conflicts");

    // Carrier-capture roots transfer with the closure: the
    // transfer move does not destroy the captured owner, but
    // mutating that owner while the transferred closure is
    // live still conflicts, and mutating it after the
    // transferred closure's last use passes.
    MirBindingInst captureTransfer =
        moveBind("g", transferKey, "f", outKey);
    captureTransfer.type = "fn() -> Int32";
    captureTransfer.init->type = "fn() -> Int32";
    const MirFunction captureTransferBad = fn({block("entry", {
        bindOwned("values", sourceKey),
        borrowCall("%t0", "values", sourceKey, "Span[Int32]"),
        carrierBind("view", carrierKey, "%t0", "Span[Int32]"),
        createMove, closure, captureTransfer,
        redefine("values", sourceKey),
        useCarrier("g", transferKey), ret(),
    })});
    expect(hasCode(allFindings(captureTransferBad),
                   "mutate-while-borrowed",
                   MirFindingSeverity::Definite),
           "mutate captured owner while transferred closure live conflicts");
    const MirFunction captureTransferClean = fn({block("entry", {
        bindOwned("values", sourceKey),
        borrowCall("%t0", "values", sourceKey, "Span[Int32]"),
        carrierBind("view", carrierKey, "%t0", "Span[Int32]"),
        createMove, closure, captureTransfer,
        useCarrier("g", transferKey),
        redefine("values", sourceKey),
        use("values", sourceKey), ret(),
    })});
    expect(definite(allFindings(captureTransferClean)) == 0,
           "carrier-capture Fn transfer passes, owner free after last use");
    expect(untrackedOf(captureTransferClean) == 0,
           "carrier-capture transferred closure is tracked, not untracked");
}

} // namespace claw::frontend::mir_analysis_tests
