#include "backend/codegen/llvm_internal.h"

namespace claw::codegen {

void LlvmEmitter::emitDefectBranch(
    std::string_view defectSymbol,
    const std::string& condition,
    FunctionState& state,
    std::vector<std::string>& lines) {
    const std::string symbol = quoteGlobal(defectSymbol);
    addRuntimeDecl("declare void " + symbol + "() noreturn");
    const std::string labelPrefix = tailSegment(defectSymbol);
    const std::string failLabel = state.inlineLabel(labelPrefix + ".fail");
    const std::string okLabel = state.inlineLabel(labelPrefix + ".ok");
    lines.push_back("  br i1 " + condition + ", label %" + failLabel + ", label %" + okLabel);
    lines.push_back(failLabel + ":");
    lines.push_back("  call void " + symbol + "()");
    lines.push_back("  unreachable");
    lines.push_back(okLabel + ":");
}

std::pair<std::string, std::string> LlvmEmitter::emitIntegerOverflowIntrinsic(
    const std::string& op,
    const std::string& baseType,
    const std::string& llvmTypeText,
    const std::string& left,
    const std::string& right,
    FunctionState& state,
    std::vector<std::string>& lines) {
    const std::string intrinsic = std::string("@llvm.") +
        (isSignedIntegerType(baseType) ? "s" : "u") + op + ".with.overflow." + llvmTypeText;
    const std::string pairType = "{ " + llvmTypeText + ", i1 }";
    addRuntimeDecl("declare " + pairType + " " + intrinsic + "(" + llvmTypeText + ", " +
                   llvmTypeText + ")");
    const std::string pair = state.temp("int." + op + ".overflow.pair");
    const std::string result = state.temp("int." + op + ".result");
    const std::string overflow = state.temp("int." + op + ".overflow");
    lines.push_back("  " + pair + " = call " + pairType + " " + intrinsic + "(" +
                    llvmTypeText + " " + left + ", " + llvmTypeText + " " + right + ")");
    lines.push_back("  " + result + " = extractvalue " + pairType + " " + pair + ", 0");
    lines.push_back("  " + overflow + " = extractvalue " + pairType + " " + pair + ", 1");
    return {result, overflow};
}

void LlvmEmitter::emitScanInit(
    const LirScanInitInst& value,
    FunctionState& state,
    std::vector<std::string>& lines) {
    const std::string iterableBase =
        canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(value.iterable.type)));
    if (iterableBase != "Range") {
        // Array/Span/Str scans reset their index on every entry; the item
        // and visible-index slots are rewritten before the body reads them.
        IteratorState& iterState = ensureIteratorState(
            value.stateKey,
            value.itemName,
            value.indexName,
            value.itemType,
            state);
        lines.push_back("  store i64 0, ptr " + iterState.indexSlot + ", align 8");
        if (!iterState.visibleIndexSlot.empty()) {
            lines.push_back("  store i64 0, ptr " + iterState.visibleIndexSlot + ", align 8");
        }
        return;
    }
    IteratorState& iterState = ensureRangeIteratorState(
        value.stateKey,
        value.itemName,
        value.indexName,
        value.itemType,
        state);
    const std::string rangeValue = ensureValue(value.iterable, state, lines);
    const std::string rangeType = llvmType(value.iterable.type);
    const std::string start = state.temp("range.scan.start");
    const std::string end = state.temp("range.scan.end");
    const std::string inclusive = state.temp("range.scan.inclusive");
    lines.push_back("  " + start + " = extractvalue " + rangeType + " " + rangeValue + ", 0");
    lines.push_back("  " + end + " = extractvalue " + rangeType + " " + rangeValue + ", 1");
    lines.push_back("  " + inclusive + " = extractvalue " + rangeType + " " + rangeValue + ", 2");
    const std::string itemLlvmType = llvmType(value.itemType);
    lines.push_back(
        "  store " + itemLlvmType + " " + start + ", ptr " + iterState.rangeCurrentSlot + ", align " +
        std::to_string(iterState.itemAlign));
    lines.push_back(
        "  store " + itemLlvmType + " " + end + ", ptr " + iterState.rangeEndSlot + ", align " +
        std::to_string(iterState.itemAlign));
    lines.push_back("  store i1 " + inclusive + ", ptr " + iterState.rangeInclusiveSlot + ", align 1");
    lines.push_back("  store i64 0, ptr " + iterState.indexSlot + ", align 8");
    lines.push_back("  store i1 false, ptr " + iterState.rangeFinishedSlot + ", align 1");
}

void LlvmEmitter::emitIterNext(
    const LirIterNextInst& value,
    std::string_view currentBlockLabel,
    FunctionState& state,
    std::vector<std::string>& lines) {
    const std::string iterableBase = canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(value.iterable.type)));
    if (iterableBase == "Range") {
        const std::string stateKey = std::string(currentBlockLabel) + "::" + value.itemName;
        IteratorState& iterState = ensureRangeIteratorState(
            stateKey,
            value.itemName,
            value.indexName,
            value.itemType,
            state);
        const std::string current = state.temp("range.scan.current");
        const std::string end = state.temp("range.scan.end");
        const std::string inclusive = state.temp("range.scan.inclusive");
        const std::string finished = state.temp("range.scan.finished");
        const std::string index = state.temp("range.scan.index");
        const std::string exclusiveBound = state.temp("range.scan.exclusive_bound");
        const std::string inclusiveBound = state.temp("range.scan.inclusive_bound");
        const std::string withinBound = state.temp("range.scan.within_bound");
        const std::string active = state.temp("range.scan.active");
        const std::string hasItem = state.temp("range.scan.has_item");
        const std::string atEnd = state.temp("range.scan.at_end");
        const std::string finalInclusiveItem = state.temp("range.scan.final_inclusive");
        const std::string itemLlvmType = llvmType(value.itemType);
        const std::string boundPredicate = isUnsignedIntegerType(value.itemType) ? "ult" : "slt";
        const std::string inclusivePredicate = isUnsignedIntegerType(value.itemType) ? "ule" : "sle";
        const std::string prepareLabel = state.inlineLabel("range.scan.prepare");
        const std::string finalLabel = state.inlineLabel("range.scan.final");
        const std::string advanceLabel = state.inlineLabel("range.scan.advance");

        lines.push_back(
            "  " + current + " = load " + itemLlvmType + ", ptr " + iterState.rangeCurrentSlot + ", align " +
            std::to_string(iterState.itemAlign));
        lines.push_back(
            "  " + end + " = load " + itemLlvmType + ", ptr " + iterState.rangeEndSlot + ", align " +
            std::to_string(iterState.itemAlign));
        lines.push_back("  " + inclusive + " = load i1, ptr " + iterState.rangeInclusiveSlot + ", align 1");
        lines.push_back("  " + finished + " = load i1, ptr " + iterState.rangeFinishedSlot + ", align 1");
        lines.push_back("  " + index + " = load i64, ptr " + iterState.indexSlot + ", align 8");
        lines.push_back(
            "  " + exclusiveBound + " = icmp " + boundPredicate + " " + itemLlvmType + " " + current + ", " + end);
        lines.push_back(
            "  " + inclusiveBound + " = icmp " + inclusivePredicate + " " + itemLlvmType + " " + current + ", " + end);
        lines.push_back(
            "  " + withinBound + " = select i1 " + inclusive + ", i1 " + inclusiveBound + ", i1 " + exclusiveBound);
        lines.push_back("  " + active + " = icmp eq i1 " + finished + ", false");
        lines.push_back("  " + hasItem + " = and i1 " + active + ", " + withinBound);
        lines.push_back(
            "  br i1 " + hasItem + ", label %" + prepareLabel + ", label %" + blockLabel(value.exitLabel));
        lines.push_back(prepareLabel + ":");
        lines.push_back(
            "  store " + llvmType(value.itemType) + " " + current + ", ptr " + iterState.itemSlot +
            ", align " + std::to_string(iterState.itemAlign));
        if (!value.indexName.empty()) {
            if (iterState.visibleIndexSlot.empty()) {
                throw std::runtime_error("internal compiler error: native code generation could not allocate the indexed scan binding.");
            }
            lines.push_back("  store i64 " + index + ", ptr " + iterState.visibleIndexSlot + ", align 8");
        }
        lines.push_back("  " + atEnd + " = icmp eq " + itemLlvmType + " " + current + ", " + end);
        lines.push_back("  " + finalInclusiveItem + " = and i1 " + inclusive + ", " + atEnd);
        lines.push_back(
            "  br i1 " + finalInclusiveItem + ", label %" + finalLabel + ", label %" + advanceLabel);
        lines.push_back(finalLabel + ":");
        lines.push_back("  store i1 true, ptr " + iterState.rangeFinishedSlot + ", align 1");
        lines.push_back("  br label %" + blockLabel(value.bodyLabel));
        lines.push_back(advanceLabel + ":");
        const std::string nextCurrent = state.temp("range.scan.next_current");
        const std::string nextIndex = state.temp("range.scan.next_index");
        if (value.itemType == "Char") {
            const std::string afterLastPreSurrogate = state.temp("range.scan.after_last_pre_surrogate");
            const std::string nextScalar = state.temp("range.scan.next_scalar");
            lines.push_back("  " + nextCurrent + " = add i32 " + current + ", 1");
            lines.push_back("  " + afterLastPreSurrogate + " = icmp eq i32 " + current + ", 55295");
            lines.push_back(
                "  " + nextScalar + " = select i1 " + afterLastPreSurrogate + ", i32 57344, i32 " +
                nextCurrent);
            lines.push_back("  store i32 " + nextScalar + ", ptr " + iterState.rangeCurrentSlot + ", align 4");
        } else {
            lines.push_back("  " + nextCurrent + " = add " + itemLlvmType + " " + current + ", 1");
            lines.push_back(
                "  store " + itemLlvmType + " " + nextCurrent + ", ptr " + iterState.rangeCurrentSlot + ", align " +
                std::to_string(iterState.itemAlign));
        }
        lines.push_back("  " + nextIndex + " = add i64 " + index + ", 1");
        lines.push_back("  store i64 " + nextIndex + ", ptr " + iterState.indexSlot + ", align 8");
        lines.push_back("  br label %" + blockLabel(value.bodyLabel));
        state.pendingIterBindings[value.bodyLabel].push_back(
            PendingIterBinding{
                value.iterable,
                value.itemName,
                value.indexName,
                value.itemType,
                stateKey,
                value.itemBindingKey,
                value.indexBindingKey});
        return;
    }

    if (iterableBase == "Array") {
        const auto length = fixedArrayLengthFromType(value.iterable.type);
        if (!length.has_value()) {
            throw std::runtime_error("The native backend does not yet support iterating over '" + value.iterable.type + "'.");
        }
        const std::string stateKey = std::string(currentBlockLabel) + "::" + value.itemName;
        ensureIteratorState(stateKey, value.itemName, value.indexName, value.itemType, state);
        const std::string indexValue = state.temp("array.scan.index");
        const std::string hasItem = state.temp("array.scan.has_item");
        lines.push_back("  " + indexValue + " = load i64, ptr " + state.iteratorStates.at(stateKey).indexSlot + ", align 8");
        lines.push_back("  " + hasItem + " = icmp ult i64 " + indexValue + ", " + std::to_string(*length));
        state.pendingIterBindings[value.bodyLabel].push_back(
            PendingIterBinding{
                value.iterable,
                value.itemName,
                value.indexName,
                value.itemType,
                stateKey,
                value.itemBindingKey,
                value.indexBindingKey});
        lines.push_back(
            "  br i1 " + hasItem + ", label %" + blockLabel(value.bodyLabel) + ", label %" + blockLabel(value.exitLabel));
        return;
    }

    if (iterableBase != "Span" && iterableBase != "Str" && iterableBase != "Vec") {
        throw std::runtime_error(
            "The native backend does not yet support iterating over values of type '" + value.iterable.type + "'.");
    }

    const std::string stateKey = std::string(currentBlockLabel) + "::" + value.itemName;
    IteratorState& iterState = ensureIteratorState(stateKey, value.itemName, value.indexName, value.itemType, state);
    const std::string iterableValue = ensureValue(value.iterable, state, lines);
    const std::string lengthValue = extractLength(iterableValue, value.iterable.type, state, lines);
    const std::string indexValue = state.temp("iter.index");
    lines.push_back("  " + indexValue + " = load i64, ptr " + iterState.indexSlot + ", align 8");
    const std::string hasItem = state.temp("iter.has_item");
    lines.push_back("  " + hasItem + " = icmp ult i64 " + indexValue + ", " + lengthValue);
    state.pendingIterBindings[value.bodyLabel].push_back(
        PendingIterBinding{
            value.iterable,
            value.itemName,
            value.indexName,
            value.itemType,
            stateKey,
            value.itemBindingKey,
            value.indexBindingKey});
    lines.push_back(
        "  br i1 " + hasItem + ", label %" + blockLabel(value.bodyLabel) + ", label %" + blockLabel(value.exitLabel));
}

