#pragma once

// Artifact destination guard for `claw build`: which existing
// files an implicit artifact path may replace, and which an
// explicitly named output may. Setya's rule (26 Dec 2026): an
// explicitly named output may replace the regular file the
// user pointed at (a symlink there is followed to its target,
// link preserved), never a source/input/manifest through any
// spelling; implicit destinations (the .cat.o always, the
// default output and its parent folders, build-info and
// auxiliary paths) replace only a proven prior Claw artifact
// -- the `.claw.artifact` marker section, or legacy symtab
// evidence -- never a user file with a forged ELF header.
// The publish step in native_build.cpp re-validates inside
// the pinned directory at replacement time.

#include "claw_driver/workspace/workspace.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace claw::driver::artifact_detail {

struct ProtectedPath {
    std::filesystem::path path;
    std::string label;
};

// One artifact destination after explicit-symlink resolution:
// `display` is the path the user named (or the default), and
// `publish` is the regular file actually replaced -- for an
// explicit output symlink, its target, so the link itself is
// preserved.
struct Destination {
    std::filesystem::path display;
    std::filesystem::path publish;
    std::string role;
    bool implicit = true;
    bool relocatableObject = false;
};

bool sameFilePath(const std::filesystem::path& a,
                  const std::filesystem::path& b);

// Prior-artifact proof over an open file (POSIX fd, read with
// pread; the caller opened it O_NOFOLLOW). Bounds-checked ELF
// parse: marker section, or legacy FILE-symbol + defined main.
bool looksLikePriorArtifactFd(int fd, std::uint64_t size,
                              bool relocatableObject);

// Preflight guard for one destination, before anything is
// written. Throws std::runtime_error with the tutor wording.
void guardDestination(const Destination& destination,
                      const std::vector<ProtectedPath>& protectedPaths);

// Resolve + guard the executable destination (explicit
// symlink following lives here).
Destination resolveOutputDestination(
    const std::filesystem::path& absoluteOutput, bool explicitOutput,
    const std::vector<ProtectedPath>& protectedPaths);

// Implicit auxiliary paths of a structured build.
std::vector<std::filesystem::path> auxiliaryDirectories(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& outputParent, bool release);
void guardAuxiliaryDirectory(const std::filesystem::path& path);
bool looksLikePriorBuildInfoContent(const std::string& content,
                                    const std::string& name);
void guardStructuredAuxiliary(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& outputParent, bool release);
void guardImplicitOutputParent(
    const claw::workspace::LoadedProject& project, bool explicitOutput,
    bool release);

} // namespace claw::driver::artifact_detail
