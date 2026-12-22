#include "claw_ir/mir/validation/mir_validation.h"

#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

namespace claw::frontend::mir_analysis {

namespace {

MirFinding makeFinding(
    MirFindingSeverity severity,
    std::string code,
    const std::string& moduleName,
    const MirFunction& fn,
    const MirBlock* block,
    IrSpan span,
    std::string message) {
    MirFinding finding;
    finding.severity = severity;
    finding.code = std::move(code);
    finding.moduleName = moduleName;
    finding.functionName = fn.name;
    finding.blockLabel = block ? block->label : std::string{};
    finding.span = span;
    finding.message = std::move(message);
    return finding;
}

IrSpan instSpan(const MirInst& inst) {
    return std::visit([](const auto& value) { return value.span; }, inst);
}

// Result temporaries (%tN and named results) defined by an
// instruction; empty when it defines none.
std::string instResultName(const MirInst& inst) {
    if (const auto* call = std::get_if<MirCallInst>(&inst)) {
        return call->result.value_or("");
    }
    if (const auto* field = std::get_if<MirFieldInst>(&inst)) {
        return field->result;
    }
    if (const auto* index = std::get_if<MirIndexInst>(&inst)) {
        return index->result;
    }
    if (const auto* unary = std::get_if<MirUnaryInst>(&inst)) {
        return unary->result;
    }
    if (const auto* binary = std::get_if<MirBinaryInst>(&inst)) {
        return binary->result;
    }
    if (const auto* choice = std::get_if<MirChoiceMakeInst>(&inst)) {
        return choice->result;
    }
    return {};
}

} // namespace

std::vector<MirFinding> validateMirFunction(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg) {
    std::vector<MirFinding> findings;
    const auto definite = MirFindingSeverity::Definite;
    const auto note = MirFindingSeverity::Note;

    if (fn.blocks.empty()) {
        findings.push_back(makeFinding(
            definite, "empty-function", moduleName, fn, nullptr,
            IrSpan{fn.spanLine, fn.spanColumn},
            "function has no MIR blocks"));
        return findings;
    }

    std::unordered_set<std::string> seenLabels;
    for (const MirBlock& block : fn.blocks) {
        if (!seenLabels.insert(block.label).second) {
            findings.push_back(makeFinding(
                definite, "duplicate-block-label", moduleName, fn, &block,
                block.span,
                "block label '" + block.label + "' is defined more than once"));
        }
    }

    for (const MirEdge& edge : cfg.edges) {
        if (edge.to.has_value()) {
            continue;
        }
        const MirBlock& from = fn.blocks[edge.from];
        const IrSpan span = edge.instIndex < from.insts.size()
            ? instSpan(from.insts[edge.instIndex])
            : from.span;
        if (edge.targetLabel.empty()) {
            findings.push_back(makeFinding(
                definite, "unresolved-control-target", moduleName, fn, &from,
                span, "control instruction has no resolved target block"));
        } else {
            findings.push_back(makeFinding(
                definite, "missing-jump-target", moduleName, fn, &from, span,
                "jump target '" + edge.targetLabel + "' has no block"));
        }
    }

    std::unordered_map<std::string, std::string> tempDefinedIn;
    for (size_t b = 0; b < fn.blocks.size(); ++b) {
        const MirBlock& block = fn.blocks[b];
        bool terminated = false;
        bool hasTerminator = false;
        for (const MirInst& inst : block.insts) {
            if (terminated) {
                findings.push_back(makeFinding(
                    definite, "inst-after-terminator", moduleName, fn, &block,
                    instSpan(inst),
                    "instruction emitted after the block terminator"));
                break;
            }
            if (const auto* pick = std::get_if<MirPickInst>(&inst);
                pick && pick->cases.empty()) {
                findings.push_back(makeFinding(
                    definite, "empty-pick", moduleName, fn, &block,
                    instSpan(inst), "pick has no cases"));
            }
            if (const auto* tryInst = std::get_if<MirTryInst>(&inst);
                tryInst && tryInst->failLabel.empty() && !tryInst->autoPropagate) {
                findings.push_back(makeFinding(
                    definite, "try-without-fail-target", moduleName, fn, &block,
                    instSpan(inst),
                    "try neither propagates nor names a failure block"));
            }
            const std::string result = instResultName(inst);
            if (!result.empty() && result.front() == '%') {
                const auto [it, inserted] =
                    tempDefinedIn.emplace(result, block.label);
                if (!inserted) {
                    findings.push_back(makeFinding(
                        note, "duplicate-temp-definition", moduleName, fn,
                        &block, instSpan(inst),
                        "temporary '" + result + "' also defined in block '" +
                            it->second + "'"));
                }
            }
            if (mirInstTerminatesBlock(inst)) {
                terminated = true;
                hasTerminator = true;
            }
        }
        if (!hasTerminator && b + 1 == fn.blocks.size()) {
            findings.push_back(makeFinding(
                note, "missing-terminator", moduleName, fn, &block, block.span,
                "last block ends without a terminator"));
        } else if (!hasTerminator) {
            findings.push_back(makeFinding(
                note, "missing-terminator", moduleName, fn, &block, block.span,
                "block ends without a terminator and falls through"));
        }
        if (!cfg.reachable[b]) {
            findings.push_back(makeFinding(
                note, "unreachable-block", moduleName, fn, &block, block.span,
                "block is not reachable from the entry block"));
        }
    }
    return findings;
}


namespace {

// First "<...>" placeholder token in `text`, or empty. A token is
// '<', one or more word characters, then '>': the shape every
// lowering placeholder takes ("<unknown>", "<unknown_init>").
// Quoted text is a string literal, whose content is user data and
// may legitimately spell a placeholder.
std::string placeholderToken(const std::string& text) {
    if (!text.empty() && text.front() == '"') {
        return {};
    }
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '<') {
            continue;
        }
        size_t j = i + 1;
        while (j < text.size() &&
               ((text[j] >= 'a' && text[j] <= 'z') ||
                (text[j] >= 'A' && text[j] <= 'Z') ||
                (text[j] >= '0' && text[j] <= '9') || text[j] == '_')) {
            ++j;
        }
        if (j > i + 1 && j < text.size() && text[j] == '>') {
            return text.substr(i, j - i + 1);
        }
    }
    return {};
}

