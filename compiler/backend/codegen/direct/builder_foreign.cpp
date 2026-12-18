#include "backend/codegen/direct/builder_internal.h"

#include <llvm/IR/Type.h>
#include <llvm/IR/Value.h>

#include <vector>

namespace claw::codegen::direct {

// Safe external contract call, mirroring the text emitter exactly:
// declare <return> @<linkageName>(<scalar params>) with no extension
// attributes, pass scalars by value, bind the result when present.
// Admission has already rejected raw-only/opaque contracts and every
// non-scalar boundary type.
void FunctionBuilder::build_external_call(const LirCallInst& call) {
    const std::string return_type = normalize_direct_type(call.type);
    std::vector<llvm::Type*> param_types;
    std::vector<llvm::Value*> arguments;
    for (const LirValue& arg : call.args) {
        const std::string arg_type = normalize_direct_type(arg.type);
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
