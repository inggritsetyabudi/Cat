#include "backend/codegen/llvm_internal.h"

namespace claw::codegen {

namespace {
// Identical per-module copies of the builtin Result/Maybe templates are
// not user duplicates (mirrors direct admission).
bool isSyntheticBuiltinChoice(const LirChoice& choice) {
    const auto caseIs = [](const LirChoiceCase& c, const char* name,
                           std::vector<std::string> payload) {
        return c.name == name && c.payloadTypes == payload;
    };
    if (choice.name == "Result") {
        return choice.typeParams == std::vector<std::string>{"T", "E"} &&
            choice.cases.size() == 2 && caseIs(choice.cases[0], "Ok", {"T"}) &&
            caseIs(choice.cases[1], "Fail", {"E"});
    }
    if (choice.name == "Maybe") {
        return choice.typeParams == std::vector<std::string>{"T"} &&
            choice.cases.size() == 2 && caseIs(choice.cases[0], "None", {}) &&
            caseIs(choice.cases[1], "Some", {"T"});
    }
    return false;
}

[[noreturn]] void rejectDuplicateSymbol(
    const char* kind, const std::string& name, const std::string& symbol) {
    // Identity is the module-qualified symbol; a duplicate symbol
    // means two modules share one module name (or hand-built LIR
    // redeclared the same declaration).
    throw std::runtime_error(
        std::string("duplicate ") + kind + " symbol '" + symbol +
        "'. Hint: two modules with the same module name cannot both "
        "define '" + name + "'; rename one module or one " + kind + ".");
}
} // namespace

void LlvmEmitter::collectDecls() {
    for (const auto& module : program.modules) {
        for (const auto& decl : module.decls) {
            std::visit(Overloaded{
                [&](const LirFunction& fn) {
                    if (!functionsBySymbol.emplace(fn.linkage.symbol, &fn).second) {
                        throw std::runtime_error(
                            "duplicate function symbol '" + fn.linkage.symbol +
                            "'. Hint: two modules with the same module name cannot both "
                            "define '" + fn.name + "'; rename one module or one function.");
                    }
                    // Same bare name in another module is a distinct
                    // identity; only identity-less bare resolution
                    // becomes ambiguous (nullptr sentinel).
                    if (const auto existing = functionsByName.find(fn.name);
                        existing != functionsByName.end()) {
                        existing->second = nullptr;
                    } else {
                        functionsByName.emplace(fn.name, &fn);
                    }
                },
                [&](const LirShape& shape) {
                    if (!shape.linkage.symbol.empty() &&
                        !shapesBySymbol.emplace(shape.linkage.symbol, &shape).second) {
                        rejectDuplicateSymbol("shape", shape.name, shape.linkage.symbol);
                    }
                    if (const auto existing = shapesByName.find(shape.name);
                        existing != shapesByName.end()) {
                        existing->second = nullptr;
                    } else {
                        shapesByName.emplace(shape.name, &shape);
                    }
                    std::unordered_map<std::string, size_t> fields;
                    for (size_t i = 0; i < shape.fields.size(); ++i) {
                        fields[shape.fields[i].name] = i;
                    }
                    if (!shape.linkage.symbol.empty()) {
                        shapeFieldIndices[shape.linkage.symbol] = fields;
                    }
                    shapeFieldIndices[shape.name] = fields;
                },
                [&](const LirChoice& choice) {
                    const auto existing = choicesByName.find(choice.name);
                    const bool identicalSyntheticCopy =
                        existing != choicesByName.end() &&
                        existing->second != nullptr &&
                        isSyntheticBuiltinChoice(*existing->second) &&
                        isSyntheticBuiltinChoice(choice);
                    if (!choice.linkage.symbol.empty() &&
                        !choicesBySymbol.emplace(choice.linkage.symbol, &choice).second &&
                        !identicalSyntheticCopy) {
                        rejectDuplicateSymbol("choice", choice.name, choice.linkage.symbol);
                    }
                    if (identicalSyntheticCopy) {
                        return;
                    }
                    if (existing != choicesByName.end()) {
                        existing->second = nullptr;
                    } else {
                        choicesByName.emplace(choice.name, &choice);
                    }
                },
                [&](const LirStatic& stat) {
                    if (!staticsBySymbol.emplace(stat.link.symbol, &stat).second) {
                        rejectDuplicateSymbol("static", stat.name, stat.link.symbol);
                    }
                    if (const auto existing = staticsByName.find(stat.name);
                        existing != staticsByName.end()) {
                        existing->second = nullptr;
                    } else {
                        staticsByName.emplace(stat.name, &stat);
                    }
                }
            }, decl);
        }
    }
}

const LirShape* LlvmEmitter::findShape(std::string_view base) const {
    if (const auto it = shapesBySymbol.find(std::string(base));
        it != shapesBySymbol.end()) {
        return it->second;
    }
    const auto it = shapesByName.find(std::string(base));
    return it != shapesByName.end() ? it->second : nullptr;
}

const LirChoice* LlvmEmitter::findChoice(std::string_view base) const {
    if (const auto it = choicesBySymbol.find(std::string(base));
        it != choicesBySymbol.end()) {
        return it->second;
    }
    const auto it = choicesByName.find(std::string(base));
    return it != choicesByName.end() ? it->second : nullptr;
}

const LirStatic* LlvmEmitter::findStatic(
    std::string_view moduleName, std::string_view name) const {
    if (!moduleName.empty()) {
        const std::string symbol =
            std::string(moduleName) + "::" + std::string(name);
        if (const auto it = staticsBySymbol.find(symbol);
            it != staticsBySymbol.end()) {
            return it->second;
        }
    }
    const auto it = staticsByName.find(std::string(name));
    return it != staticsByName.end() ? it->second : nullptr;
}

const LirFunction* LlvmEmitter::entryFunction() const {
    for (const auto& module : program.modules) {
        for (const auto& decl : module.decls) {
            if (const auto* fn = std::get_if<LirFunction>(&decl)) {
                if (fn->linkage.symbol == program.entrySymbol) {
                    return fn;
                }
            }
        }
    }
    return nullptr;
}

std::string LlvmEmitter::llvmType(const std::string& typeText) const {
    const std::string stripped = stripViewPrefix(typeText);
    const ParsedTypeName parsedType = parseTypeName(stripped);
    const std::string& base = parsedType.base;

    if (stripped == "Unit" || base == "Unit") return "void";
    if (stripped == "Bool" || base == "Bool") return "i1";
    if (stripped == "integer literal" || base == "integer literal") return "i32";
    if (stripped == "float literal" || base == "float literal") return "double";
    if (base == "Int8" || base == "UInt8") return "i8";
    if (base == "Int16" || base == "UInt16") return "i16";
    if (base == "Char" || base == "Int32" || base == "UInt32") return "i32";
    if (base == "Int64" || base == "UInt64" || base == "USize") return "i64";
    if (base == "Int128" || base == "UInt128") return "i128";
    if (base == "Float32") return "float";
    if (base == "Float64") return "double";
    if (base == "Str" || base == "Span") return "%claw.slice";
    if (base == "String" || base == "Vec") return "%claw.buffer";
    if (base == "Addr" || base == "RawPtr" || base == "RawMut" || base == "Fn" || base == "CStr" ||
        base == "OwnedCStr" || base == "Arena" || base == "Anchor" || base == "Map" ||
        base == "Set" || base == "Queue") {
        return "ptr";
    }
    if (base == "Id") {
        // Plain handle {index, generation, tag}.
        return "{ i64, i64, i64 }";
    }
    if (base == "ArenaError" && findChoice(base) == nullptr) {
        // Builtin error choice with no frontend declaration: tag only.
        return "{ i32 }";
    }

    if (base == "Tuple") {
        if (parsedType.args.empty()) {
            throw std::runtime_error("The native backend requires at least one element type for a tuple.");
        }
        std::ostringstream tupleType;
        tupleType << "{ ";
        for (size_t i = 0; i < parsedType.args.size(); ++i) {
            if (i > 0) {
                tupleType << ", ";
            }
            const std::string elementType = llvmType(parsedType.args[i]);
            tupleType << (elementType == "void" ? "[0 x i8]" : elementType);
        }
        tupleType << " }";
        return tupleType.str();
    }

    if (base == "Array") {
        const auto length = fixedArrayLengthFromType(stripped);
        const auto elementType = fixedArrayElementTypeFromType(stripped);
        if (!length.has_value() || !elementType.has_value()) {
            throw std::runtime_error("The native backend does not yet support general Array[T, N] element lowering (staged); only Array[Int32, N], Array[UInt8, N] and Array[Id[T], N] are lowered today.");
        }
        return "[" + std::to_string(*length) + " x " + llvmType(*elementType) + "]";
    }

    if (base == "Range") {
        if (parsedType.args.size() != 1) {
            throw std::runtime_error("The native backend requires one supported scalar type for Range.");
        }
        const std::string& elementType = parsedType.args.front();
        if (elementType != "Int8" && elementType != "Int16" && elementType != "Int32" &&
            elementType != "Int64" && elementType != "Int128" && elementType != "UInt8" && elementType != "UInt16" &&
            elementType != "UInt32" && elementType != "UInt64" && elementType != "UInt128" && elementType != "USize" &&
            elementType != "Char") {
            throw std::runtime_error("The native backend does not support Range[" + elementType + "].");
        }
        const std::string scalarType = llvmType(elementType);
        return "{ " + scalarType + ", " + scalarType + ", i1 }";
    }

    if (const LirShape* foundShape = findShape(base)) {
        const LirShape& shape = *foundShape;
        if (shape.typeParams.empty() && shape.layout.has_value() && !shape.layout->isTemplate) {
            return quoteType(shape.linkage.symbol);
        }
        if (!shape.typeParams.empty()) {
            const ParsedTypeName parsed = parseTypeName(stripped);
            if (parsed.args.size() != shape.typeParams.size()) {
                throw std::runtime_error(
                    "internal compiler error: native code generation expected " + std::to_string(shape.typeParams.size()) +
                    (shape.typeParams.size() == 1 ? " type argument for shape '" : " type arguments for shape '") +
                    base + "', got " + std::to_string(parsed.args.size()) + ".");
            }
            std::unordered_map<std::string, std::string> bindings;
            for (size_t i = 0; i < shape.typeParams.size(); ++i) {
                bindings[shape.typeParams[i]] = parsed.args[i];
            }
            std::ostringstream concreteType;
            concreteType << "{ ";
            for (size_t i = 0; i < shape.fields.size(); ++i) {
                if (i > 0) {
                    concreteType << ", ";
                }
                concreteType << llvmType(substituteTypeText(shape.fields[i].type, bindings));
            }
            concreteType << " }";
            return concreteType.str();
        }
    }
    if (const auto choice = resolveChoiceType(typeText); choice.has_value()) {
        return choice->llvmTypeText;
    }

    throw std::runtime_error("The native backend does not yet support type '" + typeText + "'.");
}

std::string LlvmEmitter::emitTypeDecls() const {
    std::ostringstream out;
    bool first = true;
    for (const auto& module : program.modules) {
        for (const auto& decl : module.decls) {
            if (const auto* shape = std::get_if<LirShape>(&decl)) {
                if (!shape->layout.has_value() || shape->layout->isTemplate || !shape->typeParams.empty()) {
                    continue;
                }
                if (!first) {
                    out << "\n";
                }
                first = false;
                out << quoteType(shape->linkage.symbol) << " = type { ";
                for (size_t i = 0; i < shape->fields.size(); ++i) {
                    if (i > 0) {
                        out << ", ";
                    }
                    out << llvmType(shape->fields[i].type);
                }
                out << " }\n";
            } else if (const auto* choice = std::get_if<LirChoice>(&decl)) {
                if (!choice->layout.has_value() || choice->layout->isTemplate || !choice->typeParams.empty()) {
                    continue;
                }
                if (!first) {
                    out << "\n";
                }
                first = false;
                out << quoteType(choice->linkage.symbol) << " = type { i32";
                const size_t paddingBytes = choice->layout->payloadOffsetBytes > choice->layout->tagSizeBytes
                    ? choice->layout->payloadOffsetBytes - choice->layout->tagSizeBytes
                    : 0;
                if (paddingBytes > 0) {
                    out << ", [" << paddingBytes << " x i8]";
                }
                if (choice->layout->payloadSizeBytes > 0) {
                    out << ", [" << choice->layout->payloadSizeBytes << " x i8]";
                }
                out << " }\n";
            }
        }
    }
    return out.str();
}

std::string LlvmEmitter::emitStaticGlobals() {
    std::ostringstream out;
    bool first = true;
    for (const auto& module : program.modules) {
        for (const auto& decl : module.decls) {
            if (const auto* stat = std::get_if<LirStatic>(&decl)) {
                if (!first) {
                    out << "\n";
                }
                first = false;
                
                std::string llvmVal;
                const std::string storageType = stripViewPrefix(stat->type);
                if (storageType == "Char" || storageType == "Int8" || storageType == "Int16" ||
                    storageType == "Int32" || storageType == "Int64" || storageType == "Int128" ||
                    storageType == "UInt8" || storageType == "UInt16" || storageType == "UInt32" ||
                    storageType == "UInt64" || storageType == "UInt128" || storageType == "USize") {
                    // The static value text is the literal as written
                    // (possibly hex/underscored/suffixed, possibly
                    // negated); normalize through the same integer
                    // literal parser expressions use.
                    const bool negative = !stat->value.empty() && stat->value.front() == '-';
                    const auto literal = frontend::numeric_literals::parseIntegerLiteralText(
                        negative ? stat->value.substr(1) : stat->value);
                    if (!literal.valid) {
                        throw std::runtime_error(
                            "internal compiler error: native code generation could not parse static '" + stat->name +
                            "' integer value '" + stat->value + "'.");
                    }
                    llvmVal = (negative ? "-" : "") + literal.magnitude;
                } else if (storageType == "Float32" || storageType == "Float64") {
                    llvmVal = llvmFloatConstant(stat->value, storageType);
                } else if (storageType == "Bool") {
                    llvmVal = stat->value == "true" ? "1" : "0";
                } else if (storageType == "Str") {
                    const auto& info = internString(stat->value);
                    llvmVal = "{ ptr " + info.globalName + ", i64 " + std::to_string(info.length) + " }";
                } else {
                    // Never invent a zero constant for an unsupported
                    // static type (maturity K15): sema rejects these,
                    // and reaching here is a lowering error, not a 0.
                    throw std::runtime_error(
                        "The native backend does not yet support static '" + stat->name +
                        "' of type '" + stat->type + "'.");
                }
                
                out << quoteGlobal(stat->link.symbol) << " = " << llvmFunctionLinkage(stat->link) 
                    << "constant " << llvmType(stat->type) << " " << llvmVal;
            }
        }
    }
    return out.str();
}

const StringConstantInfo& LlvmEmitter::internString(std::string_view literal) {
    // Keyed by decoded bytes: static Str values and string literals share
    // the quoted-literal representation, and different byte contents can
    // never collide on a spelling-based key.
    const std::string decoded = decodeStringLiteral(literal);
    const std::string& key = decoded;
    const auto it = stringPool.find(key);
    if (it != stringPool.end()) {
        return it->second;
    }

    StringConstantInfo info;
    info.globalName = "@.str." + std::to_string(stringPool.size());
    info.length = decoded.size();
    info.arrayType = "[" + std::to_string(info.length + 1) + " x i8]";
    stringPool.emplace(key, info);
    return stringPool.find(key)->second;
}

std::string LlvmEmitter::emitStringGlobals() {
    std::ostringstream out;
    bool first = true;
    const auto collectLiteral = [&](const LirValue& value) {
        if (isStringLiteral(value.text)) {
            internString(value.text);
        }
    };
    for (const auto& module : program.modules) {
        for (const auto& decl : module.decls) {
            if (const auto* fn = std::get_if<LirFunction>(&decl)) {
                for (const auto& block : fn->blocks) {
                    for (const auto& inst : block.insts) {
                        std::visit(Overloaded{
                            [&](const LirPhiInst& value) {
                                for (const auto& in : value.inputs) {
                                    collectLiteral(in.value);
                                }
                            },
                            [&](const LirStoreInst& value) {
                                collectLiteral(value.value);
                            },
                            [&](const LirStoreFieldInst& value) {
                                collectLiteral(value.object);
                                collectLiteral(value.value);
                            },
                            [&](const LirReturnInst& value) {
                                collectLiteral(value.value);
                            },
                            [&](const LirDiscardInst& value) {
                                collectLiteral(value.value);
                            },
                            [&](const LirBoundsCheckInst& value) {
                                for (const auto& arg : value.args) {
                                    collectLiteral(arg);
                                }
                            },
                            [&](const LirCallInst& value) {
                                for (const auto& arg : value.args) {
                                    collectLiteral(arg);
                                }
                            },
                            [&](const LirIterNextInst& value) {
                                collectLiteral(value.iterable);
                            },
                            [&](const LirScanInitInst& value) {
                                collectLiteral(value.iterable);
                            },
                            [&](const LirBranchInst& value) {
                                collectLiteral(value.condition);
                            },
                            [&](const LirSwitchInst& value) {
                                collectLiteral(value.value);
                            },
                            [&](const LirTryInst& value) {
                                collectLiteral(value.value);
                            },
                            [&](const LirChoiceMakeInst& value) {
                                for (const auto& payload : value.payloads) {
                                    collectLiteral(payload);
                                }
                            },
                            [&](const LirFieldInst& value) {
                                collectLiteral(value.object);
                            },
                            [&](const LirIndexInst& value) {
                                collectLiteral(value.object);
                                collectLiteral(value.index);
                            },
                            [&](const LirStoreIndexInst& value) {
                                collectLiteral(value.object);
                                collectLiteral(value.index);
                                collectLiteral(value.value);
                            },
                            [&](const LirUnaryInst& value) {
                                collectLiteral(value.operand);
                            },
                            [&](const LirBinaryInst& value) {
                                collectLiteral(value.left);
                                collectLiteral(value.right);
                            },
                            [&](const auto&) {}
                        }, inst);
                    }
                }
            }
        }
    }

    for (const auto& [decoded, info] : stringPool) {
        if (!first) {
            out << "\n";
        }
        first = false;
        out << info.globalName << " = private unnamed_addr constant " << info.arrayType
            << " c\"" << escapeLlvmBytes(decoded) << "\\00\"\n";
    }
    return out.str();
}

void LlvmEmitter::addRuntimeDecl(const std::string& decl) {
    if (runtimeDeclKeys.insert(decl).second) {
        runtimeDecls.push_back(decl);
    }
}

void LlvmEmitter::addExternalDecl(const std::string& decl) {
    if (externalDeclKeys.insert(decl).second) {
        externalDecls.push_back(decl);
    }
}

bool LlvmEmitter::usesRuntimePointerAbi(const std::string& argType) const {
    const std::string llvmArgType = llvmType(argType);
    // i128 passes by value, matching the C runtime __int128 parameter.
    return llvmArgType == "%claw.slice" || llvmArgType == "%claw.buffer";
}

std::string LlvmEmitter::llvmRuntimeParamType(const std::string& argType) const {
    if (argType == "Int8") return "i8 signext";
    if (argType == "UInt8") return "i8 zeroext";
    if (argType == "Int16") return "i16 signext";
    if (argType == "UInt16") return "i16 zeroext";
    return usesRuntimePointerAbi(argType) ? std::string("ptr") : llvmType(argType);
}
std::string LlvmEmitter::runtimeSymbol(std::string_view callee, const std::string& argType) {
    const std::string llvmArgType = llvmType(argType);
    std::string suffix;
    if ((callee == "print" || callee == "println") && argType == "UInt8") {
        suffix = "u8";
    } else if ((callee == "print" || callee == "println") && argType == "UInt16") {
        suffix = "u16";
    } else if ((callee == "print" || callee == "println") && argType == "UInt32") {
        suffix = "u32";
    } else if ((callee == "print" || callee == "println") && argType == "UInt64") {
        suffix = "u64";
    } else if ((callee == "print" || callee == "println") && argType == "USize") {
        suffix = "usize";
    } else if ((callee == "print" || callee == "println") && argType == "UInt128") {
        suffix = "u128";
    } else if (llvmArgType == "%claw.slice") {
        suffix = "slice";
    } else if (llvmArgType == "%claw.buffer") {
        suffix = "buffer";
    } else if (llvmArgType == "ptr") {
        suffix = "ptr";
    } else {
        suffix = llvmArgType;
    }
    std::replace(suffix.begin(), suffix.end(), '%', '_');
    std::replace(suffix.begin(), suffix.end(), '"', '_');
    std::replace(suffix.begin(), suffix.end(), '.', '_');
    const std::string symbol = quoteGlobal(std::string("claw.runtime.") + std::string(callee) + "." + suffix);
    addRuntimeDecl("declare void " + symbol + "(" + llvmRuntimeParamType(argType) + ")");
    return symbol;
}

std::string LlvmEmitter::externalSymbol(const LirCallInst& call) {
    if (!call.externalInfo.has_value()) {
        throw std::runtime_error("The native backend requires explicit external metadata for external calls.");
    }
    const auto& info = *call.externalInfo;
    if (info.fromForeignBlock) {
        throw std::runtime_error("The native backend does not yet support `foreign c` calls (frontend tracking only; lowering and linking are not implemented): '" + call.callee + "'.");
    }
    if (info.rawOnly || info.opaqueResult) {
        throw std::runtime_error("The native backend does not yet support raw-only or opaque external calls: '" + call.callee + "'.");
    }

    // Same safe external scalar boundary as direct admission
    // (maturity K8): Bool would be i1 here but _Bool is i8 in C, Char
    // and small ints need extension attributes, and aggregates have
    // no proven C ABI. Reject by name instead of emitting a wrong ABI.
    const auto safeExternalScalar = [](std::string_view typeText) {
        const std::string base = canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(typeText)));
        return base == "Int32" || base == "Int64" || base == "UInt32" || base == "UInt64" ||
            base == "USize" || base == "Float32" || base == "Float64";
    };
    if (stripViewPrefix(call.type) != "Unit" && !safeExternalScalar(call.type)) {
        throw std::runtime_error(
            "The native backend does not yet support external call '" + call.callee +
            "' return type '" + call.type + "' (safe external scalars only).");
    }
    std::vector<std::string> paramTypes;
    paramTypes.reserve(call.args.size());
    for (const auto& arg : call.args) {
        if (!safeExternalScalar(arg.type)) {
            throw std::runtime_error(
                "The native backend does not yet support external call '" + call.callee +
                "' argument type '" + arg.type + "' (safe external scalars only).");
        }
        paramTypes.push_back(llvmType(arg.type));
    }

    std::ostringstream decl;
    decl << "declare " << llvmType(call.type) << " " << quoteGlobal(info.linkageName) << "(";
    for (size_t i = 0; i < paramTypes.size(); ++i) {
        if (i > 0) {
            decl << ", ";
        }
        decl << paramTypes[i];
    }
    decl << ")";
    addExternalDecl(decl.str());
    return quoteGlobal(info.linkageName);
}

