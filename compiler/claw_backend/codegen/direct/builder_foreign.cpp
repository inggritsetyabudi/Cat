#include "claw_backend/codegen/direct/builder_internal.h"

#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <vector>

namespace claw::codegen::direct {

// `foreign c` call (PRD section 22.6): a signature declared in
// code, called inside `raw { }`. Declare
// <return> @<linkageName>(<params>) with no extension attributes,
// pass scalars by value, a borrowed `raw CStr` as the pointer
// into the source text, and a confined `raw Bytes` /
// `raw MutBytes` as the two C arguments (pointer, length)
// extracted from the slice pair -- the length is the owner's
// real length, never a caller-supplied count. Bind the result
// when present; the symbol resolves against the default libc
// plus `[link] libraries` on the LLD link line. Admission has
// already rejected untyped opaque dependency calls and every
// other boundary type, including a raw borrow return.
void FunctionBuilder::build_external_call(const LirCallInst& call) {
    // Confined errno (i67): `errno()` lowers to a load through
    // `__errno_location`, declared here in the backend only.
    // Admission has pinned the exact `Int32()` signature and
    // the raw region; the pointer is consumed by the load and
    // never bound as a Cat value, so nothing can store, cast
    // or launder it.
    if (call.externalInfo->linkageName == "errno") {
        llvm::Function* location = module_builder.runtime_function(
            module_builder.module->getTargetTriple().isOSWindows()
                ? "_errno"
                : "__errno_location",
            llvm::PointerType::getUnqual(module_builder.context), {});
        llvm::Value* pointer = builder.CreateCall(
            location, {}, temp_name("errno.location"));
        llvm::Value* code = builder.CreateLoad(
            llvm::Type::getInt32Ty(module_builder.context), pointer,
            temp_name("errno.code"));
        if (call.result.has_value()) {
            values_by_identity[*call.result] = code;
            addresses_by_identity.erase(*call.result);
        }
        return;
    }
    const std::string return_type = normalize_direct_type(call.type);
    std::vector<llvm::Type*> param_types;
    std::vector<llvm::Value*> arguments;
    for (const LirValue& arg : call.args) {
        const std::string arg_type = normalize_direct_type(arg.type);
        if (arg_type == "Bytes" || arg_type == "MutBytes") {
            llvm::Value* slice = materialize_for(arg, arg_type);
            param_types.push_back(
                llvm::PointerType::getUnqual(module_builder.context));
            arguments.push_back(builder.CreateExtractValue(
                slice, {0}, temp_name("foreign.bytes.ptr")));
            param_types.push_back(
                llvm::Type::getInt64Ty(module_builder.context));
            arguments.push_back(builder.CreateExtractValue(
                slice, {1}, temp_name("foreign.bytes.len")));
            continue;
        }
        param_types.push_back(module_builder.llvm_type(arg_type));
        arguments.push_back(materialize_for(arg, arg_type));
    }
    llvm::Type* llvm_return = return_type == "Unit"
        ? llvm::Type::getVoidTy(module_builder.context)
        : module_builder.llvm_type(return_type);
    llvm::Function* callee = module_builder.runtime_function(
        call.externalInfo->linkageName, llvm_return, param_types);
    if (call.result.has_value() && return_type != "Unit") {
        llvm::Value* result = builder.CreateCall(
            callee, arguments, sanitize_local_name(*call.result));
        values_by_identity[*call.result] = result;
        addresses_by_identity.erase(*call.result);
    } else {
        builder.CreateCall(callee, arguments);
    }
}

} // namespace claw::codegen::direct
