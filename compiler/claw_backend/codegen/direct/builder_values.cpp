#include "claw_backend/codegen/direct/builder_internal.h"

#include <llvm/ADT/APFloat.h>
#include <llvm/ADT/APInt.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <bit>
#include <cctype>
#include <cstdint>
#include <stdexcept>

namespace claw::codegen::direct {

std::string sanitize_local_name(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const char c : name) {
        if (c == '%') {
            continue;
        }
        out.push_back(
            (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '.')
                ? c
                : '_');
    }
    return out;
}

std::string sanitize_block_label(std::string_view label) {
    std::string out;
    out.reserve(label.size());
    for (const char c : label) {
        out.push_back(
            (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '.' ||
             c == '-')
                ? c
                : '_');
    }
    return out.empty() ? std::string("block") : out;
}

llvm::Constant* float_constant(
    llvm::LLVMContext& context, std::string_view text, std::string_view normalized_type) {
    const auto bits = float_literal_bits(text, normalized_type);
    if (!bits.has_value()) {
        throw std::runtime_error(
            "LLVM direct builder could not materialize float literal '" + std::string(text) + "'.");
    }
    if (normalized_type == "Float32") {
        const float value = std::bit_cast<float>(static_cast<std::uint32_t>(bits->first));
        return llvm::ConstantFP::get(context, llvm::APFloat(value));
    }
    const double value = std::bit_cast<double>(bits->first);
    return llvm::ConstantFP::get(context, llvm::APFloat(value));
}

llvm::Constant* integer_constant(
    llvm::LLVMContext& context, const IntegerLiteralValue& value, unsigned width) {
    llvm::APInt magnitude(width, value.magnitude, 10);
    if (value.negative) {
        magnitude = -magnitude;
    }
    return llvm::ConstantInt::get(context, magnitude);
}

std::string FunctionBuilder::temp_name(std::string_view prefix) {
    return sanitize_local_name(std::string(prefix) + "." + std::to_string(next_local++));
}

llvm::BasicBlock* FunctionBuilder::inline_block(std::string_view prefix) {
    const std::string label = sanitize_block_label(
        function.name + "." + std::string(prefix) + "." +
        std::to_string(next_inline_block++));
    return llvm::BasicBlock::Create(
        module_builder.context, label, llvm_function, next_original_block);
}

// Entry-block storage only; stores stay at their original location.
// Insert before the first non-alloca instruction so a spill discovered in
// a later block never lands after the entry terminator.
llvm::Value* FunctionBuilder::create_entry_alloca(
    llvm::Type* type, std::size_t align_bytes, const std::string& name) {
    llvm::BasicBlock& entry = llvm_function->getEntryBlock();
    auto insert_point = entry.begin();
    while (insert_point != entry.end() && llvm::isa<llvm::AllocaInst>(*insert_point)) {
        ++insert_point;
    }
    llvm::IRBuilder<llvm::NoFolder> alloca_builder(module_builder.context);
    alloca_builder.SetInsertPoint(&entry, insert_point);
    llvm::Value* alloca = alloca_builder.CreateAlloca(type, nullptr, name);
    llvm::cast<llvm::AllocaInst>(alloca)->setAlignment(llvm::Align(align_bytes));
    return alloca;
}

llvm::Value* FunctionBuilder::load_from_align(
    llvm::Value* address, std::string_view type_text, std::size_t align_bytes,
    const std::string& name) {
    llvm::LoadInst* load = builder.CreateLoad(abi_type(type_text), address, name);
    load->setAlignment(llvm::Align(align_bytes));
    return load;
}

llvm::Value* FunctionBuilder::load_from(
    llvm::Value* address, std::string_view type_text, const std::string& name) {
    const std::string stripped = strip_direct_ref(normalize_direct_type(type_text));
    return load_from_align(address, stripped, type_info(stripped).align_bytes, name);
}

