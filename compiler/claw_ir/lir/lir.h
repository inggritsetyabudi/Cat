#pragma once

#include "claw_ir/mir/mir.h"

#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace claw::frontend {

enum class LirSafetyTag {
    None,
    ProvenSafe,
    BoundsCheckRequired,
    UnsafeBoundary,
};

enum class LirCallKind {
    Direct,
    ModuleDirect,
    Runtime,
    Builtin,
    External,
    Foreign,
};

struct LirValue {
    std::string text;
    std::string type;
    bool isUnit = false;
    std::string bindingKey;
    // Closure creation argument only; see MirValue::mutatedCapture.
    bool mutatedCapture = false;
};

struct LirParam {
    std::string name;
    std::string type;
    AbiPassKind passKind = AbiPassKind::Unknown;
    // Outlined closure parameter/capture identity; see MirParam.
    std::string bindingKey;
    // Outlined closure capture only; see MirParam::mutatedCapture.
    bool mutatedCapture = false;
};

struct LirPhiInput {
    std::string label;
    LirValue value;
};

struct LirSwitchCase {
    std::string tag;
    std::vector<std::string> bindings;
    std::string targetLabel;
    std::vector<std::string> bindingKeys;
    // Aligned with bindings: true when the binding is a
    // read-only `ref payload` view into a borrowed scrutinee's
    // storage; the builder materializes the payload slot
    // address and admission types the definition `ref payload`.
    std::vector<bool> bindingBorrowed;
};

struct LirShapeField {
    std::string name;
    std::string type;
};

struct LirChoiceCase {
    std::string name;
    std::vector<std::string> payloadTypes;
};

struct LirObjectInst {
    bool isMutable = false;
    std::string name;
    std::string type;
    std::string storage;
    std::string bindingKey;
    IrSpan span;
};

struct LirPhiInst {
    std::string result;
    std::string type;
    std::vector<LirPhiInput> inputs;
    IrSpan span;
};

struct LirBoundsCheckInst {
    std::string kind;
    std::string subject;
    std::optional<LirValue> receiver;
    std::vector<LirValue> args;
    std::string failLabel;
    IrSpan span;
};

struct LirStoreInst {
    std::string target;
    LirValue value;
    std::string targetBindingKey;
    // Assignment through a `ref mut` view (see MirStoreInst): write
    // the inner value through the borrow instead of rebinding the slot.
    bool throughBorrow = false;
    IrSpan span;
};

struct LirStoreFieldInst {
    LirValue object;
    std::string field;
    LirValue value;
    LirSafetyTag safety = LirSafetyTag::ProvenSafe;
    IrSpan span;
};

struct LirReturnInst {
    LirValue value;
    IrSpan span;
};

struct LirDiscardInst {
    LirValue value;
    IrSpan span;
};

struct LirDropInst {
    std::string name;
    std::string type;
    std::string bindingKey;
    // Drop only when the binding's hidden drop flag is set
    // (definite assignment, ratified design decision 2026-12-22).
    bool conditional = false;
    IrSpan span;
};

struct LirDropFlagInst {
    std::string name;
    std::string bindingKey;
    bool value = false;
    IrSpan span;
};

struct LirBranchInst {
    LirValue condition;
    std::string trueLabel;
    std::string falseLabel;
    IrSpan span;
};

struct LirGotoInst {
    std::string targetLabel;
    IrSpan span;
};

struct LirIterNextInst {
    std::string itemName;
    std::string indexName;
    std::string itemType;
    LirValue iterable;
    std::string bodyLabel;
    std::string exitLabel;
    std::string itemBindingKey;
    std::string indexBindingKey;
    // Provably enters at least once (non-empty range literal),
    // stamped from MIR; admission's ownership-state join then
    // reaches the exit only through a body iteration, exactly
    // like a scan over an Array.
    bool mustEnter = false;
    IrSpan span;
};

struct LirScanInitInst {
    std::string stateKey;
    std::string itemName;
    std::string indexName;
    std::string itemType;
    LirValue iterable;
    std::string itemBindingKey;
    std::string indexBindingKey;
    IrSpan span;
};

struct LirSwitchInst {
    LirValue value;
    std::vector<LirSwitchCase> cases;
    std::string defaultLabel;
    IrSpan span;
};

struct LirTryInst {
    LirValue value;
    std::string okName;
    std::string failName;
    std::string successLabel;
    std::string failLabel;
    bool autoPropagate = false;
    std::string okBindingKey;
    std::string failBindingKey;
    IrSpan span;
};

struct LirChoiceMakeInst {
    std::string result;
    std::string type;
    std::string variantName;
    std::vector<LirValue> payloads;
    IrSpan span;
};

struct LirBreakInst {
    std::string targetLabel;
    IrSpan span;
};

struct LirContinueInst {
    std::string targetLabel;
    IrSpan span;
};

struct LirExternalCallInfo {
    std::string dependencyRoot;
    std::string abi = "unknown";
    std::string linkageName;
    // True for an untyped dependency call (no signature exists
    // for it anywhere); false for a `foreign c` signature.
    bool opaqueResult = false;
};

