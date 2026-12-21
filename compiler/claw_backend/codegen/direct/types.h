#pragma once

#include <string>
#include <string_view>

namespace llvm {
class LLVMContext;
class StructType;
class Type;
} // namespace llvm

namespace claw::codegen::direct {

// Scalar admitted type name -> LLVM type. Str/String map to the named
// %claw.slice / %claw.buffer structs owned by the module being built;
// aggregates are constructed by the builder from DirectTypeInfo.
llvm::Type* direct_llvm_type(
    llvm::LLVMContext& context, std::string_view normalized_type,
    llvm::StructType* slice_type, llvm::StructType* buffer_type);

// Runtime print/println symbol suffix and parameter attributes, mirroring
// the text emitter's runtimeSymbol contract.
std::string runtime_print_symbol(std::string_view callee, std::string_view effective_type);
// Show text conversion for f-string interpolation, sharing the
// print suffix table (Char diverges: Show renders the scalar
// itself, suffix "char"; print renders its codepoint).
std::string runtime_show_symbol(std::string_view effective_type);
bool runtime_print_uses_pointer(std::string_view effective_type);
bool runtime_print_is_signext(std::string_view effective_type);
bool runtime_print_is_zeroext(std::string_view effective_type);

} // namespace claw::codegen::direct
