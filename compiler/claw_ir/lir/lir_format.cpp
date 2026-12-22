#include "claw_ir/lir/lir_internal.h"

#include <sstream>
#include <string>
#include <variant>

namespace claw::frontend {

using namespace lir_detail;

namespace lir_detail {

std::string formatInst(const LirInst& inst, int indent) {
    const std::string pad = indentText(indent);
    return std::visit(Overloaded{
        [&](const LirObjectInst& value) {
            std::ostringstream out;
            out << pad << "alloc " << value.storage << ' ' << (value.isMutable ? "var " : "val ")
                << value.name << " : " << value.type << "\n";
            return out.str();
        },
        [&](const LirPhiInst& value) {
            std::ostringstream out;
            out << pad << value.result << " = phi " << value.type << " [";
            for (size_t i = 0; i < value.inputs.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << value.inputs[i].label << ": " << formatValue(value.inputs[i].value);
            }
            out << "]\n";
            return out.str();
        },
        [&](const LirBoundsCheckInst& value) {
            std::ostringstream out;
            out << pad << "bounds_check " << value.kind << ' ' << value.subject << '(';
            for (size_t i = 0; i < value.args.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << formatValue(value.args[i]);
            }
            out << ") fail -> " << value.failLabel << "\n";
            return out.str();
        },
        [&](const LirStoreInst& value) {
            std::ostringstream out;
            out << pad << (value.throughBorrow ? "store_through " : "store ")
                << value.target << " <- " << formatValue(value.value)
                << " : " << value.value.type << "\n";
            return out.str();
        },
        [&](const LirStoreFieldInst& value) {
            std::ostringstream out;
            out << pad << "store_field " << formatValue(value.object) << '.' << value.field << " <- "
                << formatValue(value.value) << " : " << value.value.type << safetySuffix(value.safety) << "\n";
            return out.str();
        },
        [&](const LirReturnInst& value) {
            std::ostringstream out;
            out << pad << "return " << formatValue(value.value) << " : " << value.value.type << "\n";
            return out.str();
        },
        [&](const LirDiscardInst& value) {
            std::ostringstream out;
            out << pad << "discard " << formatValue(value.value) << " : " << value.value.type << "\n";
            return out.str();
        },
        [&](const LirDropInst& value) {
            std::ostringstream out;
            out << pad << (value.conditional ? "drop? " : "drop ") << value.name
                << " : " << value.type << "\n";
            return out.str();
        },
        [&](const LirDropFlagInst& value) {
            std::ostringstream out;
            out << pad << "drop_flag " << value.name << " = "
                << (value.value ? "true" : "false") << "\n";
            return out.str();
        },
        [&](const LirBranchInst& value) {
            std::ostringstream out;
            out << pad << "branch " << formatValue(value.condition) << " -> " << value.trueLabel << ", "
                << value.falseLabel << "\n";
            return out.str();
        },
        [&](const LirGotoInst& value) {
            return pad + "goto " + value.targetLabel + "\n";
        },
        [&](const LirScanInitInst& value) {
            std::ostringstream out;
            out << pad << "scan_init " << value.itemName << ": " << value.itemType;
            if (!value.indexName.empty()) {
                out << ", " << value.indexName << ": USize";
            }
            out << " from " << formatValue(value.iterable) << " : " << value.iterable.type << "\n";
            return out.str();
        },
        [&](const LirIterNextInst& value) {
            std::ostringstream out;
            out << pad << "iter_next " << value.itemName << ": " << value.itemType;
            if (!value.indexName.empty()) {
                out << ", " << value.indexName << ": USize";
            }
            out << " over "
                << formatValue(value.iterable) << " -> " << value.bodyLabel << ", " << value.exitLabel << "\n";
            return out.str();
        },
        [&](const LirSwitchInst& value) {
            std::ostringstream out;
            out << pad << "switch " << formatValue(value.value) << " : " << value.value.type << "\n";
            for (const auto& item : value.cases) {
                if (item.tag == "_") {
                    continue;
                }
                out << pad << "case " << item.tag;
                if (!item.bindings.empty()) {
                    out << '(';
                    for (size_t i = 0; i < item.bindings.size(); ++i) {
                        if (i > 0) {
                            out << ", ";
                        }
                        out << item.bindings[i];
                    }
                    out << ')';
                }
                out << " -> " << item.targetLabel << "\n";
            }
            out << pad << "default -> " << value.defaultLabel << "\n";
            return out.str();
        },
        [&](const LirTryInst& value) {
            std::ostringstream out;
            out << pad << "try " << formatValue(value.value) << " -> " << value.okName;
            if (!value.successLabel.empty()) {
                out << ", success " << value.successLabel;
            }
            if (value.autoPropagate) {
                out << ", propagate\n";
            } else {
                out << ", else " << value.failName << " -> " << value.failLabel << "\n";
            }
            return out.str();
        },
        [&](const LirChoiceMakeInst& value) {
            std::ostringstream out;
            out << pad << value.result << " = " << value.variantName << '(';
            for (size_t i = 0; i < value.payloads.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << formatValue(value.payloads[i]);
            }
            out << ") : " << value.type << "\n";
            return out.str();
        },
        [&](const LirBreakInst& value) {
            return pad + "break -> " + value.targetLabel + "\n";
        },
        [&](const LirContinueInst& value) {
            return pad + "continue -> " + value.targetLabel + "\n";
        },
        [&](const LirCallInst& value) {
            std::ostringstream out;
            if (value.result.has_value()) {
                out << pad << *value.result << " = ";
            } else {
                out << pad;
            }
            out << "call." << callKindName(value.kind) << ' ' << value.callee
                << formatBracketParams(value.typeArgs) << '(';
            for (size_t i = 0; i < value.args.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << formatValue(value.args[i]);
            }
            out << ") : " << value.type;
            if (!value.hook.empty()) {
                out << " hook " << value.hook;
            }
            out << externalInfoSuffix(value.externalInfo) << safetySuffix(value.safety)
                << calleeSymbolSuffix(value.callee, value.calleeSymbol);
            if (!value.contractName.empty()) {
                out << " [contract=" << value.contractName << "]";
            }
            out << "\n";
            return out.str();
        },
        [&](const LirFieldInst& value) {
            std::ostringstream out;
            out << pad << value.result << (value.address ? " = field_addr " : " = field ")
                << formatValue(value.object) << '.' << value.field
                << " : " << value.type << safetySuffix(value.safety) << "\n";
            return out.str();
        },
        [&](const LirIndexInst& value) {
            std::ostringstream out;
            out << pad << value.result << (value.address ? " = index_addr " : " = index ")
                << formatValue(value.object) << "[" << formatValue(value.index)
                << "] : " << value.type << "\n";
            return out.str();
        },
        [&](const LirStrRangeViewInst& value) {
            std::ostringstream out;
            out << pad << value.result << " = str_range_view " << formatValue(value.receiver) << '['
                << formatValue(value.range) << "] : " << value.type
                << (value.safeResult ? " safe" : " defect-on-invalid") << "\n";
            return out.str();
        },
        [&](const LirStoreIndexInst& value) {
            std::ostringstream out;
            out << pad << "store_index " << formatValue(value.object) << "[" << formatValue(value.index) << "] <- "
                << formatValue(value.value) << " : " << value.value.type << " [bounds-check]\n";
            return out.str();
        },
        [&](const LirUnaryInst& value) {
            std::ostringstream out;
            out << pad << value.result << " = " << (value.op == "-" ? "neg" : value.op) << ' '
                << formatValue(value.operand) << " : " << value.type
                << (value.overflow == OverflowCheck::Panic ? " [overflow-check]" : "") << "\n";
            return out.str();
        },
        [&](const LirBinaryInst& value) {
            std::ostringstream out;
            out << pad << value.result << " = " << value.op << ' ' << formatValue(value.left) << ", "
                << formatValue(value.right) << " : " << value.type
                << (value.overflow == OverflowCheck::Panic ? " [overflow-check]" : "") << "\n";
            return out.str();
        },
        [&](const LirDefectInst& value) {
            std::ostringstream out;
            out << pad << "defect " << value.kind;
            if (!value.detail.empty()) {
                out << ' ' << '"' << value.detail << '"';
            }
            out << "\n";
            return out.str();
        }
    }, inst);
}

} // namespace lir_detail

namespace lir_detail {

std::string formatDecl(const LirDecl& decl) {
    return std::visit(Overloaded{
        [&](const LirFunction& fn) {
            std::ostringstream out;
            out << "lir.fn " << fn.name << formatBracketParams(fn.typeParams) << '(';
            for (size_t i = 0; i < fn.params.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << formatParam(fn.params[i]);
            }
            out << ") -> " << fn.returnType << formatBounds(fn.bounds)
                << " [" << describeAbiPassKind(fn.returnPassKind) << "]"
                << formatSymbolLinkInfo(fn.linkage);
            if (!fn.contractName.empty()) {
                out << " [contract=" << fn.contractName << "]";
            }
            out << "\n";
            for (const auto& block : fn.blocks) {
                out << "  block " << block.label;
                if (block.rawRegion.has_value()) {
                    out << " [raw: " << *block.rawRegion << "]";
                }
                if (!block.predecessors.empty()) {
                    out << " [preds: ";
                    for (size_t i = 0; i < block.predecessors.size(); ++i) {
                        if (i > 0) {
                            out << ", ";
                        }
                        out << block.predecessors[i];
                    }
                    out << ']';
                }
                out << ":\n";
                for (const auto& inst : block.insts) {
                    out << formatInst(inst, 2);
                }
            }
            return out.str();
        },
        [&](const LirShape& shape) {
            std::ostringstream out;
            out << "lir." << (shape.isViewShape ? "view_shape " : "shape ")
                << shape.name;
            if (shape.isViewShape && !shape.scopeParamName.empty()) {
                out << "[" << shape.scopeParamName << "]";
            }
            out << formatTypeParams(shape.typeParams)
                << formatSymbolLinkInfo(shape.linkage) << "\n";
            if (shape.layout.has_value()) {
                out << "  " << formatLayoutInfo(*shape.layout) << "\n";
            }
            for (const auto& field : shape.fields) {
                out << "  field " << field.name << ": " << field.type;
                if (shape.layout.has_value() && !shape.layout->isTemplate) {
                    if (const auto* layoutField = findLayoutField(*shape.layout, field.name)) {
                        out << " @offset=" << layoutField->offsetBytes
                            << " size=" << layoutField->sizeBytes
                            << " align=" << layoutField->alignBytes;
                    }
                }
                out << "\n";
            }
            out << formatContractFacts(shape.derivedContracts, shape.sendFact,
                                       shape.syncFact);
            return out.str();
        },
        [&](const LirChoice& choice) {
            std::ostringstream out;
            out << "lir.choice " << choice.name << formatTypeParams(choice.typeParams)
                << formatSymbolLinkInfo(choice.linkage) << "\n";
            if (choice.layout.has_value()) {
                out << "  " << formatLayoutInfo(*choice.layout) << "\n";
            }
            for (const auto& item : choice.cases) {
                out << "  case " << item.name;
                if (!item.payloadTypes.empty()) {
                    out << '(';
                    for (size_t i = 0; i < item.payloadTypes.size(); ++i) {
                        if (i > 0) {
                            out << ", ";
                        }
                        out << item.payloadTypes[i];
                    }
                    out << ')';
                }
                if (choice.layout.has_value() && !choice.layout->isTemplate) {
                    if (const auto* variant = findLayoutVariant(*choice.layout, item.name)) {
                        out << " @payload_offset=" << variant->payloadOffsetBytes
                            << " size=" << variant->payloadSizeBytes
                            << " align=" << variant->payloadAlignBytes;
                    }
                }
                out << "\n";
            }
            out << formatContractFacts(choice.derivedContracts, choice.sendFact,
                                       choice.syncFact);
            return out.str();
        },
        [&](const LirStatic& stat) {
            std::ostringstream out;
            out << "lir.static " << stat.name << ": " << stat.type << " = " << stat.value << "\n";
            return out.str();
        }
    }, decl);
}

} // namespace lir_detail

std::string formatLirModule(const LirModule& module) {
    std::ostringstream out;
    out << "lir.module " << (module.name.empty() ? std::string("<unknown>") : module.name) << "\n";
    for (const auto& decl : module.decls) {
        out << formatDecl(decl);
    }
    return out.str();
}

std::string formatLirProgram(const LirProgram& program) {
    std::ostringstream out;
    out << "lir.program entry " << (program.entryModule.empty() ? std::string("<unknown>") : program.entryModule)
        << " symbol " << (program.entrySymbol.empty() ? std::string("<unknown>::main") : program.entrySymbol) << "\n";
    for (size_t i = 0; i < program.modules.size(); ++i) {
        if (i > 0) {
            out << "\n";
        }
        out << formatLirModule(program.modules[i]);
    }
    return out.str();
}

} // namespace claw::frontend
