#include "backend/codegen/llvm_internal.h"

namespace claw::codegen {

std::string LlvmEmitter::emitFunction(const LirFunction& fn) {
    if (!fn.typeParams.empty()) {
        // A generic template has no native body until
        // monomorphization lowering exists (PRD section 22 points
        // 1-2); reject by name instead of emitting it once.
        throw std::runtime_error(
            "The native backend does not yet support generic function '" +
            fn.name +
            "': generic monomorphization lowering is staged (frontend "
            "tracking only).");
    }
    FunctionState state{fn};
    for (const auto& block : fn.blocks) {
        for (const auto& inst : block.insts) {
            if (const auto* init = std::get_if<LirScanInitInst>(&inst)) {
                const std::string iterableBase =
                    canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(init->iterable.type)));
                if (iterableBase == "Range") {
                    ensureRangeIteratorState(
                        init->stateKey,
                        init->itemName,
                        init->indexName,
                        init->itemType,
                        state);
                } else {
                    ensureIteratorState(
                        init->stateKey,
                        init->itemName,
                        init->indexName,
                        init->itemType,
                        state);
                }
            } else if (const auto* iter = std::get_if<LirIterNextInst>(&inst)) {
                const std::string iterableBase =
                    canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(iter->iterable.type)));
                if (iterableBase == "Range") {
                    ensureRangeIteratorState(
                        block.label + "::" + iter->itemName,
                        iter->itemName,
                        iter->indexName,
                        iter->itemType,
                        state);
                } else {
                    ensureIteratorState(
                        block.label + "::" + iter->itemName,
                        iter->itemName,
                        iter->indexName,
                        iter->itemType,
                        state);
                }
            }
        }
    }

    for (const auto& block : fn.blocks) {
        for (const auto& inst : block.insts) {
            const auto* rangeView = std::get_if<LirStrRangeViewInst>(&inst);
            if (!rangeView || !rangeView->safeResult) {
                continue;
            }
            const auto layout = abiLayoutForType(rangeView->type);
            if (!layout.has_value()) {
                throw std::runtime_error("internal compiler error: native code generation could not resolve safe Str range result layout for '" +
                    rangeView->type + "'.");
            }
            const std::string address = state.temp(rangeView->result + ".str.range.maybe.addr");
            state.entryAllocas.push_back(
                "  " + address + " = alloca " + llvmType(rangeView->type) + ", align " +
                std::to_string(layout->align));
            state.namedAddresses[rangeView->result] = address;
            state.valueTypes[rangeView->result] = rangeView->type;
        }
    }

    std::ostringstream out;
    out << "define " << llvmFunctionLinkage(fn.linkage) << llvmFunctionReturnType(fn) << " "
        << quoteGlobal(fn.linkage.symbol) << "(";

    bool needsComma = false;
    if (usesIndirectAbi(fn.returnType, fn.returnPassKind)) {
        state.returnSlot = localName("ret.slot");
        out << "ptr " << *state.returnSlot;
        needsComma = true;
    }

    for (const auto& param : fn.params) {
        const bool pointerAbi = usesPointerAbi(param.type, param.passKind);
        const std::string paramName = pointerAbi
            ? localName("arg." + param.name + ".addr")
            : localName("arg." + param.name);
        state.valueTypes[param.name] = param.type;
        if (pointerAbi) {
            state.namedAddresses[param.name] = paramName;
        } else {
            state.params[param.name] = paramName;
        }

        if (needsComma) {
            out << ", ";
        }
        out << llvmParamAbiType(param) << " " << paramName;
        needsComma = true;
    }
    out << ") {\n";

    // Lower the complete body before writing entry storage: helpers may
    // discover fixed-size temporaries in any nested/synthetic block. Only
    // storage moves; stores, calls and ownership cleanup retain their order.
    std::vector<std::string> renderedBlocks;
    for (size_t blockIndex = 0; blockIndex < fn.blocks.size(); ++blockIndex) {
        const auto& block = fn.blocks[blockIndex];
        std::ostringstream blockOut;
        bool hasTerminator = false;
        std::vector<std::string> blockLines;
        state.currentBlockLabel = block.label;
        materializePendingBlockBindings(block.label, state, blockLines);

        for (const auto& inst : block.insts) {
            std::visit(Overloaded{
                [&](const LirObjectInst& value) {
                    const auto layout = abiLayoutForType(value.type);
                    const size_t align = layout.has_value() ? layout->align : 1;
                    const std::string bindingKey = value.bindingKey.empty() ? value.name : value.bindingKey;
                    std::string pointerName = localName(value.name + ".addr");
                    if (!state.allocatedLocalNames.insert(pointerName).second) {
                        do {
                            pointerName = state.temp(value.name + ".addr");
                        } while (!state.allocatedLocalNames.insert(pointerName).second);
                    }
                    state.stackPointers[bindingKey] = pointerName;
                    state.valueTypes[bindingKey] = value.type;
                    if (typeHasOwnedDrop(value.type)) {
                        state.uninitializedOwnedAggregates.insert(bindingKey);
                        state.initializedAggregateFields.erase(bindingKey);
                    }
                    if (isBorrowPointerObjectType(value.type)) {
                        state.borrowPointerObjects.insert(bindingKey);
                        state.entryAllocas.push_back("  " + pointerName + " = alloca ptr, align 8");
                    } else {
                        state.entryAllocas.push_back("  " + pointerName + " = alloca " + llvmType(value.type) + ", align " + std::to_string(align));
                    }
                },
                [&](const LirStoreInst& value) {
                    const std::string targetKey = value.targetBindingKey.empty()
                        ? value.target
                        : value.targetBindingKey;
                    if (value.throughBorrow) {
                        // Write the inner value through the borrow: a
                        // local borrow object holds the owner address
                        // in its ptr slot; an address parameter already
                        // is that address.
                        const std::string viewType = valueTypeForName(targetKey, state);
                        const std::string innerType = stripViewPrefix(viewType);
                        std::string ownerAddress;
                        if (const auto slotIt = state.stackPointers.find(targetKey);
                            slotIt != state.stackPointers.end() &&
                            state.borrowPointerObjects.contains(targetKey)) {
                            ownerAddress = state.temp("borrow.ptr");
                            blockLines.push_back(
                                "  " + ownerAddress + " = load ptr, ptr " +
                                slotIt->second + ", align 8");
                        } else if (const auto addrIt = state.namedAddresses.find(targetKey);
                                   addrIt != state.namedAddresses.end()) {
                            ownerAddress = addrIt->second;
                        } else {
                            throw std::runtime_error(
                                "internal compiler error: native code generation expected view storage for '" +
                                targetKey + "'.");
                        }
                        const auto layout = abiLayoutForType(innerType);
                        const size_t align = layout.has_value() ? layout->align : 1;
                        const std::string operand = ensureValue(value.value, state, blockLines);
                        storeValueToAddress(ownerAddress, innerType, operand, align, blockLines);
                        return;
                    }
                    const auto targetIt = state.stackPointers.find(targetKey);
                    if (targetIt == state.stackPointers.end()) {
                        throw std::runtime_error("internal compiler error: native code generation expected stack storage for '" + targetKey + "'.");
                    }
                    const std::string targetType = valueTypeForName(targetKey, state).empty()
                        ? value.value.type
                        : valueTypeForName(targetKey, state);
                    const auto layout = abiLayoutForType(targetType);
                    const size_t align = layout.has_value() ? layout->align : 1;
                    if (state.borrowPointerObjects.contains(targetKey)) {
                        const std::string ownerAddress = ensureAddress(value.value, state, blockLines);
                        blockLines.push_back("  store ptr " + ownerAddress + ", ptr " + targetIt->second + ", align 8");
                    } else {
                        const std::string operand = ensureValue(value.value, state, blockLines);
                        storeValueToAddress(targetIt->second, targetType, operand, align, blockLines);
                    }
                    state.uninitializedOwnedAggregates.erase(targetKey);
                    state.initializedAggregateFields.erase(targetKey);
                },
                [&](const LirReturnInst& value) {
                    if (state.returnSlot.has_value()) {
                        const auto layout = abiLayoutForType(fn.returnType);
                        const size_t align = layout.has_value() ? layout->align : 1;
                        const std::string operand = ensureValue(value.value, state, blockLines);
                        storeValueToAddress(*state.returnSlot, fn.returnType, operand, align, blockLines);
                        blockLines.push_back("  ret void");
                    } else {
                        const std::string returnType = llvmType(fn.returnType);
                        if (returnType == "void") {
                            blockLines.push_back("  ret void");
                        } else {
                            const std::string operand = ensureValue(value.value, state, blockLines);
                            blockLines.push_back("  ret " + returnType + " " + operand);
                        }
                    }
                    hasTerminator = true;
                },
                [&](const LirDiscardInst& value) {
                    (void)ensureValue(value.value, state, blockLines);
                },
                [&](const LirDropInst& value) {
                    const LirValue dropValue{value.name, value.type, false, value.bindingKey};
                    if (typeHasOwnedDrop(value.type)) {
                        const std::string address = ensureAddress(dropValue, state, blockLines);
                        emitOwnedDropAtAddress(value.type, address, state, blockLines);
                    } else {
                        blockLines.push_back("  ; drop " + value.name + " : " + value.type);
                    }
                },
                [&](const LirBranchInst& value) {
                    std::string operand = ensureValue(value.condition, state, blockLines);
                    std::string conditionType = llvmType(value.condition.type);
                    if (conditionType != "i1") {
                        const std::string compareReg = state.temp("cond");
                        blockLines.push_back("  " + compareReg + " = icmp ne " + conditionType + " " + operand + ", 0");
                        operand = compareReg;
                    }
                    blockLines.push_back("  br i1 " + operand + ", label %" + blockLabel(value.trueLabel) + ", label %" + blockLabel(value.falseLabel));
                    hasTerminator = true;
                },
                [&](const LirGotoInst& value) {
                    blockLines.push_back("  br label %" + blockLabel(value.targetLabel));
                    hasTerminator = true;
                },
                [&](const LirScanInitInst& value) {
                    emitScanInit(value, state, blockLines);
                },
                [&](const LirCallInst& value) {
                    if (value.safety == LirSafetyTag::UnsafeBoundary) {
                        if (!block.rawRegion.has_value()) {
                            throw std::runtime_error(
                                "internal compiler error: native code generation encountered unsafe-boundary call outside raw region: '" + value.callee + "'.");
                        }
                        blockLines.push_back("  ; unsafe_boundary " + value.callee + " [raw: " + *block.rawRegion + "]");
                    }
                    emitCallInst(value, state, blockLines);
                },
                [&](const LirUnaryInst& value) {
                    const std::string resultType = llvmType(value.type);
                    const std::string operand = ensureValue(value.operand, state, blockLines);
                    const std::string baseType = canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(value.type)));
                    std::ostringstream line;
                    line << "  " << localName(value.result) << " = ";
                    if (value.op == "-") {
                        if (isFloatingType(baseType)) {
                            line << "fneg " << resultType << " " << operand;
                        } else if (integerTypeBitWidth(baseType) != 0) {
                            // Negation defects on overflow in every mode
                            // (PRD section 22.13): signed MIN, or any
                            // nonzero unsigned value. A literal operand
                            // of magnitude 2^(width-1) is the spelling
                            // of MIN itself (-128_Int8), not a negation
                            // of a representable positive value, so it
                            // emits MIN directly without the check.
                            const bool isSigned = isSignedIntegerType(baseType);
                            const int bits = integerTypeBitWidth(baseType);
                            bool literalMinimum = false;
                            if (isSigned && value.operand.bindingKey.empty() &&
                                isIntegerLiteral(value.operand.text) &&
                                value.operand.text.front() != '-') {
                                const auto literal = frontend::numeric_literals::parseIntegerLiteralText(
                                    value.operand.text);
                                const std::string minMagnitude =
                                    integerMinText(bits, true).substr(1);
                                literalMinimum = literal.valid &&
                                    literal.magnitude == minMagnitude;
                            }
                            if (literalMinimum) {
                                line << "add " << resultType << " "
                                     << integerMinText(bits, true) << ", 0";
                            } else {
                                const std::string invalid = state.temp("neg.overflow");
                                blockLines.push_back(
                                    "  " + invalid + " = icmp " +
                                    std::string(isSigned ? "eq " : "ne ") + resultType +
                                    " " + operand + ", " +
                                    (isSigned ? integerMinText(bits, true)
                                              : std::string("0")));
                                emitDefectBranch(
                                    "claw.runtime.defect.integer_overflow",
                                    invalid, state, blockLines);
                                line << "sub " << resultType << " 0, " << operand;
                            }
                        } else {
                            line << "sub " << resultType << " 0, " << operand;
                        }
                    } else if (value.op.rfind("as:", 0) == 0) {
                        const std::string srcBase = canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(value.operand.type)));
                        const std::string srcType = llvmType(value.operand.type);
                        const bool srcFloat = isFloatingType(srcBase);
                        const bool dstFloat = isFloatingType(baseType);
                        const bool srcSigned = srcBase.rfind("Int",0)==0;
                        const bool dstSigned = baseType.rfind("Int",0)==0;
                        std::string opcode;
                        if (srcFloat && dstFloat) opcode = (srcType=="float" ? "fpext" : "fptrunc");
                        else if (srcFloat) opcode = dstSigned ? "fptosi" : "fptoui";
                        else if (dstFloat) opcode = srcSigned ? "sitofp" : "uitofp";
                        else {
                            auto bits = [](const std::string& t){ return t=="i8"?8:t=="i16"?16:t=="i32"?32:t=="i64"?64:t=="i128"?128:0; };
                            opcode = bits(resultType) < bits(srcType) ? "trunc" : (srcSigned ? "sext" : "zext");
                            if (bits(resultType) == bits(srcType)) opcode = "add";
                        }
                        if ((integerTypeBitWidth(srcBase) != 0 || srcBase == "Char") &&
                            integerTypeBitWidth(baseType) != 0) {
                            // Integer-to-integer `as` defects when the
                            // value is outside the target range, in
                            // every mode and either direction (PRD
                            // section 22.13), including same-width sign
                            // changes and a negative signed value cast
                            // to a wider unsigned type. Conversions
                            // that provably always fit emit no check.
                            // Char is an unsigned 32-bit scalar value.
                            const int srcBits = srcBase == "Char"
                                ? 32
                                : integerTypeBitWidth(srcBase);
                            const int dstBits = integerTypeBitWidth(baseType);
                            std::vector<std::string> conditions;
                            const auto compare = [&](const char* predicate,
                                                     const std::string& bound) {
                                const std::string condition = state.temp("cast.range");
                                blockLines.push_back(
                                    "  " + condition + " = icmp " + predicate + " " +
                                    srcType + " " + operand + ", " + bound);
                                conditions.push_back(condition);
                            };
                            if (dstSigned && srcSigned && dstBits < srcBits) {
                                compare("slt", integerMinText(dstBits, true));
                                compare("sgt", integerMaxText(dstBits, true));
                            } else if (dstSigned && !srcSigned && dstBits <= srcBits) {
                                compare("ugt", integerMaxText(dstBits, true));
                            } else if (!dstSigned && srcSigned) {
                                compare("slt", "0");
                                if (dstBits < srcBits) {
                                    compare("sgt", integerMaxText(dstBits, false));
                                }
                            } else if (!dstSigned && !srcSigned && dstBits < srcBits) {
                                compare("ugt", integerMaxText(dstBits, false));
                            }
                            if (!conditions.empty()) {
                                std::string invalid = conditions.front();
                                for (size_t i = 1; i < conditions.size(); ++i) {
                                    const std::string combined = state.temp("cast.invalid");
                                    blockLines.push_back(
                                        "  " + combined + " = or i1 " + invalid + ", " +
                                        conditions[i]);
                                    invalid = combined;
                                }
                                emitDefectBranch(
                                    "claw.runtime.defect.integer_overflow",
                                    invalid, state, blockLines);
                            }
                        }
                        if (srcFloat && !dstFloat) {
                            // Saturating cast (PRD section 20): clamp to the
                            // destination range, NaN -> 0, exactly like the
                            // direct backend. The intrinsic is exact for
                            // every width; a manual float clamp cannot
                            // represent the i64/u64/i128 bounds and would
                            // overflow fptosi/fptoui for narrow targets.
                            const std::string srcSuffix = srcType == "float" ? "f32" : "f64";
                            line << "call " << resultType << " @llvm." << opcode
                                 << ".sat." << resultType << "." << srcSuffix
                                 << "(" << srcType << " " << operand << ")";
                        } else if (opcode == "add") line << "add " << resultType << " " << operand << ", 0";
                        else line << opcode << " " << srcType << " " << operand << " to " << resultType;
                    } else if (value.op == "~") {
                        line << "xor " << resultType << " " << operand << ", -1";
                    } else if (value.op == "not") {
                        line << "xor i1 " << operand << ", true";
                    } else {
                        throw std::runtime_error("The native backend does not yet support unary op '" + value.op + "'.");
                    }
                    blockLines.push_back(line.str());
                    state.valueTypes[value.result] = value.type;
                    state.namedValues[value.result] = localName(value.result);
                },
                [&](const LirBinaryInst& value) {
                    const std::string resultType = llvmType(value.type);
                    const std::string operandType = llvmType(value.left.type);
                    const std::string left = ensureValue(value.left, state, blockLines);
                    const std::string right = ensureValue(value.right, state, blockLines);
                    const std::string baseType = canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(value.left.type)));
                    std::ostringstream line;
                    if (value.op == "range_exclusive" || value.op == "range_inclusive") {
                        const std::string withStart = state.temp("range.start");
                        const std::string withEnd = state.temp("range.end");
                        blockLines.push_back(
                            "  " + withStart + " = insertvalue " + resultType + " zeroinitializer, " +
                            operandType + " " + left + ", 0");
                        blockLines.push_back(
                            "  " + withEnd + " = insertvalue " + resultType + " " + withStart + ", " +
                            operandType + " " + right + ", 1");
                        blockLines.push_back(
                            "  " + localName(value.result) + " = insertvalue " + resultType + " " + withEnd +
                            ", i1 " + std::string(value.op == "range_inclusive" ? "true" : "false") + ", 2");
                        state.valueTypes[value.result] = value.type;
                        state.namedValues[value.result] = localName(value.result);
                        return;
                    }
                    if (value.op == "in") {
                        const std::string rangeType = llvmType(value.right.type);
                        const std::string start = state.temp("range.start");
                        const std::string end = state.temp("range.end");
                        const std::string inclusive = state.temp("range.inclusive");
                        const std::string aboveStart = state.temp("range.above.start");
                        const std::string belowExclusiveEnd = state.temp("range.below.exclusive.end");
                        const std::string belowInclusiveEnd = state.temp("range.below.inclusive.end");
                        const std::string belowEnd = state.temp("range.below.end");
                        const bool isUnsigned = isUnsignedIntegerType(baseType);
                        const std::string startPredicate = isUnsigned ? "uge" : "sge";
                        const std::string exclusivePredicate = isUnsigned ? "ult" : "slt";
                        const std::string inclusivePredicate = isUnsigned ? "ule" : "sle";
                        blockLines.push_back("  " + start + " = extractvalue " + rangeType + " " + right + ", 0");
                        blockLines.push_back("  " + end + " = extractvalue " + rangeType + " " + right + ", 1");
                        blockLines.push_back("  " + inclusive + " = extractvalue " + rangeType + " " + right + ", 2");
                        blockLines.push_back(
                            "  " + aboveStart + " = icmp " + startPredicate + " " + operandType + " " + left + ", " + start);
                        blockLines.push_back(
                            "  " + belowExclusiveEnd + " = icmp " + exclusivePredicate + " " + operandType + " " + left + ", " + end);
                        blockLines.push_back(
                            "  " + belowInclusiveEnd + " = icmp " + inclusivePredicate + " " + operandType + " " + left + ", " + end);
                        blockLines.push_back(
                            "  " + belowEnd + " = select i1 " + inclusive + ", i1 " + belowInclusiveEnd +
                            ", i1 " + belowExclusiveEnd);
                        blockLines.push_back(
                            "  " + localName(value.result) + " = and i1 " + aboveStart + ", " + belowEnd);
                        state.valueTypes[value.result] = value.type;
                        state.namedValues[value.result] = localName(value.result);
                        return;
                    }
                    if ((value.op == "eq" || value.op == "neq") && baseType == "Unit") {
                        // Unit has one value; equality is constant
                        // (PRD section 22 point 12).
                        blockLines.push_back(
                            "  " + localName(value.result) +
                            " = icmp eq i1 true, " +
                            (value.op == "eq" ? "true" : "false"));
                        state.valueTypes[value.result] = value.type;
                        state.namedValues[value.result] = localName(value.result);
                        return;
                    }
                    if ((value.op == "add" || value.op == "sub" || value.op == "mul") &&
                        integerTypeBitWidth(baseType) != 0) {
                        // Plain integer + - * defect on overflow in
                        // every mode (PRD section 22.13); float
                        // arithmetic below stays IEEE and unchecked.
                        const auto [wrapped, overflow] = emitIntegerOverflowIntrinsic(
                            value.op, baseType, operandType, left, right, state, blockLines);
                        emitDefectBranch(
                            "claw.runtime.defect.integer_overflow",
                            overflow, state, blockLines);
                        blockLines.push_back(
                            "  " + localName(value.result) + " = add " + resultType + " " +
                            wrapped + ", 0");
                        state.valueTypes[value.result] = value.type;
                        state.namedValues[value.result] = localName(value.result);
                        return;
                    }
                    std::string arithmeticRight = right;
                    std::string signedOverflow;
                    std::string signedMinimum;
                    std::string operationResult = localName(value.result);
                    if ((value.op == "div" || value.op == "rem") && !isFloatingType(baseType)) {
                        // All supported integer /, %, /= and %= paths meet here.
                        // Branch before LLVM can observe a zero divisor, including
                        // literal operands that would otherwise produce poison.
                        const std::string isZero = state.temp("div.zero");
                        const std::string failLabel = state.inlineLabel("div.zero");
                        const std::string okLabel = state.inlineLabel("div.ok");
                        const std::string defectSymbol = quoteGlobal("claw.runtime.defect.division_by_zero");
                        addRuntimeDecl("declare void " + defectSymbol + "() noreturn");
                        blockLines.push_back("  " + isZero + " = icmp eq " + operandType + " " + right + ", 0");
                        std::string invalidDivisor = isZero;
                        if (isSignedIntegerType(baseType)) {
                            signedMinimum = baseType == "Int8" ? "-128" :
                                baseType == "Int16" ? "-32768" :
                                baseType == "Int32" ? "-2147483648" :
                                baseType == "Int64" ? "-9223372036854775808" :
                                "-170141183460469231731687303715884105728";
                            const std::string isMin = state.temp("div.is.min");
                            const std::string isMinusOne = state.temp("div.is.minus.one");
                            signedOverflow = state.temp("div.overflow");
                            invalidDivisor = state.temp("div.invalid");
                            blockLines.push_back("  " + isMin + " = icmp eq " + operandType + " " + left + ", " + signedMinimum);
                            blockLines.push_back("  " + isMinusOne + " = icmp eq " + operandType + " " + right + ", -1");
                            blockLines.push_back("  " + signedOverflow + " = and i1 " + isMin + ", " + isMinusOne);
                            blockLines.push_back("  " + invalidDivisor + " = or i1 " + isZero + ", " + signedOverflow);
                            if (value.op == "rem") {
                                operationResult = state.temp("div.result");
                            }
                        }
                        // Neither zero nor MIN/-1 may reach LLVM integer
                        // division, even in statically dead IR. A zero
                        // divisor defects below; MIN / -1 is overflow
                        // and defects in every mode (PRD section
                        // 22.13), while MIN % -1 selects 0 below.
                        arithmeticRight = state.temp("div.safe.divisor");
                        blockLines.push_back("  " + arithmeticRight + " = select i1 " + invalidDivisor +
                            ", " + operandType + " 1, " + operandType + " " + right);
                        blockLines.push_back("  br i1 " + isZero + ", label %" + failLabel + ", label %" + okLabel);
                        blockLines.push_back(failLabel + ":");
                        blockLines.push_back("  call void " + defectSymbol + "()");
                        blockLines.push_back("  unreachable");
                        blockLines.push_back(okLabel + ":");
                        if (value.op == "div" && !signedOverflow.empty()) {
                            emitDefectBranch(
                                "claw.runtime.defect.integer_overflow",
                                signedOverflow, state, blockLines);
                        }
                    }
                    if (value.op == "shift_left" || value.op == "shift_right") {
                        // Overshift defects in every mode, exactly
                        // like the division guard above: neither a
                        // negative count nor a count at or beyond
                        // the width reaches the LLVM shift.
                        const std::string width =
                            (baseType == "Int8" || baseType == "UInt8") ? "8" :
                            (baseType == "Int16" || baseType == "UInt16") ? "16" :
                            (baseType == "Int32" || baseType == "UInt32") ? "32" :
                            (baseType == "Int128" || baseType == "UInt128") ? "128" : "64";
                        const std::string tooLarge = state.temp("shift.too.large");
                        const std::string failLabel = state.inlineLabel("shift.range");
                        const std::string okLabel = state.inlineLabel("shift.ok");
                        const std::string defectSymbol =
                            quoteGlobal("claw.runtime.defect.shift_out_of_range");
                        addRuntimeDecl("declare void " + defectSymbol + "() noreturn");
                        blockLines.push_back("  " + tooLarge + " = icmp uge " +
                                             operandType + " " + right + ", " + width);
                        std::string invalid = tooLarge;
                        if (isSignedIntegerType(baseType)) {
                            const std::string negative = state.temp("shift.negative");
                            invalid = state.temp("shift.invalid");
                            blockLines.push_back("  " + negative + " = icmp slt " +
                                                 operandType + " " + right + ", 0");
                            blockLines.push_back("  " + invalid + " = or i1 " +
                                                 tooLarge + ", " + negative);
                        }
                        arithmeticRight = state.temp("shift.safe.count");
                        blockLines.push_back("  " + arithmeticRight + " = select i1 " +
                                             invalid + ", " + operandType + " 0, " +
                                             operandType + " " + right);
                        blockLines.push_back("  br i1 " + invalid + ", label %" +
                                             failLabel + ", label %" + okLabel);
                        blockLines.push_back(failLabel + ":");
                        blockLines.push_back("  call void " + defectSymbol + "()");
                        blockLines.push_back("  unreachable");
                        blockLines.push_back(okLabel + ":");
                    }
                    line << "  " << operationResult << " = ";
                    if (value.op == "add") {
                        line << (isFloatingType(baseType) ? "fadd " : "add ") << resultType;
                    } else if (value.op == "sub") {
                        line << (isFloatingType(baseType) ? "fsub " : "sub ") << resultType;
                    } else if (value.op == "mul") {
                        line << (isFloatingType(baseType) ? "fmul " : "mul ") << resultType;
                    } else if (value.op == "div") {
                        if (isFloatingType(baseType)) {
                            line << "fdiv " << resultType;
                        } else {
                            line << (isSignedIntegerType(baseType) ? "sdiv " : "udiv ") << resultType;
                        }
                    } else if (value.op == "bit_and") {
                        line << "and " << resultType;
                    } else if (value.op == "bit_or") {
                        line << "or " << resultType;
                    } else if (value.op == "bit_xor") {
                        line << "xor " << resultType;
                    } else if (value.op == "shift_left") {
                        line << "shl " << resultType;
                    } else if (value.op == "shift_right") {
                        line << (isSignedIntegerType(baseType) ? "ashr " : "lshr ") << resultType;
                    } else if (value.op == "rem") {
                        line << (isSignedIntegerType(baseType) ? "srem " : "urem ") << resultType;
                    } else if (value.op == "eq" || value.op == "neq" || value.op == "lt" || value.op == "lte" || value.op == "gt" || value.op == "gte") {
                        if (baseType == "Id" && (value.op == "eq" || value.op == "neq")) {
                            // Id identity is (index, generation, tag).
                            std::string equal = state.temp("id.eq");
                            blockLines.push_back("  " + equal + " = icmp eq i1 true, true");
                            for (int field = 0; field < 3; ++field) {
                                const std::string leftField = state.temp("id.eq.left");
                                const std::string rightField = state.temp("id.eq.right");
                                const std::string fieldEqual = state.temp("id.eq.field");
                                const std::string nextEqual = state.temp("id.eq");
                                blockLines.push_back(
                                    "  " + leftField + " = extractvalue { i64, i64, i64 } " +
                                    left + ", " + std::to_string(field));
                                blockLines.push_back(
                                    "  " + rightField + " = extractvalue { i64, i64, i64 } " +
                                    right + ", " + std::to_string(field));
                                blockLines.push_back(
                                    "  " + fieldEqual + " = icmp eq i64 " + leftField +
                                    ", " + rightField);
                                blockLines.push_back(
                                    "  " + nextEqual + " = and i1 " + equal + ", " + fieldEqual);
                                equal = nextEqual;
                            }
                            if (value.op == "eq") {
                                blockLines.push_back(
                                    "  " + localName(value.result) + " = and i1 " + equal + ", true");
                            } else {
                                blockLines.push_back(
                                    "  " + localName(value.result) + " = xor i1 " + equal + ", true");
                            }
                            state.valueTypes[value.result] = value.type;
                            state.namedValues[value.result] = localName(value.result);
                            return;
                        }
                        if (baseType == "Str" || baseType == "Span") {
                            if (value.op == "eq" || value.op == "neq") {
                                const std::string equalSymbol = quoteGlobal("claw.runtime.str.eq");
                                addRuntimeDecl("declare i1 " + equalSymbol + "(ptr, ptr)");
                                const std::string addrLeft = state.temp("str.eq.left.addr");
                                const std::string addrRight = state.temp("str.eq.right.addr");
                                state.entryAllocas.push_back("  " + addrLeft + " = alloca %claw.slice, align 8");
                                blockLines.push_back("  store %claw.slice " + left + ", ptr " + addrLeft + ", align 8");
                                state.entryAllocas.push_back("  " + addrRight + " = alloca %claw.slice, align 8");
                                blockLines.push_back("  store %claw.slice " + right + ", ptr " + addrRight + ", align 8");
                                const std::string eqReg = (value.op == "eq") ? localName(value.result) : state.temp("str.eq.raw");
                                blockLines.push_back("  " + eqReg + " = call i1 " + equalSymbol + "(ptr " + addrLeft + ", ptr " + addrRight + ")");
                                if (value.op == "neq") {
                                    blockLines.push_back("  " + localName(value.result) + " = xor i1 " + eqReg + ", true");
                                }
                                state.valueTypes[value.result] = value.type;
                                state.namedValues[value.result] = localName(value.result);
                                return;
                            }
                            throw std::runtime_error("The native backend does not yet support order comparison for Str/Span.");
                        }

                        if (isFloatingType(baseType)) {
                            line << "fcmp ";
                            if (value.op == "eq") line << "oeq ";
                            else if (value.op == "neq") line << "une ";
                            else if (value.op == "lt") line << "olt ";
                            else if (value.op == "lte") line << "ole ";
                            else if (value.op == "gt") line << "ogt ";
                            else line << "oge ";
                        } else {
                            line << "icmp ";
                            if (value.op == "eq") line << "eq ";
                            else if (value.op == "neq") line << "ne ";
                            else if (value.op == "lt") line << (isSignedIntegerType(baseType) ? "slt " : "ult ");
                            else if (value.op == "lte") line << (isSignedIntegerType(baseType) ? "sle " : "ule ");
                            else if (value.op == "gt") line << (isSignedIntegerType(baseType) ? "sgt " : "ugt ");
                            else line << (isSignedIntegerType(baseType) ? "sge " : "uge ");
                        }
                        line << operandType;
                    } else {
                        throw std::runtime_error("The native backend does not yet support binary op '" + value.op + "'.");
                    }
                    line << " " << left << ", " << arithmeticRight;
                    blockLines.push_back(line.str());
                    if (!signedOverflow.empty() && value.op == "rem") {
                        // MIN % -1 is 0; MIN / -1 defected above.
                        blockLines.push_back("  " + localName(value.result) + " = select i1 " + signedOverflow +
                            ", " + resultType + " 0, " + resultType + " " + operationResult);
                    }
                    state.valueTypes[value.result] = value.type;
                    state.namedValues[value.result] = localName(value.result);
                },
                [&](const LirFieldInst& value) {
                    size_t fieldAlign = 1;
                    if (parseTypeName(value.object.type).base == "Tuple" || parseTypeName(value.object.type).base == "Array") {
                        const auto elementLayout = abiLayoutForType(value.type);
                        if (!elementLayout.has_value()) {
                            throw std::runtime_error("internal compiler error: native code generation could not resolve tuple element layout for '" + value.type + "'.");
                        }
                        fieldAlign = elementLayout->align;
                    } else {
                        const auto* layoutField = findShapeFieldLayout(value.object.type, value.field);
                        if (layoutField == nullptr) {
                            throw std::runtime_error("The native backend only supports field access on concrete shapes, got '" + value.object.type + "'.");
                        }
                        fieldAlign = layoutField->alignBytes;
                    }
                    const std::string fieldAddress = emitFieldAddress(value.object, value.field, state, blockLines);
                    state.valueTypes[value.result] = value.type;
                    if (value.address) {
                        state.namedAddresses[value.result] = fieldAddress;
                        state.namedValues.erase(value.result);
                        return;
                    }
                    blockLines.push_back(
                        "  " + localName(value.result) + " = load " + llvmType(value.type) + ", ptr " + fieldAddress +
                        ", align " + std::to_string(fieldAlign));
                    state.namedValues[value.result] = localName(value.result);
                },
                [&](const LirIndexInst& value) {
                    emitIndexLoad(value, state, blockLines);
                },
                [&](const LirStrRangeViewInst& value) {
                    emitStrRangeView(value, state, blockLines);
                },
                [&](const LirStoreIndexInst& value) {
                    emitIndexStore(value, state, blockLines);
                },
                [&](const LirPhiInst& value) {
                    state.valueTypes[value.result] = value.type;
                    blockLines.push_back("  ; phi " + value.result + " omitted during code generation");
                },
                [&](const LirDefectInst& value) {
                    needsTrap = true;
                    blockLines.push_back("  ; defect " + value.kind + " \"" + value.detail + "\"");
                    blockLines.push_back("  call void @llvm.trap()");
                    blockLines.push_back("  unreachable");
                    hasTerminator = true;
                },
                [&](const LirBoundsCheckInst& value) {
                    emitBoundsCheck(value, state, blockLines);
                },
                [&](const LirStoreFieldInst& value) {
                    emitStoreField(value, state, blockLines);
                },
                [&](const LirIterNextInst& value) {
                    emitIterNext(value, block.label, state, blockLines);
                    hasTerminator = true;
                },
                [&](const LirSwitchInst& value) {
                    emitSwitch(value, state, blockLines);
                    hasTerminator = true;
                },
                [&](const LirTryInst& value) {
                    if (emitTry(value, state, blockLines)) {
                        hasTerminator = true;
                    }
                },
                [&](const LirChoiceMakeInst& value) {
                    emitChoiceMakeInst(value, state, blockLines);
                },
                [&](const LirBreakInst& value) {
                    blockLines.push_back("  br label %" + blockLabel(value.targetLabel));
                    hasTerminator = true;
                },
                [&](const LirContinueInst& value) {
                    blockLines.push_back("  br label %" + blockLabel(value.targetLabel));
                    hasTerminator = true;
                }
            }, inst);
        }

        for (const auto& line : blockLines) {
            blockOut << line << "\n";
        }
        if (!hasTerminator) {
            const bool nextBlockAcceptsFallthrough =
                blockIndex + 1 < fn.blocks.size() &&
                std::find(
                    fn.blocks[blockIndex + 1].predecessors.begin(),
                    fn.blocks[blockIndex + 1].predecessors.end(),
                    block.label) != fn.blocks[blockIndex + 1].predecessors.end();
            if (nextBlockAcceptsFallthrough) {
                blockOut << "  br label %" << blockLabel(fn.blocks[blockIndex + 1].label) << "\n";
            } else if (llvmFunctionReturnType(fn) == "void") {
                blockOut << "  ret void\n";
            } else {
                blockOut << "  unreachable\n";
            }
        }
        renderedBlocks.push_back(blockOut.str());
    }
    for (size_t blockIndex = 0; blockIndex < fn.blocks.size(); ++blockIndex) {
        out << blockLabel(fn.blocks[blockIndex].label) << ":\n";
        if (blockIndex == 0) {
            for (const auto& allocation : state.entryAllocas) {
                out << allocation << "\n";
            }
        }
        out << renderedBlocks[blockIndex];
    }
    out << "}\n";
    return out.str();
}

} // namespace claw::codegen
