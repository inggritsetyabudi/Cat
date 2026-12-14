#include "native/runtime/runtime_object.h"

#include "codegen/native_object_internal.h"
#include "native/runtime/runtime_ir_internal.h"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/TargetParser/Triple.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace claw::native::runtime {
namespace {

constexpr std::string_view kTargetTriple = "x86_64-unknown-linux-gnu";
constexpr std::string_view kAbi = "gnu";
constexpr std::string_view kVersion = "native-runtime-ir-1";

} // namespace

const RuntimeManifest& runtimeManifest() {
    static const RuntimeManifest manifest{kTargetTriple, kAbi, kVersion};
    return manifest;
}

void validateRuntimeTarget(std::string_view expectedTargetTriple) {
    const RuntimeManifest& manifest = runtimeManifest();
    if (manifest.targetTriple != expectedTargetTriple) {
        throw std::runtime_error(
            "Cat runtime IR target '" + std::string(manifest.targetTriple) +
            "' does not match requested target '" +
            std::string(expectedTargetTriple) +
            "'. No fallback was attempted; rebuild Claw for this target.");
    }
    if (manifest.abi != "gnu") {
        throw std::runtime_error(
            "Cat runtime IR ABI '" + std::string(manifest.abi) +
            "' is not the validated glibc (gnu) ABI. No fallback was attempted.");
    }
}

void emitRuntimeObject(const std::filesystem::path& path,
                       std::string_view expectedTargetTriple,
                       bool optimize) {
    validateRuntimeTarget(expectedTargetTriple);
    llvm::LLVMContext context;
    auto module = std::make_unique<llvm::Module>("claw.runtime.ir", context);
    module->setTargetTriple(llvm::Triple(std::string(kTargetTriple)));
    module->setSourceFileName("claw.runtime.ir");
    detail::RuntimeIr rt(*module);
    detail::addPrintDefinitions(rt);
    detail::addMemoryDefinitions(rt);
    detail::addStringDefinitions(rt);
    // finishNativeModule verifies, optionally optimizes, emits the
    // object, and publishes it staged so a failure never truncates a
    // prior object.
    (void)claw::codegen::finishNativeModule(std::move(module), path, optimize);
}

} // namespace claw::native::runtime
