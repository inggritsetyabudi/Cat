#pragma once

#include "claw_backend/codegen/direct/admission.h"

#include <memory>

namespace llvm {
class LLVMContext;
class Module;
} // namespace llvm

namespace claw::codegen::direct {

// Builds the admitted program directly through the LLVM API. The caller
// owns the context and must keep it alive while the module is finished.
std::unique_ptr<llvm::Module> build_direct_module(
    const DirectProgram& program, llvm::LLVMContext& context,
    bool release = false);

} // namespace claw::codegen::direct
