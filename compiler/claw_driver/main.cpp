#include "claw_driver/driver_internal.h"

#include "claw_ownership/ownership.h"
#include "claw_semantic/type_checking/sema.h"
#if defined(CLAW_ENABLE_LLVM_OBJECT)
#include "claw_backend/codegen/llvm_direct.h"
#endif
#include "claw_frontend/diagnostics/compiler_stack.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_driver/native_build.h"
#include "claw_ir/hir/hir.h"
#include "claw_ir/lir/lir.h"
#include "claw_ir/mir/mir.h"
#include "claw_ir/mir/validation/mir_validation.h"
#include "claw_driver/driver_fmt.h"
#include "claw_frontend/lexer/lexer.h"
#include "claw_frontend/parser/parser.h"
#include "claw_driver/workspace/workspace.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <fstream>

using namespace claw::driver::driver_detail;

namespace {

// The whole driver runs on the provisioned compiler stack
// (claw_frontend/diagnostics/compiler_stack.h): the parser
// depth guards bound recursion, and the provisioned stack
// makes every program inside those guards check the same
// in Debug and Release builds instead of segfaulting on
// the default 8 MB main-thread stack at -O0.
int runClawMain(int argc, char** argv) {
    const bool requestedBuild = argc > 1 &&
        (std::string_view(argv[1]) == "build" || std::string_view(argv[1]) == "build-native" ||
         std::string_view(argv[1]) == "run");
    BuildProgress buildProgress(requestedBuild);

    // Help/version/unknown-command surface, before any command runs:
    //   claw --help | -h | help            global help, stdout, exit 0
    //   claw help <command>                command help, stdout, exit 0
    //   claw <command> --help | -h         command help, stdout, exit 0
    //   claw --version | -V | version      version, stdout, exit 0
    // Anything else unknown is a usage error: a named error line
    // (with a did-you-mean for a near command typo) plus help, on
    // stderr, exit 1. Color follows the destination stream.
    const auto printVersion = []() {
#ifndef CLAW_VERSION
#define CLAW_VERSION "unknown"
#endif
        // Version comes from CMake project(VERSION ...) in the root
        // CMakeLists.txt (single source); the surface note is a
        // milestone claim, kept separate from the version number.
#ifdef CLAW_ENABLE_LLVM_OBJECT
        std::cout << "claw (C@ compiler) " CLAW_VERSION
                     " (development build; language surface v0.1-v0.3; LLVM backend)\n";
#else
        std::cout << "claw (C@ compiler) " CLAW_VERSION
                     " (development build; language surface v0.1-v0.3; no-LLVM frontend-only variant)\n";
#endif
    };
    const auto unknownCommand = [](std::string_view raw) {
        std::cerr << cliErrorPrefix() << "unknown command '" << raw << "'\n";
        if (const std::string suggestion = suggestCommand(raw);
            !suggestion.empty()) {
            std::cerr << cliHelpPrefix() << "did you mean 'claw " << suggestion
                      << "'?\n";
        }
        printUsage(true);
        return 1;
    };
    if (argc == 1) {
        printUsage(true);
        return 1;
    }
    {
        const std::string_view first(argv[1]);
        if (first == "--help" || first == "-h") {
            if (argc == 2) {
                printUsage();
                return 0;
            }
            std::cerr << cliErrorPrefix() << "unexpected argument '"
                      << argv[2] << "' after '" << first << "'\n"
                      << cliHelpPrefix()
                      << "use 'claw --help' for global help or 'claw help "
                         "<command>' for one command\n";
            printUsage(true);
            return 1;
        }
        if (first == "help") {
            if (argc == 2) {
                printUsage();
                return 0;
            }
            if (argc > 3) {
                std::cerr << cliErrorPrefix() << "unexpected argument '"
                          << argv[3] << "' after 'claw help " << argv[2]
                          << "'\n"
                          << cliHelpPrefix()
                          << "use 'claw help <command>' with one command\n";
                printUsage(true);
                return 1;
            }
            if (std::string_view(argv[2]) == "--help" ||
                std::string_view(argv[2]) == "-h") {
                printCommandHelp("help");
                return 0;
            }
            const std::string topic = helpTopicForCommand(argv[2]);
            if (topic.empty()) {
                return unknownCommand(argv[2]);
            }
            printCommandHelp(topic);
            return 0;
        }
        if (first == "--version" || first == "-V" || first == "version") {
            if (argc == 3 && (std::string_view(argv[2]) == "--help" ||
                              std::string_view(argv[2]) == "-h")) {
                printCommandHelp("version");
                return 0;
            }
            if (argc == 2) {
                printVersion();
                return 0;
            }
            std::cerr << cliErrorPrefix() << "unexpected argument '"
                      << argv[2] << "' after '" << first << "'\n"
                      << cliHelpPrefix()
                      << "use 'claw --version' on its own\n";
            printUsage(true);
            return 1;
        }
        const std::string topic = helpTopicForCommand(first);
        if (topic.empty()) {
            return unknownCommand(first);
        }
        for (int i = 2; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "--help" || arg == "-h") {
                if (argc == 3) {
                    printCommandHelp(topic);
                    return 0;
                }
                // Help takes no other argument, exactly like
                // --version: `claw build -h x.cat` must not print
                // help and silently ignore the file.
                const std::string_view extra =
                    i == 2 ? std::string_view(argv[3])
                           : std::string_view(argv[2]);
                std::cerr << cliErrorPrefix() << "unexpected argument '"
                          << extra << "' with 'claw " << first << " "
                          << arg << "'\n"
                          << cliHelpPrefix() << "use 'claw " << first
                          << " --help' on its own\n";
                printCommandHelp(topic, true);
                return 1;
            }
        }
    }
    const bool isRun = argc > 1 && std::string_view(argv[1]) == "run";
    if (argc > 1 && (std::string_view(argv[1]) == "clean" || std::string_view(argv[1]) == "fmt")) {
        namespace fs = std::filesystem;
        const std::string_view cmd(argv[1]);
        fs::path target = argc > 2 ? argv[2] : ".";
        if (cmd == "clean") {
            return runCleanCommand(argc, argv);
        }
        return claw::driver::runFmtCommand(argc, argv);
    }
    if (argc > 1 && std::string_view(argv[1]) == "init") {
        return runInitCommand(argc, argv);
    }
    const std::string rawCommand = argv[1];
    const std::string command = canonicalizeCommand(rawCommand);
    const std::string topic = helpTopicForCommand(rawCommand);
    claw::driver::NativeBuildProfile buildProfile = claw::driver::NativeBuildProfile::Debug;
    // There is exactly one native backend (direct LLVM module
    // construction, IR runtime, in-process LLD, no external clang)
    // and no flag selects it: a one-choice flag would be a second
    // way to say the default. Every unrecognized option -- on
    // build, run, and every other verb alike -- is the generic
    // unknown-option error below, tutoring the one usage form.
    const bool releaseAllowed = command == "build" || command == "llvm";
    const bool jsonAllowed = command == "ast";
    // One default-input rule for every project verb (build, run,
    // check, validate, ast, hir, mir, mir-check, lir, llvm): with
    // no [input] the current folder is the input, so it must be a
    // project root (claw.toml) -- exactly what `claw run` already
    // meant, now shared by `claw build [--release]` and the rest
    // instead of each verb inventing its own requirement. A
    // folder without claw.toml (a lone .cat file included) is
    // rejected by the loader with the init/single-file tutor,
    // never searched for an entry. `claw doc` is the one
    // exception: it renders one .cat file and workspace-wide
    // documentation is not generated yet, so its file stays
    // required. fmt/clean/init already default to the current
    // folder in their own commands above.
    const bool inputRequired = false; // doc defaults to the project entry
    const std::string usageForm =
        isRun ? "claw run [--release] [input] [output]"
              : command == "build"
                    ? "claw build [--release] [input] [output]"
                    : command == "llvm" ? "claw llvm [--release] [input]"
                    : command == "ast"
                          ? "claw ast [--json] [input] [output]"
                          : command == "doc" ? "claw doc [source.cat | project]"
                                             : "claw " + topic + " [input]";
    const auto usageError = [&](const std::string& message) {
        if (command == "build") {
            printBuildError(message);
            std::cerr << cliHelpPrefix() << "use '" << usageForm << "'\n";
        } else {
            std::cerr << cliErrorPrefix() << message << "\n";
            printCommandHelp(topic, true);
        }
        return 1;
    };
    std::vector<std::string> positional;
    // Name a build failure before the project loads (usage
    // error, frontend-only rejection, folder without claw.toml):
    // the explicit input as given, or the current folder's own
    // name for the default workspace input -- never the
    // placeholder `<input>` or a bare `.`. Once the project
    // loads, buildName becomes the manifest project name below.
    const auto preLoadBuildName = [&positional]() {
        if (!positional.empty()) return positional[0];
        std::error_code ec;
        const std::filesystem::path cwd =
            std::filesystem::current_path(ec);
        const std::string name =
            ec ? std::string{} : cwd.filename().string();
        return name.empty() ? std::string(".") : name;
    };
    bool releaseFlagSeen = false;
    bool jsonFlagSeen = false;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (jsonAllowed && arg == "--json") {
            if (jsonFlagSeen) {
                return usageError(
                    "option --json was given more than once");
            }
            jsonFlagSeen = true;
        } else if (releaseAllowed && arg == "--release") {
            if (releaseFlagSeen) {
                const int rc = usageError(
                    "option --release was given more than once");
                if (command == "build") {
                    printBuildFailure(preLoadBuildName());
                }
                return rc;
            }
            releaseFlagSeen = true;
            buildProfile = claw::driver::NativeBuildProfile::Release;
        } else if (arg.size() > 1 && arg.front() == '-') {
            const int rc = usageError(
                std::string(command == "build" ? "unknown build option "
                                               : "unknown option ") +
                std::string(arg) + " for 'claw " + topic + "'");
            if (command == "build") {
                printBuildFailure(preLoadBuildName());
            }
            return rc;
        } else {
            positional.emplace_back(arg);
        }
    }
    const size_t maxPositional =
        command == "build" || command == "ast" ? 2 : 1;
    if ((inputRequired && positional.empty()) ||
        positional.size() > maxPositional) {
        const std::string message =
            positional.empty()
                ? "missing input for 'claw " + topic + "'"
                : "unexpected extra argument '" +
                      positional[maxPositional] + "' for 'claw " + topic +
                      "'";
        const int rc = usageError(message);
        if (command == "build") {
            printBuildFailure(preLoadBuildName());
        }
        return rc;
    }
