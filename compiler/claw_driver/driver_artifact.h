#pragma once

// Artifact destination guard for `claw build`: which existing
// files an implicit artifact path may replace, and which an
// explicitly named output may. the ratified design rule (26 Dec 2026): an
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
    // Identity judged at preflight (guardDestination):
    // `expectedPresent` false means the destination was
    // absent and must still be absent at publish; true pins
    // the exact device+inode that may be replaced. A
    // different file swapped onto the path during the build
    // -- a sentinel at an explicit output, a marked copy at
    // an implicit one, a planted file where none was -- is
    // refused at publish instead of overwritten
    // (integration batch 32).
    bool expectedPresent = false;
    unsigned long long expectedDevice = 0;
    unsigned long long expectedInode = 0;
};

// Identity of one implicit build-info file as judged by
// guardStructuredAuxiliary before anything is written,
// threaded to writeStructuredAuxiliary so its publish
// validator can require exactly that file (or its judged
// absence), not merely the marked content shape.
struct BuildInfoIdentity {
    std::string name;
    bool present = false;
    unsigned long long device = 0;
    unsigned long long inode = 0;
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
void guardDestination(Destination& destination,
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
void guardAuxiliaryFile(const std::filesystem::path& path);
bool looksLikePriorBuildInfoContent(const std::string& content,
                                    const std::string& name);
// Set-level build-info proof: exact form plus its own
// marker, or the complete exact-form trio in infoDir (a
// lone legacy-shaped file proves nothing).
bool looksLikePriorBuildInfoSet(const std::filesystem::path& infoDir,
                                const std::string& name,
                                const std::string& content);
struct StructuredAuxiliaryGuard {
    std::vector<BuildInfoIdentity> buildInfo;
    // Identity of the fingerprint record file (name is its
    // file name under target/build/fingerprints/).
    BuildInfoIdentity fingerprint;
};
StructuredAuxiliaryGuard guardStructuredAuxiliary(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& outputParent, bool release);
void guardImplicitOutputParent(
    const claw::workspace::LoadedProject& project, bool explicitOutput,
    bool release);

} // namespace claw::driver::artifact_detail
