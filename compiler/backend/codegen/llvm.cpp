#include "backend/codegen/llvm_internal.h"

namespace claw::codegen {

std::string_view nativeTargetTriple() noexcept {
#if defined(__APPLE__)
#if defined(__aarch64__)
    return "aarch64-apple-darwin";
#else
    return "x86_64-apple-darwin";
#endif
#elif defined(_WIN32)
    return "x86_64-w64-windows-gnu";
#elif defined(__linux__)
#if defined(__aarch64__)
    return "aarch64-unknown-linux-gnu";
#else
    return "x86_64-unknown-linux-gnu";
#endif
#else
    return "x86_64-unknown-unknown";
#endif
}

std::string emitLlvmIr(const LirProgram& program) {
    return LlvmEmitter(program).emit();
}

std::string emitLlvmIr(std::string_view entryModule, const std::vector<MirUnitView>& units) {
    return emitLlvmIr(buildLirProgram(entryModule, units));
}

std::string emitNativeLlvmIr(const LirProgram& program) {
    return LlvmEmitter(program, true).emit();
}

std::string emitNativeLlvmIr(const LirProgram& program, bool release) {
    return LlvmEmitter(program, true, release).emit();
}

std::string emitNativeLlvmIr(std::string_view entryModule, const std::vector<MirUnitView>& units) {
    return emitNativeLlvmIr(buildLirProgram(entryModule, units));
}

} // namespace claw::codegen
