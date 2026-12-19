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
    out << "Claw, the C@ compiler\n"
              << "\n"
              << "Usage:\n"
              << "  claw <command> <file.cat | workspace | claw.toml> [output]\n"
              << "  claw build [--release] [--native-backend=<backend>] <input> [output]\n"
              << "  claw run [--release] [file.cat | project-folder] [output]\n"
              << "  claw init [folder]\n"
              << "  claw clean [--cache | --all] [path]\n"
              << "  claw fmt [path] [--check]\n"
              << "  claw doc <source.cat>\n"
              << "\n"
              << "Commands:\n"
              << "  build         Compile a program into a native executable\n"
              << "  run           Build and run a project or a single .cat file\n"
              << "  check         Check a program for errors without building it\n"
              << "  validate      Check a workspace, including its entry point\n"
              << "  init          Create a new project (claw.toml and src/main.cat)\n"
              << "  fmt           Format .cat source files; --check only reports changes\n"
              << "  clean         Remove build artifacts; --cache clears the cache, --all removes everything\n"
              << "  doc           Print Markdown documentation for shared items\n"
              << "  hir           Print the analyzed HIR (compiler inspection output)\n"
              << "  mir           Print the ownership-checked MIR (compiler inspection output)\n"
              << "  mir-check     Internal: validate MIR CFG and drop/move/borrow dataflow; print findings\n"
              << "  lir           Print the LIR used by the native backend (compiler inspection output)\n"
              << "  llvm          Print the LLVM IR for a program\n"
              << "\n"
              << "Build options:\n"
              << "  --release                    Build with optimizations; warnings are errors\n"
              << "  --native-backend=<backend>   llvm-direct-lld (default, no external clang),\n"
              << "                               clang (deprecated legacy path), llvm-object, or llvm-direct\n"
              << "\n"
              << "Aliases: emit-hir, emit-mir, emit-lir, emit-llvm, build-native\n"
              << "Run `claw --help` for this text or `claw --version` for the compiler version.\n";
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
    if (rawCommand == "hir" || rawCommand == "emit-hir") {
        return "hir";
    }
    if (rawCommand == "mir" || rawCommand == "emit-mir") {
        return "mir";
    }
    if (rawCommand == "mir-check" || rawCommand == "check-mir") {
        return "mir-check";
    }
    if (rawCommand == "lir" || rawCommand == "emit-lir") {
        return "lir";
    }
    if (rawCommand == "llvm" || rawCommand == "emit-llvm") {
        return "llvm";
    }
    if (rawCommand == "build" || rawCommand == "build-native" || rawCommand == "run") {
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