struct LirCallInst {
    std::optional<std::string> result;
    std::string callee;
    std::vector<LirValue> args;
    std::string type;
    std::optional<std::string> builtinTag;
    LirCallKind kind = LirCallKind::Direct;
    LirSafetyTag safety = LirSafetyTag::None;
    std::string hook;
    std::optional<LirExternalCallInfo> externalInfo;
    std::optional<LirValue> builtinReceiver;
    // Module-qualified callee identity from MIR; backends resolve
    // direct calls by this symbol, never by bare name alone.
    std::string calleeSymbol;
    IrSpan span;
    // Monomorphization type arguments and contract provenance from
    // MIR (PRD section 22 points 1-3).
    std::vector<std::string> typeArgs;
    std::string contractName;
    // Defining-module contract identity from MIR; bound dispatch
    // resolution in monomorphization keys on this, so an import
    // alias at either side resolves to the same contract.
    std::string contractIdentity;
};

struct LirFieldInst {
    std::string result;
    LirValue object;
    std::string field;
    std::string type;
    LirSafetyTag safety = LirSafetyTag::ProvenSafe;
    // Place address for a `ref mut` projection borrow (see MirFieldInst).
    bool address = false;
    IrSpan span;
};

struct LirIndexInst {
    std::string result;
    LirValue object;
    LirValue index;
    std::string type;
    bool address = false;
    IrSpan span;
};

struct LirStrRangeViewInst {
    std::string result;
    LirValue receiver;
    LirValue range;
    std::string type;
    bool safeResult = false;
    IrSpan span;
};

struct LirStoreIndexInst {
    LirValue object;
    LirValue index;
    LirValue value;
    IrSpan span;
};

struct LirUnaryInst {
    std::string result;
    std::string op;
    LirValue operand;
    std::string type;
    OverflowCheck overflow = OverflowCheck::None;
    IrSpan span;
};

struct LirBinaryInst {
    std::string result;
    std::string op;
    LirValue left;
    LirValue right;
    std::string type;
    OverflowCheck overflow = OverflowCheck::None;
    IrSpan span;
};

struct LirDefectInst {
    std::string kind;
    std::string detail;
    IrSpan span;
};

using LirInst = std::variant<
    LirObjectInst,
    LirPhiInst,
    LirBoundsCheckInst,
    LirStoreInst,
    LirStoreFieldInst,
    LirReturnInst,
    LirDiscardInst,
    LirDropInst,
    LirDropFlagInst,
    LirBranchInst,
    LirGotoInst,
    LirScanInitInst,
    LirIterNextInst,
    LirSwitchInst,
    LirTryInst,
    LirChoiceMakeInst,
    LirBreakInst,
    LirContinueInst,
    LirCallInst,
    LirFieldInst,
    LirIndexInst,
    LirStrRangeViewInst,
    LirStoreIndexInst,
    LirUnaryInst,
    LirBinaryInst,
    LirDefectInst>;

struct LirBlock {
    std::string label;
    std::optional<std::string> rawRegion;
    std::vector<std::string> predecessors;
    std::vector<LirInst> insts;
    IrSpan span;
};

struct LirFunction {
    std::string name;
    std::string moduleName;
    // Generic template data from MIR (PRD section 22 points 1-2);
    // admission rejects a template function by name.
    std::vector<std::string> typeParams;
    std::vector<BoundInfo> bounds;
    std::string contractName;
    std::string contractIdentity;
    size_t spanLine = 0;
    size_t spanColumn = 0;
    std::vector<LirParam> params;
    std::string returnType;
    AbiPassKind returnPassKind = AbiPassKind::Unknown;
    SymbolLinkInfo linkage;
    std::vector<LirBlock> blocks;
};

struct LirShape {
    std::string name;
    bool isViewShape = false;
    std::string scopeParamName;
    std::vector<std::string> typeParams;
    std::vector<std::string> derivedContracts;
    std::string sendFact;
    std::string syncFact;
    std::vector<LirShapeField> fields;
    SymbolLinkInfo linkage;
    std::optional<TypeLayoutInfo> layout;
};

struct LirChoice {
    std::string name;
    std::vector<std::string> typeParams;
    std::vector<std::string> derivedContracts;
    std::string sendFact;
    std::string syncFact;
    std::vector<LirChoiceCase> cases;
    SymbolLinkInfo linkage;
    std::optional<TypeLayoutInfo> layout;
};

struct LirStatic {
    std::string name;
    std::string type;
    std::string value;
    AbiPassKind passKind = AbiPassKind::Unknown;
    SymbolLinkInfo link;
};

using LirDecl = std::variant<LirFunction, LirShape, LirChoice, LirStatic>;

struct LirModule {
    std::string name;
    std::vector<LirDecl> decls;
};

struct LirProgram {
    std::string entryModule;
    std::string entrySymbol;
    std::vector<LirModule> modules;
};

LirProgram buildLirProgram(const MirProgram& program);
LirProgram buildLirProgram(std::string_view entryModule, const std::vector<MirUnitView>& units);
std::string formatLirModule(const LirModule& module);
std::string formatLirProgram(const LirProgram& program);
std::string emitLirProgram(const MirProgram& program);
std::string emitLirProgram(std::string_view entryModule, const std::vector<MirUnitView>& units);

} // namespace claw::frontend
