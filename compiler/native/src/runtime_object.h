#pragma once

#include <filesystem>
#include <string_view>

namespace claw::native::runtime {

// Cat runtime built as LLVM IR by Claw itself (stage (c) of the frozen
// design): every claw.runtime.* symbol is defined by IR construction in
// native/runtime/runtime_*.cpp and calls libc only. No C runtime source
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

// Builds the runtime module, verifies it, and emits the relocatable
// object to `path` (staging file owned by the caller).
void emitRuntimeObject(const std::filesystem::path& path,
                       std::string_view expectedTargetTriple,
                       bool optimize);

} // namespace claw::native::runtime
