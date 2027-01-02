#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace claw::native::link {

// Windows x86_64 counterpart of linkElfExecutable: links a Cat
// COFF object (plus the separate IR runtime object in debug;
// release passes no runtime object because the whole-program
// object already contains the reachable runtime) into a PE
// console executable with LLD in-process (lld::lldMain, COFF
// flavor). No external link.exe/clang process is spawned and
// there is no fallback: on failure this throws
// std::runtime_error carrying the LLD diagnostics.
//
// CRT discovery is Cat's own, mirroring the ELF side: the
// MSVC static CRT (libcmt/libvcruntime/libucrt) and the
// Windows SDK import libraries (kernel32) are located from
// VCToolsInstallDir / WindowsSdkDir / LIB when set (the
// vcvars environment), else from the standard Visual Studio
// 2022 and Windows Kits install roots. A missing piece is
// named in the error with the searched paths; nothing is
// silently substituted. `release` selects /OPT:REF (the COFF
// form of the release dead-code link profile; /OPT:ICF is
// deliberately not used, it would fold identical function
// bodies and break function-pointer identity, the same
// reason LLD --icf=all was rejected on ELF).
void linkCoffExecutable(const std::filesystem::path& catObject,
                        const std::optional<std::filesystem::path>& runtimeObject,
                        const std::filesystem::path& stagingOutput,
                        bool release = false,
                        const std::vector<std::string>& linkLibraries = {});

} // namespace claw::native::link
