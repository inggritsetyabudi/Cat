#include "driver/driver_internal.h"

#include "driver/workspace/workspace.h"

#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>

namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {

void printUsage(bool toStderr) {
    std::ostream& out = toStderr ? std::cerr : std::cout;
    out << "Usage: claw <command> <file.cat|workspace|config> [output.exe]\n"
              << "Commands:\n"
              << "  doc           Generate Markdown documentation for shared items\n"
              << "  check         Parse and validate semantics + ownership\n"
              << "  validate      Validate a workspace entry graph rooted at main.cat\n"
              << "  air           Emit analyzed AIR after semantic analysis\n"
              << "  oir           Emit lowered OIR closer to backend\n"
              << "  lir           Emit backend-facing lowering IR derived from OIR\n"
              << "  llvm          Emit LLVM IR lowered from LIR\n"
              << "  build         Compile a validated entry graph into a native executable\n"
              << "Build options: --release, --native-backend=llvm-direct-lld|clang|llvm-object|llvm-direct "
              "(default: llvm-direct-lld, no external clang; --native-backend=clang is the explicit legacy path)\n"
              << "Aliases:\n"
              << "  emit-air, emit-oir, emit-lir, emit-llvm, build-native\n"
              << "  --help, --version\n";
}

std::string canonicalizeCommand(std::string_view rawCommand) {
    if (rawCommand == "check") {
        return "check";
    }
    if (rawCommand == "doc") {
        return "doc";
    }
    if (rawCommand == "validate") {
        return "validate";
    }
    if (rawCommand == "air" || rawCommand == "emit-air") {
        return "air";
    }
    if (rawCommand == "oir" || rawCommand == "emit-oir") {
        return "oir";
    }
    if (rawCommand == "lir" || rawCommand == "emit-lir") {
        return "lir";
    }
    if (rawCommand == "llvm" || rawCommand == "emit-llvm") {
        return "llvm";
    }
    if (rawCommand == "build" || rawCommand == "build-native") {
        return "build";
    }
    return {};
}

std::string buildUnitContext(const claw::workspace::LoadedProject& project,
                             const claw::workspace::LoadedUnit& unit,
                             std::string_view projectName) {
    if (!project.structuredPackage) return std::string(projectName) + "::main";
    std::error_code error;
    auto relative = std::filesystem::relative(unit.path, project.packageRoot, error);
    std::string module = error ? unit.path.stem().string() : relative.replace_extension().generic_string();
    std::string normalized;
    for (char character : module) {
        if (character == '/') normalized += "::";
        else normalized += character;
    }
    return std::string(projectName) + "::" + (normalized.empty() ? unit.path.stem().string() : normalized);
}

} // namespace driver_detail

} // namespace claw::driver
