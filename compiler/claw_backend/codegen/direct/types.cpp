#include "claw_backend/codegen/direct/types.h"

#include "claw_backend/codegen/direct/admission.h"

#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Type.h>

#include <stdexcept>

namespace claw::codegen::direct {

llvm::Type* direct_llvm_type(
    llvm::LLVMContext& context, std::string_view normalized_type,
    llvm::StructType* slice_type, llvm::StructType* buffer_type) {
    // Stored Unit is a zero-size value, [0 x i8] (the same form a
    // Unit shape/tuple field already takes); a Unit function
    // return stays void at the signature, never this type.
    if (normalized_type == "Unit") {
        return llvm::ArrayType::get(llvm::Type::getInt8Ty(context), 0);
    }
    if (normalized_type == "Bool") return llvm::Type::getInt1Ty(context);
    if (normalized_type == "Float32") return llvm::Type::getFloatTy(context);
    if (normalized_type == "Float64") return llvm::Type::getDoubleTy(context);
    if (normalized_type == "Str") return slice_type;
    if (normalized_type == "String") return buffer_type;
    const unsigned width = direct_integer_bit_width(normalized_type);
    if (width != 0) {
        return llvm::IntegerType::get(context, width);
    }
    throw std::runtime_error(
        "internal compiler error: unsupported type reached native code generation: '" + std::string(normalized_type) + "'.");
}

namespace {

std::string runtime_format_suffix(std::string_view effective_type) {
    std::string suffix;
    if (effective_type == "UInt8") {
        suffix = "u8";
    } else if (effective_type == "UInt16") {
        suffix = "u16";
    } else if (effective_type == "UInt32") {
        suffix = "u32";
    } else if (effective_type == "UInt64") {
        suffix = "u64";
    } else if (effective_type == "USize") {
        suffix = "usize";
    } else if (effective_type == "UInt128") {
        suffix = "u128";
    } else if (effective_type == "Str") {
        suffix = "slice";
    } else if (effective_type == "String") {
        suffix = "buffer";
    } else if (effective_type == "Bool") {
        suffix = "i1";
    } else if (effective_type == "Float32") {
        suffix = "float";
    } else if (effective_type == "Float64") {
        suffix = "double";
    } else {
        suffix = "i" + std::to_string(direct_integer_bit_width(effective_type));
    }
    return suffix;
}

} // namespace

std::string runtime_print_symbol(std::string_view callee, std::string_view effective_type) {
    return "claw.runtime." + std::string(callee) + "." +
        runtime_format_suffix(effective_type);
}

std::string runtime_show_symbol(std::string_view effective_type) {
    // Char is the one divergence: print renders its codepoint as
    // an integer (i32 suffix above), Show renders the scalar
    // itself, UTF-8 encoded.
    if (effective_type == "Char") {
        return "claw.runtime.show.char";
    }
    return "claw.runtime.show." + runtime_format_suffix(effective_type);
}

bool runtime_print_uses_pointer(std::string_view effective_type) {
    // Int128/UInt128 pass by value (i128), matching the C runtime
    // __int128 parameter; only slice/buffer aggregates use pointers.
    return effective_type == "Str" || effective_type == "String";
}

bool runtime_print_is_signext(std::string_view effective_type) {
    return effective_type == "Int8" || effective_type == "Int16";
}

bool runtime_print_is_zeroext(std::string_view effective_type) {
    return effective_type == "UInt8" || effective_type == "UInt16";
}

} // namespace claw::codegen::direct
