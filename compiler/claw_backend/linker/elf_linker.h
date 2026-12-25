#pragma once

#include <filesystem>

namespace claw::native::link {

// Links a Cat object plus the IR runtime object into a PIE ELF
// executable with LLD in-process (lld::lldMain, Gnu flavor). No external
// clang/gcc/ld process is spawned and there is no fallback: on failure
// this throws std::runtime_error carrying the LLD diagnostics, and the
// staging output is removed by the caller. Linux x86_64 glibc only.
void linkElfExecutable(const std::filesystem::path& catObject,
                       const std::filesystem::path& runtimeObject,
                       const std::filesystem::path& stagingOutput,
                       bool garbageCollectSections = false);

} // namespace claw::native::link
