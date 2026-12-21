#pragma once

// Helper internal LIR, dipakai bersama file lir/*.cpp.
#include "claw_ir/lir/lir.h"

#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace claw::frontend {

namespace lir_detail {

template <typename... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <typename... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

std::string indentText(int indent);

std::string formatValue(const LirValue& value);

LirValue lowerValue(const MirValue& value);

std::string tailSegment(std::string_view text);

bool isStrTypeText(std::string_view type);

bool isInt32RangeTypeText(std::string_view type);

std::string receiverSegment(std::string_view text);

std::string sanitizeHookSegment(std::string_view text);

std::optional<LirExternalCallInfo> lowerExternalInfo(const MirCallInst& call);

std::string externalInfoSuffix(const std::optional<LirExternalCallInfo>& info);

std::string calleeSymbolSuffix(const std::string& callee, const std::string& symbol);

std::string formatSymbolLinkInfo(const SymbolLinkInfo& info);

std::string formatTypeParams(const std::vector<std::string>& params);

std::string formatBracketParams(const std::vector<std::string>& params);

std::string formatBounds(const std::vector<BoundInfo>& bounds);

std::string formatContractFacts(const std::vector<std::string>& derived,
                                const std::string& sendFact,
                                const std::string& syncFact);

std::string formatLayoutInfo(const TypeLayoutInfo& layout);

std::string formatParam(const LirParam& param);

const LayoutFieldInfo* findLayoutField(const TypeLayoutInfo& layout, std::string_view fieldName);

const LayoutVariantInfo* findLayoutVariant(const TypeLayoutInfo& layout, std::string_view variantName);

bool isRuntimeCall(std::string_view callee);

bool isKnownBuiltinMethod(std::string_view name);

bool requiresBoundsCheck(std::string_view name);

bool isOpaqueExternalType(std::string_view type);

LirCallKind classifyCallKind(const MirCallInst& call, const std::unordered_set<std::string>& knownFunctions);

LirSafetyTag classifyCallSafety(const MirCallInst& call);

std::string classifyHook(const MirCallInst& call, LirCallKind kind);

std::string callKindName(LirCallKind kind);

std::string safetySuffix(LirSafetyTag tag);

bool hasPlaceholderTarget(std::string_view label);

void addEdge(
    std::unordered_map<std::string, std::vector<std::string>>& predecessors,
    std::string_view target,
    std::string_view source);

void populatePredecessors(LirFunction& function);

LirFunction lowerFunction(const MirFunction& fn, const std::unordered_set<std::string>& knownFunctions);

std::unordered_set<std::string> collectKnownFunctions(const MirProgram& program);

std::string formatInst(const LirInst& inst, int indent);

std::string formatDecl(const LirDecl& decl);

} // namespace lir_detail

} // namespace claw::frontend
