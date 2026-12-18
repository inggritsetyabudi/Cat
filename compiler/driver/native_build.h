#pragma once

#include "ir/mir/mir.h"
#include "driver/workspace/workspace.h"

#include <filesystem>
#include <functional>
#include <string_view>
#include <vector>

namespace claw::driver {

enum class NativeBuildProfile { Debug, Release };
enum class NativeBuildBackend { Clang, LlvmObject, LlvmDirect, LlvmDirectLld };

enum class NativeBuildStage { Resolving, Checking, Ownership, Lowering, Emitting, Linking };

std::filesystem::path defaultNativeOutputPath(const claw::workspace::LoadedProject& project, NativeBuildProfile profile = NativeBuildProfile::Debug);

std::filesystem::path buildNativeExecutable(
    const claw::workspace::LoadedProject& project,
    std::string_view entryModule,
    const std::vector<claw::frontend::MirUnitView>& units,
    const std::filesystem::path& compilerBinaryPath,
    const std::filesystem::path& outputPath,
    NativeBuildProfile profile,
    const std::function<void(NativeBuildStage)>& onStage,
    const std::function<void()>& beforeLinkOutput,
    NativeBuildBackend backend = NativeBuildBackend::LlvmDirectLld);

} // namespace claw::driver
