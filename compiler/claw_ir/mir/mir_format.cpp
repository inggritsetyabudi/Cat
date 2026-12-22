#include "claw_ir/mir/mir.h"

#include <sstream>
#include <string>
#include <variant>

namespace claw::frontend {
namespace {

template <typename... Ts>
struct Overloaded : Ts... {
    using Ts::operator()...;
};
template <typename... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

std::string indentText(int indent) {
    return std::string(static_cast<size_t>(indent) * 2, ' ');
}
// Show the resolved identity when the source spelling alone does not
// determine it: qualified module/method calls and import aliases. A
// bare local call already spells its own tail name.
std::string calleeSymbolSuffix(const std::string& callee, const std::string& symbol) {
    if (symbol.empty()) {
        return {};
    }
    const size_t scope = symbol.rfind("::");
    const std::string tail = scope == std::string::npos ? symbol : symbol.substr(scope + 2);
    const bool moduleQualified = !callee.empty() && callee.front() >= 'a' &&
        callee.front() <= 'z' && callee.find('.') != std::string::npos;
    if (!moduleQualified && tail == callee) {
        return {};
    }
    return " [symbol=" + symbol + "]";
}
std::string externalCallSuffix(const std::optional<MirExternalCallInfo>& info) {
    if (!info.has_value()) {
        return {};
    }

    std::ostringstream out;
    out << " [extern abi=" << (info->abi.empty() ? std::string("unknown") : info->abi)
        << " dep=" << (info->dependencyRoot.empty() ? std::string("<external>") : info->dependencyRoot)
        << " symbol=" << (info->linkageName.empty() ? std::string("<callee>") : info->linkageName)
        << (info->rawOnly ? " raw" : " safe");
    if (info->opaqueResult) {
        out << " opaque-result";
    }
    out << ']';
    return out.str();
}
std::string formatSymbolLinkInfo(const SymbolLinkInfo& info) {
    std::ostringstream out;
    out << " [abi=" << (info.abi.empty() ? std::string("unknown") : info.abi)
        << " link=" << describeLinkageKind(info.linkage)
        << " symbol=" << (info.symbol.empty() ? std::string("<unknown>") : info.symbol)
        << " ffi=" << (info.ffiStable ? "true" : "false") << ']';
    return out.str();
}

std::string formatLayoutInfo(const TypeLayoutInfo& layout) {
    std::ostringstream out;
    out << "layout repr=" << layout.repr
        << " kind=" << describeTypeLayoutKind(layout.kind)
        << " size=" << layout.sizeBytes
        << " align=" << layout.alignBytes
        << " pass=" << describeAbiPassKind(layout.passKind)
        << " ffi=" << (layout.ffiStable ? "true" : "false");
    if (layout.kind == TypeLayoutKind::Tagged && !layout.isTemplate) {
        out << " tag=" << layout.tagSizeBytes
            << " payload_offset=" << layout.payloadOffsetBytes
            << " payload_size=" << layout.payloadSizeBytes;
    }
    if (layout.isTemplate) {
        out << " unresolved=true";
    }
    return out.str();
}

std::string formatParam(const MirParam& param) {
    return param.name + ": " + param.type + " [" + describeAbiPassKind(param.passKind) + "]";
}

std::string formatBracketParams(const std::vector<std::string>& params) {
    if (params.empty()) {
        return {};
    }
    std::ostringstream out;
    out << "[";
    for (size_t i = 0; i < params.size(); ++i) {
        if (i > 0) {
            out << ", ";
        }
        out << params[i];
    }
    out << "]";
    return out.str();
}

std::string formatBounds(const std::vector<BoundInfo>& bounds) {
    if (bounds.empty()) {
        return {};
    }
    std::ostringstream out;
    out << " with ";
    for (size_t i = 0; i < bounds.size(); ++i) {
        if (i > 0) {
            out << ", ";
        }
        out << bounds[i].param << ": " << bounds[i].contract;
        if (!bounds[i].contractArgs.empty()) {
            out << "[";
            for (size_t j = 0; j < bounds[i].contractArgs.size(); ++j) {
                if (j > 0) {
                    out << ", ";
                }
                out << bounds[i].contractArgs[j].describe();
            }
            out << "]";
        }
    }
    return out.str();
}

std::string formatContractFacts(const std::vector<std::string>& derived,
                                const std::string& sendFact,
                                const std::string& syncFact) {
    if (derived.empty() && sendFact.empty() && syncFact.empty()) {
        return {};
    }
    std::ostringstream out;
    out << "  facts";
    if (!derived.empty()) {
        out << " derive=[";
        for (size_t i = 0; i < derived.size(); ++i) {
            if (i > 0) {
                out << ", ";
            }
            out << derived[i];
        }
        out << "]";
    }
    if (!sendFact.empty()) {
        out << " send=" << sendFact;
    }
    if (!syncFact.empty()) {
        out << " sync=" << syncFact;
    }
    out << "\n";
    return out.str();
}

std::string formatTypeParams(const std::vector<std::string>& params) {
    if (params.empty()) {
        return {};
    }

    std::ostringstream out;
    out << " of ";
    for (size_t i = 0; i < params.size(); ++i) {
        if (i > 0) {
            out << ", ";
        }
        out << params[i];
    }
    return out.str();
}

const LayoutFieldInfo* findLayoutField(const TypeLayoutInfo& layout, std::string_view fieldName) {
    for (const auto& field : layout.fields) {
        if (field.name == fieldName) {
            return &field;
        }
    }
    return nullptr;
}

const LayoutVariantInfo* findLayoutVariant(const TypeLayoutInfo& layout, std::string_view variantName) {
    for (const auto& variant : layout.variants) {
        if (variant.name == variantName) {
            return &variant;
        }
    }
    return nullptr;
}
std::string formatValue(const MirValue& value) {
    return value.text;
}

std::string formatInst(const MirInst& inst, int indent) {
    const std::string pad = indentText(indent);
    return std::visit(Overloaded{
        [&](const MirBindingInst& value) {
            std::ostringstream out;
            out << pad << (value.isMutable ? "var " : "val ") << value.name << ": " << value.type;
            if (value.init.has_value()) {
                out << " = " << formatValue(*value.init);
            }
            out << "\n";
            return out.str();
        },
        [&](const MirStoreInst& value) {
            std::ostringstream out;
            out << pad << (value.throughBorrow ? "store_through " : "store ")
                << value.target << " <- " << formatValue(value.value)
                << " : " << value.value.type << "\n";
            return out.str();
        },
        [&](const MirStoreFieldInst& value) {
            std::ostringstream out;
            out << pad << "store_field " << formatValue(value.object) << "." << value.field << " <- "
                << formatValue(value.value) << " : " << value.value.type << "\n";
            return out.str();
        },
        [&](const MirIndexInst& value) {
            std::ostringstream out;
            out << pad << value.result << (value.address ? " = index_addr " : " = index ")
                << formatValue(value.object) << "[" << formatValue(value.index)
                << "] : " << value.type << "\n";
            return out.str();
        },
        [&](const MirStoreIndexInst& value) {
            std::ostringstream out;
            out << pad << "store_index " << formatValue(value.object) << "[" << formatValue(value.index) << "] <- "
                << formatValue(value.value) << " : " << value.value.type << "\n";
            return out.str();
        },
        [&](const MirReturnInst& value) {
            std::ostringstream out;
            out << pad << "return " << formatValue(value.value) << " : " << value.value.type << "\n";
            return out.str();
        },
        [&](const MirDiscardInst& value) {
            std::ostringstream out;
            out << pad << "discard " << formatValue(value.value) << " : " << value.value.type << "\n";
            return out.str();
        },
        [&](const MirDropInst& value) {
            std::ostringstream out;
            out << pad << (value.conditional ? "drop? " : "drop ") << value.name
                << " : " << value.type << "\n";
            return out.str();
        },
        [&](const MirDropFlagInst& value) {
            std::ostringstream out;
            out << pad << "drop_flag " << value.name << " = "
                << (value.value ? "true" : "false") << "\n";
            return out.str();
        },
        [&](const MirBranchInst& value) {
            std::ostringstream out;
            out << pad << "branch " << formatValue(value.condition) << " -> " << value.trueLabel << ", "
                << value.falseLabel << "\n";
            return out.str();
        },
        [&](const MirGotoInst& value) {
            return pad + "goto " + value.targetLabel + "\n";
        },
        [&](const MirScanInitInst& value) {
            std::ostringstream out;
            out << pad << "scan_init " << value.itemName << ": " << value.itemType;
            if (!value.indexName.empty()) {
                out << ", " << value.indexName << ": USize";
            }
            out << " from " << formatValue(value.iterable) << " : " << value.iterable.type << "\n";
            return out.str();
        },
        [&](const MirScanInst& value) {
            std::ostringstream out;
            out << pad << "scan " << value.itemName << ": " << value.itemType;
            if (!value.indexName.empty()) {
                out << ", " << value.indexName << ": USize";
            }
            out << " over "
                << formatValue(value.iterable) << " -> " << value.bodyLabel << ", " << value.exitLabel << "\n";
            return out.str();
        },
        [&](const MirPickInst& value) {
            std::ostringstream out;
            out << pad << "pick " << formatValue(value.value) << " : " << value.value.type << "\n";
            for (const auto& item : value.cases) {
                out << pad << "case " << item.tag;
                if (!item.bindings.empty()) {
                    out << "(";
                    for (size_t i = 0; i < item.bindings.size(); ++i) {
                        if (i > 0) {
                            out << ", ";
                        }
                        out << item.bindings[i];
                    }
                    out << ")";
                }
                out << " -> " << item.targetLabel << "\n";
            }
            return out.str();
        },
        [&](const MirTryInst& value) {
            std::ostringstream out;
            out << pad << "try " << formatValue(value.value) << " -> " << value.okName;
            if (value.autoPropagate) {
                out << " propagate\n";
            } else {
                out << ", else " << value.failName << " -> " << value.failLabel << "\n";
            }
            return out.str();
        },
        [&](const MirChoiceMakeInst& value) {
            std::ostringstream out;
            out << pad << value.result << " = " << value.variantName << "(";
            for (size_t i = 0; i < value.payloads.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << formatValue(value.payloads[i]);
            }
            out << ") : " << value.type << "\n";
            return out.str();
        },
        [&](const MirStopInst& value) {
            if (value.targetLabel.empty()) {
                return pad + "stop\n";
            }
            return pad + "stop -> " + value.targetLabel + "\n";
        },
        [&](const MirSkipInst& value) {
            if (value.targetLabel.empty()) {
                return pad + "skip\n";
            }
            return pad + "skip -> " + value.targetLabel + "\n";
        },
        [&](const MirCallInst& value) {
            std::ostringstream out;
            if (value.result.has_value()) {
                out << pad << *value.result << " = ";
            } else {
                out << pad;
            }
            out << "call " << value.callee
                << formatBracketParams(value.typeArgs) << "(";
            for (size_t i = 0; i < value.args.size(); ++i) {
                if (i > 0) {
                    out << ", ";
                }
                out << formatValue(value.args[i]);
            }
            out << ") : " << value.type << externalCallSuffix(value.externalInfo)
                << calleeSymbolSuffix(value.callee, value.calleeSymbol);
            if (value.builtinTag.has_value()) {
                out << " [builtin=" << *value.builtinTag << "]";
            }
            if (!value.contractName.empty()) {
                out << " [contract=" << value.contractName << "]";
            }
            out << "\n";
            return out.str();
        },
        [&](const MirFieldInst& value) {
            std::ostringstream out;
            out << pad << value.result << (value.address ? " = field_addr " : " = field ")
                << formatValue(value.object) << "." << value.field
                << " : " << value.type << "\n";
            return out.str();
        },
        [&](const MirUnaryInst& value) {
            std::ostringstream out;
            out << pad << value.result << " = " << (value.op == "-" ? "neg" : value.op) << ' '
                << formatValue(value.operand) << " : " << value.type
                << (value.overflow == OverflowCheck::Panic ? " [overflow-check]" : "") << "\n";
            return out.str();
        },
        [&](const MirBinaryInst& value) {
            std::ostringstream out;
            out << pad << value.result << " = " << value.op << " " << formatValue(value.left) << ", "
                << formatValue(value.right) << " : " << value.type
                << (value.overflow == OverflowCheck::Panic ? " [overflow-check]" : "") << "\n";
            return out.str();
        }
    }, inst);
}

std::string formatDecl(const MirDecl& decl) {
    return std::visit(Overloaded{
        [&](const MirFunction& fn) {
            std::ostringstream out;
            out << "mir.fn " << fn.name << formatBracketParams(fn.typeParams) << "(";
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
                out << ":\n";
                for (const auto& inst : block.insts) {
                    out << formatInst(inst, 2);
                }
            }
            return out.str();
        },
        [&](const MirShape& shape) {
            std::ostringstream out;
            out << "mir." << (shape.isViewShape ? "view_shape " : "shape ")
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
        [&](const MirChoice& choice) {
            std::ostringstream out;
            out << "mir.choice " << choice.name << formatTypeParams(choice.typeParams)
                << formatSymbolLinkInfo(choice.linkage) << "\n";
            if (choice.layout.has_value()) {
                out << "  " << formatLayoutInfo(*choice.layout) << "\n";
            }
            for (const auto& item : choice.cases) {
                out << "  case " << item.name;
                if (!item.payloadTypes.empty()) {
                    out << "(";
                    for (size_t i = 0; i < item.payloadTypes.size(); ++i) {
                        if (i > 0) {
                            out << ", ";
                        }
                        out << item.payloadTypes[i];
                    }
                    out << ")";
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
        [&](const MirStatic& stat) {
            std::ostringstream out;
            out << "mir.static " << stat.name << ": " << stat.type << " = " << stat.value << "\n";
            return out.str();
        }
    }, decl);
}

} // namespace

std::string formatMirModule(const MirModule& module) {
    std::ostringstream out;
    out << "mir.module " << (module.name.empty() ? std::string("<unknown>") : module.name) << "\n";
    for (const auto& decl : module.decls) {
        out << formatDecl(decl);
    }
    return out.str();
}

std::string formatMirProgram(const MirProgram& program) {
    std::ostringstream out;
    out << "mir.program entry " << (program.entryModule.empty() ? std::string("<unknown>") : program.entryModule)
        << " symbol " << (program.entrySymbol.empty() ? std::string("<unknown>::main") : program.entrySymbol) << "\n";
    for (size_t i = 0; i < program.modules.size(); ++i) {
        if (i > 0) {
            out << "\n";
        }
        out << formatMirModule(program.modules[i]);
    }
    return out.str();
}

std::string emitMirProgram(std::string_view entryModule, const std::vector<MirUnitView>& units) {
    return formatMirProgram(buildMirProgram(entryModule, units));
}

} // namespace claw::frontend