void FunctionBuilder::store_to_align(
    llvm::Value* address, std::string_view type_text, std::size_t align_bytes,
    llvm::Value* value) {
    llvm::StoreInst* store = builder.CreateStore(value, address);
    store->setAlignment(llvm::Align(align_bytes));
}

void FunctionBuilder::store_to(
    llvm::Value* address, std::string_view type_text, llvm::Value* value) {
    const std::string stripped = strip_direct_ref(normalize_direct_type(type_text));
    store_to_align(address, stripped, type_info(stripped).align_bytes, value);
}

llvm::Value* FunctionBuilder::materialize_string_slice(const LirValue& value) {
    const std::string decoded = decode_string_literal_text(value.text).value_or("");
    llvm::GlobalVariable* global = module_builder.intern_string(decoded, decoded);
    auto* array_type = llvm::cast<llvm::ArrayType>(global->getValueType());
    llvm::Value* pointer = builder.CreateInBoundsGEP(
        array_type, global, {builder.getInt64(0), builder.getInt64(0)},
        temp_name("str.ptr"));
    llvm::Value* slice = builder.CreateInsertValue(
        llvm::PoisonValue::get(module_builder.slice_type), pointer, {0},
        temp_name("str.slice"));
    return builder.CreateInsertValue(
        slice, builder.getInt64(decoded.size()), {1}, temp_name("str.slice"));
}

std::string FunctionBuilder::effective_value_type(const LirValue& value) {
    if (value.type == "integer literal") return "Int32";
    if (value.type == "float literal") return "Float64";
    return normalize_direct_type(value.type);
}

llvm::Value* FunctionBuilder::materialize_for(
    const LirValue& value, std::string_view context_type) {
    const bool literal = is_string_literal_text(value.text) || value.text == "true" ||
        value.text == "false" || parse_integer_literal_value(value.text).has_value() ||
        is_float_literal_text(value.text);
    return materialize_value(
        value, literal ? std::string(context_type) : effective_value_type(value));
}

// Effective type is the admitted context type; literals adapt to it.
llvm::Value* FunctionBuilder::materialize_value(
    const LirValue& value, std::string_view effective_type) {
    const std::string effective = normalize_direct_type(effective_type);
    if (effective == "Unit" || value.isUnit) {
        // Stored Unit is a zero-size value; every Unit
        // materializes as the same [0 x i8] zeroinitializer, so
        // loads/stores/comparisons access 0 bytes and need no
        // special case (a zero-size shape value likewise loads
        // and stores its 0-byte aggregate). A Unit
        // function return never reaches here as a value (the call
        // binds no result).
        return llvm::Constant::getNullValue(abi_type("Unit"));
    }
    if (is_string_literal_text(value.text)) {
        return materialize_string_slice(value);
    }
    if (value.text == "true" || value.text == "false") {
        return builder.getInt1(value.text == "true");
    }
    if (const auto integer = parse_integer_literal_value(value.text); integer.has_value()) {
        const std::string stripped = strip_direct_ref(effective);
        if (is_direct_floating_type(stripped)) {
            return float_constant(module_builder.context, value.text, stripped);
        }
        return integer_constant(
            module_builder.context, *integer, direct_integer_bit_width(stripped));
    }
    if (is_float_literal_text(value.text)) {
        return float_constant(
            module_builder.context, value.text, strip_direct_ref(effective));
    }
    const std::string identity = binding_identity(value.bindingKey, value.text);
    if (const auto found = stack_slots_by_identity.find(identity);
        found != stack_slots_by_identity.end()) {
        if (borrow_pointer_objects.contains(identity)) {
            llvm::LoadInst* owner = builder.CreateLoad(
                llvm::PointerType::getUnqual(module_builder.context), found->second,
                temp_name("borrow.ptr"));
            owner->setAlignment(llvm::Align(8));
            return load_from(owner, effective, temp_name("load"));
        }
        return load_from(found->second, effective, temp_name("load"));
    }
    if (const auto found = values_by_identity.find(identity);
        found != values_by_identity.end()) {
        return found->second;
    }
    if (const auto found = addresses_by_identity.find(identity);
        found != addresses_by_identity.end()) {
        return load_from(found->second, effective, temp_name("load"));
    }
    if (value.bindingKey.empty()) {
        if (llvm::GlobalVariable* global =
                module_builder.static_global(function.moduleName, value.text)) {
            return load_from(global, effective, temp_name("load"));
        }
    }
    throw std::runtime_error(
        "LLVM direct builder could not materialize value '" + value.text +
        "' in function '" + function.name + "'.");
}