void LlvmEmitter::emitBoundsCheck(const LirBoundsCheckInst& value, FunctionState& state, std::vector<std::string>& lines) {
    if (value.kind == "replace") {
        throw std::runtime_error(
            "The native backend does not yet support replace "
            "lowering (bounds check '" +
            value.kind +
            "'); it is tracked in the frontend only in this slice.");
    }
    const std::string receiverType = value.receiver.has_value()
        ? value.receiver->type
        : valueTypeForName(value.subject, state);
    if (receiverType.empty()) {
        throw std::runtime_error("internal compiler error: native code generation could not resolve bounds-check receiver '" + value.subject + "'.");
    }

    const std::string receiverValue = value.receiver.has_value()
        ? ensureValue(*value.receiver, state, lines)
        : ensureNamedValue(value.subject, state, lines);
    if (value.kind == "span") {
        // span(a, b): a <= b <= owner length in every mode; the
        // fail block is the bounds defect trap.
        if (value.args.size() != 2) {
            throw std::runtime_error("internal compiler error: native code generation expected two arguments for span bounds check.");
        }
        const ParsedTypeName ownerType = parseTypeName(stripViewPrefix(receiverType));
        const std::string lengthValue = ownerType.base == "Array"
            ? ownerType.args[1]
            : extractLength(receiverValue, receiverType, state, lines);
        const std::string startValue = ensureValue(value.args[0], state, lines);
        const std::string endValue = ensureValue(value.args[1], state, lines);
        const std::string orderedValue = state.temp("bounds.span.ordered");
        const std::string withinValue = state.temp("bounds.span.within");
        const std::string validValue = state.temp("bounds.span.valid");
        const std::string failLabel = blockLabel(value.failLabel);
        const std::string continueLabel = state.inlineLabel("bounds.ok");
        lines.push_back("  " + orderedValue + " = icmp ule i64 " + startValue + ", " + endValue);
        lines.push_back("  " + withinValue + " = icmp ule i64 " + endValue + ", " + lengthValue);
        lines.push_back("  " + validValue + " = and i1 " + orderedValue + ", " + withinValue);
        lines.push_back("  br i1 " + validValue + ", label %" + continueLabel + ", label %" + failLabel);
        lines.push_back(continueLabel + ":");
        return;
    }
    const std::string lengthValue = extractLength(receiverValue, receiverType, state, lines);
    const std::string failLabel = blockLabel(value.failLabel);
    const std::string continueLabel = state.inlineLabel("bounds.ok");

    if (value.kind == "byte_at") {
        if (value.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected one argument for byte_at bounds check.");
        }
        const std::string indexValue = ensureValue(value.args[0], state, lines);
        const std::string checkValue = state.temp("bounds.byte_at");
        lines.push_back("  " + checkValue + " = icmp ult i64 " + indexValue + ", " + lengthValue);
        lines.push_back("  br i1 " + checkValue + ", label %" + continueLabel + ", label %" + failLabel);
        lines.push_back(continueLabel + ":");
        return;
    }

    if (value.kind == "first_byte" || value.kind == "last_byte") {
        const std::string checkValue = state.temp("bounds.non_empty");
        lines.push_back("  " + checkValue + " = icmp ne i64 " + lengthValue + ", 0");
        lines.push_back("  br i1 " + checkValue + ", label %" + continueLabel + ", label %" + failLabel);
        lines.push_back(continueLabel + ":");
        return;
    }

    if (value.kind == "slice") {
        if (value.args.size() != 2) {
            throw std::runtime_error("internal compiler error: native code generation expected two arguments for slice bounds check.");
        }
        const std::string startValue = ensureValue(value.args[0], state, lines);
        const std::string countValue = ensureValue(value.args[1], state, lines);
        const std::string startOkValue = state.temp("bounds.slice.start");
        const std::string startOkLabel = state.inlineLabel("bounds.slice.start_ok");
        lines.push_back("  " + startOkValue + " = icmp ule i64 " + startValue + ", " + lengthValue);
        lines.push_back("  br i1 " + startOkValue + ", label %" + startOkLabel + ", label %" + failLabel);
        lines.push_back(startOkLabel + ":");
        const std::string remainingValue = state.temp("bounds.slice.remaining");
        lines.push_back("  " + remainingValue + " = sub i64 " + lengthValue + ", " + startValue);
        const std::string countOkValue = state.temp("bounds.slice.count");
        lines.push_back("  " + countOkValue + " = icmp ule i64 " + countValue + ", " + remainingValue);
        lines.push_back("  br i1 " + countOkValue + ", label %" + continueLabel + ", label %" + failLabel);
        lines.push_back(continueLabel + ":");
        return;
    }

    throw std::runtime_error("The native backend does not yet support this bounds check ('" + value.kind + "').");
}

