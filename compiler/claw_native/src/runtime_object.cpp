#include "claw_native/src/runtime_object.h"

#include "claw_backend/codegen/native_object_internal.h"
#include "claw_native/src/runtime_ir_internal.h"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/TargetParser/Triple.h>

#include <memory>
#include <stdexcept>
#include <string>

namespace claw::native::runtime {
namespace {

// Host triple: the runtime IR is emitted for the host the
// compiler runs on (GNU/Linux x86_64 proven; Windows x86_64
// MSVC/UCRT the expanding second target). The manifest names
// the host, and validateRuntimeTarget refuses any other
// triple -- no silent cross-target runtime.
#if defined(_WIN32)
constexpr std::string_view kTargetTriple = "x86_64-pc-windows-msvc";
constexpr std::string_view kAbi = "msvc";
#else
constexpr std::string_view kTargetTriple = "x86_64-unknown-linux-gnu";
constexpr std::string_view kAbi = "gnu";
#endif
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
    if (manifest.abi != "gnu" && manifest.abi != "msvc") {
        throw std::runtime_error(
            "Cat runtime IR ABI '" + std::string(manifest.abi) +
            "' is not a validated ABI (glibc gnu or MSVC/UCRT). "
            "No fallback was attempted.");
    }
}

std::unique_ptr<llvm::Module> buildRuntimeModule(
    llvm::LLVMContext& context, std::string_view expectedTargetTriple) {
    validateRuntimeTarget(expectedTargetTriple);
    auto module = std::make_unique<llvm::Module>("claw.runtime.ir", context);
    module->setTargetTriple(llvm::Triple(std::string(kTargetTriple)));
    module->setSourceFileName("claw.runtime.ir");
    detail::RuntimeIr rt(*module);
    detail::addPrintDefinitions(rt);
    detail::addShowDefinitions(rt);
    detail::addMemoryDefinitions(rt);
    detail::addVecDefinitions(rt);
    detail::addSmqDefinitions(rt);
    detail::addStringDefinitions(rt);
    detail::addStackGuardDefinitions(rt);
    // Fs before process: the Windows process boundary reuses
    // the wide-string helpers addFsDefinitions installs.
    detail::addFsDefinitions(rt);
    detail::addProcessDefinitions(rt);
    return module;
}

void emitRuntimeObject(const std::filesystem::path& path,
                       std::string_view expectedTargetTriple,
                       bool optimize) {
    llvm::LLVMContext context;
    // finishNativeModule verifies, optionally optimizes, emits the
    // object, and publishes it staged so a failure never truncates a
    // prior object.
    claw::codegen::finishNativeModule(
        buildRuntimeModule(context, expectedTargetTriple), path, optimize);
}

void emitRuntimeObjectFd(int outputFd,
                         std::string_view expectedTargetTriple,
                         bool optimize) {
    llvm::LLVMContext context;
    claw::codegen::finishNativeModuleFd(
        buildRuntimeModule(context, expectedTargetTriple), outputFd,
        optimize);
}

std::string emitRuntimeIrText(std::string_view expectedTargetTriple) {
    llvm::LLVMContext context;
    auto module = buildRuntimeModule(context, expectedTargetTriple);
    std::string message;
    llvm::raw_string_ostream diagnostics(message);
    if (llvm::verifyModule(*module, &diagnostics)) {
        throw std::runtime_error(
            "Cat runtime IR verification failed: " + message);
    }
    std::string text;
    llvm::raw_string_ostream stream(text);
    module->print(stream, nullptr);
    stream.flush();
    return text;
}

namespace {

std::unique_ptr<llvm::Module> parseProgramIr(
    const std::filesystem::path& programIrPath, llvm::LLVMContext& context,
    const char* mode) {
    llvm::SMDiagnostic diagnostic;
    auto program = llvm::parseIRFile(programIrPath.string(), diagnostic, context);
    if (!program) {
        std::string message;
        llvm::raw_string_ostream stream(message);
        diagnostic.print("claw-runtime-ir", stream);
        stream.flush();
        throw std::runtime_error(
            std::string("Cat ") + mode +
            " sanitizer IR: cannot parse program IR " +
            programIrPath.string() + ": " + message);
    }
    return program;
}

} // namespace

std::string emitWholeProgramSanitizerIrText(
    const std::filesystem::path& programIrPath) {
    llvm::LLVMContext context;
    auto program = parseProgramIr(programIrPath, context, "whole-program");
    auto runtime = buildRuntimeModule(
        context, runtimeManifest().targetTriple);
    return claw::codegen::emitWholeProgramSanitizerIr(
        std::move(program), std::move(runtime));
}

std::string emitSanitizerLibraryIrText(
    const std::filesystem::path& programIrPath) {
    llvm::LLVMContext context;
    auto program = parseProgramIr(programIrPath, context, "library");
    auto runtime = buildRuntimeModule(
        context, runtimeManifest().targetTriple);
    return claw::codegen::emitSanitizerLibraryIr(
        std::move(program), std::move(runtime));
}

} // namespace claw::native::runtime
