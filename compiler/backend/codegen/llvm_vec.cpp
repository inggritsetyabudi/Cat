#include "llvm_internal.h"

#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace claw::codegen {

// Vec push/try_push/pop (ratified 2026-12-19, PRD section 2) on the
// text path, mirroring the direct builder: reserve/try_reserve grow
// the buffer header in the owner's slot geometrically and return the
// element slot, the element store is typed here, commit publishes it;
// pop_slot moves len down and the element loads out of the slot.
// try_push is Maybe[T]: None when stored, Some(value) when allocation
// failed. pop is Maybe[T]: Some(element), None when empty.
bool LlvmEmitter::emitVecGrowthCall(
    const LirCallInst& value, FunctionState& state, std::vector<std::string>& lines) {
    const std::string tag = value.builtinTag.value_or("");
    if (tag != "Vec.push" && tag != "Vec.try_push" && tag != "Vec.pop") {
        return false;
    }
    if (!value.builtinReceiver.has_value()) {
        throw std::runtime_error(
            "internal compiler error: native code generation expected an explicit "
            "builtin receiver value for '" + value.callee + "'.");
    }
    const LirValue& receiver = *value.builtinReceiver;
    const ParsedTypeName vecType = parseTypeName(stripViewPrefix(receiver.type));
    static const std::unordered_set<std::string> plainScalarElements = {
        "Bool", "Char", "Int8", "Int16", "Int32", "Int64", "Int128",
        "UInt8", "UInt16", "UInt32", "UInt64", "UInt128", "USize",
        "Float32", "Float64"};
    if (vecType.base != "Vec" || vecType.args.size() != 1 ||
        !(plainScalarElements.contains(vecType.args.front()) ||
          isCollectionElementTypeText(vecType.args.front()))) {
        throw std::runtime_error(
            "LLVM lowering expected a Vec over a plain scalar or Id[T] element for " +
            tag + ", got '" + receiver.type + "'.");
    }
    const std::string elementType = vecType.args.front();
    const auto elementLayout = abiLayoutForType(elementType);
    if (!elementLayout.has_value()) {
        throw std::runtime_error(
            "LLVM lowering does not yet support Vec element type '" + elementType + "'.");
    }
    // Growth writes the buffer header back into the owner slot, so the
    // receiver must already resolve to a real address; a spilled copy
    // would lose the growth and free the old buffer twice.
    const auto buffer = tryAddressOfValue(receiver, state, lines);
    if (!buffer.has_value()) {
        throw std::runtime_error(
            "native code generation could not resolve a mutable Vec place for '" +
            receiver.text +
            "'; bind the Vec to a `var` or pass `ref mut` so growth reaches the owner.");
    }
    const std::string elemSize = std::to_string(elementLayout->size);
    const std::string elemAlign = std::to_string(elementLayout->align);
    const std::string commitSymbol = quoteGlobal("claw.runtime.vec.commit");

    if (tag == "Vec.push") {
        if (value.args.size() != 1) {
            throw std::runtime_error(
                "internal compiler error: native code generation expected one "
                "argument for Vec.push.");
        }
        const std::string reserveSymbol = quoteGlobal("claw.runtime.vec.reserve");
        addRuntimeDecl("declare ptr " + reserveSymbol + "(ptr, i64, i64)");
        addRuntimeDecl("declare void " + commitSymbol + "(ptr)");
        const std::string slot = state.temp("vec.push.slot");
        lines.push_back(
            "  " + slot + " = call ptr " + reserveSymbol + "(ptr " + *buffer +
            ", i64 " + elemSize + ", i64 " + elemAlign + ")");
        const std::string operand = ensureValue(value.args.front(), state, lines);
        storeValueToAddress(slot, elementType, operand, elementLayout->align, lines);
        lines.push_back("  call void " + commitSymbol + "(ptr " + *buffer + ")");
        return true;
    }

    if (!value.result.has_value()) {
        return true;
    }
    const bool falliblePush = tag == "Vec.try_push";
    if (value.args.size() != (falliblePush ? 1u : 0u)) {
        throw std::runtime_error(
            "internal compiler error: native code generation expected " +
            std::string(falliblePush ? "one argument" : "no arguments") + " for " +
            tag + ".");
    }
    const std::string slotSymbol = quoteGlobal(
        falliblePush ? "claw.runtime.vec.try_reserve" : "claw.runtime.vec.pop_slot");
    addRuntimeDecl(
        "declare ptr " + slotSymbol + "(ptr, i64" + (falliblePush ? ", i64" : "") + ")");
    if (falliblePush) {
        addRuntimeDecl("declare void " + commitSymbol + "(ptr)");
    }
    const std::string slot = state.temp(falliblePush ? "vec.try_push.slot" : "vec.pop.slot");
    lines.push_back(
        "  " + slot + " = call ptr " + slotSymbol + "(ptr " + *buffer + ", i64 " +
        elemSize + (falliblePush ? ", i64 " + elemAlign : "") + ")");
    const auto maybeLayout = abiLayoutForType(value.type);
    const std::string resultSlot = state.temp("vec.growth.addr");
    state.entryAllocas.push_back(
        "  " + resultSlot + " = alloca " + llvmType(value.type) + ", align " +
        std::to_string(maybeLayout.has_value() ? maybeLayout->align : 1));
    const std::string hasSlot = state.temp("vec.growth.ok");
    lines.push_back("  " + hasSlot + " = icmp ne ptr " + slot + ", null");
    const std::string suffix = std::to_string(state.nextInlineBlock++);
    const std::string slotLabel = "vec.growth.slot." + suffix;
    const std::string emptyLabel = "vec.growth.empty." + suffix;
    const std::string joinLabel = "vec.growth.join." + suffix;
    lines.push_back(
        "  br i1 " + hasSlot + ", label %" + slotLabel + ", label %" + emptyLabel);
    lines.push_back(slotLabel + ":");
    if (falliblePush) {
        const std::string operand = ensureValue(value.args.front(), state, lines);
        storeValueToAddress(slot, elementType, operand, elementLayout->align, lines);
        lines.push_back("  call void " + commitSymbol + "(ptr " + *buffer + ")");
        constructChoiceValueAtAddress(resultSlot, value.type, "None", {}, state, lines);
    } else {
        // Move the element out; plain scalar and Id[T] elements carry
        // no drop glue, so the load is the whole transfer.
        const std::string elementValue = loadValueFromAddress(
            slot, elementType, elementLayout->align, state, lines);
        const std::string elementName = state.temp("vec.pop.element");
        state.namedValues[elementName] = elementValue;
        state.valueTypes[elementName] = elementType;
        constructChoiceValueAtAddress(
            resultSlot, value.type, "Some",
            {LirValue{elementName, elementType, false}}, state, lines);
        state.namedValues.erase(elementName);
        state.valueTypes.erase(elementName);
    }
    lines.push_back("  br label %" + joinLabel);
    lines.push_back(emptyLabel + ":");
    if (falliblePush) {
        constructChoiceValueAtAddress(
            resultSlot, value.type, "Some", {value.args.front()}, state, lines);
    } else {
        constructChoiceValueAtAddress(resultSlot, value.type, "None", {}, state, lines);
    }
    lines.push_back("  br label %" + joinLabel);
    lines.push_back(joinLabel + ":");
    state.namedAddresses[*value.result] = resultSlot;
    state.namedValues.erase(*value.result);
    state.params.erase(*value.result);
    state.valueTypes[*value.result] = value.type;
    return true;
}

} // namespace claw::codegen