void LlvmEmitter::emitSwitch(const LirSwitchInst& value, FunctionState& state, std::vector<std::string>& lines) {
    if (value.cases.size() == 1 && value.cases.front().tag == "_" &&
        value.cases.front().bindings.empty()) {
        lines.push_back("  br label %" + blockLabel(value.cases.front().targetLabel));
        return;
    }
    const auto choice = resolveChoiceType(value.value.type);
    if (!choice.has_value()) {
        throw std::runtime_error("The native backend does not yet support switch over choice type '" + value.value.type + "'.");
    }

    const std::string switchValue = ensureValue(value.value, state, lines);
    const std::string tagValue = state.temp("choice.tag");
    lines.push_back("  " + tagValue + " = extractvalue " + choice->llvmTypeText + " " + switchValue + ", 0");
    const auto wildcard = std::find_if(value.cases.begin(), value.cases.end(), [](const LirSwitchCase& item) {
        return item.tag == "_";
    });
    const std::string fallbackLabel = wildcard == value.cases.end() ? value.defaultLabel : wildcard->targetLabel;
    lines.push_back("  switch i32 " + tagValue + ", label %" + blockLabel(fallbackLabel) + " [");

    for (const auto& item : value.cases) {
        if (item.tag == "_") {
            continue;
        }
        size_t tagIndex = choice->cases.size();
        for (size_t i = 0; i < choice->cases.size(); ++i) {
            if (choice->cases[i].name == item.tag) {
                tagIndex = i;
                break;
            }
        }
        if (tagIndex == choice->cases.size()) {
            throw std::runtime_error("internal compiler error: native code generation could not resolve switch tag '" + item.tag + "' in choice '" + value.value.type + "'.");
        }

        if (!item.bindings.empty()) {
            state.pendingChoiceBindings[item.targetLabel].push_back(
                PendingChoiceBinding{value.value, item.tag, item.bindings, item.bindingKeys});
        }
        lines.push_back("    i32 " + std::to_string(tagIndex) + ", label %" + blockLabel(item.targetLabel));
    }

    lines.push_back("  ]");
}

bool LlvmEmitter::emitTry(const LirTryInst& value, FunctionState& state, std::vector<std::string>& lines) {
    const auto choice = resolveChoiceType(value.value.type);
    if (!choice.has_value()) {
        throw std::runtime_error("The native backend does not yet support try over type '" + value.value.type + "'.");
    }

    const auto okIt = std::find_if(choice->cases.begin(), choice->cases.end(), [](const ConcreteChoiceCaseInfo& item) {
        return sameBackendIdentifier(item.name, "Ok");
    });
    const auto failIt = std::find_if(choice->cases.begin(), choice->cases.end(), [](const ConcreteChoiceCaseInfo& item) {
        return sameBackendIdentifier(item.name, "Fail");
    });
    if (okIt == choice->cases.end() || failIt == choice->cases.end()) {
        throw std::runtime_error("`try` requires the value type to define Ok(...) and Fail(...) variants; type '" + value.value.type + "'.");
    }
    if (okIt->payloadTypes.size() != 1 || failIt->payloadTypes.size() != 1) {
        throw std::runtime_error("`try` requires the Ok(...) and Fail(...) variants to carry exactly one payload each; type '" + value.value.type + "'.");
    }

    const std::string outcomeValue = ensureValue(value.value, state, lines);
    const std::string tagValue = state.temp("try.tag");
    lines.push_back("  " + tagValue + " = extractvalue " + choice->llvmTypeText + " " + outcomeValue + ", 0");

    const size_t okIndex = static_cast<size_t>(std::distance(choice->cases.begin(), okIt));
    const std::string checkValue = state.temp("try.is_ok");
    const std::string successLabel = value.successLabel.empty() ? state.inlineLabel("try.ok") : blockLabel(value.successLabel);
    const std::string failLabel = value.autoPropagate
        ? state.inlineLabel("try.fail")
        : blockLabel(value.failLabel);
    lines.push_back("  " + checkValue + " = icmp eq i32 " + tagValue + ", " + std::to_string(okIndex));
    lines.push_back("  br i1 " + checkValue + ", label %" + successLabel + ", label %" + failLabel);

    if (value.autoPropagate) {
        const auto returnChoice = resolveChoiceType(state.function.returnType);
        if (!returnChoice.has_value()) {
            throw std::runtime_error("Automatic `try` propagation requires the enclosing function to return a Result type.");
        }
        const auto returnFailIt = std::find_if(returnChoice->cases.begin(), returnChoice->cases.end(), [](const ConcreteChoiceCaseInfo& item) {
            return sameBackendIdentifier(item.name, "Fail");
        });
        if (returnFailIt == returnChoice->cases.end() || returnFailIt->payloadTypes.size() != 1) {
            throw std::runtime_error("Automatic `try` propagation requires the enclosing function's Result type to define Fail(E) with a single payload.");
        }

        const std::string failTempName = "__try_fail_" + std::to_string(state.nextInlineBlock++);
        lines.push_back(failLabel + ":");
        materializeChoiceBinding(PendingChoiceBinding{value.value, failIt->name, {failTempName}}, state, lines);

        const std::string returnAddr = state.temp("try.fail.ret.addr");
        const auto returnLayout = abiLayoutForType(state.function.returnType);
        const size_t returnAlign = returnLayout.has_value() ? returnLayout->align : 1;
        state.entryAllocas.push_back("  " + returnAddr + " = alloca " + llvmType(state.function.returnType) + ", align " + std::to_string(returnAlign));
        constructChoiceValueAtAddress(
            returnAddr,
            state.function.returnType,
            returnFailIt->name,
            {LirValue{failTempName, returnFailIt->payloadTypes[0], false}},
            state,
            lines);

        if (state.returnSlot.has_value()) {
            const std::string operand = loadValueFromAddress(returnAddr, state.function.returnType, returnAlign, state, lines);
            storeValueToAddress(*state.returnSlot, state.function.returnType, operand, returnAlign, lines);
            lines.push_back("  ret void");
        } else {
            const std::string operand = loadValueFromAddress(returnAddr, state.function.returnType, returnAlign, state, lines);
            lines.push_back("  ret " + llvmType(state.function.returnType) + " " + operand);
        }
    } else {
        state.pendingChoiceBindings[value.failLabel].push_back(PendingChoiceBinding{
            value.value, failIt->name, {value.failName}, {value.failBindingKey}});
    }

    if (!value.successLabel.empty()) {
        state.pendingChoiceBindings[value.successLabel].push_back(PendingChoiceBinding{
            value.value, okIt->name, {value.okName}, {value.okBindingKey}});
        return true;
    }

    lines.push_back(successLabel + ":");
    materializeChoiceBinding(
        PendingChoiceBinding{value.value, okIt->name, {value.okName}, {value.okBindingKey}}, state, lines);
    return false;
}

