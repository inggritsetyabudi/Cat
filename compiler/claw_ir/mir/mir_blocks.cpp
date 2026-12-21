#include "claw_ir/mir/mir_internal.h"

namespace claw::frontend {

using namespace mir_detail;

namespace mir_detail {

size_t lowerBlock(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const BlockStmt* block,
    const std::string& label,
    FunctionLoweringContext& context,
    const std::string& fallthroughLabel,
    const MirEmitter& emitter) {
    const size_t entryBlockIndex = context.addBlock(label);
    const SpanGuard spanGuard(context, block ? block->span : SourceSpan{});
    std::optional<size_t> currentBlockIndex = entryBlockIndex;

    if (!block) {
        if (!fallthroughLabel.empty()) {
            appendInst(context, entryBlockIndex, MirGotoInst{fallthroughLabel});
        }
        return entryBlockIndex;
    }

    for (const auto& stmt : block->statements) {
        if (!currentBlockIndex.has_value()) {
            return entryBlockIndex;
        }
        currentBlockIndex = lowerStmt(
            sema,
            ownership,
            stmt.get(),
            context,
            *currentBlockIndex,
            emitter);
    }

    if (currentBlockIndex.has_value()) {
        appendDropInsts(context, *currentBlockIndex, dropsAtBlockEnd(ownership, block));
        if (!fallthroughLabel.empty()) {
            appendInst(context, *currentBlockIndex, MirGotoInst{fallthroughLabel});
        }
    }

    return entryBlockIndex;
}

bool lowerValueBlock(
    const SemanticAnalyzer& sema,
    const OwnershipResult* ownership,
    const BlockStmt* block,
    const std::string& label,
    const std::string& fallthroughLabel,
    const std::string& resultName,
    bool storeResult,
    FunctionLoweringContext& context,
    const MirEmitter& emitter) {
    std::optional<size_t> currentBlockIndex = context.addBlock(label);
    const SpanGuard spanGuard(context, block ? block->span : SourceSpan{});
    if (block) {
        for (size_t i = 0; i < block->statements.size() && currentBlockIndex.has_value(); ++i) {
            const Stmt* stmt = block->statements[i].get();
            if (i + 1 == block->statements.size()) {
                if (const auto* tail = dynamic_cast<const ExprStmt*>(stmt); tail && tail->expr) {
                    const MirValue value = lowerExpr(sema, tail->expr.get(), context, *currentBlockIndex);
                    const std::string tailType = exprType(sema, tail->expr.get());
                    if (storeResult && tailType != "Never" && !value.isUnit && !value.terminates) {
                        appendInst(context, *currentBlockIndex, MirStoreInst{resultName, value});
                    }
                    if (tailType == "Never" || value.terminates) {
                        currentBlockIndex.reset();
                    }
                    break;
                }
            }
            currentBlockIndex = lowerStmt(sema, ownership, stmt, context, *currentBlockIndex, emitter);
        }
    }

    if (currentBlockIndex.has_value()) {
        appendDropInsts(context, *currentBlockIndex, dropsAtBlockEnd(ownership, block));
        if (!fallthroughLabel.empty()) {
            appendInst(context, *currentBlockIndex, MirGotoInst{fallthroughLabel});
        }
        return true;
    }
    return false;
}

} // namespace mir_detail

} // namespace claw::frontend
