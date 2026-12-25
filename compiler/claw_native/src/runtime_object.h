#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace llvm {
class LLVMContext;
class Module;
} // namespace llvm

namespace claw::native::runtime {

// Cat runtime built as LLVM IR by Claw itself (stage (c) of the frozen
// design): every claw.runtime.* symbol is defined by IR construction in
// compiler/claw_native/src/runtime_*.cpp and calls libc only. No C runtime source
// is compiled at Claw build time or user build time on the LLVM paths,
// and no precompiled runtime object is embedded. Libc (malloc, fwrite,
// fprintf, ...) is the platform C library, not a Cat C runtime.
struct RuntimeManifest {
    std::string_view targetTriple; // x86_64-unknown-linux-gnu
    std::string_view abi;          // gnu (glibc), not musl/UCRT
    std::string_view version;      // runtime contract version
};

const RuntimeManifest& runtimeManifest();

// Throws std::runtime_error on target/ABI mismatch; no fallback.
void validateRuntimeTarget(std::string_view expectedTargetTriple);

// Builds the runtime module in the caller's LLVMContext (validating
// the target first; throws on mismatch, no fallback). The release
// whole-program path links this module into the program module in
// the same context instead of emitting a separate runtime object.
std::unique_ptr<llvm::Module> buildRuntimeModule(
    llvm::LLVMContext& context, std::string_view expectedTargetTriple);

// Builds the runtime module, verifies it, and emits the relocatable
// object to `path` (staging file owned by the caller).
void emitRuntimeObject(const std::filesystem::path& path,
                       std::string_view expectedTargetTriple,
                       bool optimize);

// Same runtime module as emitRuntimeObject, returned as verified IR
// text. Test evidence only: it lets the default-matrix gate relink the
// default program IR together with the IR runtime under target
// ASan/UBSan/LSan, so runtime code is instrumented too instead of
// silently substituting the legacy C runtime. User builds never take
// this path; they link the object above in-process.
std::string emitRuntimeIrText(std::string_view expectedTargetTriple);

} // namespace claw::native::runtime