std::string LlvmEmitter::emitDeclarations() {
    std::ostringstream out;
    bool first = true;
    for (const auto& decl : runtimeDecls) {
        if (!first) {
            out << "\n";
        }
        first = false;
        out << decl;
    }
    for (const auto& decl : externalDecls) {
        if (!first) {
            out << "\n";
        }
        first = false;
        out << decl;
    }
    if (needsTrap) {
        if (!first) {
            out << "\n";
        }
        out << "declare void @llvm.trap()";
    }
    return out.str();
}

std::optional<AbiLayout> LlvmEmitter::abiLayoutForType(std::string_view typeText) const {
    const std::string stripped = trim(stripViewPrefix(typeText));
    const ParsedTypeName parsed = parseTypeName(stripped);
    const std::string& base = parsed.base;

    if (base == "Unit") return AbiLayout{0, 1};
    if (base == "Bool" || base == "Int8" || base == "UInt8") return AbiLayout{1, 1};
    if (base == "Int16" || base == "UInt16") return AbiLayout{2, 2};
    if (base == "Char" || base == "Int32" || base == "UInt32" || base == "Float32") return AbiLayout{4, 4};
    if (base == "Int64" || base == "UInt64" || base == "USize" || base == "Float64") {
        return AbiLayout{8, 8};
    }
    if (base == "Int128" || base == "UInt128") return AbiLayout{16, 16};
    if (base == "Str" || base == "Span") return AbiLayout{16, 8};
    if (base == "String" || base == "Vec") return AbiLayout{24, 8};
    if (base == "Array") {
        const auto length = fixedArrayLengthFromType(stripped);
        const size_t elementSize = fixedArrayElementSizeFromType(stripped);
        if (!length.has_value()) {
            return std::nullopt;
        }
        const auto byteSize = fixedArrayByteSize(*length, elementSize, defaultTargetSpec());
        if (!byteSize.has_value()) {
            return std::nullopt;
        }
        return AbiLayout{*byteSize, fixedArrayElementAlignFromType(stripped)};
    }
    if (base == "Addr" || base == "RawPtr" || base == "RawMut" || base == "Fn" || base == "CStr" ||
        base == "OwnedCStr" || base == "Arena" || base == "Anchor" || base == "Map" ||
        base == "Set" || base == "Queue") {
        return AbiLayout{8, 8};
    }
    if (base == "Id") return AbiLayout{24, 8};
    if (base == "ArenaError" && findChoice(base) == nullptr) return AbiLayout{4, 4};

    if (base == "Tuple") {
        if (parsed.args.empty()) {
            return std::nullopt;
        }
        size_t size = 0;
        size_t align = 1;
        for (const auto& elementType : parsed.args) {
            const auto elementLayout = abiLayoutForType(elementType);
            if (!elementLayout.has_value()) {
                return std::nullopt;
            }
            size = roundUpTo(size, elementLayout->align);
            size += elementLayout->size;
            align = std::max(align, elementLayout->align);
        }
        return AbiLayout{roundUpTo(size, align), align};
    }

    if (base == "Range") {
        if (parsed.args.size() != 1) {
            return std::nullopt;
        }
        const std::string& elementType = parsed.args.front();
        if (elementType != "Int8" && elementType != "Int16" && elementType != "Int32" &&
            elementType != "Int64" && elementType != "Int128" && elementType != "UInt8" && elementType != "UInt16" &&
            elementType != "UInt32" && elementType != "UInt64" && elementType != "UInt128" && elementType != "USize" &&
            elementType != "Char") {
            return std::nullopt;
        }
        const auto elementLayout = abiLayoutForType(elementType);
        if (!elementLayout.has_value()) {
            return std::nullopt;
        }
        const size_t align = std::max<size_t>(1, elementLayout->align);
        size_t size = 0;
        size = roundUpTo(size, elementLayout->align) + elementLayout->size;
        size = roundUpTo(size, elementLayout->align) + elementLayout->size;
        size += 1; // The trailing inclusive flag is an i1 with byte alignment.
        return AbiLayout{roundUpTo(size, align), align};
    }

    if (findShape(base) != nullptr) {
        if (const TypeLayoutInfo* layout = resolveShapeLayout(typeText)) {
            return AbiLayout{layout->sizeBytes, layout->alignBytes};
        }
    }

    if (const auto choice = resolveChoiceType(typeText); choice.has_value()) {
        return AbiLayout{choice->sizeBytes, choice->alignBytes};
    }

    return std::nullopt;
}

