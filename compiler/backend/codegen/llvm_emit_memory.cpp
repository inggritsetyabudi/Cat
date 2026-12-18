#include "backend/codegen/llvm_internal.h"

namespace claw::codegen {

bool LlvmEmitter::typeHasOwnedDrop(std::string_view typeText) const {
    std::unordered_set<std::string> active;
    const auto visit = [&](const auto& self, std::string_view candidateText) -> bool {
        const std::string normalized = trim(candidateText);
        if (stripViewPrefix(normalized) != normalized) {
            return false;
        }
        const ParsedTypeName parsed = parseTypeName(normalized);
        const std::string base = canonicalBackendTypeBase(parsed.base);
        if (base == "String" || base == "Anchor" || base == "Arena" || base == "Vec") {
            return true;
        }
        if (!active.insert(normalized).second) {
            return false;
        }

        bool found = false;
        if (base == "Tuple") {
            found = std::any_of(parsed.args.begin(), parsed.args.end(), [&](const std::string& arg) {
                return self(self, arg);
            });
        } else if (const auto shapeIt = shapesByName.find(base); shapeIt != shapesByName.end()) {
            const LirShape& shape = *shapeIt->second;
            std::unordered_map<std::string, std::string> bindings;
            // A view shape's single argument is its scope name, not a
            // type argument; its fields still carry owned drops.
            const bool viewScopeArg = shape.isViewShape && parsed.args.size() == 1;
            if (viewScopeArg || shape.typeParams.size() == parsed.args.size()) {
                for (size_t i = 0; i < shape.typeParams.size(); ++i) {
                    bindings[shape.typeParams[i]] = parsed.args[i];
                }
                for (const auto& field : shape.fields) {
                    const std::string fieldType = substituteTypeText(field.type, bindings);
                    if (self(self, fieldType)) {
                        found = true;
                        break;
                    }
                }
            }
        } else if (const auto choice = resolveChoiceType(normalized); choice.has_value()) {
            for (const auto& item : choice->cases) {
                if (std::any_of(item.payloadTypes.begin(), item.payloadTypes.end(), [&](const std::string& payloadType) {
                        return self(self, payloadType);
                    })) {
                    found = true;
                    break;
                }
            }
        }

        active.erase(normalized);
        return found;
    };
    return visit(visit, typeText);
}

void LlvmEmitter::emitOwnedDropAtAddress(
    std::string_view typeText,
    std::string_view address,
    FunctionState& state,
    std::vector<std::string>& lines) {
    const std::string normalized = trim(typeText);
    if (stripViewPrefix(normalized) != normalized) {
        return;
    }
    const ParsedTypeName parsed = parseTypeName(normalized);
    const std::string base = canonicalBackendTypeBase(parsed.base);

    if (base == "Arena") {
        const std::string value = loadValueFromAddress(address, normalized, 8, state, lines);
        const std::string freeSymbol = quoteGlobal("claw.runtime.arena.free");
        addRuntimeDecl("declare void " + freeSymbol + "(ptr)");
        lines.push_back("  call void " + freeSymbol + "(ptr " + value + ")");
        return;
    }

    if (base == "String" || base == "Anchor" || base == "Vec") {
        const auto layout = abiLayoutForType(normalized);
        const size_t align = layout.has_value() ? layout->align : 1;
        const std::string value = loadValueFromAddress(address, normalized, align, state, lines);
        const bool isBuffer = base == "String" || base == "Vec";
        const std::string data = isBuffer
            ? state.temp(base == "String" ? "string.drop.data" : "vec.drop.data")
            : value;
        if (isBuffer) {
            // Vec elements are plain Int32/UInt8 in this slice, so
            // freeing the buffer is the complete element drop.
            lines.push_back("  " + data + " = extractvalue %claw.buffer " + value + ", 0");
        } else if (parsed.args.size() == 1 && typeHasOwnedDrop(parsed.args.front())) {
            emitOwnedDropAtAddress(parsed.args.front(), value, state, lines);
        }
        const std::string runtimeName = isBuffer
            ? "claw.runtime.string.free"
            : "claw.runtime.anchor.free";
        const std::string freeSymbol = quoteGlobal(runtimeName);
        addRuntimeDecl("declare void " + freeSymbol + "(ptr)");
        lines.push_back("  call void " + freeSymbol + "(ptr " + data + ")");
        return;
    }

    if (base == "Tuple") {
        const std::string llvmAggregateType = llvmType(normalized);
        for (size_t i = 0; i < parsed.args.size(); ++i) {
            if (!typeHasOwnedDrop(parsed.args[i])) {
                continue;
            }
            const std::string fieldAddress = state.temp("tuple.drop.field.addr");
            lines.push_back(
                "  " + fieldAddress + " = getelementptr inbounds " + llvmAggregateType + ", ptr " +
                std::string(address) + ", i32 0, i32 " + std::to_string(i));
            emitOwnedDropAtAddress(parsed.args[i], fieldAddress, state, lines);
        }
        return;
    }

    if (const auto shapeIt = shapesByName.find(base); shapeIt != shapesByName.end()) {
        const LirShape& shape = *shapeIt->second;
        std::unordered_map<std::string, std::string> bindings;
        // A view shape's single argument is its scope name, not a type
        // argument; its owned fields still drop.
        const bool viewScopeArg = shape.isViewShape && parsed.args.size() == 1;
        if (!viewScopeArg && shape.typeParams.size() != parsed.args.size()) {
            return;
        }
        for (size_t i = 0; i < shape.typeParams.size(); ++i) {
            bindings[shape.typeParams[i]] = parsed.args[i];
        }
        const std::string llvmAggregateType = llvmType(normalized);
        for (size_t i = 0; i < shape.fields.size(); ++i) {
            const std::string fieldType = substituteTypeText(shape.fields[i].type, bindings);
            if (!typeHasOwnedDrop(fieldType)) {
                continue;
            }
            const std::string fieldAddress = state.temp("shape.drop.field.addr");
            lines.push_back(
                "  " + fieldAddress + " = getelementptr inbounds " + llvmAggregateType + ", ptr " +
                std::string(address) + ", i32 0, i32 " + std::to_string(i));
            emitOwnedDropAtAddress(fieldType, fieldAddress, state, lines);
        }
        return;
    }

    const auto choice = resolveChoiceType(normalized);
    if (!choice.has_value()) {
        return;
    }
    std::vector<size_t> droppingCases;
    for (size_t i = 0; i < choice->cases.size(); ++i) {
        const auto& item = choice->cases[i];
        if (std::any_of(item.payloadTypes.begin(), item.payloadTypes.end(), [&](const std::string& payloadType) {
                return typeHasOwnedDrop(payloadType);
            })) {
            droppingCases.push_back(i);
        }
    }
    if (droppingCases.empty()) {
        return;
    }

    const std::string tagAddress = state.temp("choice.drop.tag.addr");
    const std::string tag = state.temp("choice.drop.tag");
    lines.push_back(
        "  " + tagAddress + " = getelementptr inbounds " + choice->llvmTypeText + ", ptr " +
        std::string(address) + ", i32 0, i32 0");
    lines.push_back("  " + tag + " = load i32, ptr " + tagAddress + ", align " + std::to_string(choice->tagSizeBytes));

    const std::string doneLabel = state.inlineLabel("drop.choice.done");
    std::vector<std::pair<size_t, std::string>> caseLabels;
    for (const size_t caseIndex : droppingCases) {
        caseLabels.emplace_back(caseIndex, state.inlineLabel("drop.choice.case"));
    }
    lines.push_back("  switch i32 " + tag + ", label %" + blockLabel(doneLabel) + " [");
    for (const auto& [caseIndex, caseLabel] : caseLabels) {
        lines.push_back("    i32 " + std::to_string(caseIndex) + ", label %" + blockLabel(caseLabel));
    }
    lines.push_back("  ]");

    for (const auto& [caseIndex, caseLabel] : caseLabels) {
        const auto& item = choice->cases[caseIndex];
        lines.push_back(blockLabel(caseLabel) + ":");
        const size_t payloadCount = std::min(item.payloadTypes.size(), item.layout.payloadFields.size());
        for (size_t i = 0; i < payloadCount; ++i) {
            const std::string& payloadType = item.payloadTypes[i];
            if (!typeHasOwnedDrop(payloadType)) {
                continue;
            }
            const size_t payloadOffset = choice->payloadOffsetBytes + item.layout.payloadFields[i].offsetBytes;
            const std::string payloadAddress = state.temp("choice.drop.payload.addr");
            lines.push_back(
                "  " + payloadAddress + " = getelementptr inbounds i8, ptr " + std::string(address) +
                ", i64 " + std::to_string(payloadOffset));
            emitOwnedDropAtAddress(payloadType, payloadAddress, state, lines);
        }
        lines.push_back("  br label %" + blockLabel(doneLabel));
    }
    lines.push_back(blockLabel(doneLabel) + ":");
}

void LlvmEmitter::emitStoreField(const LirStoreFieldInst& value, FunctionState& state, std::vector<std::string>& lines) {
    size_t fieldAlign = 1;
    const ParsedTypeName objectType = parseTypeName(value.object.type);
    if (objectType.base == "Tuple") {
        const size_t index = findShapeFieldIndex(value.object.type, value.field);
        const auto elementLayout = abiLayoutForType(objectType.args[index]);
        if (!elementLayout.has_value()) {
            throw std::runtime_error("internal compiler error: native code generation could not resolve tuple element layout for '" + value.object.type + "'.");
        }
        fieldAlign = elementLayout->align;
    } else if (objectType.base == "Array") {
        const auto elementLayout = objectType.args.empty()
            ? std::optional<AbiLayout>{}
            : abiLayoutForType(objectType.args.front());
        if (!elementLayout.has_value()) {
            throw std::runtime_error("internal compiler error: native code generation could not resolve fixed-array element layout.");
        }
        fieldAlign = elementLayout->align;
    } else {
        const auto* layoutField = findShapeFieldLayout(value.object.type, value.field);
        if (layoutField == nullptr) {
            throw std::runtime_error("The native backend only supports field assignment on concrete shapes, got '" + value.object.type + "'.");
        }
        fieldAlign = layoutField->alignBytes;
    }

    const std::string fieldAddress = emitFieldAddress(value.object, value.field, state, lines);
    const std::string operand = ensureValue(value.value, state, lines);
    const std::string objectKey = value.object.bindingKey.empty() ? value.object.text : value.object.bindingKey;
    const bool firstInitialization = state.uninitializedOwnedAggregates.contains(objectKey);
    if (!firstInitialization && typeHasOwnedDrop(value.value.type)) {
        emitOwnedDropAtAddress(value.value.type, fieldAddress, state, lines);
    }
    storeValueToAddress(fieldAddress, value.value.type, operand, fieldAlign, lines);
    if (firstInitialization) {
        auto& initializedFields = state.initializedAggregateFields[objectKey];
        initializedFields.insert(value.field);
        size_t expectedFieldCount = 0;
        if (objectType.base == "Tuple") {
            expectedFieldCount = objectType.args.size();
        } else if (const auto shapeIt = shapesByName.find(objectType.base); shapeIt != shapesByName.end()) {
            expectedFieldCount = shapeIt->second->fields.size();
        }
        if (expectedFieldCount > 0 && initializedFields.size() >= expectedFieldCount) {
            state.uninitializedOwnedAggregates.erase(objectKey);
            state.initializedAggregateFields.erase(objectKey);
        }
    }
}

} // namespace claw::codegen
