#include "claw_backend/codegen/direct/builder_internal.h"
#include "claw_backend/codegen/direct/types.h"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <string>
#include <utility>
#include <vector>

namespace claw::codegen::direct {

// F-string expansion (PRD section 22 point 11): admission proved
// every argument is a literal Str segment or a builtin-Show value.
// Each part becomes a (pointer, length) byte range -- Str/String
// parts point at their existing bytes (interpolation borrows, the
// owner is never dropped here), scalar parts are rendered by the
// claw.runtime.show.* helpers into a stack buffer with the same
// formats print uses. One allocation sized to the exact total,
// then a copy per part: the result is an owned String the caller
// drops exactly once. No format parser runs at runtime.
void FunctionBuilder::build_fstring(const LirCallInst& call) {
    if (!call.result.has_value()) {
        return;
    }
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* void_type = llvm::Type::getVoidTy(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);

    std::vector<std::pair<llvm::Value*, llvm::Value*>> parts;
    llvm::Value* total = builder.getInt64(0);
    for (const LirValue& arg : call.args) {
        const std::string stripped =
            strip_direct_ref(effective_value_type(arg));
        llvm::Value* data = nullptr;
        llvm::Value* length = nullptr;
        if (stripped == "Str" || stripped == "String") {
            llvm::Value* aggregate = is_string_literal_text(arg.text)
                ? materialize_string_slice(arg)
                : load_from(materialize_address(arg, arg.type), stripped,
                            temp_name("fstring.part"));
            data = builder.CreateExtractValue(
                aggregate, {0}, temp_name("fstring.part.ptr"));
            length = builder.CreateExtractValue(
                aggregate, {1}, temp_name("fstring.part.len"));
        } else {
            // 64 bytes covers every show kind (widest: Int128).
            llvm::Value* buffer = create_entry_alloca(
                llvm::ArrayType::get(
                    llvm::Type::getInt8Ty(module_builder.context), 64),
                8, temp_name("fstring.show.buffer"));
            llvm::Value* value = materialize_for(arg, stripped);
            llvm::Function* show = module_builder.runtime_function(
                runtime_show_symbol(stripped), i64_type,
                {llvm_type(stripped), pointer_type});
            if (runtime_print_is_signext(stripped)) {
                show->addParamAttr(0, llvm::Attribute::SExt);
            }
            if (runtime_print_is_zeroext(stripped)) {
                show->addParamAttr(0, llvm::Attribute::ZExt);
            }
            llvm::CallInst* rendered = builder.CreateCall(
                show, {value, buffer}, temp_name("fstring.show.len"));
            if (runtime_print_is_signext(stripped)) {
                rendered->addParamAttr(0, llvm::Attribute::SExt);
            }
            if (runtime_print_is_zeroext(stripped)) {
                rendered->addParamAttr(0, llvm::Attribute::ZExt);
            }
            data = buffer;
            length = rendered;
        }
        parts.emplace_back(data, length);
        total = builder.CreateAdd(total, length, temp_name("fstring.total"));
    }

    // Empty text still allocates one byte, like String.from, so the
    // buffer pointer is always freeable and never null.
    llvm::Value* is_empty = builder.CreateICmpEQ(
        total, builder.getInt64(0), temp_name("fstring.empty"));
    llvm::Value* capacity = builder.CreateSelect(
        is_empty, builder.getInt64(1), total, temp_name("fstring.capacity"));
    llvm::Value* data = builder.CreateCall(
        module_builder.runtime_function(
            "claw.runtime.string.alloc", pointer_type, {i64_type}),
        {capacity}, temp_name("fstring.data"));
    llvm::Value* offset = builder.getInt64(0);
    for (const auto& [part_data, part_length] : parts) {
        llvm::Value* destination = builder.CreateInBoundsGEP(
            llvm::Type::getInt8Ty(module_builder.context), data, {offset},
            temp_name("fstring.copy.dst"));
        builder.CreateCall(
            module_builder.runtime_function(
                "claw.runtime.string.copy", void_type,
                {pointer_type, pointer_type, i64_type}),
            {destination, part_data, part_length});
        offset = builder.CreateAdd(offset, part_length, temp_name("fstring.offset"));
    }
    llvm::Value* first = builder.CreateInsertValue(
        llvm::PoisonValue::get(module_builder.buffer_type), data, {0},
        temp_name("fstring.first"));
    llvm::Value* second = builder.CreateInsertValue(
        first, total, {1}, temp_name("fstring.second"));
    values_by_identity[*call.result] = builder.CreateInsertValue(
        second, capacity, {2}, sanitize_local_name(*call.result));
    addresses_by_identity.erase(*call.result);
}

} // namespace claw::codegen::direct