const TypeLayoutInfo* LlvmEmitter::resolveShapeLayout(std::string_view typeText) const {
    const ParsedTypeName parsed = parseTypeName(typeText);
    const LirShape* foundShape = findShape(parsed.base);
    if (foundShape == nullptr) {
        return nullptr;
    }

    const LirShape& shape = *foundShape;
    if (shape.typeParams.empty()) {
        return shape.layout.has_value() && !shape.layout->isTemplate ? &*shape.layout : nullptr;
    }
    if (parsed.args.size() != shape.typeParams.size()) {
        return nullptr;
    }

    const std::string key = parsed.base + "[" + joinTypeArgs(parsed.args) + "]";
    if (const auto found = concreteShapeLayouts.find(key); found != concreteShapeLayouts.end()) {
        return &found->second;
    }
    if (!concreteShapeLayoutsInProgress.insert(key).second) {
        return nullptr;
    }

    std::unordered_map<std::string, std::string> bindings;
    for (size_t i = 0; i < shape.typeParams.size(); ++i) {
        bindings[shape.typeParams[i]] = parsed.args[i];
    }

    TypeLayoutInfo layout;
    layout.typeName = std::string(typeText);
    layout.repr = "claw-internal";
    layout.abi = "claw";
    layout.kind = TypeLayoutKind::Aggregate;
    layout.ffiStable = false;
    layout.alignBytes = 1;
    for (const auto& field : shape.fields) {
        const std::string fieldType = substituteTypeText(field.type, bindings);
        const auto fieldLayout = abiLayoutForType(fieldType);
        if (!fieldLayout.has_value()) {
            concreteShapeLayoutsInProgress.erase(key);
            return nullptr;
        }
        const size_t offset = roundUpTo(layout.sizeBytes, fieldLayout->align);
        layout.fields.push_back(LayoutFieldInfo{
            field.name,
            ResolvedType{},
            offset,
            fieldLayout->size,
            fieldLayout->align,
        });
        layout.sizeBytes = offset + fieldLayout->size;
        layout.alignBytes = std::max(layout.alignBytes, fieldLayout->align);
    }
    layout.sizeBytes = roundUpTo(layout.sizeBytes, layout.alignBytes);

    concreteShapeLayoutsInProgress.erase(key);
    const auto [stored, _] = concreteShapeLayouts.emplace(key, std::move(layout));
    return &stored->second;
}