struct PlaceholderScan {
    std::string moduleName;
    std::vector<MirFinding> findings;
    std::unordered_set<std::string> seen;

    void check(
        const std::string& field,
        const std::string& text,
        const std::string& ownerName,
        const std::string& blockLabel,
        IrSpan span) {
        const std::string token = placeholderToken(text);
        if (token.empty()) {
            return;
        }
        const std::string key = ownerName + "|" + blockLabel + "|" +
            std::to_string(span.line) + ":" +
            std::to_string(span.column) + "|" + token;
        if (!seen.insert(key).second) {
            return;
        }
        MirFinding finding;
        finding.severity = MirFindingSeverity::Note;
        finding.code = "placeholder-value";
        finding.moduleName = moduleName;
        finding.functionName = ownerName;
        finding.blockLabel = blockLabel;
        finding.span = span;
        finding.message = "placeholder '" + token + "' in " + field +
            "; MIR lowering left an unresolved value here";
        findings.push_back(std::move(finding));
    }

    void checkValue(
        const MirValue& value,
        const std::string& ownerName,
        const std::string& blockLabel,
        IrSpan span) {
        check("value", value.text, ownerName, blockLabel, span);
        check("value type", value.type, ownerName, blockLabel, span);
        for (const MirTemporaryDrop& owner : value.borrowedOwners) {
            check("temporary owner", owner.name, ownerName, blockLabel, span);
            check("temporary owner type", owner.type, ownerName, blockLabel, span);
        }
    }

