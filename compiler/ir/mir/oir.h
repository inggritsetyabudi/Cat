#pragma once

#include "semantic/type_checking/types.h"

#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace claw::frontend {

class SemanticAnalyzer;
struct OwnershipResult;
struct RealmDecl;
struct Decl;
struct Stmt;
struct Expr;
struct FnDecl;
struct ShapeDecl;
struct ChoiceDecl;
struct StaticDecl;
struct BlockStmt;

struct OirTemporaryDrop {
    std::string name;
    std::string type;
    std::string bindingKey;
};

struct OirValue {
    std::string text;
    std::string type;
    bool isUnit = false;
    bool terminates = false;
    std::string bindingKey;
    std::vector<OirTemporaryDrop> borrowedOwners;
};

struct OirParam {
    std::string name;
    std::string type;
    AbiPassKind passKind = AbiPassKind::Unknown;
};

struct OirShapeField {
    std::string name;
    std::string type;
};

struct OirChoiceCase {
    std::string name;
    std::vector<std::string> payloadTypes;
};

struct OirPickCase {
    std::string tag;
    std::vector<std::string> bindings;
    std::string targetLabel;
    std::vector<std::string> bindingKeys;
};

struct OirBindingInst {
    bool isMutable = false;
    std::string name;
    std::string type;
    std::optional<OirValue> init;
    std::string bindingKey;
};

struct OirStoreInst {
    std::string target;
    OirValue value;
    std::string targetBindingKey;
    // Assignment through a `ref mut` view: value is the inner value to
    // write through the borrow, not a new owner address for the slot.
    // Binding/result-slot stores keep this false (they store the
    // owner's address into a borrow object).
    bool throughBorrow = false;
};

struct OirStoreFieldInst {
    OirValue object;
    std::string field;
    OirValue value;
};

struct OirReturnInst {
    OirValue value;
};

struct OirDiscardInst {
    OirValue value;
};

struct OirDropInst {
    std::string name;
    std::string type;
    std::string bindingKey;
};

struct OirBranchInst {
    OirValue condition;
    std::string trueLabel;
    std::string falseLabel;
};

struct OirGotoInst {
    std::string targetLabel;
};

struct OirScanInst {
    std::string itemName;
    std::string indexName;
    std::string itemType;
    OirValue iterable;
    std::string bodyLabel;
    std::string exitLabel;
    std::string itemBindingKey;
    std::string indexBindingKey;
};

struct OirScanInitInst {
    std::string stateKey;
    std::string itemName;
    std::string indexName;
    std::string itemType;
    OirValue iterable;
    std::string itemBindingKey;
    std::string indexBindingKey;
};

struct OirPickInst {
    OirValue value;
    std::vector<OirPickCase> cases;
};

struct OirTryInst {
    OirValue value;
    std::string okName;
    std::string failName;
    std::string failLabel;
    bool autoPropagate = false;
    std::string okBindingKey;
    std::string failBindingKey;
};

struct OirChoiceMakeInst {
    std::string result;
    std::string type;
    std::string variantName;
    std::vector<OirValue> payloads;
};

struct OirStopInst {
    std::string targetLabel;
};

struct OirSkipInst {
    std::string targetLabel;
};

struct OirExternalCallInfo {
    std::string dependencyRoot;
    std::string abi = "unknown";
    std::string linkageName;
    bool rawOnly = true;
    bool opaqueResult = false;
};

struct OirCallInst {
    std::optional<std::string> result;
    std::string callee;
    std::vector<OirValue> args;
    std::string type;
    std::optional<std::string> builtinTag;
    std::optional<OirExternalCallInfo> externalInfo;
    std::optional<OirValue> builtinReceiver;
};

struct OirFieldInst {
    std::string result;
    OirValue object;
    std::string field;
    std::string type;
    // Place address for a `ref mut` projection borrow: result holds
    // the field's address (type is the ref mut view type), not a copy.
    bool address = false;
};

