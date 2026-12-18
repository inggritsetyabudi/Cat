#include "backend/codegen/llvm_internal.h"

namespace claw::codegen {

std::string llvmFunctionLinkage(const SymbolLinkInfo& linkage) {
    switch (linkage.linkage) {
    case LinkageKind::Internal:
        return "internal ";
    case LinkageKind::Shared:
    case LinkageKind::Runtime:
    case LinkageKind::External:
        return {};
    }
    return {};
}

std::string LlvmEmitter::symbolForDirectCall(std::string_view callee) const {
    const auto directIt = functionsByName.find(std::string(callee));
    if (directIt != functionsByName.end()) {
        return quoteGlobal(directIt->second->linkage.symbol);
    }

    const std::string tail = tailSegment(callee);
    const auto tailIt = functionsByName.find(tail);
    if (tailIt != functionsByName.end()) {
        return quoteGlobal(tailIt->second->linkage.symbol);
    }

    throw std::runtime_error("Unable to resolve direct call target '" + std::string(callee) + "' in LLVM lowering.");
}

void LlvmEmitter::emitCallInst(const LirCallInst& value, FunctionState& state, std::vector<std::string>& lines) {
    if (value.kind == LirCallKind::Builtin) {
        emitBuiltinCall(value, state, lines);
        return;
    }

    const LirFunction* directTarget = nullptr;
    std::string calleeSymbol;
    switch (value.kind) {
    case LirCallKind::Direct:
    case LirCallKind::ModuleDirect:
        directTarget = lookupDirectFunction(value.callee);
        calleeSymbol = symbolForDirectCall(value.callee);
        break;
    case LirCallKind::Runtime:
        if (value.args.size() != 1) {
            throw std::runtime_error("LLVM lowering currently supports exactly one runtime call argument.");
        }
        calleeSymbol = runtimeSymbol(value.callee, value.args.front().type);
        break;
    case LirCallKind::External:
        calleeSymbol = externalSymbol(value);
        break;
    case LirCallKind::Builtin:
        throw std::runtime_error("LLVM lowering routed builtin call incorrectly for '" + value.callee + "'.");
    case LirCallKind::Foreign:
        throw std::runtime_error("LLVM lowering does not yet support foreign calls without typed contracts.");
    }

    std::vector<std::string> argTypes;
    std::vector<std::string> args;
    std::optional<std::string> resultSlot;

    if (directTarget != nullptr && usesIndirectAbi(directTarget->returnType, directTarget->returnPassKind)) {
        const std::string returnType = llvmType(directTarget->returnType);
        const auto returnLayout = abiLayoutForType(directTarget->returnType);
        const size_t returnAlign = returnLayout.has_value() ? returnLayout->align : 1;
        resultSlot = state.temp("call.ret.addr");
        state.entryAllocas.push_back("  " + *resultSlot + " = alloca " + returnType + ", align " + std::to_string(returnAlign));
        argTypes.push_back("ptr");
        args.push_back(*resultSlot);
    }

    for (size_t i = 0; i < value.args.size(); ++i) {
        const auto& arg = value.args[i];
        if (value.kind == LirCallKind::Runtime && usesRuntimePointerAbi(arg.type)) {
            argTypes.push_back(llvmRuntimeParamType(arg.type));
            args.push_back(ensureAddress(arg, state, lines));
            continue;
        }
        if (directTarget != nullptr && i < directTarget->params.size() && usesPointerAbi(directTarget->params[i].type, directTarget->params[i].passKind)) {
            argTypes.push_back("ptr");
            args.push_back(ensureAddress(arg, state, lines));
            continue;
        }
        argTypes.push_back(value.kind == LirCallKind::Runtime ? llvmRuntimeParamType(arg.type) : llvmType(arg.type));
        args.push_back(ensureValue(arg, state, lines));
    }
    std::ostringstream call;
    const std::string returnType = directTarget != nullptr ? llvmFunctionReturnType(*directTarget) : llvmType(value.type);
    if (value.result.has_value() && returnType != "void") {
        call << "  " << localName(*value.result) << " = ";
    } else {
        call << "  ";
    }
    call << "call " << returnType << " " << calleeSymbol << "(";
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            call << ", ";
        }
        call << argTypes[i] << " " << args[i];
    }
    call << ")";
    lines.push_back(call.str());

    if (!value.result.has_value()) {
        return;
    }
    state.valueTypes[*value.result] = value.type;
    if (resultSlot.has_value()) {
        state.namedAddresses[*value.result] = *resultSlot;
        state.namedValues.erase(*value.result);
        state.params.erase(*value.result);
        return;
    }
    if (returnType != "void") {
        state.namedValues[*value.result] = localName(*value.result);
    }
}

} // namespace claw::codegen