llvm::Value* FunctionBuilder::materialize_address(
    const LirValue& value, std::string_view declared_type) {
    const std::string identity = binding_identity(value.bindingKey, value.text);
    if (const auto found = stack_slots_by_identity.find(identity);
        found != stack_slots_by_identity.end()) {
        if (borrow_pointer_objects.contains(identity)) {
            llvm::LoadInst* owner = builder.CreateLoad(
                llvm::PointerType::getUnqual(module_builder.context), found->second,
                temp_name("borrow.ptr"));
            owner->setAlignment(llvm::Align(8));
            return owner;
        }
        return found->second;
    }
    if (const auto found = addresses_by_identity.find(identity);
        found != addresses_by_identity.end()) {
        return found->second;
    }
    if (is_direct_ref_type(normalize_direct_type(value.type))) {
        // A ref-typed SSA value whose borrow representation is
        // the owner's address (a `ref Array[T, N]` call result,
        // a returned `ref Choice`/`ref Shape` address, a
        // container/Pool header address) already names the
        // owner; spilling it would store the pointer into a
        // value slot and hand back the spill instead of the
        // owner. Other pointer-ABI pointees are different: a
        // `ref Anchor[T]` SSA value is the cell pointer itself,
        // not the address of the slot holding it, so it must
        // spill below like a header-copy ref result (ref
        // String, a struct SSA).
        const DirectTypeKind inner_kind = type_info(
            strip_direct_ref(normalize_direct_type(value.type))).kind;
        const bool address_representation =
            inner_kind == DirectTypeKind::Array ||
            inner_kind == DirectTypeKind::Shape ||
            inner_kind == DirectTypeKind::Choice ||
            inner_kind == DirectTypeKind::Vec ||
            inner_kind == DirectTypeKind::Set ||
            inner_kind == DirectTypeKind::Map ||
            inner_kind == DirectTypeKind::Queue ||
            inner_kind == DirectTypeKind::Pool;
        if (address_representation) {
            if (const auto found = values_by_identity.find(identity);
                found != values_by_identity.end() &&
                found->second->getType()->isPointerTy()) {
                return found->second;
            }
        }
    }
    if (value.bindingKey.empty() && !is_string_literal_text(value.text)) {
        if (llvm::GlobalVariable* global =
                module_builder.static_global(function.moduleName, value.text)) {
            return global;
        }
    }
    const std::string stripped = strip_direct_ref(normalize_direct_type(declared_type));
    const bool cacheable = !identity.empty() && !is_string_literal_text(value.text) &&
        value.text != "true" && value.text != "false" &&
        !parse_integer_literal_value(value.text).has_value() &&
        !is_float_literal_text(value.text);
    llvm::Value* operand = materialize_value(value, declared_type);
    llvm::BasicBlock* current_block = builder.GetInsertBlock();
    if (cacheable && operand != nullptr) {
        if (const auto found = spill_addresses_by_value.find(operand);
            found != spill_addresses_by_value.end() && found->second.first == current_block) {
            return found->second.second;
        }
    }
    llvm::Value* address = create_entry_alloca(
        abi_type(stripped), type_info(stripped).align_bytes, temp_name("addr"));
    store_to(address, stripped, operand);
    if (cacheable && operand != nullptr) {
        // Never erase the SSA value: a sibling branch must be able to
        // spill it again on its own path instead of loading this spill.
        spill_addresses_by_value[operand] = {current_block, address};
    }
    return address;
}

} // namespace claw::codegen::direct
