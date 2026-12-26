#include "claw_ir/lir/lir_internal.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace claw::frontend {

using namespace lir_detail;

namespace lir_detail {

bool hasPlaceholderTarget(std::string_view label) {
    return label.empty() || label.front() == '<';
}

void addEdge(
    std::unordered_map<std::string, std::vector<std::string>>& predecessors,
    std::string_view target,
    std::string_view source) {
    if (hasPlaceholderTarget(target)) {
        return;
    }

    auto& inputs = predecessors[std::string(target)];
    const std::string sourceName(source);
    if (std::find(inputs.begin(), inputs.end(), sourceName) == inputs.end()) {
        inputs.push_back(std::move(sourceName));
    }
}

void populatePredecessors(LirFunction& function) {
    std::unordered_map<std::string, std::vector<std::string>> predecessors;

    for (const auto& block : function.blocks) {
        for (const auto& inst : block.insts) {
            std::visit(Overloaded{
                [&](const LirBranchInst& value) {
                    addEdge(predecessors, value.trueLabel, block.label);
                    addEdge(predecessors, value.falseLabel, block.label);
                },
                [&](const LirGotoInst& value) {
                    addEdge(predecessors, value.targetLabel, block.label);
                },
                [&](const LirIterNextInst& value) {
                    addEdge(predecessors, value.bodyLabel, block.label);
                    addEdge(predecessors, value.exitLabel, block.label);
                },
                [&](const LirSwitchInst& value) {
                    for (const auto& item : value.cases) {
                        if (item.tag != "_") {
                            addEdge(predecessors, item.targetLabel, block.label);
                        }
                    }
                    addEdge(predecessors, value.defaultLabel, block.label);
                },
                [&](const LirBoundsCheckInst& value) {
                    addEdge(predecessors, value.failLabel, block.label);
                },
                [&](const LirTryInst& value) {
                    if (!value.successLabel.empty()) {
                        addEdge(predecessors, value.successLabel, block.label);
                    }
                    addEdge(predecessors, value.failLabel, block.label);
                },
                [&](const LirBreakInst& value) {
                    addEdge(predecessors, value.targetLabel, block.label);
                },
                [&](const LirContinueInst& value) {
                    addEdge(predecessors, value.targetLabel, block.label);
                },
                [&](const auto&) {}
            }, inst);
        }
    }

    int nextPhi = 0;
    for (auto& block : function.blocks) {
        const auto it = predecessors.find(block.label);
        if (it != predecessors.end()) {
            block.predecessors = it->second;
        }
        if (block.predecessors.size() <= 1) {
            continue;
        }

        LirPhiInst join;
        join.result = "%phi" + std::to_string(nextPhi++);
        join.type = "Control";
        if (!block.insts.empty()) {
            join.span = std::visit(
                [](const auto& value) { return value.span; }, block.insts.front());
        }
        for (const auto& pred : block.predecessors) {
            join.inputs.push_back(LirPhiInput{pred, LirValue{"ctrl." + pred, "Control", false}});
        }
        block.insts.insert(block.insts.begin(), LirInst{std::move(join)});
    }
}

LirFunction lowerFunction(const MirFunction& fn, const std::unordered_set<std::string>& knownFunctions) {
    LirFunction lowered;
    lowered.name = fn.name;
    lowered.moduleName = fn.moduleName;
    lowered.spanLine = fn.spanLine;
    lowered.spanColumn = fn.spanColumn;
    lowered.returnType = fn.returnType;
    lowered.returnPassKind = fn.returnPassKind;
    lowered.linkage = fn.linkage;
    lowered.typeParams = fn.typeParams;
    lowered.bounds = fn.bounds;
    lowered.contractName = fn.contractName;
    lowered.contractIdentity = fn.contractIdentity;
    lowered.params.reserve(fn.params.size());
    for (const auto& param : fn.params) {
        lowered.params.push_back(
            LirParam{param.name, param.type, param.passKind, param.bindingKey,
                param.mutatedCapture});
    }

    int nextDefect = 0;
    int nextTry = 0;
    std::vector<LirBlock> defectBlocks;
    lowered.blocks.reserve(fn.blocks.size());

    for (const auto& block : fn.blocks) {
        LirBlock currentBlock;
        currentBlock.label = block.label;
        currentBlock.rawRegion = block.rawRegion;
        currentBlock.span = block.span;

        for (size_t instIndex = 0; instIndex < block.insts.size(); ++instIndex) {
            const bool hasTrailingInsts = instIndex + 1 < block.insts.size();
            const auto& inst = block.insts[instIndex];
            std::visit(Overloaded{
                [&](const MirBindingInst& value) {
                    currentBlock.insts.push_back(LirObjectInst{
                        value.isMutable, value.name, value.type, "stack", value.bindingKey, value.span});
                    if (value.init.has_value()) {
                        currentBlock.insts.push_back(LirStoreInst{
                            value.name, lowerValue(*value.init), value.bindingKey,
                            false, value.span});
                    }
                },
                [&](const MirStoreInst& value) {
                    currentBlock.insts.push_back(LirStoreInst{
                        value.target, lowerValue(value.value), value.targetBindingKey,
                        value.throughBorrow, value.span});
                },
                [&](const MirStoreFieldInst& value) {
                    currentBlock.insts.push_back(LirStoreFieldInst{
                        lowerValue(value.object),
                        value.field,
                        lowerValue(value.value),
                        LirSafetyTag::ProvenSafe,
                        value.span,
                    });
                },
                [&](const MirReturnInst& value) {
                    currentBlock.insts.push_back(LirReturnInst{lowerValue(value.value), value.span});
                },
                [&](const MirDiscardInst& value) {
                    currentBlock.insts.push_back(LirDiscardInst{lowerValue(value.value), value.span});
                },
                [&](const MirDropInst& value) {
                    currentBlock.insts.push_back(LirDropInst{
                        value.name, value.type, value.bindingKey, value.conditional,
                        value.span});
                },
                [&](const MirDropFlagInst& value) {
                    currentBlock.insts.push_back(LirDropFlagInst{
                        value.name, value.bindingKey, value.value, value.span});
                },
                [&](const MirBranchInst& value) {
                    currentBlock.insts.push_back(LirBranchInst{lowerValue(value.condition), value.trueLabel, value.falseLabel, value.span});
                },
                [&](const MirGotoInst& value) {
                    currentBlock.insts.push_back(LirGotoInst{value.targetLabel, value.span});
                },
                [&](const MirScanInitInst& value) {
                    currentBlock.insts.push_back(LirScanInitInst{
                        value.stateKey,
                        value.itemName,
                        value.indexName,
                        value.itemType,
                        lowerValue(value.iterable),
                        value.itemBindingKey,
                        value.indexBindingKey,
                        value.span});
                },
                [&](const MirScanInst& value) {
                    currentBlock.insts.push_back(LirIterNextInst{
                        value.itemName,
                        value.indexName,
                        value.itemType,
                        lowerValue(value.iterable),
                        value.bodyLabel,
                        value.exitLabel,
                        value.itemBindingKey,
                        value.indexBindingKey,
                        value.mustEnter,
                        value.span});
                },
                [&](const MirPickInst& value) {
                    // Defensive: a lone irrefutable case is a plain
                    // block even if an MIR producer emits it as a pick
                    // (the frontend already lowers it to a goto).
                    if (value.cases.size() == 1 && value.cases.front().tag == "_" &&
                        value.cases.front().bindings.empty()) {
                        currentBlock.insts.push_back(
                            LirGotoInst{value.cases.front().targetLabel, value.span});
                        return;
                    }
                    LirSwitchInst loweredSwitch;
                    loweredSwitch.span = value.span;
                    loweredSwitch.value = lowerValue(value.value);
                    const auto wildcard = std::find_if(value.cases.begin(), value.cases.end(), [](const MirPickCase& item) {
                        return item.tag == "_";
                    });
                    for (const auto& item : value.cases) {
                        loweredSwitch.cases.push_back(
                            LirSwitchCase{item.tag, item.bindings, item.targetLabel, item.bindingKeys,
                                          item.bindingBorrowed});
                    }
                    currentBlock.insts.push_back(std::move(loweredSwitch));
                    auto& loweredSwitchInst = std::get<LirSwitchInst>(currentBlock.insts.back());
                    if (wildcard != value.cases.end()) {
                        loweredSwitchInst.defaultLabel = wildcard->targetLabel;
                    } else {
                        const std::string defectLabel = currentBlock.label + ".defect.pick." + std::to_string(nextDefect++);
                        loweredSwitchInst.defaultLabel = defectLabel;
                        LirBlock defectBlock;
                        defectBlock.label = defectLabel;
                        defectBlock.span = value.span;
                        defectBlock.insts.push_back(LirDefectInst{"unreachable_choice", "switch reached no matching case", value.span});
                        defectBlocks.push_back(std::move(defectBlock));
                    }
                },
                [&](const MirTryInst& value) {
                    std::string successLabel;
                    if (hasTrailingInsts) {
                        successLabel = currentBlock.label + ".try_ok." + std::to_string(nextTry++);
                    }
                    currentBlock.insts.push_back(LirTryInst{
                        lowerValue(value.value),
                        value.okName,
                        value.failName,
                        successLabel,
                        value.failLabel,
                        value.autoPropagate,
                        value.okBindingKey,
                        value.failBindingKey,
                        value.span});
                    if (!successLabel.empty()) {
                        lowered.blocks.push_back(std::move(currentBlock));
                        currentBlock = LirBlock{};
                        currentBlock.label = successLabel;
                        currentBlock.rawRegion = block.rawRegion;
                        currentBlock.span = value.span;
                    }
                },
                [&](const MirChoiceMakeInst& value) {
                    std::vector<LirValue> payloads;
                    payloads.reserve(value.payloads.size());
                    for (const auto& payload : value.payloads) {
                        payloads.push_back(lowerValue(payload));
                    }
                    currentBlock.insts.push_back(LirChoiceMakeInst{value.result, value.type, value.variantName, std::move(payloads), value.span});
                },
                [&](const MirStopInst& value) {
                    currentBlock.insts.push_back(LirBreakInst{value.targetLabel.empty() ? std::string("<unresolved-break>") : value.targetLabel, value.span});
                },
                [&](const MirSkipInst& value) {
                    currentBlock.insts.push_back(LirContinueInst{value.targetLabel.empty() ? std::string("<unresolved-continue>") : value.targetLabel, value.span});
                },
                [&](const MirCallInst& value) {
                    const LirCallKind kind = classifyCallKind(value, knownFunctions);
                    std::vector<LirValue> args;
                    args.reserve(value.args.size());
                    for (const auto& arg : value.args) {
                        args.push_back(lowerValue(arg));
                    }

                    if (value.builtinTag == std::optional<std::string>{"Str.get"} &&
                        value.result.has_value() && value.builtinReceiver.has_value() && args.size() == 1) {
                        currentBlock.insts.push_back(LirStrRangeViewInst{
                            *value.result,
                            lowerValue(*value.builtinReceiver),
                            args.front(),
                            value.type,
                            true,
                            value.span});
                        return;
                    }

                    LirSafetyTag safety = classifyCallSafety(value);
                    if (safety == LirSafetyTag::BoundsCheckRequired) {
                        const std::string defectLabel = currentBlock.label + ".defect.bounds." + std::to_string(nextDefect++);
                        const std::string subject = [&]() {
                            const std::string receiver = receiverSegment(value.callee);
                            return receiver.empty() ? std::string("<receiver>") : receiver;
                        }();
                        currentBlock.insts.push_back(LirBoundsCheckInst{
                            tailSegment(value.callee),
                            subject,
                            value.builtinReceiver.has_value()
                                ? std::optional<LirValue>{lowerValue(*value.builtinReceiver)}
                                : std::nullopt,
                            args,
                            defectLabel,
                            value.span,
                        });

                        LirBlock defectBlock;
                        defectBlock.label = defectLabel;
                        defectBlock.span = value.span;
                        defectBlock.insts.push_back(LirDefectInst{"bounds", tailSegment(value.callee) + " requires in-range access", value.span});
                        defectBlocks.push_back(std::move(defectBlock));
                        safety = LirSafetyTag::ProvenSafe;
                    }

                    currentBlock.insts.push_back(LirCallInst{
                        value.result,
                        value.callee,
                        std::move(args),
                        value.type,
                        value.builtinTag,
                        kind,
                        safety,
                        classifyHook(value, kind),
                        lowerExternalInfo(value),
                        value.builtinReceiver.has_value()
                            ? std::optional<LirValue>{lowerValue(*value.builtinReceiver)}
                            : std::nullopt,
                        value.calleeSymbol,
                        value.span,
                        value.typeArgs,
                        value.contractName,
                        value.contractIdentity,
                    });
                },
                [&](const MirFieldInst& value) {
                    currentBlock.insts.push_back(LirFieldInst{value.result, lowerValue(value.object), value.field, value.type, LirSafetyTag::ProvenSafe, value.address, value.span});
                },
                [&](const MirIndexInst& value) {
                    const LirValue object = lowerValue(value.object);
                    const LirValue index = lowerValue(value.index);
                    if (!value.address && isStrTypeText(object.type) && isInt32RangeTypeText(index.type)) {
                        currentBlock.insts.push_back(LirStrRangeViewInst{
                            value.result, object, index, value.type, false, value.span});
                    } else {
                        currentBlock.insts.push_back(LirIndexInst{
                            value.result, object, index, value.type, value.address, value.span});
                    }
                },
                [&](const MirStoreIndexInst& value) {
                    currentBlock.insts.push_back(LirStoreIndexInst{
                        lowerValue(value.object), lowerValue(value.index), lowerValue(value.value), value.span});
                },
                [&](const MirUnaryInst& value) {
                    currentBlock.insts.push_back(LirUnaryInst{value.result, value.op, lowerValue(value.operand), value.type, value.overflow, value.span});
                },
                [&](const MirBinaryInst& value) {
                    currentBlock.insts.push_back(LirBinaryInst{value.result, value.op, lowerValue(value.left), lowerValue(value.right), value.type, value.overflow, value.span});
                }
            }, inst);
        }

        lowered.blocks.push_back(std::move(currentBlock));
    }

    for (auto& defect : defectBlocks) {
        lowered.blocks.push_back(std::move(defect));
    }

    populatePredecessors(lowered);
    return lowered;
}

std::unordered_set<std::string> collectKnownFunctions(const MirProgram& program) {
    std::unordered_set<std::string> names;
    for (const auto& module : program.modules) {
        for (const auto& decl : module.decls) {
            if (const auto* fn = std::get_if<MirFunction>(&decl)) {
                names.insert(fn->name);
            }
        }
    }
    return names;
}

} // namespace lir_detail

} // namespace claw::frontend
