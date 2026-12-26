#pragma once

#include "claw_driver/driver_artifact.h"
#include "claw_ir/mir/mir.h"
#include "claw_driver/workspace/workspace.h"

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace claw::driver {

enum class NativeBuildProfile { Debug, Release };

// Suffix of a native executable for the target OS. Claw builds for
// the host target today, so the suffix follows the host platform:
// Windows PE binaries carry ".exe"; ELF (Linux) and Mach-O (macOS)
// executables have no extension. When cross-compilation lands this
// must come from the target triple, not the host. This is the one
// place that decides it. An explicit output path from the user is
// used exactly as given; no suffix is ever appended to it.
constexpr std::string_view nativeExecutableSuffix() {
#if defined(_WIN32)
    return ".exe";
#else
    return "";
#endif
}

enum class NativeBuildStage { Resolving, Checking, Ownership, Lowering, Emitting, Linking };

// Module name -> source path for coded diagnostics that are
// raised past the frontend (the MIR gate at `check`, admission
// at build). Only unambiguous module names map to a file; a
// duplicate module name keeps the entry-file fallback rather
// than pointing at a wrong file.
std::map<std::string, std::string> moduleSourcePaths(
    const claw::workspace::LoadedProject& project);

std::filesystem::path defaultNativeOutputPath(const claw::workspace::LoadedProject& project, NativeBuildProfile profile = NativeBuildProfile::Debug);

// explicitOutput is true when the user named the output path
// themselves (ratified design decision, 26 Dec 2026): replacing that exact regular
// file is their instruction, and a symlink there is followed to
// its regular-file target with the link preserved; only
// source/input/manifest collisions (any spelling, hardlinks
// included) and non-regular destinations are refused. A default
// output path, the implicit <output>.cat.o object, and implicit
// build-info/auxiliary paths are paths the user never named, so
// an existing file there that is not a proven prior Claw
// artifact (marker section, or legacy symtab evidence -- never a
// bare ELF header) is refused instead of silently overwritten.
struct NativeBuildResult {
    std::filesystem::path outputPath;
    // Build-info identities judged before any artifact was
    // written; writeStructuredAuxiliary requires exactly
    // those files (or their judged absence) at publish.
    std::vector<claw::driver::artifact_detail::BuildInfoIdentity>
        buildInfoIdentities;
};

NativeBuildResult buildNativeExecutable(
    const claw::workspace::LoadedProject& project,
    std::string_view entryModule,
    const std::vector<claw::frontend::MirUnitView>& units,
    const std::filesystem::path& outputPath,
    bool explicitOutput,
    NativeBuildProfile profile,
    const std::function<void(NativeBuildStage)>& onStage,
    const std::function<void()>& beforeLinkOutput);

// Structured-build auxiliary output beside the executable
// (deps/, examples/, build-info/, symbols/) and under
// target/build/: implicit paths, guarded like the .cat.o --
// a symlink, non-folder, or user file there is refused, never
// followed or truncated. Called after a successful build;
// buildNativeExecutable already guarded them before writing
// any artifact, and this re-judges at write time.
void writeStructuredAuxiliary(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& builtPath, NativeBuildProfile profile,
    const std::string& projectName,
    const std::vector<claw::driver::artifact_detail::BuildInfoIdentity>&
        buildInfoIdentities);

} // namespace claw::driver
