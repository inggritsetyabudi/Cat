#include "driver/driver_internal.h"

#include "ownership/ownership.h"
#include "semantic/type_checking/sema.h"
#include "backend/codegen/llvm.h"
#include "frontend/diagnostics/diagnostics.h"
#include "driver/native_build.h"
#include "ir/hir/air.h"
#include "ir/lir/lir.h"
#include "ir/mir/oir.h"
#include "frontend/lexer/lexer.h"
#include "frontend/parser/parser.h"
#include "driver/workspace/workspace.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace claw::driver::driver_detail;

int main(int argc, char** argv) {
    const bool requestedBuild = argc > 1 &&
        (std::string_view(argv[1]) == "build" || std::string_view(argv[1]) == "build-native");
    BuildProgress buildProgress(requestedBuild);

    if (argc == 2) {
        const std::string_view only(argv[1]);
        if (only == "--help" || only == "-h" || only == "help") {
            printUsage();
            return 0;
        }
        if (only == "--version" || only == "-V" || only == "version") {
#ifndef CLAW_VERSION
#define CLAW_VERSION "unknown"
#endif
            // Version comes from CMake project(VERSION ...) in the root
            // CMakeLists.txt (single source); the surface note is a
            // milestone claim, kept separate from the version number.
#ifdef CLAW_ENABLE_LLVM_OBJECT
            std::cout << "claw (C@ compiler) " CLAW_VERSION
                         " (development build, v0.1-v0.3 surface, product LLVM backend)\n";
#else
            std::cout << "claw (C@ compiler) " CLAW_VERSION
                         " (development build, v0.1-v0.3 surface, no-LLVM legacy-only variant)\n";
#endif
            return 0;
        }
    }
    if (argc < 3) {
        if (requestedBuild) {
            printBuildError("usage: claw build [--release] <input> [output]");
            printBuildFailure("<input>");
        } else {
            printUsage(true);
        }
        return 1;
    }

    const std::string rawCommand = argv[1];
    const std::string command = canonicalizeCommand(rawCommand);
    if (command.empty()) {
        std::cerr << "Unknown command: " << rawCommand << "\n";
        printUsage(true);
        return 1;
    }
    claw::driver::NativeBuildProfile buildProfile = claw::driver::NativeBuildProfile::Debug;
        // Product default (Setya, 13 Dec 2026): llvm-direct-lld, no external
    // clang. --native-backend=clang is the explicit legacy path.
    claw::driver::NativeBuildBackend buildBackend = claw::driver::NativeBuildBackend::LlvmDirectLld;
    std::vector<std::string> positional;
    bool backendFlagSeen = false;
    bool releaseFlagSeen = false;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        const bool isBackendFlag = command == "build" &&
            (arg == "--native-backend=llvm-object" ||
             arg == "--native-backend=llvm-direct" ||
             arg == "--native-backend=llvm-direct-lld" ||
             arg == "--native-backend=clang");
        if (command == "build" && arg == "--release" && releaseFlagSeen) {
            printBuildError("duplicate build option --release");
            printBuildFailure(positional.empty() ? "<input>" : positional[0]);
            return 1;
        } else if (isBackendFlag && backendFlagSeen) {
            // A wrapper appending its own backend must not silently
            // change the toolchain the user asked for.
            printBuildError("duplicate build option " + std::string(arg) +
                            " (--native-backend given more than once)");
            printBuildFailure(positional.empty() ? "<input>" : positional[0]);
            return 1;
        } else if (command == "build" && arg == "--release") {
            releaseFlagSeen = true;
            buildProfile = claw::driver::NativeBuildProfile::Release;
        } else if (command == "build" && arg == "--native-backend=llvm-object") {
            backendFlagSeen = true;
            buildBackend = claw::driver::NativeBuildBackend::LlvmObject;
        } else if (command == "build" && arg == "--native-backend=llvm-direct") {
            backendFlagSeen = true;
            buildBackend = claw::driver::NativeBuildBackend::LlvmDirect;
        } else if (command == "build" && arg == "--native-backend=llvm-direct-lld") {
            backendFlagSeen = true;
            buildBackend = claw::driver::NativeBuildBackend::LlvmDirectLld;
        } else if (command == "build" && arg == "--native-backend=clang") {
            backendFlagSeen = true;
            buildBackend = claw::driver::NativeBuildBackend::Clang;
        } else if (command == "build" && arg.size() > 1 && arg.front() == '-') {
            printBuildError("unknown build option " + std::string(arg));
            printBuildFailure(positional.empty() ? "<input>" : positional[0]);
            return 1;
        } else {
            positional.emplace_back(arg);
        }
    }
    if (positional.empty() || positional.size() > 2) {
        if (command == "build") {
            printBuildError("usage: claw build [--release] <input> [output]");
            printBuildFailure(positional.empty() ? "<input>" : positional[0]);
        } else {
            printUsage(true);
        }
        return 1;
    }
    const std::string filepath = positional[0];
    const std::string outputArg = positional.size() == 2 ? positional[1] : std::string{};

    if (command == "doc" && argc != 3) {
        std::cerr << "Usage: claw doc <source.cat>\n";
        return 1;
    }

    const auto buildStarted = std::chrono::steady_clock::now();
    buildProgress.setContext(std::filesystem::path(filepath).stem().string() + "::main");
    buildProgress.begin();

    std::filesystem::path openedPath;
    std::vector<std::filesystem::path> triedPaths;
    std::string source;
    std::string diagnosticPath;
    std::string buildName = std::filesystem::path(filepath).stem().string();
    try {
        if (!resolveInputPath(filepath, &openedPath, &triedPaths)) {
            buildProgress.beforeMessage();
            printOpenFailure(filepath, triedPaths);
            if (command == "build") printBuildFailure(buildName);
            buildProgress.fail("input path unresolved; see details");
            return 1;
        }

        source = std::filesystem::is_regular_file(openedPath)
            ? readFileBestEffort(openedPath.string())
            : std::string{};
        diagnosticPath = openedPath.empty() ? filepath : openedPath.string();
    } catch (const std::filesystem::filesystem_error& e) {
        buildProgress.beforeMessage();
        std::cerr << "Input path check failed: " << e.what() << "\n";
        if (command == "build") printBuildFailure(buildName);
        buildProgress.fail("input path check failed; see error above");
        return 1;
    }

    try {
        if (command == "doc") {
            if (!std::filesystem::is_regular_file(openedPath) || openedPath.extension() != ".cat") {
                std::cerr << "claw doc expects a regular .cat source file.\n";
                return 1;
            }

            claw::frontend::Lexer lexer(source);
            claw::frontend::Parser parser(lexer.tokenize());
            auto realm = parser.parseFile();
            auto warnings = attachPath(realm->warnings, openedPath);
            if (!warnings.empty()) {
                std::cerr << formatDiagnosticsWithSources(warnings, diagnosticPath, source, command == "build") << "\n";
            }
            std::cout << renderDocumentation(*realm);
            return 0;
        }

        claw::workspace::ProjectLoader loader;
        auto project = loader.load(openedPath.empty() ? std::filesystem::path(filepath) : openedPath);
        const std::string projectName = project.config.has_value() && !project.config->name.empty()
            ? project.config->name : project.units[project.entryIndex].ast->name;
        if (command == "build") {
            buildName = projectName;
            buildProgress.setTotal(2 * project.units.size() + 4);
            buildProgress.setContext(buildUnitContext(project, project.units[project.entryIndex], projectName));
        }
        buildProgress.advance();
        buildProgress.stage(claw::driver::NativeBuildStage::Checking);

        const auto warnings = collectProjectWarnings(project);
        if (!warnings.empty()) {
            buildProgress.beforeMessage();
            std::cerr << formatDiagnosticsWithSources(warnings, diagnosticPath, source, command == "build") << "\n";
        }
        neutralizeRootEntrySharedDecls(project);
        validateMainDeclarations(project);
        validateMainCalls(project);

        std::vector<std::unique_ptr<claw::frontend::SemanticAnalyzer>> analyzers;
        analyzers.reserve(project.units.size());

        for (const auto& unit : project.units) {
            if (command == "build") {
                buildProgress.setContext(buildUnitContext(project, unit, projectName));
                buildProgress.stage(claw::driver::NativeBuildStage::Checking);
            }
            auto sema = std::make_unique<claw::frontend::SemanticAnalyzer>(unit.importedBindings, project.target);
            const auto emitSemanticWarnings = [&]() {
                const auto semanticWarnings = attachPath(sema->warnings(), unit.path);
                if (!semanticWarnings.empty()) {
                    buildProgress.beforeMessage();
                    std::cerr << formatDiagnosticsWithSources(semanticWarnings, diagnosticPath, source, command == "build") << "\n";
                }
            };
            try {
                sema->analyze(unit.ast.get());
            } catch (const claw::frontend::DiagnosticError& error) {
                emitSemanticWarnings();
                throw claw::frontend::DiagnosticError(error.what(), attachPath(error.diagnostics(), unit.path));
            }
            emitSemanticWarnings();
            analyzers.push_back(std::move(sema));
            if (command == "build") buildProgress.advance();
        }

        validateEntryPoint(project, *analyzers[project.entryIndex], command == "validate" || command == "build");

        if (command == "air") {
            claw::frontend::AirEmitter air(*analyzers[project.entryIndex]);
            std::cout << air.emit(project.units[project.entryIndex].ast.get());
            return 0;
        }

        std::vector<std::unique_ptr<claw::frontend::OwnershipChecker>> ownershipCheckers;
        ownershipCheckers.reserve(project.units.size());
        for (size_t i = 0; i < project.units.size(); ++i) {
            if (command == "build") {
                buildProgress.setContext(buildUnitContext(project, project.units[i], projectName));
                buildProgress.stage(claw::driver::NativeBuildStage::Ownership);
            }
            auto ownership = std::make_unique<claw::frontend::OwnershipChecker>();
            try {
                ownership->check(project.units[i].ast.get(), *analyzers[i]);
            } catch (const claw::frontend::DiagnosticError& error) {
                throw claw::frontend::DiagnosticError(error.what(), attachPath(error.diagnostics(), project.units[i].path));
            }
            ownershipCheckers.push_back(std::move(ownership));
            if (command == "build") buildProgress.advance();
        }

        if (command == "oir" || command == "lir" || command == "llvm" || command == "build") {
            std::vector<claw::frontend::OirUnitView> units;
            units.reserve(project.units.size());
            for (size_t i = 0; i < project.units.size(); ++i) {
                units.push_back(claw::frontend::OirUnitView{project.units[i].ast.get(), analyzers[i].get(), &ownershipCheckers[i]->result()});
            }

            const bool emitWholeProject = project.structuredPackage &&
                project.units[project.entryIndex].path.filename() == "main.cat" &&
                project.units[project.entryIndex].path.parent_path().lexically_normal() == project.packageRoot.lexically_normal();

            if (command == "oir") {
                if (emitWholeProject) {
                    std::cout << claw::frontend::emitOirProgram(project.units[project.entryIndex].ast->name, units);
                } else {
                    claw::frontend::OirEmitter oir(*analyzers[project.entryIndex], &ownershipCheckers[project.entryIndex]->result());
                    std::cout << oir.emit(project.units[project.entryIndex].ast.get());
                }
            } else if (command == "lir") {
                if (emitWholeProject) {
                    std::cout << claw::frontend::emitLirProgram(project.units[project.entryIndex].ast->name, units);
                } else {
                    claw::frontend::OirEmitter oir(*analyzers[project.entryIndex], &ownershipCheckers[project.entryIndex]->result());
                    const std::string entryRealm = project.units[project.entryIndex].ast->name;
                    const claw::frontend::OirProgram program{entryRealm, entryRealm + "::main", {oir.lowerRealm(project.units[project.entryIndex].ast.get())}};
                    std::cout << claw::frontend::emitLirProgram(program);
                }
            } else if (command == "llvm") {
                if (emitWholeProject) {
                    std::cout << claw::codegen::emitLlvmIr(project.units[project.entryIndex].ast->name, units);
                } else {
                    claw::frontend::OirEmitter oir(*analyzers[project.entryIndex], &ownershipCheckers[project.entryIndex]->result());
                    const std::string entryRealm = project.units[project.entryIndex].ast->name;
                    const claw::frontend::OirProgram program{entryRealm, entryRealm + "::main", {oir.lowerRealm(project.units[project.entryIndex].ast.get())}};
                    std::cout << claw::codegen::emitLlvmIr(claw::frontend::buildLirProgram(program));
                }
            } else {
                std::filesystem::path outputPath = outputArg.empty()
                    ? claw::driver::defaultNativeOutputPath(project)
                    : resolveOutputPath(outputArg);
                if (!outputPath.has_extension()) {
                    outputPath += ".exe";
                }
                buildProgress.setContext(buildUnitContext(project, project.units[project.entryIndex], projectName));
                const auto builtPath = claw::driver::buildNativeExecutable(
                    project,
                    project.units[project.entryIndex].ast->name,
                    units,
                    std::filesystem::path(argv[0]),
                    outputPath,
                    buildProfile,
                    [&buildProgress](claw::driver::NativeBuildStage stage) {
                        buildProgress.stage(stage);
                    },
                    [&buildProgress]() { buildProgress.beforeMessage(); },
                    buildBackend);
                const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - buildStarted).count();
                buildProgress.succeed();
                const std::string finished = "Finished native release [" +
                    std::string(buildProfile == claw::driver::NativeBuildProfile::Release ? "optimized" : "debug + unoptimized") +
                    "] in " + std::to_string(elapsed) + "s";
                const std::string output = "     Output " + std::filesystem::absolute(builtPath).string();
                if (diagnosticColorEnabled()) {
                    std::cerr << "\033[1;32m" << finished << "\033[0m\n"
                              << "\033[36;2m" << output << "\033[0m\n";
                } else {
                    std::cerr << finished << "\n" << output << "\n";
                }
            }
            return 0;
        }
        if (command == "validate") {
            std::cout << "Workspace graph validated";
            if (project.config.has_value()) {
                std::cout << " for project " << project.config->name
                          << " (edition " << project.config->edition << ")";
            }
            std::cout << ", entry module: "
                      << project.units[project.entryIndex].ast->name << "\n";
            return 0;
        }

        std::cout << "Check passed for module: " << project.units[project.entryIndex].ast->name
                  << "\n";
    } catch (const claw::frontend::DiagnosticError& e) {
        buildProgress.beforeMessage();
        std::cerr << formatDiagnosticsWithSources(e.diagnostics(), diagnosticPath, source, command == "build") << "\n";
        if (command == "build") printBuildFailure(buildName);
        buildProgress.fail("compile rejected; see diagnostics");
        return 1;
    } catch (const std::exception& e) {
        buildProgress.beforeMessage();
        if (command == "build") {
            printBuildError(e.what());
            printBuildFailure(buildName);
        } else {
            std::cerr << "Compilation failed: " << e.what() << "\n";
        }
        buildProgress.fail("native build failed; see error above");
        return 1;
    }

    return 0;
}