std::optional<ConcreteChoiceInfo> LlvmEmitter::resolveChoiceType(std::string_view typeText) const {
    const ParsedTypeName parsed = parseTypeName(typeText);
    const auto* choice = findChoice(parsed.base);
    if (choice == nullptr) {
        if (parsed.base == "ArenaError" && parsed.args.empty()) {
            // Builtin error choice when the frontend emits no
            // declaration: three payload-less cases, tag only. A
            // declared ArenaError resolves through the normal path.
            ConcreteChoiceInfo info;
            info.typeText = "ArenaError";
            info.llvmTypeText = "{ i32 }";
            info.tagSizeBytes = 4;
            info.payloadOffsetBytes = 4;
            info.payloadSizeBytes = 0;
            info.sizeBytes = 4;
            info.alignBytes = 4;
            for (const char* name : {"StaleId", "ForeignId", "OutOfBounds"}) {
                ConcreteChoiceCaseInfo caseInfo;
                caseInfo.name = name;
                info.cases.push_back(std::move(caseInfo));
            }
            return info;
        }
        return std::nullopt;
    }
    if (!choice->layout.has_value()) {
        return std::nullopt;
    }

    ConcreteChoiceInfo info;
    info.typeText = trim(stripViewPrefix(typeText));
    info.tagSizeBytes = choice->layout->tagSizeBytes == 0 ? 4 : choice->layout->tagSizeBytes;

    if (choice->typeParams.empty()) {
        if (choice->layout->isTemplate) {
            return std::nullopt;
        }
        info.llvmTypeText = quoteType(choice->linkage.symbol);
        info.payloadOffsetBytes = choice->layout->payloadOffsetBytes;
        info.payloadSizeBytes = choice->layout->payloadSizeBytes;
        info.sizeBytes = choice->layout->sizeBytes;
        info.alignBytes = choice->layout->alignBytes;
        info.cases.reserve(choice->cases.size());
        for (size_t i = 0; i < choice->cases.size(); ++i) {
            ConcreteChoiceCaseInfo caseInfo;
            caseInfo.name = choice->cases[i].name;
            caseInfo.payloadTypes = choice->cases[i].payloadTypes;
            if (i < choice->layout->variants.size()) {
                caseInfo.layout = choice->layout->variants[i];
            }
            info.cases.push_back(std::move(caseInfo));
        }
        return info;
    }

    if (parsed.args.size() != choice->typeParams.size()) {
        throw std::runtime_error(
            "internal compiler error: native code generation expected " + std::to_string(choice->typeParams.size()) +
            (choice->typeParams.size() == 1 ? " type argument for choice '" : " type arguments for choice '") +
            parsed.base + "', got " + std::to_string(parsed.args.size()) + ".");
    }

    std::unordered_map<std::string, std::string> bindings;
    for (size_t i = 0; i < choice->typeParams.size(); ++i) {
        bindings[choice->typeParams[i]] = parsed.args[i];
    }

    size_t maxPayloadSize = 0;
    size_t maxPayloadAlign = 1;
    info.cases.reserve(choice->cases.size());
    for (const auto& item : choice->cases) {
        ConcreteChoiceCaseInfo caseInfo;
        caseInfo.name = item.name;
        size_t nextOffset = 0;
        size_t variantAlign = 1;
        for (size_t payloadIndex = 0; payloadIndex < item.payloadTypes.size(); ++payloadIndex) {
            const std::string payloadType = substituteTypeText(item.payloadTypes[payloadIndex], bindings);
            // Borrow payloads store the owner's address (one pointer
            // slot), not a copy of the inner value.
            const auto layout = isBorrowPayloadType(payloadType)
                ? std::optional<AbiLayout>{AbiLayout{8, 8}}
                : abiLayoutForType(payloadType);
            if (!layout.has_value()) {
                throw std::runtime_error(
                    "The native backend does not yet support payload type '" + payloadType +
                    "' in concrete choice '" + info.typeText + "'.");
            }
            nextOffset = roundUpTo(nextOffset, layout->align);
            caseInfo.payloadTypes.push_back(payloadType);
            caseInfo.layout.payloadFields.push_back(LayoutFieldInfo{
                "payload" + std::to_string(payloadIndex),
                ResolvedType{},
                nextOffset,
                layout->size,
                layout->align,
            });
            nextOffset += layout->size;
            variantAlign = std::max(variantAlign, layout->align);
        }
        caseInfo.layout.name = item.name;
        caseInfo.layout.payloadSizeBytes = roundUpTo(nextOffset, variantAlign);
        caseInfo.layout.payloadAlignBytes = variantAlign;
        maxPayloadSize = std::max(maxPayloadSize, caseInfo.layout.payloadSizeBytes);
        maxPayloadAlign = std::max(maxPayloadAlign, caseInfo.layout.payloadAlignBytes);
        info.cases.push_back(std::move(caseInfo));
    }

    info.alignBytes = std::max(info.tagSizeBytes, maxPayloadAlign);
    info.payloadOffsetBytes = roundUpTo(info.tagSizeBytes, maxPayloadAlign);
    info.payloadSizeBytes = maxPayloadSize;
    info.sizeBytes = roundUpTo(info.payloadOffsetBytes + info.payloadSizeBytes, info.alignBytes);
    info.llvmTypeText = choiceStorageType(info.tagSizeBytes, info.payloadOffsetBytes, info.payloadSizeBytes);
    for (auto& item : info.cases) {
        item.layout.payloadOffsetBytes = info.payloadOffsetBytes;
    }
    return info;
}

