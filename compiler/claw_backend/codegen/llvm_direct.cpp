#include "claw_backend/codegen/llvm_direct.h"

#include "claw_backend/codegen/direct/admission.h"
#include "claw_backend/codegen/direct/builder.h"
#include "claw_backend/codegen/native_object_internal.h"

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

std::string emitDirectNativeIr(
    const claw::frontend::LirProgram& program,
    bool optimize) {
    // Inspection admits a library module without `fn main` (no
    // entry wrapper); staged forms still reject in admission with
    // the same diagnostic a build produces.
    const direct::DirectProgram admitted =
        direct::admit_direct_program(program, false);
    llvm::LLVMContext context;
    auto module = direct::build_direct_module(admitted, context, optimize);
    return printVerifiedNativeModule(std::move(module));
}

} // namespace claw::codegen