    void checkInst(
        const MirInst& inst,
        const std::string& ownerName,
        const std::string& blockLabel) {
        const IrSpan span = instSpan(inst);
        const auto field = [&](const char* name, const std::string& text) {
            check(name, text, ownerName, blockLabel, span);
        };
        const auto value = [&](const MirValue& v) {
            checkValue(v, ownerName, blockLabel, span);
        };
        if (const auto* i = std::get_if<MirBindingInst>(&inst)) {
            field("binding name", i->name);
            field("binding type", i->type);
            if (i->init) value(*i->init);
        } else if (const auto* i = std::get_if<MirStoreInst>(&inst)) {
            field("store target", i->target);
            value(i->value);
        } else if (const auto* i = std::get_if<MirStoreFieldInst>(&inst)) {
            value(i->object);
            field("field name", i->field);
            value(i->value);
        } else if (const auto* i = std::get_if<MirReturnInst>(&inst)) {
            value(i->value);
        } else if (const auto* i = std::get_if<MirDiscardInst>(&inst)) {
            value(i->value);
        } else if (const auto* i = std::get_if<MirDropInst>(&inst)) {
            field("drop name", i->name);
            field("drop type", i->type);
        } else if (const auto* i = std::get_if<MirDropFlagInst>(&inst)) {
            field("drop flag name", i->name);
        } else if (const auto* i = std::get_if<MirBranchInst>(&inst)) {
            value(i->condition);
            field("branch target", i->trueLabel);
            field("branch target", i->falseLabel);
        } else if (const auto* i = std::get_if<MirGotoInst>(&inst)) {
            field("jump target", i->targetLabel);
        } else if (const auto* i = std::get_if<MirScanInst>(&inst)) {
            field("scan item type", i->itemType);
            value(i->iterable);
            field("scan target", i->bodyLabel);
            field("scan target", i->exitLabel);
        } else if (const auto* i = std::get_if<MirScanInitInst>(&inst)) {
            field("scan item type", i->itemType);
            value(i->iterable);
        } else if (const auto* i = std::get_if<MirPickInst>(&inst)) {
            value(i->value);
            for (const MirPickCase& pickCase : i->cases) {
                field("pick case", pickCase.tag);
                field("pick target", pickCase.targetLabel);
                for (const std::string& binding : pickCase.bindings) {
                    field("pick binding", binding);
                }
            }
        } else if (const auto* i = std::get_if<MirTryInst>(&inst)) {
            value(i->value);
            field("try target", i->failLabel);
        } else if (const auto* i = std::get_if<MirChoiceMakeInst>(&inst)) {
            field("choice type", i->type);
            field("choice variant", i->variantName);
            for (const MirValue& payload : i->payloads) value(payload);
        } else if (const auto* i = std::get_if<MirStopInst>(&inst)) {
            field("stop target", i->targetLabel);
        } else if (const auto* i = std::get_if<MirSkipInst>(&inst)) {
            field("skip target", i->targetLabel);
        } else if (const auto* i = std::get_if<MirCallInst>(&inst)) {
            field("callee", i->callee);
            field("call type", i->type);
            if (i->builtinTag) field("builtin tag", *i->builtinTag);
            field("callee symbol", i->calleeSymbol);
            field("contract name", i->contractName);
            for (const std::string& arg : i->typeArgs) {
                field("type argument", arg);
            }
            if (i->externalInfo) {
                field("external linkage", i->externalInfo->linkageName);
            }
            if (i->builtinReceiver) value(*i->builtinReceiver);
            for (const MirValue& arg : i->args) value(arg);
        } else if (const auto* i = std::get_if<MirFieldInst>(&inst)) {
            value(i->object);
            field("field name", i->field);
            field("field type", i->type);
        } else if (const auto* i = std::get_if<MirIndexInst>(&inst)) {
            value(i->object);
            value(i->index);
            field("index type", i->type);
        } else if (const auto* i = std::get_if<MirStoreIndexInst>(&inst)) {
            value(i->object);
            value(i->index);
            value(i->value);
        } else if (const auto* i = std::get_if<MirUnaryInst>(&inst)) {
            field("unary operator", i->op);
            value(i->operand);
            field("unary type", i->type);
        } else if (const auto* i = std::get_if<MirBinaryInst>(&inst)) {
            field("binary operator", i->op);
            value(i->left);
            value(i->right);
            field("binary type", i->type);
        }
    }
};

} // namespace

std::vector<MirFinding> validateMirModulePlaceholders(
    const MirModule& module) {
    PlaceholderScan scan;
    scan.moduleName = module.name;
    scan.check("module name", module.name, module.name, {}, IrSpan{});
    for (const MirDecl& decl : module.decls) {
        if (const auto* fn = std::get_if<MirFunction>(&decl)) {
            const IrSpan span{fn->spanLine, fn->spanColumn};
            scan.check("function name", fn->name, fn->name, {}, span);
            scan.check("return type", fn->returnType, fn->name, {}, span);
            scan.check("function symbol", fn->linkage.symbol, fn->name, {}, span);
            for (const MirParam& param : fn->params) {
                scan.check("parameter type", param.type, fn->name, {}, span);
            }
            for (const MirBlock& block : fn->blocks) {
                scan.check("block label", block.label, fn->name, block.label, block.span);
                for (const MirInst& inst : block.insts) {
                    scan.checkInst(inst, fn->name, block.label);
                }
            }
        } else if (const auto* shape = std::get_if<MirShape>(&decl)) {
            scan.check("shape name", shape->name, shape->name, {}, IrSpan{});
            for (const MirShapeField& field : shape->fields) {
                scan.check("field type", field.type, shape->name, {}, IrSpan{});
            }
        } else if (const auto* choice = std::get_if<MirChoice>(&decl)) {
            scan.check("choice name", choice->name, choice->name, {}, IrSpan{});
            for (const MirChoiceCase& choiceCase : choice->cases) {
                for (const std::string& payload : choiceCase.payloadTypes) {
                    scan.check("payload type", payload, choice->name, {}, IrSpan{});
                }
            }
        } else if (const auto* stat = std::get_if<MirStatic>(&decl)) {
            scan.check("static name", stat->name, stat->name, {}, IrSpan{});
            scan.check("static type", stat->type, stat->name, {}, IrSpan{});
            scan.check("static initializer", stat->value, stat->name, {}, IrSpan{});
        }
    }
    return std::move(scan.findings);
}

} // namespace claw::frontend::mir_analysis