#ifndef CLAW_ENABLE_LLVM_OBJECT
    // A missing input is reported as itself (CAT0003) before
    // the frontend-only backend rejection: `claw llvm --release
    // missing.cat` is an input error, not a backend error.
    if (!positional.empty()) {
        std::filesystem::path opened;
        std::vector<std::filesystem::path> tried;
        if (!resolveInputPath(positional[0], &opened, &tried)) {
            buildProgress.beforeMessage();
            printOpenFailure(positional[0], tried);
            if (command == "build") {
                printBuildFailure(
                    std::filesystem::path(positional[0]).stem().string());
            }
            return 1;
        }
    }
    if (command == "build") {
        // Frontend-only variant: reject build/run early, after
        // command-line parsing and before progress or semantic
        // analysis. Check/fmt/doc/mir-check/validate/ast/hir/mir/lir/
        // init/clean keep working in this build; claw llvm does
        // not (Fase 4: IR inspection uses the direct builder).
        printFrontendOnlyBuildRejection();
        printBuildFailure(preLoadBuildName());
        return 1;
    }
    if (command == "llvm") {
        printFrontendOnlyLlvmRejection();
        return 1;
    }
#endif
    // One input rule for every project verb, enforced by
    // ProjectLoader::load: a project folder (claw.toml, entry
    // root main.cat), its claw.toml or root main.cat, a module
    // file inside a project, or a standalone single .cat file.
    // With no [input] the input is the current folder, which
    // must therefore be a project root; a folder without
    // claw.toml is rejected with the same init/single-file
    // tutor on every verb, never searched recursively for a
    // lone .cat file. The first positional is always the
    // input, so [output] is never guessed from a lone name.
    const std::string filepath = positional.empty() ? "." : positional[0];
    const std::string outputArg = positional.size() == 2 ? positional[1] : std::string{};

    const auto buildStarted = std::chrono::steady_clock::now();
    std::string buildName = positional.empty()
        ? preLoadBuildName()
        : std::filesystem::path(filepath).stem().string();
    buildProgress.setContext(buildName + "::main");
    buildProgress.begin();

    std::filesystem::path openedPath;
    std::vector<std::filesystem::path> triedPaths;
    std::string source;
    std::string diagnosticPath;
    // Warnings are collected but emitted late, exactly once: after
    // the primary diagnostics when a later stage rejects the
    // program, or just before the success output when nothing does.
    // That covers both families: project warnings (dead code
    // CAT0301, doc CAT0007, shared-in-root-main) collected once the
    // project loads, and per-unit semantic warnings (CAT0106
    // non-final expression, CAT0118 deprecated use) collected as
    // each unit is analyzed. Emitting (and, in a release build,
    // promoting) project warnings up front used to return before
    // semantic/ownership/MIR analysis ran, so a release build with
    // dead code plus a type or borrow error reported only CAT0301
    // and hid the real error; per-unit semantic warnings used to
    // print during analysis and never promoted at all, so a release
    // build succeeded past them. The order is now deterministic in
    // every mode: stage errors first (coded, with span and tutor
    // help), then the semantic warnings in unit analysis order,
    // then the project warnings. In a release build every warning
    // except a deprecation warning (CAT0118, ratified 2027-01-01:
    // deprecated API stays usable for its one deprecation release)
    // is promoted to an error with the CAT0008 summary last;
    // CAT0118 stays a warning and never blocks the artifact.
    std::vector<claw::frontend::Diagnostic> projectWarnings;
    std::vector<claw::frontend::Diagnostic> semanticWarnings;
    bool projectWarningsEmitted = false;
    const bool releaseBuild = command == "build" &&
        buildProfile == claw::driver::NativeBuildProfile::Release;
    const auto hasReleaseBlockingWarnings = [&]() {
        const auto blocking = [](const claw::frontend::Diagnostic& warning) {
            return warning.code != "CAT0118";
        };
        return std::any_of(semanticWarnings.begin(),
                           semanticWarnings.end(), blocking) ||
               std::any_of(projectWarnings.begin(),
                           projectWarnings.end(), blocking);
    };
    const auto emitProjectWarnings =
        [&](const std::vector<claw::frontend::Diagnostic>& rootErrors = {}) {
        if (projectWarningsEmitted) {
            return;
        }
        projectWarningsEmitted = true;
        // Cascade suppression (integration batch 28), deliberately
        // narrow: a dead-code warning the root error itself
        // caused is noise on top of that error -- a typo'd use
        // (`answr`, did-you-mean 'answer') makes its binding
        // "unused", an unknown field makes every real field
        // "never read", a duplicate declaration orphans the
        // first binding, and an initializer error (overflow
        // literal) orphans its binding on the same line.
        // Genuine dead code beside an unrelated error still
        // shows, in check and in release (the pinned order:
        // root error, then CAT0301, then CAT0008).
        const auto quotedName = [](const std::string& message,
                                   const std::string& marker) {
            const size_t at = message.find(marker);
            if (at == std::string::npos) return std::string{};
            const size_t begin = at + marker.size();
            const size_t end = message.find('\'', begin);
            return end == std::string::npos
                ? std::string{}
                : message.substr(begin, end - begin);
        };
        const auto isCascade = [&](const claw::frontend::Diagnostic& warning) {
            if (warning.stage != "dead-code") return false;
            const std::string name = quotedName(warning.message, "'");
            const std::string shape =
                quotedName(warning.message, "of shape '");
            const bool unusedBinding =
                warning.message.rfind("unused ", 0) == 0 &&
                warning.message.find("private") == std::string::npos &&
                warning.message.find("import") == std::string::npos;
            for (const auto& error : rootErrors) {
                const std::string errorPath =
                    error.path.empty() ? diagnosticPath : error.path;
                if (errorPath != warning.path) continue;
                if (!name.empty() &&
                    error.message.find("did you mean") !=
                        std::string::npos &&
                    error.message.find(name) != std::string::npos) {
                    return true;
                }
                if (!name.empty() && error.code == "CAT0105" &&
                    error.message.find(name) != std::string::npos) {
                    return true;
                }
                if (!shape.empty() &&
                    error.message.find("Unknown field") !=
                        std::string::npos &&
                    error.message.find("on type " + shape) !=
                        std::string::npos) {
                    return true;
                }
                if (unusedBinding && warning.span.line != 0 &&
                    error.span.line == warning.span.line) {
                    return true;
                }
            }
            return false;
        };
        std::vector<claw::frontend::Diagnostic> allWarnings =
            semanticWarnings;
        for (const auto& warning : projectWarnings) {
            if (isCascade(warning)) {
                continue;
            }
            allWarnings.push_back(warning);
        }
        if (allWarnings.empty()) {
            return;
        }
        buildProgress.beforeMessage();
        if (!releaseBuild) {
            std::cerr << formatDiagnosticsWithSources(
                             allWarnings, diagnosticPath, source,
                             command == "build")
                      << "\n";
            return;
        }
        // Release treats warnings as errors, with one ratified
        // exception: a deprecation warning (CAT0118) stays a
        // warning so deprecated API remains usable through its
        // one deprecation release. Name dead code (CAT0301)
        // explicitly so it is clear it must be fixed, not merely
        // noted, before release.
        auto releaseDiagnostics = std::move(allWarnings);
        bool hasDeadCode = false;
        bool hasBlockingWarning = false;
        for (auto& diagnostic : releaseDiagnostics) {
            if (diagnostic.code == "CAT0118") {
                continue;
            }
            hasBlockingWarning = true;
            if (diagnostic.stage == "dead-code") hasDeadCode = true;
            diagnostic.severity = claw::frontend::DiagnosticSeverity::Error;
        }
        std::cerr << formatDiagnosticsWithSources(releaseDiagnostics, diagnosticPath, source, true) << "\n";
        if (hasDeadCode) {
            std::cerr << "error[CAT0008]: warnings other than deprecation warnings (CAT0118) are treated as errors in a release build, and dead code (CAT0301) must be fixed before release. Hint: fix the diagnostics above, or build without --release while iterating.\n";
        } else if (hasBlockingWarning) {
            std::cerr << "error[CAT0008]: warnings other than deprecation warnings (CAT0118) are treated as errors in a release build. Hint: fix the warnings above, or build without --release while iterating.\n";
        }
    };
    try {
        if (!resolveInputPath(filepath, &openedPath, &triedPaths)) {
            buildProgress.beforeMessage();
            printOpenFailure(filepath, triedPaths);
            if (command == "build") printBuildFailure(buildName);
            buildProgress.fail("input path not found; see the details above");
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
            // One .cat file, or a project (folder / claw.toml /
            // no input = current folder). The project loader
            // decides the entry file from the manifest
            // (entry = "lib.cat" documents the library gate
            // even when a stray main.cat sits beside it;
            // entry = "main.cat" documents root main.cat) and
            // resolves imports, so a gate that only re-exports
            // (`share import src.api.{ ... }`) documents the
            // re-exported items with their origin `///`.
            // Body semantics are not validated: run `check`
            // separately.
            if (std::filesystem::is_directory(openedPath) ||
                openedPath.filename() == "claw.toml") {
                const auto root = std::filesystem::is_directory(openedPath)
                    ? openedPath : openedPath.parent_path();
                if (!std::filesystem::is_regular_file(root / "claw.toml")) {
                    std::cerr << cliErrorPrefix()
                              << "claw doc: '" << root.string()
                              << "' is not a project folder (no claw.toml).\n"
                              << cliHelpPrefix()
                              << "pass one .cat file, or a project folder "
                                 "containing claw.toml\n";
                    return 1;
                }
            } else if (!std::filesystem::is_regular_file(openedPath) ||
                       openedPath.extension() != ".cat") {
                std::cerr << cliErrorPrefix()
                          << "claw doc expects one regular .cat source file "
                             "or a project folder; '"
                          << openedPath.string() << "' is not a .cat file.\n"
                          << cliHelpPrefix()
                          << "pass one .cat file (a module file inside a "
                             "project works) or the project folder\n";
                return 1;
            }

            claw::workspace::ProjectLoader docLoader;
            auto docProject = docLoader.load(openedPath);
            const auto& entryUnit =
                docProject.units[docProject.entryIndex];
            const std::filesystem::path docPath = entryUnit.path;
            source = entryUnit.source;
            diagnosticPath = docPath.string();
            auto warnings = attachPath(entryUnit.ast->warnings, docPath);
            if (!warnings.empty()) {
                std::cerr << formatDiagnosticsWithSources(warnings, diagnosticPath, source, command == "build") << "\n";
            }
            const auto rendered = renderDocumentation(
                *entryUnit.ast, entryUnit.importedBindings);
            std::cout << rendered.markdown;
            if (rendered.markdown.empty()) {
                // Never succeed silently: an empty result used
                // to be indistinguishable from the command not
                // running at all.
                std::cerr << cliHelpPrefix()
                          << "claw doc: no documented share items in '"
                          << docPath.string() << "' ("
                          << rendered.shareTotal
                          << " share item(s), "
                          << rendered.shareUndocumented
                          << " without a /// comment). Hint: put a /// "
                             "comment directly above a share fn/shape/"
                             "choice/contract, or above the item where "
                             "it is defined when lib.cat re-exports it "
                             "with `share import`, for example:\n"
                          << "  /// Adds two numbers.\n"
                          << "  share fn add(a: Int32, b: Int32) -> Int32 "
                             "{ return a + b }\n";
            }
            return 0;
        }

        claw::workspace::ProjectLoader loader;
        auto project = loader.load(openedPath.empty() ? std::filesystem::path(filepath) : openedPath);
        const std::string projectName = project.config.has_value() && !project.config->name.empty()
            ? project.config->name : project.units[project.entryIndex].ast->name;
        if (command == "build") {
            buildName = projectName;
            buildProgress.setPackage(projectName, project.config.has_value() && !project.config->version.empty() ? project.config->version : "0.1.0");
            buildProgress.setTotal(2 * project.units.size() + 4);
            buildProgress.setContext(buildUnitContext(project, project.units[project.entryIndex], projectName));
        }
        if (project.isLibrary &&
            (command == "build" || command == "validate" ||
             (command == "llvm" && releaseFlagSeen))) {
            const std::string verb =
                isRun ? "run"
                      : command == "llvm" ? "llvm --release" : command;
            std::cerr << cliErrorPrefix() << "'" << projectName
                      << "' is a library package (entry = \"lib.cat\"); "
                      << "`claw " << verb
                      << "` needs an application with fn main in root "
                         "main.cat.\n"
                      << cliHelpPrefix()
                      << "check the library with `claw check`, document "
                         "it with `claw doc`, or depend on it from an "
                         "application: name = { path = \"...\" } under "
                         "[dependencies] in the application's claw.toml\n";
            if (command == "build") printBuildFailure(projectName);
            return 1;
        }
        if (command == "ast") {
            // Parse-stage inspection: dump the tree exactly as
            // parsed, before entry validation, dead-code
            // collection, or semantic analysis can rewrite or
            // reject it. A parse error still fails in the loader
            // above, before any output file is touched.
            return runAstCommand(project, jsonFlagSeen, outputArg,
                                 diagnosticPath, source);
        }
        // A module file inside a project loads in project
        // context so check and the inspection verbs can work
        // on that module, but it is not a program entry: fn
        // main lives only in root main.cat. The entry verbs
        // (build/run, validate, llvm --release whole-program)
        // reject it here with the project-root tutor instead
        // of demanding a fn main in the module or writing
        // output under the module's subfolder.
        if (project.structuredPackage &&
            !isRootMainEntryUnit(
                project, project.units[project.entryIndex]) &&
            (command == "build" || command == "validate" ||
             (command == "llvm" && releaseFlagSeen))) {
            const std::string verb =
                isRun ? "run"
                      : command == "llvm" ? "llvm --release" : command;
            claw::frontend::Diagnostic diagnostic;
            diagnostic.stage = "entry";
            diagnostic.message =
                "'" + project.units[project.entryIndex].path.string() +
                "' is a module inside the project at '" +
                project.packageRoot.string() +
                "', and fn main lives only in root main.cat, so "
                "this file has no program entry for `claw " +
                verb + "`. Hint: pass the project root '" +
                project.packageRoot.string() +
                "' or its root main.cat instead; `claw check` on "
                "this file still checks the module on its own.";
            diagnostic.path =
                project.units[project.entryIndex].path.string();
            throw claw::frontend::DiagnosticError(
                "Entry point validation failed.", {diagnostic});
        }
        buildProgress.advance();
        buildProgress.stage(claw::driver::NativeBuildStage::Checking);

        // Collect now, emit late (see emitProjectWarnings above):
        // entry/semantic/ownership/MIR errors must be reported
        // first and must never be hidden behind dead code, in a
        // release build or any other mode. The release gate itself
        // sits in the build branch, after lowering and admission
        // validation, so it cannot cover those diagnostics either.
        projectWarnings = collectProjectWarnings(project);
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
            // Each unit gates `@since`/`@deprecated` uses against
            // its own package's edition. The bundled stdlib is
            // the official `std` package, so its units gate
            // against stdlib/claw.toml like any library package;
            // a standalone file targets the current edition.
            std::string unitEdition =
                claw::frontend::compat::currentEdition();
            if (unit.packageIndex < project.packages.size() &&
                project.packages[unit.packageIndex].config.has_value() &&
                !project.packages[unit.packageIndex].config->edition.empty()) {
                unitEdition =
                    project.packages[unit.packageIndex].config->edition;
            } else if (project.config.has_value() &&
                       !project.config->edition.empty()) {
                unitEdition = project.config->edition;
            }
            auto sema = std::make_unique<claw::frontend::SemanticAnalyzer>(
                unit.importedBindings, project.target, unitEdition);
            // Collect, do not print yet: emitProjectWarnings emits
            // these after any stage error (and promotes all but
            // CAT0118 in a release build), exactly once. A unit whose analysis
            // fails still contributes the warnings it produced
            // before the error; units never reached contribute
            // none, as before.
            const auto collectSemanticWarnings = [&]() {
                auto unitWarnings = attachPath(sema->warnings(), unit.path);
                semanticWarnings.insert(
                    semanticWarnings.end(),
                    std::make_move_iterator(unitWarnings.begin()),
                    std::make_move_iterator(unitWarnings.end()));
            };
            try {
                sema->analyze(unit.ast.get());
            } catch (const claw::frontend::DiagnosticError& error) {
                collectSemanticWarnings();
                throw claw::frontend::DiagnosticError(error.what(), attachPath(error.diagnostics(), unit.path));
            }
            collectSemanticWarnings();
            analyzers.push_back(std::move(sema));
            if (command == "build") buildProgress.advance();
        }

        // `claw llvm --release` prints the exact whole-program
        // module a release build links, so it requires the entry
        // point exactly like build/validate and reports a library
        // with the coded CAT0004 entry diagnostic, not an
        // admission subset rejection. Plain `claw llvm` still
        // inspects a library module without `fn main`.
        validateEntryPoint(
            project, *analyzers[project.entryIndex],
            command == "validate" || command == "build" ||
                (command == "llvm" && releaseFlagSeen));

        if (command == "hir") {
            // A structured package's HIR covers every module, like
            // `claw mir` on the whole project; emitting only the
            // entry module would silently drop the declarations of
            // every imported module.
            const bool emitWholeProject = project.structuredPackage &&
                project.units[project.entryIndex].path.filename() == "main.cat" &&
                project.units[project.entryIndex].path.parent_path().lexically_normal() == project.packageRoot.lexically_normal();
            std::string hirText;
            if (emitWholeProject) {
                for (size_t i = 0; i < project.units.size(); ++i) {
                    claw::frontend::HirEmitter hir(*analyzers[i]);
                    hirText += hir.emit(project.units[i].ast.get());
                }
            } else {
                claw::frontend::HirEmitter hir(*analyzers[project.entryIndex]);
                hirText = hir.emit(project.units[project.entryIndex].ast.get());
            }
            emitProjectWarnings();
            std::cout << hirText;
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

        if (command == "check" || command == "validate" || command == "mir" || command == "mir-check" || command == "lir" || command == "llvm" || command == "build") {
            std::vector<claw::frontend::MirUnitView> units;
            units.reserve(project.units.size());
            for (size_t i = 0; i < project.units.size(); ++i) {
                units.push_back(claw::frontend::MirUnitView{project.units[i].ast.get(), analyzers[i].get(), &ownershipCheckers[i]->result(), project.units[i].path.string()});
            }

            const bool emitWholeProject = project.structuredPackage &&
                project.units[project.entryIndex].path.filename() == "main.cat" &&
                project.units[project.entryIndex].path.parent_path().lexically_normal() == project.packageRoot.lexically_normal();

            if (command == "check" || command == "validate") {
                // `claw check` runs the same MIR gate as build
                // (MS-06): lower every unit exactly as the build
                // path does and enforce the definite findings, so
                // a program the AST pass accepts but the MIR
                // dataflow rejects (a borrow of a temporary stored
                // in a Maybe, a closure returning such a borrow)
                // fails check with the same code, span, and tutor
                // help build gives, instead of a false green. No
                // LIR lowering or codegen runs. Dead-code warnings
                // keep their check behavior (CAT0301 stays a
                // warning here; only release builds promote it) and
                // are emitted after this gate, so a MIR error is
                // reported before them, never behind them.
                // Each unit carries its source path into MIR
                // (MirUnitView::sourcePath), so a finding in an
                // imported module points at that module's file
                // here and at the MIR -> LIR boundary build uses,
                // with no per-command path map to keep in sync.
                // `claw validate` is exactly this gate plus the
                // required entry point validateEntryPoint already
                // enforced above; it used to return success before
                // this branch, so the Maybe temporary escape was
                // CAT0202 in check/build yet validate exited 0.
                const auto program = claw::frontend::buildMirProgram(
                    project.units[project.entryIndex].ast->name, units);
                claw::frontend::mir_analysis::enforceMirCheck(program);
                emitProjectWarnings();
                if (command == "validate") {
                    std::cout << "Workspace graph validated";
                    if (project.config.has_value()) {
                        std::cout << " for project " << project.config->name
                                  << " (edition " << project.config->edition
                                  << ")";
                    }
                    std::cout << ", entry module: "
                              << project.units[project.entryIndex].ast->name
                              << "\n";
                } else {
                    std::cout << "Check passed for module: "
                              << project.units[project.entryIndex].ast->name
                              << "\n";
                }
            } else if (command == "mir") {
                std::string mirText;
                if (emitWholeProject) {
                    mirText = claw::frontend::emitMirProgram(project.units[project.entryIndex].ast->name, units);
                } else {
                    claw::frontend::MirEmitter mir(*analyzers[project.entryIndex], &ownershipCheckers[project.entryIndex]->result());
                    mirText = mir.emit(project.units[project.entryIndex].ast.get());
                }
                emitProjectWarnings();
                std::cout << mirText;
            } else if (command == "mir-check") {
                // Internal check mode: same MIR the pipeline gate sees,
                // but findings are reported instead of enforced.
                const std::string entryModule = project.units[project.entryIndex].ast->name;
                claw::frontend::MirProgram program;
                if (emitWholeProject) {
                    program = claw::frontend::buildMirProgram(entryModule, units);
                } else {
                    claw::frontend::MirEmitter mir(*analyzers[project.entryIndex], &ownershipCheckers[project.entryIndex]->result());
                    claw::frontend::MirModule entryMir = mir.lowerModule(project.units[project.entryIndex].ast.get());
                    entryMir.sourcePath = project.units[project.entryIndex].path.string();
                    program = claw::frontend::MirProgram{entryModule, entryModule + "::main", {std::move(entryMir)}};
                }
                const auto result = claw::frontend::mir_analysis::checkMirProgram(program);
                std::cout << claw::frontend::mir_analysis::formatMirCheckReport(result);
                emitProjectWarnings();
                return result.definiteCount() == 0 ? 0 : 1;
            } else if (command == "lir") {
                std::string lirText;
                if (emitWholeProject) {
                    lirText = claw::frontend::emitLirProgram(project.units[project.entryIndex].ast->name, units);
                } else {
                    claw::frontend::MirEmitter mir(*analyzers[project.entryIndex], &ownershipCheckers[project.entryIndex]->result());
                    const std::string entryModule = project.units[project.entryIndex].ast->name;
                    claw::frontend::MirModule entryMir = mir.lowerModule(project.units[project.entryIndex].ast.get());
                    entryMir.sourcePath = project.units[project.entryIndex].path.string();
                    const claw::frontend::MirProgram program{entryModule, entryModule + "::main", {std::move(entryMir)}};
                    lirText = claw::frontend::emitLirProgram(program);
                }
                emitProjectWarnings();
                std::cout << lirText;
            } else if (command == "llvm") {
#if defined(CLAW_ENABLE_LLVM_OBJECT)
                // Inspection prints exactly what a build lowers --
                // same LIR, same admission, same direct builder.
                // Without --release: the verified program IR of a
                // debug build. With --release: the exact merged
                // whole-program module a release build links, under
                // release-build admission. A form admission rejects
                // is rejected here with the same diagnostic, never
                // displayed as if it could be built. Nothing is
                // written to disk; redirect stdout to save the IR.
                const auto lir = claw::frontend::buildLirProgram(
                    project.units[project.entryIndex].ast->name, units);
                std::string irText;
                try {
                    irText = claw::codegen::emitDirectNativeIr(
                        lir, releaseFlagSeen,
                        claw::driver::moduleSourcePaths(project));
                } catch (const std::exception& error) {
                    const std::string message = error.what();
                    if (message.rfind("unsupported for native compilation:", 0) != 0) {
                        throw;
                    }
                    throw std::runtime_error(
                        message + " The native backend (the only backend; "
                        "no external clang) supports a defined subset of "
                        "the language today; this program uses something "
                        "outside that subset. No fallback was attempted.");
                }
                emitProjectWarnings();
                std::cout << irText;
#endif
            } else {
                if (releaseBuild && hasReleaseBlockingWarnings()) {
                    // The release gate (warnings other than
                    // deprecation CAT0118, dead code CAT0301 and
                    // per-unit semantic warnings included, are
                    // errors) runs only after every
                    // stage that can reject the program on its own
                    // merits has had its say: entry/semantic/
                    // ownership above, and here the MIR gate inside
                    // LIR lowering plus native admission -- the same
                    // validation buildNativeExecutable performs
                    // before touching any artifact, repeated here so
                    // a MIR/admission error (e.g. a CAT0202 borrow
                    // escape) is reported first instead of being
                    // hidden behind CAT0301. Only a program that
                    // passes all of that is rejected for its
                    // warnings alone, with no artifact produced.
                    const auto lir = claw::frontend::buildLirProgram(
                        project.units[project.entryIndex].ast->name, units);
#if defined(CLAW_ENABLE_LLVM_OBJECT)
                    try {
                        claw::codegen::admitDirectNativeProgram(
                            lir, claw::driver::moduleSourcePaths(project));
                    } catch (const std::exception& error) {
                        // Same boundary wording buildNativeExecutable
                        // gives an admission subset rejection; a coded
                        // user diagnostic passes through as itself.
                        const std::string message = error.what();
                        if (message.rfind("unsupported for native compilation:", 0) != 0) {
                            throw;
                        }
                        throw std::runtime_error(
                            message + " The native backend (the only "
                            "backend; no external clang) supports a defined "
                            "subset of the language today; this program uses "
                            "something outside that subset. No fallback was "
                            "attempted.");
                    }
#endif
                    (void)lir; // admission input; unused in the frontend-only variant
                    emitProjectWarnings();
                    return 1;
                }
                // An explicit output path is used exactly as given;
                // only the default name carries the target OS
                // executable suffix (see nativeExecutableSuffix).
                const std::filesystem::path outputPath = outputArg.empty()
                    ? claw::driver::defaultNativeOutputPath(project, buildProfile)
                    : resolveOutputPath(outputArg);
                buildProgress.setContext(buildUnitContext(project, project.units[project.entryIndex], projectName));
                // Serialize builds of one structured project:
                // concurrent builds judge the same prior
                // artifact identities and their publishes can
                // refuse both. Held across the build and the
                // auxiliary publish, released before the
                // built program runs (see ProjectBuildLock).
                auto buildLock = claw::driver::acquireProjectBuildLock(
                    project, [&buildProgress]() {
                        buildProgress.beforeMessage();
                        std::cerr << "Blocking waiting for another "
                                     "Claw build of this project "
                                     "to finish\n";
                        std::cerr.flush();
                    });
                const auto buildResult = claw::driver::buildNativeExecutable(
                    project,
                    project.units[project.entryIndex].ast->name,
                    units,
                    outputPath,
                    !outputArg.empty(),
                    buildProfile,
                    [&buildProgress](claw::driver::NativeBuildStage stage) {
                        buildProgress.stage(stage);
                    });
                const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - buildStarted).count();
                // Implicit auxiliary paths (build-info and
                // friends) are guarded like the .cat.o: never
                // followed through a symlink, never truncating
                // a user file. See writeStructuredAuxiliary.
                const auto& builtPath = buildResult.outputPath;
                claw::driver::writeStructuredAuxiliary(
                    project, builtPath, buildProfile, projectName,
                    buildResult);
                buildLock.release();
                // Linking and the auxiliary publish -- the last
                // counted step -- have both returned successfully,
                // so count that step and close the progress line
                // at the full counter now. Only then do the
                // continuation lines print below it: debug warnings
                // (after a successful build and before Completed;
                // a failed build reports its error first, see the
                // catch blocks below), then Completed and
                // Output/Running. A failure in linking or in the
                // auxiliary publish never reaches this point, so
                // it never claims the full counter or Completed.
                buildProgress.completeFinalStep();
                emitProjectWarnings();
                buildProgress.succeed();
                const std::string finished = std::string("Completed ") +
                    (buildProfile == claw::driver::NativeBuildProfile::Release ? "`release`" : "`[debug + unoptimized]`") +
                    " build in " + std::to_string(elapsed) + "s";
                if (isRun) {
                    // Completed first, then the green Running line with
                    // the binary path (relative to the working directory
                    // when it lives under it, e.g. target/debug/<name>),
                    // then the program's own output below it. Status goes
                    // to stderr; color only on a color terminal.
                    const std::filesystem::path absoluteBuilt =
                        std::filesystem::absolute(builtPath);
                    std::error_code relativeEc;
                    const std::filesystem::path relativeBuilt =
                        std::filesystem::relative(absoluteBuilt, relativeEc);
                    const std::string shownPath =
                        (!relativeEc && !relativeBuilt.empty() &&
                         *relativeBuilt.begin() != "..")
                            ? relativeBuilt.generic_string()
                            : absoluteBuilt.string();
                    if (diagnosticColorEnabled()) {
                        std::cerr << "\033[1;32m" << finished << "\033[0m\n"
                                  << "\033[1;32m     Running\033[0m " << shownPath << "\n";
                    } else {
                        std::cerr << finished << "\n"
                                  << "     Running " << shownPath << "\n";
                    }
                    std::cerr.flush(); std::cout.flush();
                    // Exec directly, never through a shell, and
                    // forward the program's exit status (or death
                    // by the same signal) exactly; see
                    // driver_run.cpp.
                    return runBuiltProgram(absoluteBuilt);
                }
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

        emitProjectWarnings();
        std::cout << "Check passed for module: " << project.units[project.entryIndex].ast->name
                  << "\n";
    } catch (const claw::frontend::DiagnosticError& e) {
        // Primary stage errors first, then the project warnings
        // (promoted errors in a release build), with dead-code
        // cascade in the erroring module suppressed (see
        // emitProjectWarnings). The once-only emitter keeps
        // either from being duplicated.
        buildProgress.beforeMessage();
        std::cerr << formatDiagnosticsWithSources(e.diagnostics(), diagnosticPath, source, command == "build") << "\n";
        emitProjectWarnings(e.diagnostics());
        if (command == "build") printBuildFailure(buildName);
        buildProgress.fail("build failed; see the errors above");
        return 1;
    } catch (const std::exception& e) {
        buildProgress.beforeMessage();
        if (command == "build") {
            printBuildError(e.what());
        } else {
            std::cerr << "error: " << e.what() << "\n";
        }
        emitProjectWarnings();
        if (command == "build") printBuildFailure(buildName);
        buildProgress.fail("native build failed; see error above");
        return 1;
    }

    return 0;
}

} // namespace

int main(int argc, char** argv) {
    return claw::frontend::runWithCompilerStack(
        [argc, argv] { return runClawMain(argc, argv); });
}
