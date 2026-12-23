#include "claw_backend/codegen/direct/builder_internal.h"
#include "claw_backend/codegen/direct/types.h"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <string>
#include <vector>

namespace claw::codegen::direct {

// F-string expansion (PRD section 22 point 11): admission proved
// every argument is a literal Str segment or a native-Show value
// (direct_show_supported). Each part becomes a (pointer, length)
// byte range -- Str/String parts point at their existing bytes
// (interpolation borrows, the owner is never dropped here),
// scalar parts are rendered by the claw.runtime.show.* helpers
// into a stack buffer with the same formats print uses, a
// `@derive(Show)` aggregate or container renders through its
// outlined Show function, and a hand-written Show value
// dispatches to its method -- each into a temporary the
// assembly frees after copying.
// The result is an owned String the caller drops exactly once.
// No format parser runs at runtime.
void FunctionBuilder::build_fstring(const LirCallInst& call) {
    if (!call.result.has_value()) {
        return;
    }
    auto* pointer_type = llvm::PointerType::getUnqual(module_builder.context);
    auto* i64_type = llvm::Type::getInt64Ty(module_builder.context);

    std::vector<ShowTextPart> parts;
    for (const LirValue& arg : call.args) {
        const std::string stripped =
            strip_direct_ref(effective_value_type(arg));
        const bool builtin_surface = stripped == "Bool" ||
            stripped == "Char" || stripped == "Str" ||
            stripped == "String" || stripped == "Float32" ||
            stripped == "Float64" || is_direct_integer_type(stripped);
        if (!builtin_surface) {
            // Derived aggregate, container, hand-written Show,
            // or Unit/tuple/Maybe/Result/ArenaError: borrow the
            // value's address and render its Show text as one
            // owned temporary part.
            append_show_part(
                parts, materialize_address(arg, arg.type), stripped);
            continue;
        }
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
        parts.push_back(ShowTextPart{data, length, nullptr});
    }

    values_by_identity[*call.result] = assemble_show_string(parts);
    addresses_by_identity.erase(*call.result);
}

} // namespace claw::codegen::direct