bool LlvmEmitter::usesIndirectAbi(std::string_view, AbiPassKind passKind) const {
    return passKind == AbiPassKind::Indirect;
}

bool LlvmEmitter::usesBorrowPointerAbi(std::string_view typeText, AbiPassKind passKind) const {
    const std::string baseType = canonicalBackendTypeBase(stripGenericArgs(stripViewPrefix(typeText)));
#if defined(_WIN32)
    // The emitter selects its native Windows target with this same platform macro.
    // Win64 passes a 16-byte C aggregate by address, so borrowed Span and Str
    // parameters use that ABI form even when their slice layout classifies Direct.
    if (baseType == "Span" || baseType == "Str") {
        return true;
    }
#endif
    if (passKind != AbiPassKind::Borrow) {
        return false;
    }
    // A borrowed Vec carries the owner's buffer-header address, not a
    // by-value copy: push/try_push/pop write ptr/len/cap back into
    // the owner slot, and a copy would lose the growth.
    // (Mirrors direct_param_is_address in the direct backend.)
    if (baseType == "Vec" || findShape(baseType) != nullptr ||
        findChoice(baseType) != nullptr) {
        return true;
    }
    // A ref mut scalar view must carry the owner's address so
    // assignment writes through; a by-value copy would lose the store.
    // (Mirrors direct_param_is_address in the direct backend.)
    const std::string trimmedType = trim(typeText);
    if (trimmedType.rfind("ref mut ", 0) == 0 &&
        (baseType == "Bool" || baseType == "Char" ||
         isSignedIntegerType(baseType) || isUnsignedIntegerType(baseType) ||
         isFloatingType(baseType))) {
        return true;
    }
    return false;
}