void LlvmEmitter::emitBuiltinCall(const LirCallInst& value, FunctionState& state, std::vector<std::string>& lines) {
    const std::string builtinTag = value.builtinTag.value_or(tailSegment(value.callee));
    if (builtinTag == "Generic.call" || builtinTag == "Generic.method" ||
        builtinTag == "Show.show" || builtinTag == "Default.default") {
        // Generic monomorphization and builtin/derived Show/Default
        // lowering are staged in both backends (PRD section 22
        // points 1-3); name the boundary instead of falling through
        // to a generic call.
        throw std::runtime_error(
            "The native backend does not yet support '" + builtinTag +
            "' lowering; generic functions, generic implements, and "
            "builtin/derived Show/Default are tracked in the frontend "
            "only in this slice.");
    }
    if (builtinTag.rfind("Closure.", 0) == 0 ||
        builtinTag.rfind("FString.", 0) == 0) {
        throw std::runtime_error(
            "The native backend does not yet support " +
            std::string(builtinTag.rfind("Closure.", 0) == 0
                            ? "closure lowering"
                            : "f-string lowering") +
            " (builtin '" + builtinTag +
            "'); it is tracked in the frontend only in this slice.");
    }
    if (builtinTag.rfind("Pool.", 0) == 0) {
        // Pool[T, N] inline storage has no lowering in either
        // backend yet; name the staged boundary instead of falling
        // through to a generic call.
        throw std::runtime_error(
            "The native backend does not yet support Pool[T, N] inline storage "
            "lowering (builtin '" + builtinTag +
            "'); Pool is tracked in the frontend only in this slice. "
            "Use Arena[T] for a heap arena today.");
    }
    if (builtinTag == "Array.replace" || builtinTag == "Vec.replace") {
        // Replace (PRD section 22 point 5) is frontend-tracked
        // only in this slice; name the staged boundary instead of
        // falling through to a generic call or a swap that skips
        // element drop. Bounded span(a, b)/try_span(a, b) lower
        // natively below.
        throw std::runtime_error(
            "The native backend does not yet support replace "
            "lowering (builtin '" +
            builtinTag +
            "'); it is tracked in the frontend only in this slice.");
    }
    if (builtinTag == "Char.from") {
        if (value.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected one UInt32 argument for Char.from.");
        }
        if (!value.result.has_value()) {
            return;
        }
        // Maybe[Char]: Some(n) for a Unicode scalar, None for
        // surrogates (U+D800..U+DFFF) and values above U+10FFFF.
        const std::string code = ensureValue(value.args.front(), state, lines);
        const std::string inRange = state.temp("char.from.in_range");
        const std::string belowSurrogate = state.temp("char.from.below_surrogate");
        const std::string aboveSurrogate = state.temp("char.from.above_surrogate");
        const std::string notSurrogate = state.temp("char.from.not_surrogate");
        const std::string valid = state.temp("char.from.valid");
        lines.push_back("  " + inRange + " = icmp ule i32 " + code + ", 1114111");
        lines.push_back("  " + belowSurrogate + " = icmp ult i32 " + code + ", 55296");
        lines.push_back("  " + aboveSurrogate + " = icmp ugt i32 " + code + ", 57343");
        lines.push_back("  " + notSurrogate + " = or i1 " + belowSurrogate + ", " + aboveSurrogate);
        lines.push_back("  " + valid + " = and i1 " + inRange + ", " + notSurrogate);
        const auto layout = abiLayoutForType(value.type);
        const size_t align = layout.has_value() ? layout->align : 1;
        const std::string slot = state.temp("char.from.addr");
        state.entryAllocas.push_back("  " + slot + " = alloca " + llvmType(value.type) +
                                     ", align " + std::to_string(align));
        const std::string suffix = std::to_string(state.nextInlineBlock++);
        const std::string someLabel = "char.from.some." + suffix;
        const std::string noneLabel = "char.from.none." + suffix;
        const std::string joinLabel = "char.from.join." + suffix;
        lines.push_back("  br i1 " + valid + ", label %" + someLabel + ", label %" + noneLabel);
        lines.push_back(someLabel + ":");
        constructChoiceValueAtAddress(
            slot, value.type, "Some", {LirValue{code, "Char", false}}, state, lines);
        lines.push_back("  br label %" + joinLabel);
        lines.push_back(noneLabel + ":");
        constructChoiceValueAtAddress(slot, value.type, "None", {}, state, lines);
        lines.push_back("  br label %" + joinLabel);
        lines.push_back(joinLabel + ":");
        state.namedAddresses[*value.result] = slot;
        state.namedValues.erase(*value.result);
        state.params.erase(*value.result);
        state.valueTypes[*value.result] = value.type;
        return;
    }

    if (builtinTag == "Vec.literal") {
        if (!value.result.has_value()) {
            return;
        }
        const ParsedTypeName vecType = parseTypeName(value.type);
        static const std::unordered_set<std::string> plainScalarElements = {
            "Bool", "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
            "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
            "Float32", "Float64"};
        if (vecType.base != "Vec" || vecType.args.size() != 1 ||
            !(plainScalarElements.contains(vecType.args.front()) ||
              isCollectionElementTypeText(vecType.args.front()))) {
            throw std::runtime_error(
                "The native backend does not yet support Vec[T] general element lowering (staged) for Vec.literal; only plain scalar or Id[T] elements are lowered today, got '" +
                value.type + "'.");
        }
        const std::string elementType = vecType.args.front();
        const auto elementLayout = abiLayoutForType(elementType);
        if (!elementLayout.has_value()) {
            throw std::runtime_error("LLVM lowering does not yet support Vec element type '" + elementType + "'.");
        }
        // One heap allocation sized for exactly the literal elements
        // (PRD section 2): len == cap == element count. An empty
        // literal still allocates one byte so the buffer pointer is
        // always freeable and span() never yields a null pointer.
        const size_t count = value.args.size();
        const size_t bytes = std::max<size_t>(count * elementLayout->size, 1);
        const std::string allocSymbol = quoteGlobal("claw.runtime.string.alloc");
        addRuntimeDecl("declare ptr " + allocSymbol + "(i64)");
        const std::string data = state.temp("vec.literal.data");
        lines.push_back("  " + data + " = call ptr " + allocSymbol + "(i64 " + std::to_string(bytes) + ")");
        for (size_t i = 0; i < count; ++i) {
            const std::string operand = ensureValue(value.args[i], state, lines);
            const std::string elementPtr = state.temp("vec.literal.element.ptr");
            lines.push_back(
                "  " + elementPtr + " = getelementptr inbounds " + llvmType(elementType) +
                ", ptr " + data + ", i64 " + std::to_string(i));
            storeValueToAddress(elementPtr, elementType, operand, elementLayout->align, lines);
        }
        const std::string first = state.temp("vec.literal.first");
        const std::string second = state.temp("vec.literal.second");
        const std::string result = localName(*value.result);
        lines.push_back("  " + first + " = insertvalue %claw.buffer poison, ptr " + data + ", 0");
        lines.push_back(
            "  " + second + " = insertvalue %claw.buffer " + first + ", i64 " +
            std::to_string(count) + ", 1");
        lines.push_back(
            "  " + result + " = insertvalue %claw.buffer " + second + ", i64 " +
            std::to_string(count) + ", 2");
        state.namedValues[*value.result] = result;
        state.namedAddresses.erase(*value.result);
        state.params.erase(*value.result);
        state.valueTypes[*value.result] = value.type;
        return;
    }

    if (builtinTag == "String.from") {
        if (value.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected one Str view argument for String.from.");
        }
        if (!value.result.has_value()) {
            return;
        }
        const std::string source = ensureValue(value.args.front(), state, lines);
        const std::string sourcePointer = extractPointer(source, value.args.front().type, state, lines);
        const std::string length = extractLength(source, value.args.front().type, state, lines);
        const std::string isEmpty = state.temp("string.from.empty");
        const std::string capacity = state.temp("string.from.capacity");
        lines.push_back("  " + isEmpty + " = icmp eq i64 " + length + ", 0");
        lines.push_back("  " + capacity + " = select i1 " + isEmpty + ", i64 1, i64 " + length);
        const std::string allocSymbol = quoteGlobal("claw.runtime.string.alloc");
        const std::string copySymbol = quoteGlobal("claw.runtime.string.copy");
        addRuntimeDecl("declare ptr " + allocSymbol + "(i64)");
        addRuntimeDecl("declare void " + copySymbol + "(ptr, ptr, i64)");
        const std::string data = state.temp("string.from.data");
        lines.push_back("  " + data + " = call ptr " + allocSymbol + "(i64 " + capacity + ")");
        lines.push_back("  call void " + copySymbol + "(ptr " + data + ", ptr " + sourcePointer + ", i64 " + length + ")");
        const std::string first = state.temp("string.from.first");
        const std::string second = state.temp("string.from.second");
        const std::string result = localName(*value.result);
        lines.push_back("  " + first + " = insertvalue %claw.buffer poison, ptr " + data + ", 0");
        lines.push_back("  " + second + " = insertvalue %claw.buffer " + first + ", i64 " + length + ", 1");
        lines.push_back("  " + result + " = insertvalue %claw.buffer " + second + ", i64 " + capacity + ", 2");
        state.namedValues[*value.result] = result;
        state.namedAddresses.erase(*value.result);
        state.params.erase(*value.result);
        state.valueTypes[*value.result] = value.type;
        return;
    }

    if (builtinTag == "Anchor.new") {
        if (value.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected one argument for Anchor.new.");
        }
        if (!value.result.has_value()) {
            return;
        }

        const ParsedTypeName anchorType = parseTypeName(value.type);
        if (anchorType.base != "Anchor" || anchorType.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected Anchor[T] result type for Anchor.new, got '" + value.type + "'.");
        }

        const std::string payloadType = anchorType.args.front();
        const auto payloadLayout = abiLayoutForType(payloadType);
        if (!payloadLayout.has_value()) {
            throw std::runtime_error("The native backend does not yet support Anchor payload type '" + payloadType + "'.");
        }

        const std::string allocSymbol = quoteGlobal("claw.runtime.anchor.alloc");
        addRuntimeDecl("declare ptr " + allocSymbol + "(i64)");

        const std::string allocReg = state.temp("anchor.alloc");
        const size_t payloadBytes = std::max<size_t>(payloadLayout->size, 1);
        lines.push_back("  " + allocReg + " = call ptr " + allocSymbol + "(i64 " + std::to_string(payloadBytes) + ")");

        if (payloadLayout->size > 0 && llvmType(payloadType) != "void") {
            const std::string operand = ensureValue(value.args.front(), state, lines);
            storeValueToAddress(allocReg, payloadType, operand, payloadLayout->align, lines);
        }

        state.namedValues[*value.result] = allocReg;
        state.namedAddresses.erase(*value.result);
        state.params.erase(*value.result);
        state.valueTypes[*value.result] = value.type;
        return;
    }

    if (builtinTag == "Arena.new") {
        if (!value.args.empty()) {
            throw std::runtime_error("internal compiler error: native code generation expected zero arguments for Arena.new.");
        }
        if (!value.result.has_value()) {
            return;
        }
        const ParsedTypeName arenaType = parseTypeName(value.type);
        if (arenaType.base != "Arena" || arenaType.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected Arena[T] result type for Arena.new, got '" + value.type + "'.");
        }
        const auto payloadLayout = abiLayoutForType(arenaType.args.front());
        if (!payloadLayout.has_value()) {
            throw std::runtime_error("The native backend does not yet support Arena payload type '" + arenaType.args.front() + "'.");
        }
        const std::string allocSymbol = quoteGlobal("claw.runtime.arena.new");
        addRuntimeDecl("declare ptr " + allocSymbol + "(i64, i64)");
        const std::string allocReg = state.temp("arena.new");
        lines.push_back(
            "  " + allocReg + " = call ptr " + allocSymbol + "(i64 " +
            std::to_string(std::max<size_t>(payloadLayout->size, 1)) + ", i64 " +
            std::to_string(std::max<size_t>(payloadLayout->align, 1)) + ")");
        state.namedValues[*value.result] = allocReg;
        state.namedAddresses.erase(*value.result);
        state.params.erase(*value.result);
        state.valueTypes[*value.result] = value.type;
        return;
    }

    const std::string methodName = tailSegment(builtinTag);
    const auto storeResultType = [&]() {
        if (value.result.has_value()) {
            state.valueTypes[*value.result] = value.type;
        }
    };

    if (!value.builtinReceiver.has_value()) {
        throw std::runtime_error("internal compiler error: native code generation expected an explicit builtin receiver value for '" + value.callee + "'.");
    }

    const LirValue& receiver = *value.builtinReceiver;
    const std::string receiverType = receiver.type;
    if (receiverType.empty()) {
        throw std::runtime_error("internal compiler error: native code generation could not resolve builtin receiver type for '" + receiver.text + "'.");
    }

    if (emitVecGrowthCall(value, state, lines)) {
        return;
    }

    const std::string receiverValue = ensureValue(receiver, state, lines);
    const std::string baseType = canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(receiverType)));

    // Explicit integer arithmetic families (PRD section 22.13):
    // checked_* returns Maybe[T] (None on overflow or a zero
    // divisor), wrapping_* wraps (division/remainder by zero still
    // defects, MIN / -1 wraps to MIN, MIN % -1 is 0), saturating_*
    // clamps to the type range (zero divisor still defects,
    // MIN / -1 is MAX, unsigned saturating_neg is 0).
    {
        std::string family;
        std::string operation;
        for (const char* prefix : {"checked_", "wrapping_", "saturating_"}) {
            if (methodName.rfind(prefix, 0) == 0) {
                family = std::string(prefix, std::string(prefix).size() - 1);
                operation = methodName.substr(std::string(prefix).size());
                break;
            }
        }
        const bool binaryOp = operation == "add" || operation == "sub" || operation == "mul" ||
            operation == "div" || operation == "rem";
        if (!family.empty() && (binaryOp || operation == "neg") &&
            integerTypeBitWidth(baseType) != 0) {
            if (value.args.size() != (binaryOp ? 1u : 0u)) {
                throw std::runtime_error(
                    "internal compiler error: native code generation expected " +
                    std::string(binaryOp ? "one argument" : "no arguments") + " for " +
                    builtinTag + ".");
            }
            const bool isSigned = isSignedIntegerType(baseType);
            const int bits = integerTypeBitWidth(baseType);
            const std::string ty = llvmType(receiverType);
            const std::string minText = integerMinText(bits, isSigned);
            const std::string maxText = integerMaxText(bits, isSigned);
            const std::string left = receiverValue;
            const std::string right = binaryOp ? ensureValue(value.args.front(), state, lines)
                                               : std::string{};
            std::string resultValue;
            // checked_* only: condition under which the result is None.
            std::string invalid;
            if (operation == "add" || operation == "sub" || operation == "mul") {
                if (family == "wrapping") {
                    resultValue = state.temp("int.wrapping." + operation);
                    lines.push_back("  " + resultValue + " = " + operation + " " + ty + " " +
                                    left + ", " + right);
                } else if (family == "saturating" && operation != "mul") {
                    // No llvm.smul.sat exists; mul clamps manually below.
                    const std::string intrinsic = std::string("@llvm.") +
                        (isSigned ? "s" : "u") + operation + ".sat." + ty;
                    addRuntimeDecl("declare " + ty + " " + intrinsic + "(" + ty + ", " + ty + ")");
                    resultValue = state.temp("int.saturating." + operation);
                    lines.push_back("  " + resultValue + " = call " + ty + " " + intrinsic +
                                    "(" + ty + " " + left + ", " + ty + " " + right + ")");
                } else {
                    const auto [wrapped, overflow] = emitIntegerOverflowIntrinsic(
                        operation, baseType, ty, left, right, state, lines);
                    if (family == "checked") {
                        resultValue = wrapped;
                        invalid = overflow;
                    } else {
                        // saturating_mul: clamp to MAX, or to MIN when
                        // exactly one operand is negative.
                        std::string clamp = maxText;
                        if (isSigned) {
                            const std::string leftNegative = state.temp("int.saturating.mul.left.negative");
                            const std::string rightNegative = state.temp("int.saturating.mul.right.negative");
                            const std::string negativeResult = state.temp("int.saturating.mul.negative");
                            const std::string clampReg = state.temp("int.saturating.mul.clamp");
                            lines.push_back("  " + leftNegative + " = icmp slt " + ty + " " + left + ", 0");
                            lines.push_back("  " + rightNegative + " = icmp slt " + ty + " " + right + ", 0");
                            lines.push_back("  " + negativeResult + " = xor i1 " + leftNegative + ", " + rightNegative);
                            lines.push_back("  " + clampReg + " = select i1 " + negativeResult +
                                            ", " + ty + " " + minText + ", " + ty + " " + maxText);
                            clamp = clampReg;
                        }
                        resultValue = state.temp("int.saturating.mul");
                        lines.push_back("  " + resultValue + " = select i1 " + overflow + ", " +
                                        ty + " " + clamp + ", " + ty + " " + wrapped);
                    }
                }
            } else if (operation == "div" || operation == "rem") {
                const std::string isZero = state.temp("int." + operation + ".zero");
                lines.push_back("  " + isZero + " = icmp eq " + ty + " " + right + ", 0");
                std::string edge;
                std::string invalidDivisor = isZero;
                if (isSigned) {
                    const std::string isMin = state.temp("int." + operation + ".is.min");
                    const std::string isMinusOne = state.temp("int." + operation + ".is.minus.one");
                    edge = state.temp("int." + operation + ".edge");
                    invalidDivisor = state.temp("int." + operation + ".invalid.divisor");
                    lines.push_back("  " + isMin + " = icmp eq " + ty + " " + left + ", " + minText);
                    lines.push_back("  " + isMinusOne + " = icmp eq " + ty + " " + right + ", -1");
                    lines.push_back("  " + edge + " = and i1 " + isMin + ", " + isMinusOne);
                    lines.push_back("  " + invalidDivisor + " = or i1 " + isZero + ", " + edge);
                }
                // Neither a zero divisor nor MIN / -1 reaches the LLVM
                // division, even on the checked path.
                const std::string safeRight = state.temp("int." + operation + ".safe.divisor");
                lines.push_back("  " + safeRight + " = select i1 " + invalidDivisor + ", " +
                                ty + " 1, " + ty + " " + right);
                if (family != "checked") {
                    emitDefectBranch(
                        "claw.runtime.defect.division_by_zero", isZero, state, lines);
                }
                const std::string raw = state.temp("int." + operation + ".raw");
                const std::string opcode = operation == "div"
                    ? (isSigned ? "sdiv" : "udiv")
                    : (isSigned ? "srem" : "urem");
                lines.push_back("  " + raw + " = " + opcode + " " + ty + " " + left + ", " + safeRight);
                resultValue = raw;
                if (isSigned) {
                    // MIN % -1 is 0 in every family; MIN / -1 is None
                    // (checked), MIN (wrapping) or MAX (saturating).
                    const std::string edgeResult = operation == "rem" ? "0"
                        : family == "saturating" ? maxText : minText;
                    resultValue = state.temp("int." + operation + ".result");
                    lines.push_back("  " + resultValue + " = select i1 " + edge + ", " + ty +
                                    " " + edgeResult + ", " + ty + " " + raw);
                }
                if (family == "checked") {
                    invalid = operation == "div" ? invalidDivisor : isZero;
                }
            } else {  // neg
                const std::string raw = state.temp("int.neg.raw");
                lines.push_back("  " + raw + " = sub " + ty + " 0, " + left);
                resultValue = raw;
                if (family == "checked") {
                    invalid = state.temp("int.checked.neg.invalid");
                    lines.push_back("  " + invalid + " = icmp " +
                                    std::string(isSigned ? "eq " : "ne ") + ty + " " + left +
                                    ", " + (isSigned ? minText : std::string("0")));
                } else if (family == "saturating") {
                    if (isSigned) {
                        const std::string isMin = state.temp("int.saturating.neg.is.min");
                        lines.push_back("  " + isMin + " = icmp eq " + ty + " " + left + ", " + minText);
                        resultValue = state.temp("int.saturating.neg");
                        lines.push_back("  " + resultValue + " = select i1 " + isMin + ", " +
                                        ty + " " + maxText + ", " + ty + " " + raw);
                    } else {
                        resultValue = state.temp("int.saturating.neg");
                        lines.push_back("  " + resultValue + " = add " + ty + " 0, 0");
                    }
                }
            }
            if (!value.result.has_value()) {
                return;
            }
            if (family != "checked") {
                const std::string result = localName(*value.result);
                lines.push_back("  " + result + " = add " + ty + " " + resultValue + ", 0");
                state.namedValues[*value.result] = result;
                state.namedAddresses.erase(*value.result);
                state.params.erase(*value.result);
                storeResultType();
                return;
            }
            const auto maybeLayout = abiLayoutForType(value.type);
            const std::string resultSlot = state.temp("int.checked.addr");
            state.entryAllocas.push_back(
                "  " + resultSlot + " = alloca " + llvmType(value.type) + ", align " +
                std::to_string(maybeLayout.has_value() ? maybeLayout->align : 1));
            const std::string suffix = std::to_string(state.nextInlineBlock++);
            const std::string someLabel = "int.checked.some." + suffix;
            const std::string noneLabel = "int.checked.none." + suffix;
            const std::string joinLabel = "int.checked.join." + suffix;
            lines.push_back("  br i1 " + invalid + ", label %" + noneLabel +
                            ", label %" + someLabel);
            lines.push_back(someLabel + ":");
            {
                const std::string payloadName = state.temp("int.checked.value");
                state.namedValues[payloadName] = resultValue;
                state.valueTypes[payloadName] = baseType;
                constructChoiceValueAtAddress(
                    resultSlot, value.type, "Some",
                    {LirValue{payloadName, baseType, false}}, state, lines);
                state.namedValues.erase(payloadName);
                state.valueTypes.erase(payloadName);
            }
            lines.push_back("  br label %" + joinLabel);
            lines.push_back(noneLabel + ":");
            constructChoiceValueAtAddress(resultSlot, value.type, "None", {}, state, lines);
            lines.push_back("  br label %" + joinLabel);
            lines.push_back(joinLabel + ":");
            state.namedAddresses[*value.result] = resultSlot;
            state.namedValues.erase(*value.result);
            state.params.erase(*value.result);
            storeResultType();
            return;
        }
    }

    if ((baseType == "Array" || baseType == "Vec") &&
        (methodName == "span" || methodName == "try_span")) {
        // Span views (PRD section 22 point 4): span() covers the
        // whole owner; span(a, b) is the half-open range [a, b)
        // and traps when a > b or b > len in every mode (the same
        // silent llvm.trap as index bounds); try_span(a, b)
        // returns Maybe[Span[T]] and never traps. Vec shares the
        // %claw.buffer layout, so its span is buffer pointer +
        // length as a %claw.slice, exactly like String.as_str.
        if (!value.result.has_value()) {
            return;
        }
        const ParsedTypeName ownerType = parseTypeName(stripViewPrefix(receiverType));
        const bool isArray = baseType == "Array";
        if (ownerType.args.size() != (isArray ? 2u : 1u)) {
            throw std::runtime_error(
                "internal compiler error: native code generation expected " +
                std::string(isArray ? "Array[T, N]" : "Vec[T]") + " receiver for " +
                baseType + "." + methodName + ", got '" + receiverType + "'.");
        }
        const std::string elementType = ownerType.args.front();
        std::string ownerPointer;
        std::string ownerLength;
        if (isArray) {
            ownerPointer = ensureAddress(receiver, state, lines);
            ownerLength = ownerType.args[1];
        } else {
            ownerPointer = extractPointer(receiverValue, receiverType, state, lines);
            ownerLength = extractLength(receiverValue, receiverType, state, lines);
        }
        std::string start = "0";
        std::string length = ownerLength;
        std::string inRange;
        if (value.args.size() == 2) {
            start = ensureValue(value.args[0], state, lines);
            const std::string end = ensureValue(value.args[1], state, lines);
            const std::string ordered = state.temp("span.range.ordered");
            const std::string within = state.temp("span.range.within");
            inRange = state.temp("span.range.valid");
            lines.push_back("  " + ordered + " = icmp ule i64 " + start + ", " + end);
            lines.push_back("  " + within + " = icmp ule i64 " + end + ", " + ownerLength);
            lines.push_back("  " + inRange + " = and i1 " + ordered + ", " + within);
            length = state.temp("span.range.len");
            lines.push_back("  " + length + " = sub i64 " + end + ", " + start);
        }
        const auto makeSpan = [&]() {
            const std::string elementPointer = state.temp("span.range.ptr");
            lines.push_back(
                "  " + elementPointer + " = getelementptr inbounds " +
                llvmType(elementType) + ", ptr " + ownerPointer + ", i64 " + start);
            const std::string sliceBase = state.temp("span.range.base");
            const std::string result = state.temp("span.range.value");
            lines.push_back("  " + sliceBase + " = insertvalue %claw.slice poison, ptr " + elementPointer + ", 0");
            lines.push_back("  " + result + " = insertvalue %claw.slice " + sliceBase + ", i64 " + length + ", 1");
            return result;
        };
        if (methodName == "span") {
            // The LIR bounds-check instruction before this call
            // already trapped out-of-range bounds; inRange is
            // only consumed by try_span below.
            state.namedValues[*value.result] = makeSpan();
            state.namedAddresses.erase(*value.result);
            state.params.erase(*value.result);
            storeResultType();
            return;
        }
        const auto maybeLayout = abiLayoutForType(value.type);
        const std::string resultSlot = state.temp("span.try_span.addr");
        state.entryAllocas.push_back(
            "  " + resultSlot + " = alloca " + llvmType(value.type) + ", align " +
            std::to_string(maybeLayout.has_value() ? maybeLayout->align : 1));
        const std::string suffix = std::to_string(state.nextInlineBlock++);
        const std::string someLabel = "span.try_span.some." + suffix;
        const std::string noneLabel = "span.try_span.none." + suffix;
        const std::string joinLabel = "span.try_span.join." + suffix;
        lines.push_back("  br i1 " + inRange + ", label %" + someLabel +
                        ", label %" + noneLabel);
        lines.push_back(someLabel + ":");
        {
            const std::string payloadName = state.temp("span.try_span.value");
            state.namedValues[payloadName] = makeSpan();
            state.valueTypes[payloadName] = "Span[" + elementType + "]";
            constructChoiceValueAtAddress(
                resultSlot, value.type, "Some",
                {LirValue{payloadName, "Span[" + elementType + "]", false}}, state, lines);
            state.namedValues.erase(payloadName);
            state.valueTypes.erase(payloadName);
        }
        lines.push_back("  br label %" + joinLabel);
        lines.push_back(noneLabel + ":");
        constructChoiceValueAtAddress(resultSlot, value.type, "None", {}, state, lines);
        lines.push_back("  br label %" + joinLabel);
        lines.push_back(joinLabel + ":");
        state.namedAddresses[*value.result] = resultSlot;
        state.namedValues.erase(*value.result);
        state.params.erase(*value.result);
        storeResultType();
        return;
    }

    if (baseType == "Anchor" && methodName == "get") {
        if (!value.result.has_value()) {
            return;
        }
        state.namedAddresses[*value.result] = receiverValue;
        state.namedValues.erase(*value.result);
        state.params.erase(*value.result);
        storeResultType();
        return;
    }

    if (baseType == "Arena" &&
        (methodName == "alloc" || methodName == "try_alloc" ||
         methodName == "get" || methodName == "get_mut" ||
         methodName == "try_get" || methodName == "try_get_mut" ||
         methodName == "reset" || methodName == "len")) {
        const ParsedTypeName arenaType = parseTypeName(stripViewPrefix(receiverType));
        if (arenaType.args.size() != 1) {
            throw std::runtime_error(
                "The native backend requires Arena[T] with a payload type; "
                "the untyped Arena surface was removed.");
        }
        const std::string payloadType = arenaType.args.front();
        const std::string handle = receiverValue;
        if (methodName == "len") {
            if (!value.result.has_value()) {
                return;
            }
            const std::string symbol = quoteGlobal("claw.runtime.arena.len");
            addRuntimeDecl("declare i64 " + symbol + "(ptr)");
            const std::string result = localName(*value.result);
            lines.push_back("  " + result + " = call i64 " + symbol + "(ptr " + handle + ")");
            state.namedValues[*value.result] = result;
            state.namedAddresses.erase(*value.result);
            state.params.erase(*value.result);
            storeResultType();
            return;
        }
        if (methodName == "reset") {
            emitArenaDropPayloads(handle, payloadType, state, lines);
            const std::string symbol = quoteGlobal("claw.runtime.arena.reset");
            addRuntimeDecl("declare void " + symbol + "(ptr)");
            lines.push_back("  call void " + symbol + "(ptr " + handle + ")");
            return;
        }
        if (methodName == "alloc" || methodName == "try_alloc") {
            if (value.args.size() != 1) {
                throw std::runtime_error("internal compiler error: native code generation expected one argument for Arena." + methodName + ".");
            }
            const bool fallible = methodName == "try_alloc";
            const auto payloadLayout = abiLayoutForType(payloadType);
            if (!payloadLayout.has_value()) {
                throw std::runtime_error("The native backend does not yet support Arena payload type '" + payloadType + "'.");
            }
            const std::string lenSymbol = quoteGlobal("claw.runtime.arena.len");
            const std::string generationSymbol = quoteGlobal("claw.runtime.arena.generation");
            const std::string tagSymbol = quoteGlobal("claw.runtime.arena.tag");
            const std::string reserveSymbol = quoteGlobal(
                fallible ? "claw.runtime.arena.try_reserve" : "claw.runtime.arena.reserve");
            const std::string commitSymbol = quoteGlobal("claw.runtime.arena.commit");
            addRuntimeDecl("declare i64 " + lenSymbol + "(ptr)");
            addRuntimeDecl("declare i64 " + generationSymbol + "(ptr)");
            addRuntimeDecl("declare i64 " + tagSymbol + "(ptr)");
            addRuntimeDecl("declare ptr " + reserveSymbol + "(ptr)");
            addRuntimeDecl("declare void " + commitSymbol + "(ptr)");
            const std::string index = state.temp("arena.alloc.index");
            const std::string generation = state.temp("arena.alloc.generation");
            const std::string arenaTag = state.temp("arena.alloc.tag");
            const std::string slot = state.temp("arena.alloc.slot");
            lines.push_back("  " + index + " = call i64 " + lenSymbol + "(ptr " + handle + ")");
            lines.push_back("  " + generation + " = call i64 " + generationSymbol + "(ptr " + handle + ")");
            lines.push_back("  " + arenaTag + " = call i64 " + tagSymbol + "(ptr " + handle + ")");
            lines.push_back("  " + slot + " = call ptr " + reserveSymbol + "(ptr " + handle + ")");
            const auto makeId = [&]() {
                const std::string first = state.temp("arena.id.first");
                const std::string second = state.temp("arena.id.second");
                const std::string id = state.temp("arena.id");
                lines.push_back(
                    "  " + first + " = insertvalue { i64, i64, i64 } poison, i64 " + index + ", 0");
                lines.push_back(
                    "  " + second + " = insertvalue { i64, i64, i64 } " + first +
                    ", i64 " + generation + ", 1");
                lines.push_back(
                    "  " + id + " = insertvalue { i64, i64, i64 } " + second +
                    ", i64 " + arenaTag + ", 2");
                return id;
            };
            const auto storeAndCommit = [&]() {
                if (payloadLayout->size > 0 && llvmType(payloadType) != "void") {
                    const std::string operand = ensureValue(value.args.front(), state, lines);
                    storeValueToAddress(slot, payloadType, operand, payloadLayout->align, lines);
                }
                lines.push_back("  call void " + commitSymbol + "(ptr " + handle + ")");
            };
            if (!fallible) {
                storeAndCommit();
                if (value.result.has_value()) {
                    state.namedValues[*value.result] = makeId();
                    state.namedAddresses.erase(*value.result);
                    state.params.erase(*value.result);
                    storeResultType();
                }
                return;
            }
            if (!value.result.has_value()) {
                return;
            }
            const auto maybeLayout = abiLayoutForType(value.type);
            const std::string resultSlot = state.temp("arena.try_alloc.addr");
            state.entryAllocas.push_back(
                "  " + resultSlot + " = alloca " + llvmType(value.type) + ", align " +
                std::to_string(maybeLayout.has_value() ? maybeLayout->align : 1));
            const std::string allocated = state.temp("arena.try_alloc.ok");
            lines.push_back("  " + allocated + " = icmp ne ptr " + slot + ", null");
            const std::string suffix = std::to_string(state.nextInlineBlock++);
            const std::string someLabel = "arena.try_alloc.some." + suffix;
            const std::string noneLabel = "arena.try_alloc.none." + suffix;
            const std::string joinLabel = "arena.try_alloc.join." + suffix;
            lines.push_back("  br i1 " + allocated + ", label %" + someLabel + ", label %" + noneLabel);
            lines.push_back(someLabel + ":");
            storeAndCommit();
            {
                const std::string id = makeId();
                const std::string idName = state.temp("arena.try_alloc.id");
                state.namedValues[idName] = id;
                state.valueTypes[idName] = "Id[" + payloadType + "]";
                constructChoiceValueAtAddress(
                    resultSlot, value.type, "Some",
                    {LirValue{idName, "Id[" + payloadType + "]", false}}, state, lines);
                state.namedValues.erase(idName);
                state.valueTypes.erase(idName);
            }
            lines.push_back("  br label %" + joinLabel);
            lines.push_back(noneLabel + ":");
            if (typeHasOwnedDrop(payloadType)) {
                const std::string valueAddress = ensureAddress(value.args.front(), state, lines);
                emitOwnedDropAtAddress(payloadType, valueAddress, state, lines);
            }
            constructChoiceValueAtAddress(resultSlot, value.type, "None", {}, state, lines);
            lines.push_back("  br label %" + joinLabel);
            lines.push_back(joinLabel + ":");
            state.namedAddresses[*value.result] = resultSlot;
            state.namedValues.erase(*value.result);
            state.params.erase(*value.result);
            storeResultType();
            return;
        }
        // get / get_mut / try_get / try_get_mut over an Id[T] argument.
        if (value.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected one argument for Arena." + methodName + ".");
        }
        const std::string idValue = ensureValue(value.args.front(), state, lines);
        const std::string index = state.temp("arena.id.index");
        const std::string generation = state.temp("arena.id.generation");
        const std::string arenaTag = state.temp("arena.id.tag");
        lines.push_back("  " + index + " = extractvalue { i64, i64, i64 } " + idValue + ", 0");
        lines.push_back("  " + generation + " = extractvalue { i64, i64, i64 } " + idValue + ", 1");
        lines.push_back("  " + arenaTag + " = extractvalue { i64, i64, i64 } " + idValue + ", 2");
        if (methodName == "get" || methodName == "get_mut") {
            if (!value.result.has_value()) {
                return;
            }
            const std::string checkSymbol = quoteGlobal("claw.runtime.arena.check");
            addRuntimeDecl("declare ptr " + checkSymbol + "(ptr, i64, i64, i64, i64)");
            const std::string slot = state.temp("arena.get.slot");
            lines.push_back(
                "  " + slot + " = call ptr " + checkSymbol + "(ptr " + handle +
                ", i64 " + index + ", i64 " + generation + ", i64 " + arenaTag +
                ", i64 " + (releaseProfile ? "0" : "1") + ")");
            state.namedAddresses[*value.result] = slot;
            state.namedValues.erase(*value.result);
            state.params.erase(*value.result);
            storeResultType();
            return;
        }
        if (!value.result.has_value()) {
            return;
        }
        const std::string tryCheckSymbol = quoteGlobal("claw.runtime.arena.try_check");
        const std::string slotSymbol = quoteGlobal("claw.runtime.arena.slot");
        addRuntimeDecl("declare i64 " + tryCheckSymbol + "(ptr, i64, i64, i64)");
        addRuntimeDecl("declare ptr " + slotSymbol + "(ptr, i64)");
        const std::string errorCode = state.temp("arena.try_get.code");
        lines.push_back(
            "  " + errorCode + " = call i64 " + tryCheckSymbol + "(ptr " + handle +
            ", i64 " + index + ", i64 " + generation + ", i64 " + arenaTag + ")");
        const auto resultChoice = resolveChoiceType(value.type);
        if (!resultChoice.has_value()) {
            throw std::runtime_error("The native backend does not yet support Arena.try_get result type '" + value.type + "'.");
        }
        size_t okIndex = resultChoice->cases.size();
        size_t errIndex = resultChoice->cases.size();
        for (size_t i = 0; i < resultChoice->cases.size(); ++i) {
            if (resultChoice->cases[i].name == "Ok") {
                okIndex = i;
            } else {
                errIndex = i;
            }
        }
        const auto resultLayout = abiLayoutForType(value.type);
        const std::string resultSlot = state.temp("arena.try_get.addr");
        state.entryAllocas.push_back(
            "  " + resultSlot + " = alloca " + llvmType(value.type) + ", align " +
            std::to_string(resultLayout.has_value() ? resultLayout->align : 1));
        const auto constructResult = [&](size_t caseIndex, const std::string& payloadStore) {
            lines.push_back(
                "  store " + resultChoice->llvmTypeText + " zeroinitializer, ptr " +
                resultSlot + ", align " + std::to_string(resultChoice->alignBytes));
            const std::string tagPtr = state.temp("arena.try_get.tag.ptr");
            lines.push_back(
                "  " + tagPtr + " = getelementptr inbounds " + resultChoice->llvmTypeText +
                ", ptr " + resultSlot + ", i32 0, i32 0");
            lines.push_back(
                "  store i32 " + std::to_string(caseIndex) + ", ptr " + tagPtr +
                ", align " + std::to_string(resultChoice->tagSizeBytes));
            if (!payloadStore.empty()) {
                const std::string payloadPtr = state.temp("arena.try_get.payload.ptr");
                lines.push_back(
                    "  " + payloadPtr + " = getelementptr inbounds i8, ptr " + resultSlot +
                    ", i64 " + std::to_string(resultChoice->payloadOffsetBytes));
                lines.push_back("  store " + payloadStore + ", ptr " + payloadPtr + ", align 8");
            }
        };
        const std::string isOk = state.temp("arena.try_get.is_ok");
        lines.push_back("  " + isOk + " = icmp eq i64 " + errorCode + ", 0");
        const std::string suffix = std::to_string(state.nextInlineBlock++);
        const std::string okLabel = "arena.try_get.ok." + suffix;
        const std::string errLabel = "arena.try_get.err." + suffix;
        const std::string joinLabel = "arena.try_get.join." + suffix;
        lines.push_back("  br i1 " + isOk + ", label %" + okLabel + ", label %" + errLabel);
        lines.push_back(okLabel + ":");
        {
            const std::string slot = state.temp("arena.try_get.slot");
            lines.push_back(
                "  " + slot + " = call ptr " + slotSymbol + "(ptr " + handle +
                ", i64 " + index + ")");
            constructResult(okIndex, "ptr " + slot);
        }
        lines.push_back("  br label %" + joinLabel);
        lines.push_back(errLabel + ":");
        {
            const auto errorChoice = resolveChoiceType("ArenaError");
            const auto errorCaseIndex = [&](const char* name) {
                if (errorChoice.has_value()) {
                    for (size_t i = 0; i < errorChoice->cases.size(); ++i) {
                        if (errorChoice->cases[i].name == name) {
                            return i;
                        }
                    }
                }
                return size_t{0};
            };
            const std::string isStale = state.temp("arena.try_get.stale");
            const std::string isForeign = state.temp("arena.try_get.foreign");
            const std::string errorTagInner = state.temp("arena.try_get.error.tag.inner");
            const std::string errorTag = state.temp("arena.try_get.error.tag");
            lines.push_back("  " + isStale + " = icmp eq i64 " + errorCode + ", 1");
            lines.push_back("  " + isForeign + " = icmp eq i64 " + errorCode + ", 2");
            lines.push_back(
                "  " + errorTagInner + " = select i1 " + isForeign + ", i32 " +
                std::to_string(errorCaseIndex("ForeignId")) + ", i32 " +
                std::to_string(errorCaseIndex("OutOfBounds")));
            lines.push_back(
                "  " + errorTag + " = select i1 " + isStale + ", i32 " +
                std::to_string(errorCaseIndex("StaleId")) + ", i32 " + errorTagInner);
            const std::string errorType = llvmType("ArenaError");
            const std::string errorValue = state.temp("arena.try_get.error");
            lines.push_back(
                "  " + errorValue + " = insertvalue " + errorType +
                " poison, i32 " + errorTag + ", 0");
            constructResult(errIndex, errorType + " " + errorValue);
        }
        lines.push_back("  br label %" + joinLabel);
        lines.push_back(joinLabel + ":");
        state.namedAddresses[*value.result] = resultSlot;
        state.namedValues.erase(*value.result);
        state.params.erase(*value.result);
        storeResultType();
        return;
    }

    if (methodName == "as_str" && baseType == "String") {
        if (!value.result.has_value()) {
            return;
        }
        const std::string pointerValue = extractPointer(receiverValue, receiverType, state, lines);
        const std::string lengthValue = extractLength(receiverValue, receiverType, state, lines);
        const std::string sliceBase = state.temp("string.as_str.base");
        const std::string result = localName(*value.result);
        lines.push_back("  " + sliceBase + " = insertvalue %claw.slice poison, ptr " + pointerValue + ", 0");
        lines.push_back("  " + result + " = insertvalue %claw.slice " + sliceBase + ", i64 " + lengthValue + ", 1");
        state.namedValues[*value.result] = result;
        state.namedAddresses.erase(*value.result);
        state.params.erase(*value.result);
        storeResultType();
        return;
    }

    if (methodName == "clone" && baseType == "String") {
        if (!value.args.empty()) {
            throw std::runtime_error("internal compiler error: native code generation expected no arguments for String.clone.");
        }
        if (!value.result.has_value()) {
            return;
        }
        const std::string pointerValue = extractPointer(receiverValue, receiverType, state, lines);
        const std::string lengthValue = extractLength(receiverValue, receiverType, state, lines);
        const std::string capacityValue = state.temp("string.clone.capacity");
        lines.push_back("  " + capacityValue + " = extractvalue %claw.buffer " + receiverValue + ", 2");
        const std::string allocSymbol = quoteGlobal("claw.runtime.string.alloc");
        const std::string copySymbol = quoteGlobal("claw.runtime.string.copy");
        addRuntimeDecl("declare ptr " + allocSymbol + "(i64)");
        addRuntimeDecl("declare void " + copySymbol + "(ptr, ptr, i64)");
        const std::string data = state.temp("string.clone.data");
        lines.push_back("  " + data + " = call ptr " + allocSymbol + "(i64 " + capacityValue + ")");
        lines.push_back("  call void " + copySymbol + "(ptr " + data + ", ptr " + pointerValue + ", i64 " + lengthValue + ")");
        const std::string first = state.temp("string.clone.first");
        const std::string second = state.temp("string.clone.second");
        const std::string result = localName(*value.result);
        lines.push_back("  " + first + " = insertvalue %claw.buffer poison, ptr " + data + ", 0");
        lines.push_back("  " + second + " = insertvalue %claw.buffer " + first + ", i64 " + lengthValue + ", 1");
        lines.push_back("  " + result + " = insertvalue %claw.buffer " + second + ", i64 " + capacityValue + ", 2");
        state.namedValues[*value.result] = result;
        state.namedAddresses.erase(*value.result);
        state.params.erase(*value.result);
        storeResultType();
        return;
    }

    if (methodName == "len" && (baseType == "Str" || baseType == "String" || baseType == "Span" || baseType == "Vec")) {
        if (!value.result.has_value()) {
            return;
        }
        const std::string resultReg = localName(*value.result);
        const std::string lengthValue = extractLength(receiverValue, receiverType, state, lines);
        lines.push_back("  " + resultReg + " = add i64 0, " + lengthValue);
        storeResultType();
        return;
    }

    if (methodName == "is_empty" && (baseType == "Str" || baseType == "String" || baseType == "Span" || baseType == "Vec")) {
        if (!value.result.has_value()) {
            return;
        }
        const std::string resultReg = localName(*value.result);
        const std::string lengthValue = extractLength(receiverValue, receiverType, state, lines);
        lines.push_back("  " + resultReg + " = icmp eq i64 " + lengthValue + ", 0");
        storeResultType();
        return;
    }

    if (methodName == "capacity" && (baseType == "Vec" || baseType == "String")) {
        if (!value.result.has_value()) {
            return;
        }
        const std::string resultReg = localName(*value.result);
        const std::string capReg = state.temp(baseType == "String" ? "string.cap" : "vec.cap");
        lines.push_back("  " + capReg + " = extractvalue %claw.buffer " + receiverValue + ", 2");
        lines.push_back("  " + resultReg + " = add i64 0, " + capReg);
        storeResultType();
        return;
    }

    if (builtinTag == "Str.byte_at" || (baseType == "Str" && methodName == "byte_at")) {
        if (value.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected one argument for text.byte_at.");
        }
        if (!value.result.has_value()) {
            return;
        }
        const std::string indexValue = ensureValue(value.args[0], state, lines);
        const std::string pointerValue = extractPointer(receiverValue, receiverType, state, lines);
        const std::string elementPtr = state.temp("text.byte_at.ptr");
        lines.push_back("  " + elementPtr + " = getelementptr inbounds i8, ptr " + pointerValue + ", i64 " + indexValue);
        lines.push_back("  " + localName(*value.result) + " = load i8, ptr " + elementPtr);
        storeResultType();
        return;
    }

    if (builtinTag == "Str.first_byte" || (baseType == "Str" && methodName == "first_byte")) {
        if (!value.result.has_value()) {
            return;
        }
        const std::string pointerValue = extractPointer(receiverValue, receiverType, state, lines);
        lines.push_back("  " + localName(*value.result) + " = load i8, ptr " + pointerValue);
        storeResultType();
        return;
    }

    if (builtinTag == "Str.last_byte" || (baseType == "Str" && methodName == "last_byte")) {
        if (!value.result.has_value()) {
            return;
        }
        const std::string lengthValue = extractLength(receiverValue, receiverType, state, lines);
        const std::string indexValue = state.temp("text.last_byte.index");
        lines.push_back("  " + indexValue + " = sub i64 " + lengthValue + ", 1");
        const std::string pointerValue = extractPointer(receiverValue, receiverType, state, lines);
        const std::string elementPtr = state.temp("text.last_byte.ptr");
        lines.push_back("  " + elementPtr + " = getelementptr inbounds i8, ptr " + pointerValue + ", i64 " + indexValue);
        lines.push_back("  " + localName(*value.result) + " = load i8, ptr " + elementPtr);
        storeResultType();
        return;
    }

    if (builtinTag == "Str.slice" || (baseType == "Str" && methodName == "slice")) {
        if (value.args.size() != 2) {
            throw std::runtime_error("internal compiler error: native code generation expected two arguments for text.slice.");
        }
        if (!value.result.has_value()) {
            return;
        }
        const std::string startValue = ensureValue(value.args[0], state, lines);
        const std::string countValue = ensureValue(value.args[1], state, lines);
        const std::string pointerValue = extractPointer(receiverValue, receiverType, state, lines);
        const std::string slicePtr = state.temp("text.slice.ptr");
        lines.push_back("  " + slicePtr + " = getelementptr inbounds i8, ptr " + pointerValue + ", i64 " + startValue);
        const std::string sliceBase = state.temp("text.slice.base");
        lines.push_back("  " + sliceBase + " = insertvalue %claw.slice poison, ptr " + slicePtr + ", 0");
        lines.push_back("  " + localName(*value.result) + " = insertvalue %claw.slice " + sliceBase + ", i64 " + countValue + ", 1");
        storeResultType();
        return;
    }

    if (baseType == "Str" &&
        (methodName == "starts_with" || methodName == "ends_with" || methodName == "contains")) {
        if (value.args.size() != 1) {
            throw std::runtime_error("internal compiler error: native code generation expected one argument for Str." + methodName + ".");
        }
        if (!value.result.has_value()) {
            return;
        }
        const std::string receiverAddress = ensureAddress(receiver, state, lines);
        const std::string argumentAddress = ensureAddress(value.args.front(), state, lines);
        const std::string symbol = quoteGlobal("claw.runtime.str." + methodName);
        addRuntimeDecl("declare i1 " + symbol + "(ptr, ptr)");
        lines.push_back(
            "  " + localName(*value.result) + " = call i1 " + symbol +
            "(ptr " + receiverAddress + ", ptr " + argumentAddress + ")");
        storeResultType();
        return;
    }

    throw std::runtime_error("The native backend does not yet support builtin method '" + builtinTag + "'.");
}
} // namespace claw::codegen
