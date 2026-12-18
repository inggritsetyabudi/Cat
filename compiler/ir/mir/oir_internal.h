#pragma once

// Helper internal lowering OIR, dipakai bersama file oir/*.cpp.
#include "ir/mir/oir.h"

#include "ownership/ownership.h"
#include "semantic/type_checking/sema.h"
#include "frontend/ast/ast.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace claw::frontend {

namespace oir_detail {

struct LoopTargets {
    std::string continueLabel;
    std::string breakLabel;
};

struct FunctionLoweringContext {
    const SemanticAnalyzer& sema;
    const OwnershipResult* ownership = nullptr;
    const OirEmitter* emitter = nullptr;
    OirFunction function;
    int nextTemp = 0;
    int nextBlock = 0;
    int nextRawRegion = 0;
    std::vector<LoopTargets> loopStack;
    std::vector<std::string> rawRegionStack;

    std::string tempName() {
        return "%t" + std::to_string(nextTemp++);
    }

    std::string blockName(const std::string& prefix) {
        return prefix + "_" + std::to_string(nextBlock++);
    }

    std::string rawRegionName() {
        return "raw_region_" + std::to_string(nextRawRegion++);
    }

    size_t addBlock(const std::string& label) {
        function.blocks.push_back(OirBlock{label, currentRawRegion(), {}});
        return function.blocks.size() - 1;
    }

    const LoopTargets* currentLoop() const {
        return loopStack.empty() ? nullptr : &loopStack.back();
    }

    std::optional<std::string> currentRawRegion() const {
        return rawRegionStack.empty() ? std::nullopt : std::optional<std::string>(rawRegionStack.back());
    }
};

std::string quoted(const std::string& text);

std::string binaryOpName(const std::string& op);

std::vector<OirRealm> canonicalizeRealmOrder(std::vector<OirRealm> realms, std::string_view entryRealm);

std::string exprType(const SemanticAnalyzer& sema, const Expr* expr);

const std::vector<DropAction>* dropsBeforeStmt(const OwnershipResult* ownership, const Stmt* stmt);

const std::vector<DropAction>* dropsAtBlockEnd(const OwnershipResult* ownership, const BlockStmt* block);

std::string calleeText(const Expr* expr);

std::string tailSegment(std::string_view text);

std::string receiverSegment(std::string_view text);

std::optional<OirExternalCallInfo> externalCallInfo(
    const SemanticAnalyzer& sema,
    const CallExpr* call,
    std::string_view callee,
    const std::string& type);

std::optional<std::string> builtinCallTag(const SemanticAnalyzer& sema, const CallExpr* call);

SymbolLinkInfo localLinkInfo(std::string_view realmName, std::string_view name, bool isShared);

void appendInst(FunctionLoweringContext& context, size_t blockIndex, OirInst inst);

bool hasOwnedTupleField(const ResolvedType& type);

bool hasBorrowedStorage(const ResolvedType& type);

void appendUniqueTemporaryDrop(std::vector<OirTemporaryDrop>& drops, const OirTemporaryDrop& drop);

void appendUniqueTemporaryDrop(std::vector<OirTemporaryDrop>& drops, const OirValue& value);

void appendTemporaryDrops(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::vector<OirTemporaryDrop>& drops);

bool methodReturnsBorrowFromReceiver(const MethodSignature& method);

bool callReturnsBorrowFromArgument(
    const FunctionSignature* signature,
    const MethodSignature* method,
    size_t argumentIndex);

void appendDropForValue(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::string& name,
    const ResolvedType& type,
    const std::string& bindingKey = {});

void lowerTuplePickPattern(
    const PickPattern* pattern,
    const OirValue& tupleValue,
    const ResolvedType& tupleType,
    FunctionLoweringContext& context,
    size_t blockIndex);

void lowerTupleBindingPattern(
    const PickPattern* pattern,
    const OirValue& tupleValue,
    const ResolvedType& tupleType,
    FunctionLoweringContext& context,
    size_t blockIndex);

void appendDropInsts(
    FunctionLoweringContext& context,
    size_t blockIndex,
    const std::vector<DropAction>* drops);

size_t lowerBlock(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const BlockStmt* block,
    const std::string& label,
    FunctionLoweringContext& context,
    const std::string& fallthroughLabel,
    const OirEmitter& emitter);

bool lowerValueBlock(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const BlockStmt* block,
    const std::string& label,
    const std::string& fallthroughLabel,
    const std::string& resultName,
    bool storeResult,
    FunctionLoweringContext& context,
    const OirEmitter& emitter);

OirValue lowerExpr(
    const SemanticAnalyzer& sema,
    const Expr* expr,
    FunctionLoweringContext& context,
    size_t& blockIndex);

std::optional<size_t> lowerStmt(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const Stmt* stmt,
    FunctionLoweringContext& context,
    size_t currentBlockIndex,
    const OirEmitter& emitter);

bool blockDefinitelyTerminatesImpl(const OirEmitter& emitter, const BlockStmt* block);

bool stmtDefinitelyTerminatesImpl(const OirEmitter& emitter, const Stmt* stmt);

} // namespace oir_detail

} // namespace claw::frontend