bool LlvmEmitter::isBorrowPointerObjectType(std::string_view typeText) const {
    return stripViewPrefix(typeText) != trim(typeText);
}

bool LlvmEmitter::usesPointerAbi(std::string_view typeText, AbiPassKind passKind) const {
    return usesIndirectAbi(typeText, passKind) || usesBorrowPointerAbi(typeText, passKind);
}

std::string LlvmEmitter::llvmParamAbiType(const LirParam& param) const {
    return usesPointerAbi(param.type, param.passKind) ? std::string("ptr") : llvmType(param.type);
}

std::string LlvmEmitter::llvmFunctionReturnType(const LirFunction& fn) const {
    return usesIndirectAbi(fn.returnType, fn.returnPassKind) ? std::string("void") : llvmType(fn.returnType);
}

const LirFunction* LlvmEmitter::lookupDirectFunction(
    std::string_view callee, std::string_view calleeSymbol) const {
    if (!calleeSymbol.empty()) {
        const auto found = functionsBySymbol.find(std::string(calleeSymbol));
        return found != functionsBySymbol.end() ? found->second : nullptr;
    }
    const auto directIt = functionsByName.find(std::string(callee));
    if (directIt != functionsByName.end()) {
        return directIt->second;
    }

    const std::string tail = tailSegment(callee);
    const auto tailIt = functionsByName.find(tail);
    if (tailIt != functionsByName.end()) {
        return tailIt->second;
    }
    return nullptr;
}

} // namespace claw::codegen
