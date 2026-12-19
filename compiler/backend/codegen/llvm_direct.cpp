#include "backend/codegen/llvm_direct.h"

#include "backend/codegen/direct/admission.h"
#include "backend/codegen/direct/builder.h"
#include "backend/codegen/native_object_internal.h"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

namespace claw::codegen {

void admitDirectNativeProgram(const claw::frontend::LirProgram& program) {
    (void)direct::admit_direct_program(program);
}

std::string emitDirectNativeObject(
    const claw::frontend::LirProgram& program,
    const std::filesystem::path& output,
    bool optimize) {
    const direct::DirectProgram admitted = direct::admit_direct_program(program);
    llvm::LLVMContext context;
    // optimize is the release profile from the driver; Arena
    // get/get_mut debug checks follow it.
    auto module = direct::build_direct_module(admitted, context, optimize);
    return finishNativeModule(std::move(module), output, optimize);
}

} // namespace claw::codegen
