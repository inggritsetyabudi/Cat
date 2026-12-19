#include "ir/lir/lir_internal.h"

#include <cctype>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace claw::frontend {

using namespace lir_detail;

namespace lir_detail {

std::string indentText(int indent) {
    return std::string(static_cast<size_t>(indent) * 2, ' ');
}

std::string formatValue(const LirValue& value) {
    return value.text;
}

LirValue lowerValue(const MirValue& value) {
    return LirValue{value.text, value.type, value.isUnit, value.bindingKey};
}

std::string tailSegment(std::string_view text) {
    const size_t pos = text.rfind('.');
    if (pos == std::string_view::npos) {
        return std::string(text);
    }
    return std::string(text.substr(pos + 1));
}

bool isStrTypeText(std::string_view type) {
    std::string stripped(type);
    auto removePrefix = [&](std::string_view prefix) {
        if (stripped.rfind(prefix, 0) == 0) {
            stripped.erase(0, prefix.size());
            return true;
        }
        return false;
    };
    if (removePrefix("ref mut[")) {
        const auto close = stripped.find(']');
        if (close == std::string::npos) return false;
        stripped.erase(0, close + 1);
    } else if (removePrefix("ref[")) {
        const auto close = stripped.find(']');
        if (close == std::string::npos) return false;
        stripped.erase(0, close + 1);
    } else if (!(removePrefix("ref mut ") || removePrefix("ref ") || removePrefix("look ") ||
                 removePrefix("edit "))) {
        // Owned Str has no view prefix.
    }
    while (!stripped.empty() && std::isspace(static_cast<unsigned char>(stripped.front())) != 0) {
        stripped.erase(stripped.begin());
    }
    const auto generic = stripped.find('[');
    if (generic != std::string::npos) stripped.resize(generic);
    return stripped == "Str";
}

bool isInt32RangeTypeText(std::string_view type) {
    return type == "Range[Int32]";
}

std::string receiverSegment(std::string_view text) {
    const size_t pos = text.rfind('.');
    if (pos == std::string_view::npos) {
        return {};
    }
    return std::string(text.substr(0, pos));
}

std::string sanitizeHookSegment(std::string_view text) {
    std::string sanitized;
    sanitized.reserve(text.size());
    for (const char c : text) {
        if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_') {
            sanitized.push_back(c);
        } else {
            sanitized.push_back('_');
        }
    }
    if (sanitized.empty()) {
        return "unknown";
    }
    return sanitized;
}

std::optional<LirExternalCallInfo> lowerExternalInfo(const MirCallInst& call) {
    if (call.externalInfo.has_value()) {
        const auto& info = *call.externalInfo;
        return LirExternalCallInfo{info.dependencyRoot, info.abi, info.linkageName, info.rawOnly, info.opaqueResult, info.fromForeignBlock};
    }

    if (!isOpaqueExternalType(call.type)) {
        return std::nullopt;
    }

    std::string dependencyRoot = receiverSegment(call.callee);
    std::string linkageName = tailSegment(call.callee);
    if (dependencyRoot.empty()) {
        dependencyRoot = linkageName;
    }
    return LirExternalCallInfo{dependencyRoot, "opaque", linkageName, true, true};
}

std::string externalInfoSuffix(const std::optional<LirExternalCallInfo>& info) {
    if (!info.has_value()) {
        return {};
    }

    std::ostringstream out;
    out << " [abi=" << (info->abi.empty() ? std::string("unknown") : info->abi)
        << " dep=" << (info->dependencyRoot.empty() ? std::string("<external>") : info->dependencyRoot)
        << " symbol=" << (info->linkageName.empty() ? std::string("<callee>") : info->linkageName)
        << (info->rawOnly ? " raw" : " safe");
    if (info->opaqueResult) {
        out << " opaque-result";
    }
    out << ']';
    return out.str();
}

// Mirrors the MIR formatter: identity shown when the source spelling
// alone does not determine it (qualified calls, import aliases).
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

std::string formatSymbolLinkInfo(const SymbolLinkInfo& info) {
    std::ostringstream out;
    out << " [abi=" << (info.abi.empty() ? std::string("unknown") : info.abi)
        << " link=" << describeLinkageKind(info.linkage)
        << " symbol=" << (info.symbol.empty() ? std::string("<unknown>") : info.symbol)
        << " ffi=" << (info.ffiStable ? "true" : "false") << ']';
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

std::string formatParam(const LirParam& param) {
    return param.name + ": " + param.type + " [" + describeAbiPassKind(param.passKind) + "]";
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

} // namespace lir_detail

} // namespace claw::frontend
