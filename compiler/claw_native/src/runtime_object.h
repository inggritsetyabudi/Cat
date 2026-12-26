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

// Fd form: runtime object bytes go to the caller's held
// staging descriptor, never to a path.
void emitRuntimeObjectFd(int outputFd,
                         std::string_view expectedTargetTriple,
                         bool optimize);

// Same runtime module as emitRuntimeObject, returned as verified IR
// text. Test evidence only: relink suites link program IR against
// this IR runtime instead of silently substituting the legacy C
// runtime. Note a bare `-fsanitize=address` relink of those separate
// modules instruments no memory access (no `sanitize_address`
// attribute; interceptor/LSan value only) -- genuine ASan evidence
// goes through emitWholeProgramSanitizerIrText below. User builds
// never take this path; they link the object above in-process.
std::string emitRuntimeIrText(std::string_view expectedTargetTriple);

// Test-only sanitizer evidence: parse a program `.ll` artifact,
// build the runtime in the same LLVMContext, and return the merged
// whole-program module (the exact release transform: internalize
// except the preserve list, globaldce + O2) as IR text carrying
// `sanitize_address` on its defined functions, so a clang
// ASan/LSan relink instruments the combined program+runtime module
// release actually emits instead of two unmarked separate modules.
// Throws on parse/target/verification failure; no fallback to the
// separate-module relink. User builds never take this path.
std::string emitWholeProgramSanitizerIrText(
    const std::filesystem::path& programIrPath);

// Library form of the above for a module without `main` whose
// `share` exports a C harness calls: merged program+runtime
// module, `sanitize_address` marked, exports preserved (no
// internalize/globaldce). Throws on parse/target/verification
// failure; no fallback. User builds never take this path.
std::string emitSanitizerLibraryIrText(
    const std::filesystem::path& programIrPath);

} // namespace claw::native::runtime
