#include "claw_backend/codegen/direct/builder_internal.h"

#include "claw_backend/codegen/direct/types.h"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>

#include <stdexcept>
#include <utility>

namespace claw::codegen::direct {

DirectTypeInfo ModuleBuilder::type_info(std::string_view normalized_type) {
    auto resolved = resolve_direct_type(program, normalized_type);
    if (!resolved.has_value()) {
        throw std::runtime_error(
            "internal compiler error: unsupported type reached native code generation: '" +
            std::string(normalized_type) + "'.");
    }
    return *resolved;
}

llvm::Type* ModuleBuilder::abi_type(std::string_view normalized_type) {
    return llvm_type(strip_direct_ref(normalize_direct_type(normalized_type)));
}

llvm::Type* ModuleBuilder::slot_abi_type(std::string_view normalized_type) {
    const std::string stripped =
        strip_direct_ref(normalize_direct_type(normalized_type));
    if (direct_is_zero_size(type_info(stripped))) {
        // One-byte dummy slot (direct_slot_stride, admission.h):
        // addressing only. The value load/store still uses the
        // zero-size abi_type and accesses 0 bytes, so the dummy
        // byte is never read or written as a value, and no
        // distinct-address promise is made to the program.
        return llvm::Type::getInt8Ty(context);
    }
    return abi_type(stripped);
}

llvm::Type* ModuleBuilder::llvm_type(std::string_view normalized_type) {
    const std::string normalized = normalize_direct_type(normalized_type);
    if (const auto found = llvm_types_by_name.find(normalized);
        found != llvm_types_by_name.end()) {
        return found->second;
    }
    const DirectTypeInfo info = type_info(normalized);
    llvm::Type* result = nullptr;
    switch (info.kind) {
    case DirectTypeKind::Unit:
    case DirectTypeKind::Bool:
    case DirectTypeKind::Integer:
    case DirectTypeKind::Float:
    case DirectTypeKind::Str:
    case DirectTypeKind::String:
        result = direct_llvm_type(context, normalized, slice_type, buffer_type);
        break;
    case DirectTypeKind::Anchor:
    case DirectTypeKind::Arena:
    case DirectTypeKind::Ref:
        result = llvm::PointerType::getUnqual(context);
        break;
    case DirectTypeKind::Id:
        // Plain handle {index, generation, tag}.
        result = llvm::StructType::get(
            context, {llvm::Type::getInt64Ty(context),
                      llvm::Type::getInt64Ty(context),
                      llvm::Type::getInt64Ty(context)});
        break;
    case DirectTypeKind::Tuple:
    case DirectTypeKind::Shape: {
        std::vector<llvm::Type*> elements;
        for (const DirectFieldInfo& field : info.fields) {
            // A zero-size field's abi_type is already 0 bytes
            // (Unit [0 x i8], an empty shape {}, a shape of only
            // zero-size fields), so it sits at its layout offset
            // with no dummy byte inside the aggregate; the dummy
            // stride exists only for container slots.
            elements.push_back(abi_type(field.type));
        }
        if (!info.named_struct.empty()) {
            llvm::StructType* named = llvm::StructType::create(context, info.named_struct);
            named_structs_by_symbol[info.named_struct] = named;
            llvm_types_by_name[normalized] = named;
            named->setBody(elements);
            return named;
        }
        result = llvm::StructType::get(context, elements);
        break;
    }
    case DirectTypeKind::Choice: {
        std::vector<llvm::Type*> elements = {llvm::Type::getInt32Ty(context)};
        const std::size_t padding = info.payload_offset_bytes > info.tag_size_bytes
            ? info.payload_offset_bytes - info.tag_size_bytes
            : 0;
        if (padding > 0) {
            elements.push_back(
                llvm::ArrayType::get(llvm::Type::getInt8Ty(context), padding));
        }
        if (info.payload_size_bytes > 0) {
            elements.push_back(llvm::ArrayType::get(
                llvm::Type::getInt8Ty(context), info.payload_size_bytes));
        }
        if (!info.named_struct.empty()) {
            llvm::StructType* named = llvm::StructType::create(context, info.named_struct);
            named_structs_by_symbol[info.named_struct] = named;
            llvm_types_by_name[normalized] = named;
            named->setBody(elements);
            return named;
        }
        result = llvm::StructType::get(context, elements);
        break;
    }
    case DirectTypeKind::Range: {
        llvm::Type* element = abi_type(info.element_type);
        result = llvm::StructType::get(
            context, {element, element, llvm::Type::getInt1Ty(context)});
        break;
    }
    case DirectTypeKind::Array:
        result = llvm::ArrayType::get(
            slot_abi_type(info.element_type), info.array_length);
        break;
    case DirectTypeKind::Pool:
        // Inline storage: header {tag, generation, len} then the
        // capacity slots; natural struct layout puts the slots at
        // round_up(24, align(T)), matching the frontend layout.
        result = llvm::StructType::get(
            context,
            {llvm::Type::getInt64Ty(context), llvm::Type::getInt64Ty(context),
             llvm::Type::getInt64Ty(context),
             llvm::ArrayType::get(
                 slot_abi_type(info.element_type), info.array_length)});
        break;
    case DirectTypeKind::Fn:
        // Closure fat pointer {code, env}.
        result = llvm::StructType::get(
            context, {llvm::PointerType::getUnqual(context),
                      llvm::PointerType::getUnqual(context)});
        break;
    case DirectTypeKind::Span:
        result = slice_type;
        break;
    case DirectTypeKind::Vec:
    case DirectTypeKind::Set:
    case DirectTypeKind::Map:
    case DirectTypeKind::Queue:
        // One buffer header {ptr, len, cap} for every owned
        // heap container; the element/pair type only decides
        // the slot stride and drop glue.
        result = buffer_type;
        break;
    }
    llvm_types_by_name[normalized] = result;
    return result;
}

// Interning is keyed by decoded bytes: two different byte contents can
// never share a global, whatever literal spelling produced them.
llvm::GlobalVariable* ModuleBuilder::intern_string(
    const std::string& key, const std::string& bytes) {
    if (const auto found = string_globals_by_key.find(key);
        found != string_globals_by_key.end()) {
        return found->second;
    }
    auto* array_type = llvm::ArrayType::get(llvm::Type::getInt8Ty(context), bytes.size() + 1);
    auto* initializer = llvm::ConstantDataArray::getString(context, bytes, true);
    auto* global = new llvm::GlobalVariable(
        *module, array_type, true, llvm::GlobalValue::PrivateLinkage, initializer,
        ".str." + std::to_string(string_globals_by_key.size()));
    global->setUnnamedAddr(llvm::GlobalValue::UnnamedAddr::Global);
    string_globals_by_key.emplace(key, global);
    return global;
}

llvm::Function* ModuleBuilder::runtime_function(
    const std::string& symbol, llvm::Type* return_type,
    const std::vector<llvm::Type*>& param_types) {
    if (const auto found = runtime_functions_by_symbol.find(symbol);
        found != runtime_functions_by_symbol.end()) {
        return found->second;
    }
    auto* function_type = llvm::FunctionType::get(return_type, param_types, false);
    auto* function = llvm::Function::Create(
        function_type, llvm::GlobalValue::ExternalLinkage, symbol, module.get());
    runtime_functions_by_symbol.emplace(symbol, function);
    return function;
}

llvm::Function* ModuleBuilder::runtime_print_function(
    std::string_view callee, std::string_view effective_type) {
    const std::string symbol = runtime_print_symbol(callee, effective_type);
    llvm::Type* param_type = runtime_print_uses_pointer(effective_type)
        ? llvm::PointerType::getUnqual(context)
        : llvm_type(effective_type);
    llvm::Function* function =
        runtime_function(symbol, llvm::Type::getVoidTy(context), {param_type});
    if (runtime_print_is_signext(effective_type)) {
        function->addParamAttr(0, llvm::Attribute::SExt);
    }
    if (runtime_print_is_zeroext(effective_type)) {
        function->addParamAttr(0, llvm::Attribute::ZExt);
    }
    return function;
}

llvm::Function* ModuleBuilder::division_by_zero_function() {
    llvm::Function* function = runtime_function(
        "claw.runtime.defect.division_by_zero", llvm::Type::getVoidTy(context), {});
    function->addFnAttr(llvm::Attribute::NoReturn);
    return function;
}

llvm::Function* ModuleBuilder::shift_out_of_range_function() {
    llvm::Function* function = runtime_function(
        "claw.runtime.defect.shift_out_of_range", llvm::Type::getVoidTy(context), {});
    function->addFnAttr(llvm::Attribute::NoReturn);
    return function;
}

llvm::Function* ModuleBuilder::integer_overflow_function() {
    llvm::Function* function = runtime_function(
        "claw.runtime.defect.integer_overflow", llvm::Type::getVoidTy(context), {});
    function->addFnAttr(llvm::Attribute::NoReturn);
    return function;
}

llvm::Function* ModuleBuilder::bounds_defect_function(
    const char* symbol, std::size_t i64_params) {
    std::vector<llvm::Type*> params(
        i64_params, llvm::Type::getInt64Ty(context));
    llvm::Function* function = runtime_function(
        symbol, llvm::Type::getVoidTy(context), params);
    function->addFnAttr(llvm::Attribute::NoReturn);
    return function;
}

llvm::Function* ModuleBuilder::index_out_of_bounds_function() {
    return bounds_defect_function("claw.runtime.defect.index_out_of_bounds", 2);
}

llvm::Function* ModuleBuilder::span_out_of_bounds_function() {
    return bounds_defect_function("claw.runtime.defect.span_out_of_bounds", 3);
}

llvm::Function* ModuleBuilder::str_range_out_of_bounds_function() {
    return bounds_defect_function(
        "claw.runtime.defect.str_range_out_of_bounds", 3);
}

llvm::Function* ModuleBuilder::generic_bounds_defect_function() {
    return bounds_defect_function("claw.runtime.defect.bounds", 0);
}

llvm::Function* ModuleBuilder::unreachable_choice_function() {
    return bounds_defect_function(
        "claw.runtime.defect.unreachable_choice", 0);
}

llvm::Function* ModuleBuilder::str_eq_function() {
    auto* pointer_type = llvm::PointerType::getUnqual(context);
    return runtime_function(
        "claw.runtime.str.eq", llvm::Type::getInt1Ty(context),
        {pointer_type, pointer_type});
}

} // namespace claw::codegen::direct
