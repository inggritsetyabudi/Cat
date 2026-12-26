#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace claw::native::link {

// Links a Cat object (plus the separate IR runtime object in debug;
// release passes no runtime object because the whole-program .cat.o
// already contains the reachable runtime) into a PIE ELF executable
// with LLD in-process (lld::lldMain, Gnu flavor). No external
// clang/gcc/ld process is spawned and there is no fallback: on failure
// this throws std::runtime_error carrying the LLD diagnostics, and the
// staging output is removed by the caller. Linux x86_64 glibc only.
void linkElfExecutable(const std::filesystem::path& catObject,
                       const std::optional<std::filesystem::path>& runtimeObject,
                       const std::filesystem::path& stagingOutput,
                       bool garbageCollectSections = false,
                       const std::vector<std::string>& linkLibraries = {});

} // namespace claw::native::link
