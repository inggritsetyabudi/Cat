#pragma once

// Shared hand-built-MIR helpers for the MIR analysis unit tests
// (mir_analysis_tests.cpp and mir_borrow_analysis_tests.cpp).
// The failure counter is one inline variable so both
// translation units report into the same total main() checks.

#include "claw_ir/mir/analysis/borrow_check/mir_borrow_check.h"
#include "claw_ir/mir/analysis/drop_analysis/mir_drop_analysis.h"
#include "claw_ir/mir/analysis/mir_cfg.h"
#include "claw_ir/mir/analysis/move_analysis/mir_move_analysis.h"
#include "claw_ir/mir/validation/mir_validation.h"

#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace claw::frontend::mir_analysis_tests {

using namespace claw::frontend;
using namespace claw::frontend::mir_analysis;

inline int failures = 0;

inline void expect(bool condition, const std::string& label) {
    if (!condition) {
        std::cerr << "FAIL: " << label << "\n";
        ++failures;
    }
}

inline MirValue value(const std::string& text, const std::string& key = "") {
    MirValue v;
    v.text = text;
    v.type = "String";
    v.bindingKey = key;
    return v;
}

inline MirBindingInst bind(const std::string& name, const std::string& key) {
    MirBindingInst inst;
    inst.name = name;
    inst.type = "String";
    inst.init = value("%t0");
    inst.bindingKey = key;
    inst.span = IrSpan{1, 1};
    return inst;
}

inline MirDropInst drop(const std::string& name, const std::string& key) {
    MirDropInst inst;
    inst.name = name;
    inst.type = "String";
    inst.bindingKey = key;
    inst.span = IrSpan{2, 1};
    return inst;
}

inline MirCallInst use(const std::string& name, const std::string& key) {
    MirCallInst inst;
    inst.callee = "println";
    inst.args = {value(name, key)};
    inst.type = "Unit";
    inst.span = IrSpan{3, 1};
    return inst;
}

inline MirGotoInst go(const std::string& label) {
    MirGotoInst inst;
    inst.targetLabel = label;
    return inst;
}

inline MirReturnInst ret() {
    MirReturnInst inst;
    inst.value = value("unit");
    inst.value.isUnit = true;
    return inst;
}

inline MirFunction fn(std::vector<MirBlock> blocks) {
    MirFunction f;
    f.name = "main";
    f.returnType = "Unit";
    f.blocks = std::move(blocks);
    return f;
}

inline MirBlock block(const std::string& label, std::vector<MirInst> insts) {
    MirBlock b;
    b.label = label;
    b.insts = std::move(insts);
    return b;
}

inline bool hasCode(const std::vector<MirFinding>& findings, const std::string& code,
             MirFindingSeverity severity) {
    for (const MirFinding& finding : findings) {
        if (finding.code == code && finding.severity == severity) {
            return true;
        }
    }
    return false;
}

inline size_t definite(const std::vector<MirFinding>& findings) {
    size_t count = 0;
    for (const MirFinding& finding : findings) {
        if (finding.severity == MirFindingSeverity::Definite) {
            ++count;
        }
    }
    return count;
}

inline std::vector<MirFinding> allFindings(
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

inline MirValue owned(const std::string& text, const std::string& key) {
    MirValue v = value(text, key);
    v.placeKind = MirPlaceKind::Owned;
    return v;
}

inline MirBindingInst bindOwned(const std::string& name, const std::string& key) {
    MirBindingInst inst = bind(name, key);
    inst.placeKind = MirPlaceKind::Owned;
    return inst;
}

// val t = s  (move of an owned place into a new binding)
inline MirBindingInst moveBind(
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
inline MirBindingInst borrowBind(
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

inline MirValue refValue(
    const std::string& text, const std::string& key, bool mut) {
    MirValue v = value(text, key);
    v.type = mut ? "ref mut String" : "ref String";
    v.placeKind = mut ? MirPlaceKind::RefMut : MirPlaceKind::Ref;
    return v;
}

inline MirCallInst useRef(const std::string& name, const std::string& key, bool mut) {
    MirCallInst inst;
    inst.callee = "println";
    inst.args = {refValue(name, key, mut)};
    inst.type = "Unit";
    inst.span = IrSpan{6, 1};
    return inst;
}

// x = %t9  (redefine an owner place)
inline MirStoreInst redefine(const std::string& name, const std::string& key) {
    MirStoreInst inst;
    inst.target = name;
    inst.value = value("%t9");
    inst.targetBindingKey = key;
    inst.span = IrSpan{7, 1};
    return inst;
}

// r = ref x  (plain store rebinding a borrow carrier)
inline MirStoreInst borrowStore(
    const std::string& name, const std::string& key,
    const std::string& ownerName, const std::string& ownerKey, bool mut) {
    MirStoreInst inst;
    inst.target = name;
    MirValue init = owned(ownerName, ownerKey);
    init.type = mut ? "ref mut String" : "ref String";
    init.useKind = mut ? MirUseKind::BorrowMut : MirUseKind::Borrow;
    inst.value = init;
    inst.targetBindingKey = key;
    inst.span = IrSpan{8, 1};
    return inst;
}


void testBorrowMutateConflict();
void testTwoRefMut();
void testBorrowAcrossBranch();
void testBorrowRebindKill();
void testReborrow();
void testScanBorrowConflict();
void testStampedReceiverBorrow();
void testFieldPathPrecision();
void testParamRootBorrows();
void testCarrierProvenance();
void testCarrierRebindPayloadlessFlow();
void testCarrierRebindCandidateCallFlow();
void testPickTryTokenInheritance();
void testClosureCaptureProvenance();
void testBranchTempProvenance();
void testStaticAndParamProvenance();
void testMustEnterScanRebind();
void testClosureCallProvenance();
void testTemporaryBorrowEscape();
void testAnonymousTemporaryProvenance();
void testStampedProvenanceSources();

} // namespace claw::frontend::mir_analysis_tests
