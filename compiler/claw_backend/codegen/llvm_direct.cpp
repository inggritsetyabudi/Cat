#include "claw_backend/codegen/llvm_direct.h"

#include "claw_backend/codegen/direct/admission.h"
#include "claw_backend/codegen/direct/builder.h"
#include "claw_backend/codegen/direct/monomorphize.h"
#include "claw_backend/codegen/llvm.h"
#include "claw_backend/codegen/native_object_internal.h"
#include "claw_native/src/runtime_object.h"

#include <unordered_map>

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

namespace claw::codegen {

// Every native entry monomorphizes first (PRD section 22 point
// 1, scalar slice): generic templates become concrete copies
// per called instantiation, unused templates drop, and the
// result goes through the same admission/builder path as a
// hand-written concrete program. The monomorphized program
// must outlive admission and building, whose views point into
// it.
namespace {

std::unordered_map<std::string, std::string> toModulePaths(
    const std::map<std::string, std::string>& modulePaths) {
    return {modulePaths.begin(), modulePaths.end()};
}

} // namespace

void admitDirectNativeProgram(
    const claw::frontend::LirProgram& program,
    const std::map<std::string, std::string>& modulePaths) {
    const auto monomorphized = direct::monomorphize_direct_program(program);
    (void)direct::admit_direct_program(
        monomorphized, true, toModulePaths(modulePaths));
}

std::string emitDirectNativeObject(
    const claw::frontend::LirProgram& program,
    const std::filesystem::path& output,
    bool optimize,
    const std::map<std::string, std::string>& modulePaths) {
    const auto monomorphized = direct::monomorphize_direct_program(program);
    const direct::DirectProgram admitted = direct::admit_direct_program(
        monomorphized, true, toModulePaths(modulePaths));
    llvm::LLVMContext context;
    // optimize is the release profile from the driver; Arena
    // get/get_mut debug checks follow it.
    auto module = direct::build_direct_module(admitted, context, optimize);
    if (optimize) {
        // Release whole-program: build the runtime in the same
        // context and finish program+runtime as one merged module
        // (internalize + globaldce + O2). The emitted .cat.o then
        // already contains the reachable runtime; the driver links
        // it alone. Debug keeps the separate runtime object.
        auto runtime = claw::native::runtime::buildRuntimeModule(
            context, nativeTargetTriple());
        return finishWholeProgramModule(
            std::move(module), std::move(runtime), output);
    }
    return finishNativeModule(std::move(module), output, false);
}

std::string emitDirectNativeIr(
    const claw::frontend::LirProgram& program,
    bool optimize,
    const std::map<std::string, std::string>& modulePaths) {
    // Inspection admits a library module without `fn main` (no
    // entry wrapper); staged forms still reject in admission with
    // the same diagnostic a build produces.
    const auto monomorphized = direct::monomorphize_direct_program(program);
    const direct::DirectProgram admitted = direct::admit_direct_program(
        monomorphized, false, toModulePaths(modulePaths));
    llvm::LLVMContext context;
    auto module = direct::build_direct_module(admitted, context, optimize);
    return printVerifiedNativeModule(std::move(module));
}

} // namespace claw::codegen