struct OirIndexInst {
    std::string result;
    OirValue object;
    OirValue index;
    std::string type;
    // Same place-address form as OirFieldInst::address.
    bool address = false;
};

struct OirStoreIndexInst {
    OirValue object;
    OirValue index;
    OirValue value;
};

struct OirUnaryInst {
    std::string result;
    std::string op;
    OirValue operand;
    std::string type;
};

struct OirBinaryInst {
    std::string result;
    std::string op;
    OirValue left;
    OirValue right;
    std::string type;
};

using OirInst = std::variant<
    OirBindingInst,
    OirStoreInst,
    OirStoreFieldInst,
    OirReturnInst,
    OirDiscardInst,
    OirDropInst,
    OirBranchInst,
    OirGotoInst,
    OirScanInitInst,
    OirScanInst,
    OirPickInst,
    OirTryInst,
    OirChoiceMakeInst,
    OirStopInst,
    OirSkipInst,
    OirCallInst,
    OirFieldInst,
    OirIndexInst,
    OirStoreIndexInst,
    OirUnaryInst,
    OirBinaryInst>;

struct OirBlock {
    std::string label;
    std::optional<std::string> rawRegion;
    std::vector<OirInst> insts;
};

struct OirFunction {
    std::string name;
    std::vector<OirParam> params;
    std::string returnType;
    AbiPassKind returnPassKind = AbiPassKind::Unknown;
    SymbolLinkInfo linkage;
    std::vector<OirBlock> blocks;
};

struct OirShape {
    std::string name;
    bool isViewShape = false;
    std::string scopeParamName;
    std::vector<std::string> typeParams;
    std::vector<OirShapeField> fields;
    SymbolLinkInfo linkage;
    std::optional<TypeLayoutInfo> layout;
};

struct OirChoice {
    std::string name;
    std::vector<std::string> typeParams;
    std::vector<OirChoiceCase> cases;
    SymbolLinkInfo linkage;
    std::optional<TypeLayoutInfo> layout;
};

struct OirStatic {
    std::string name;
    std::string type;
    std::string value;
    AbiPassKind passKind = AbiPassKind::Unknown;
    SymbolLinkInfo link;
};

using OirDecl = std::variant<OirFunction, OirShape, OirChoice, OirStatic>;

struct OirRealm {
    std::string name;
    std::vector<OirDecl> decls;
};

struct OirProgram {
    std::string entryRealm;
    std::string entrySymbol;
    std::vector<OirRealm> realms;
};

struct OirUnitView {
    const RealmDecl* realm = nullptr;
    const SemanticAnalyzer* sema = nullptr;
    const OwnershipResult* ownership = nullptr;
};

class OirEmitter {
public:
    explicit OirEmitter(const SemanticAnalyzer& sema, const OwnershipResult* ownership = nullptr);

    OirRealm lowerRealm(const RealmDecl* realm) const;
    std::string emit(const RealmDecl* realm) const;
    bool blockDefinitelyTerminates(const BlockStmt* block) const;
    bool stmtDefinitelyTerminates(const Stmt* stmt) const;
    bool exprDefinitelyTerminates(const Expr* expr) const;

private:
    const SemanticAnalyzer& sema;
    const OwnershipResult* ownership = nullptr;

    std::optional<OirDecl> lowerDecl(const Decl* decl, std::string_view realmName) const;
    OirFunction lowerFn(const FnDecl* fn, std::string_view realmName, std::string_view overrideName = "") const;
    OirShape lowerShape(const ShapeDecl* shape, std::string_view realmName) const;
    OirChoice lowerChoice(const ChoiceDecl* choice, std::string_view realmName) const;
    OirStatic lowerStatic(const StaticDecl* stat, std::string_view realmName) const;
};

OirProgram buildOirProgram(std::string_view entryRealm, const std::vector<OirUnitView>& units);
std::string formatOirRealm(const OirRealm& realm);
std::string formatOirProgram(const OirProgram& program);
std::string emitOirProgram(std::string_view entryRealm, const std::vector<OirUnitView>& units);

} // namespace claw::frontend
