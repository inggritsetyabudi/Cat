#pragma once

#include "ir/mir/mir.h"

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
};

struct LirParam {
    std::string name;
    std::string type;
    AbiPassKind passKind = AbiPassKind::Unknown;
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
};

struct LirPhiInst {
    std::string result;
    std::string type;
    std::vector<LirPhiInput> inputs;
};

struct LirBoundsCheckInst {
    std::string kind;
    std::string subject;
    std::optional<LirValue> receiver;
    std::vector<LirValue> args;
    std::string failLabel;
};

struct LirStoreInst {
    std::string target;
    LirValue value;
    std::string targetBindingKey;
    // Assignment through a `ref mut` view (see MirStoreInst): write
    // the inner value through the borrow instead of rebinding the slot.
    bool throughBorrow = false;
};

struct LirStoreFieldInst {
    LirValue object;
    std::string field;
    LirValue value;
    LirSafetyTag safety = LirSafetyTag::ProvenSafe;
};

struct LirReturnInst {
    LirValue value;
};

struct LirDiscardInst {
    LirValue value;
};

struct LirDropInst {
    std::string name;
    std::string type;
    std::string bindingKey;
};

struct LirBranchInst {
    LirValue condition;
    std::string trueLabel;
    std::string falseLabel;
};

struct LirGotoInst {
    std::string targetLabel;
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
};

struct LirScanInitInst {
    std::string stateKey;
    std::string itemName;
    std::string indexName;
    std::string itemType;
    LirValue iterable;
    std::string itemBindingKey;
    std::string indexBindingKey;
};

struct LirSwitchInst {
    LirValue value;
    std::vector<LirSwitchCase> cases;
    std::string defaultLabel;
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
};

struct LirChoiceMakeInst {
    std::string result;
    std::string type;
    std::string variantName;
    std::vector<LirValue> payloads;
};

struct LirBreakInst {
    std::string targetLabel;
};

struct LirContinueInst {
    std::string targetLabel;
};

struct LirExternalCallInfo {
    std::string dependencyRoot;
    std::string abi = "unknown";
    std::string linkageName;
    bool rawOnly = true;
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
};

struct LirFieldInst {
    std::string result;
    LirValue object;
    std::string field;
    std::string type;
    LirSafetyTag safety = LirSafetyTag::ProvenSafe;
    // Place address for a `ref mut` projection borrow (see MirFieldInst).
    bool address = false;
};

struct LirIndexInst {
    std::string result;
    LirValue object;
    LirValue index;
    std::string type;
    bool address = false;
};

struct LirStrRangeViewInst {
    std::string result;
    LirValue receiver;
    LirValue range;
    std::string type;
    bool safeResult = false;
};

struct LirStoreIndexInst {
    LirValue object;
    LirValue index;
    LirValue value;
};

struct LirUnaryInst {
    std::string result;
    std::string op;
    LirValue operand;
    std::string type;
};

struct LirBinaryInst {
    std::string result;
    std::string op;
    LirValue left;
    LirValue right;
    std::string type;
};

struct LirDefectInst {
    std::string kind;
    std::string detail;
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
};

struct LirFunction {
    std::string name;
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
    std::vector<LirShapeField> fields;
    SymbolLinkInfo linkage;
    std::optional<TypeLayoutInfo> layout;
};

struct LirChoice {
    std::string name;
    std::vector<std::string> typeParams;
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
