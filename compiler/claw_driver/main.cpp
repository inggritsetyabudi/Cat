#include "claw_driver/driver_internal.h"

#include "claw_ownership/ownership.h"
#include "claw_semantic/type_checking/sema.h"
#if defined(CLAW_ENABLE_LLVM_OBJECT)
#include "claw_backend/codegen/llvm_direct.h"
#endif
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_driver/native_build.h"
#include "claw_ir/hir/hir.h"
#include "claw_ir/lir/lir.h"
#include "claw_ir/mir/mir.h"
#include "claw_ir/mir/validation/mir_validation.h"
#include "claw_frontend/ast/builtin_type_names.h"
#include "claw_frontend/lexer/lexer.h"
#include "claw_frontend/parser/parser.h"
#include "claw_driver/workspace/workspace.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <cstdlib>
#include <fstream>

using namespace claw::driver::driver_detail;

namespace {

// `claw fmt` writes builtin type/contract names in their
// lowercase surface form (Setya, 2026-12-23): any casing of a
// builtin name in code (`Int32`, `INT32`, `Vec`, `Show`) becomes
// `int32` / `vec` / `show`, and a numeric literal suffix follows
// (`255_UInt8` -> `255_uint8`). Strings, char literals, and
// comments are preserved byte for byte; user type names are not
// in the builtin table and never change. The scan is textual,
// like the rest of fmt: it does not parse, so a builtin spelling
// in a position the parser would reject is still normalized.
std::string normalizeBuiltinTypeNames(const std::string& source) {
    const auto isIdentStart = [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
    };
    const auto isIdentChar = [&](char c) {
        return isIdentStart(c) || (c >= '0' && c <= '9');
    };
    std::string out;
    out.reserve(source.size());
    size_t i = 0;
    while (i < source.size()) {
        const char c = source[i];
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '/') {
            const size_t end = source.find('\n', i);
            const size_t stop = end == std::string::npos ? source.size() : end;
            out += source.substr(i, stop - i);
            i = stop;
            continue;
        }
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '*') {
            size_t depth = 0;
            size_t j = i;
            while (j < source.size()) {
                if (source[j] == '/' && j + 1 < source.size() &&
                    source[j + 1] == '*') {
                    ++depth;
                    j += 2;
                } else if (source[j] == '*' && j + 1 < source.size() &&
                           source[j + 1] == '/') {
                    --depth;
                    j += 2;
                    if (depth == 0) {
                        break;
                    }
                } else {
                    ++j;
                }
            }
            out += source.substr(i, j - i);
            i = j;
            continue;
        }
        if (c == '"' || c == '\'') {
            size_t j = i + 1;
            while (j < source.size() && source[j] != c &&
                   source[j] != '\n') {
                if (source[j] == '\\' && j + 1 < source.size()) {
                    ++j;
                }
                ++j;
            }
            if (j < source.size() && source[j] == c) {
                ++j;
            }
            out += source.substr(i, j - i);
            i = j;
            continue;
        }
        if (isIdentStart(c)) {
            size_t j = i;
            while (j < source.size() && isIdentChar(source[j])) {
                ++j;
            }
            const std::string word = source.substr(i, j - i);
            if (const auto canonical =
                    claw::frontend::canonicalBuiltinTypeName(word)) {
                out += *claw::frontend::builtinTypeSurfaceName(*canonical);
            } else {
                out += word;
            }
            i = j;
            continue;
        }
        if (c >= '0' && c <= '9') {
            size_t j = i;
            while (j < source.size() &&
                   (isIdentChar(source[j]) || source[j] == '.')) {
                // A '.' only continues the literal when a digit
                // follows (1.25), never a member access (1.to).
                if (source[j] == '.' &&
                    (j + 1 >= source.size() || source[j + 1] < '0' ||
                     source[j + 1] > '9')) {
                    break;
                }
                ++j;
            }
            std::string literal = source.substr(i, j - i);
            const size_t underscore = literal.rfind('_');
            if (underscore != std::string::npos && underscore + 1 < literal.size()) {
                const std::string suffix = literal.substr(underscore + 1);
                if (const auto canonical =
                        claw::frontend::canonicalBuiltinTypeName(suffix)) {
                    literal = literal.substr(0, underscore + 1) +
                              *claw::frontend::builtinTypeSurfaceName(
                                  *canonical);
                }
            }
            out += literal;
            i = j;
            continue;
        }
        out += c;
        ++i;
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    const bool requestedBuild = argc > 1 &&
        (std::string_view(argv[1]) == "build" || std::string_view(argv[1]) == "build-native" ||
         std::string_view(argv[1]) == "run");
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
                         " (development build; language surface v0.1-v0.3; LLVM backend)\n";
#else
            std::cout << "claw (C@ compiler) " CLAW_VERSION
                         " (development build; language surface v0.1-v0.3; no-LLVM frontend-only variant)\n";
#endif
            return 0;
        }
    }
    const bool isRun = argc > 1 && std::string_view(argv[1]) == "run";
    if (argc > 1 && (std::string_view(argv[1]) == "clean" || std::string_view(argv[1]) == "fmt")) {
        namespace fs = std::filesystem;
        const std::string_view cmd(argv[1]);
        fs::path target = argc > 2 ? argv[2] : ".";
        if (cmd == "clean") {
            std::string mode = "default";
            bool modeSeen = false, targetSeen = false;
            target = ".";
            for (int i = 2; i < argc; ++i) {
                const std::string_view arg(argv[i]);
                if (arg == "--cache" || arg == "--all") {
                    if (modeSeen) { std::cerr << "claw clean: give only one of --cache or --all.\nUsage: claw clean [--cache | --all] [path]\n"; return 1; }
                    modeSeen = true; mode = arg;
                } else if (!arg.empty() && arg.front() == '-') {
                    std::cerr << "claw clean: unknown option " << arg << ".\nUsage: claw clean [--cache | --all] [path]\n"; return 1;
                } else if (targetSeen) {
                    std::cerr << "claw clean: unexpected extra argument '" << arg << "'.\nUsage: claw clean [--cache | --all] [path]\n"; return 1;
                } else { targetSeen = true; target = arg; }
            }
            std::error_code targetEc;
            if (!fs::exists(target, targetEc)) {
                std::cerr << "claw clean: path does not exist: " << target.string() << "\n"; return 1;
            }
            fs::path root = fs::is_regular_file(target) ? target.parent_path() : target;
            if (root.empty()) root = ".";
            std::error_code ec; size_t removed = 0;
            const fs::path buildDir = root / "target" / "build";
            if (mode == "--cache") {
                const fs::path cacheDir = buildDir / "cache";
                if (fs::exists(cacheDir)) removed += fs::remove_all(cacheDir, ec);
            } else if (mode == "--all") {
                if (fs::exists(root / "target")) removed += fs::remove_all(root / "target", ec);
                if (fs::exists(root / "build")) removed += fs::remove_all(root / "build", ec);
            } else {
                for (const char* sub : {"debug", "release"}) {
                    if (fs::exists(root / "target" / sub)) removed += fs::remove_all(root / "target" / sub, ec);
                }
                if (fs::exists(root / "build")) removed += fs::remove_all(root / "build", ec);
            }
            if (ec) { std::cerr << "claw clean: failed to remove artifacts under " << root.string() << ": " << ec.message() << "\n"; return 1; }
            std::cout << "Removed " << removed << (removed == 1 ? " build artifact from " : " build artifacts from ") << buildDir.string() << "\n";
            return 0;
        }
        // fmt: idempotent brace-indent formatter, preserves strings/comments
        // text, and writes builtin type names in lowercase surface form.
        bool checkOnly = false; bool fmtTargetSeen = false; target = ".";
        for (int i = 2; i < argc; ++i) {
            const std::string_view arg(argv[i]);
            if (arg == "--check") {
                if (checkOnly) { std::cerr << "claw fmt: --check was given more than once.\nUsage: claw fmt [path] [--check]\n"; return 1; }
                checkOnly = true;
            } else if (!arg.empty() && arg.front() == '-') {
                std::cerr << "claw fmt: unknown option " << arg << ".\nUsage: claw fmt [path] [--check]\n"; return 1;
            } else if (fmtTargetSeen) {
                std::cerr << "claw fmt: unexpected extra argument '" << arg << "'.\nUsage: claw fmt [path] [--check]\n"; return 1;
            } else { fmtTargetSeen = true; target = arg; }
        }
        if (!fs::exists(target)) { std::cerr << "claw fmt: path does not exist: " << target.string() << "\n"; return 1; }
        std::vector<fs::path> files;
        if (fs::is_directory(target)) {
            for (const auto& e : fs::recursive_directory_iterator(target))
                if (e.is_regular_file() && e.path().extension() == ".cat") files.push_back(e.path());
        } else files.push_back(target);
        int changed = 0;
        for (const auto& file : files) {
            std::ifstream rawIn(file);
            if (!rawIn) { std::cerr << "claw fmt: cannot read file: " << file.string() << "\n"; return 1; }
            const std::string original((std::istreambuf_iterator<char>(rawIn)), std::istreambuf_iterator<char>());
            std::istringstream in(normalizeBuiltinTypeNames(original));
            std::string line, out; int depth = 0; bool blank = false;
            auto braceDelta = [](const std::string& l) {
                int d = 0; bool str = false;
                for (size_t i = 0; i < l.size(); ++i) {
                    if (l[i] == '"' && (i == 0 || l[i-1] != '\\')) str = !str;
                    if (str) continue;
                    if (l[i] == '/' && i + 1 < l.size() && l[i+1] == '/') break;
                    if (l[i] == '{') ++d; else if (l[i] == '}') --d;
                }
                return d;
            };
            while (std::getline(in, line)) {
                size_t b = line.find_first_not_of(" \t\r");
                std::string trimmed = b == std::string::npos ? "" : line.substr(b);
                while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t' || trimmed.back() == '\r')) trimmed.pop_back();
                if (trimmed.empty()) { if (!blank && !out.empty()) out += "\n"; blank = true; continue; }
                blank = false;
                int useDepth = depth - (trimmed[0] == '}' ? 1 : 0);
                if (useDepth < 0) useDepth = 0;
                out += std::string(useDepth * 4, ' ') + trimmed + "\n";
                depth += braceDelta(trimmed);
                if (depth < 0) depth = 0;
            }
            if (original != out) {
                ++changed;
                if (!checkOnly) { std::ofstream o(file); o << out; if (!o) { std::cerr << "claw fmt: cannot write file: " << file.string() << "\n"; return 1; } }
            }
        }
        std::cout << (checkOnly ? "Would format " : "Formatted ") << changed
                      << (changed == 1 ? " file\n" : " files\n");
        return (checkOnly && changed > 0) ? 1 : 0;
    }
    if (argc > 1 && std::string_view(argv[1]) == "init") {
        if (argc > 3 || (argc > 2 && std::string_view(argv[2]).rfind("-", 0) == 0)) {
            std::cerr << "Usage: claw init [folder]\n"; return 1;
        }
        const std::filesystem::path dir = argc > 2 ? argv[2] : ".";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec || !std::filesystem::is_directory(dir)) {
            std::cerr << "claw init: cannot create project folder: " << dir.string() << "\n"; return 1;
        }
        const auto manifest = dir / "claw.toml";
        const auto entry = dir / "src" / "main.cat";
        if (std::filesystem::exists(manifest)) {
            std::cerr << "claw init: " << manifest.string() << " already exists; this folder is already a Claw project.\n";
            return 1;
        }
        std::string name = std::filesystem::absolute(dir).filename().string();
        if (name.empty()) name = "app";
        std::filesystem::create_directories(dir / "src", ec);
        if (ec || !std::filesystem::is_directory(dir / "src")) { std::cerr << "claw init: cannot create folder: " << (dir / "src").string() << "\n"; return 1; }
        { std::ofstream out(manifest); out << "[project]\nname = \"" << name << "\"\nversion = \"0.1.0\"\nedition = \"2025\"\nlicense = \"MIT\"\nentry = \"src/main.cat\"\n\n[dependencies]\n"; if (!out) { std::cerr << "claw init: cannot write file: " << manifest.string() << "\n"; return 1; } }
        if (!std::filesystem::exists(entry)) {
            std::ofstream out(entry);
            out << "fn main() -> Int32 {\n    println(\"Hello, Cat!\")\n    return 0\n}\n";
            if (!out) { std::cerr << "claw init: cannot write file: " << entry.string() << "\n"; return 1; }
        }
        std::cout << "Created project " << name << " (" << manifest.string() << ", " << entry.string() << ")\n";
        return 0;
    }
    if (argc < 3 && !isRun) {
        if (requestedBuild) {
            printBuildError("Usage: claw build [--release] [--native-backend=<backend>] <input> [output]");
            printBuildFailure("<input>");
        } else {
            printUsage(true);
        }
        return 1;
    }

    const std::string rawCommand = argv[1];
    const std::string command = canonicalizeCommand(rawCommand);
    if (command.empty()) {
        std::cerr << "error: unknown command '" << rawCommand << "'\n";
        printUsage(true);
        return 1;
    }
    claw::driver::NativeBuildProfile buildProfile = claw::driver::NativeBuildProfile::Debug;
    // Product default (Setya, 13 Dec 2026): llvm-direct-lld, no
    // external clang, the only backend. Any other
    // --native-backend value is an unknown build option below.
    std::vector<std::string> positional;
    bool backendFlagSeen = false;
    bool releaseFlagSeen = false;
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        const bool isBackendFlag = command == "build" &&
            arg == "--native-backend=llvm-direct-lld";
        if (command == "build" && arg == "--release" && releaseFlagSeen) {
            printBuildError("option --release was given more than once");
            printBuildFailure(positional.empty() ? "<input>" : positional[0]);
            return 1;
        } else if (isBackendFlag && backendFlagSeen) {
            // A wrapper appending its own backend must not silently
            // change the toolchain the user asked for.
            printBuildError("option " + std::string(arg) +
                            " was given more than once (--native-backend may be given only once)");
            printBuildFailure(positional.empty() ? "<input>" : positional[0]);
            return 1;
        } else if (command == "build" && arg == "--release") {
            releaseFlagSeen = true;
            buildProfile = claw::driver::NativeBuildProfile::Release;
        } else if (command == "build" && arg == "--native-backend=llvm-direct-lld") {
            backendFlagSeen = true;
        } else if (command == "build" && arg.size() > 1 && arg.front() == '-') {
            printBuildError("unknown build option " + std::string(arg));
            printBuildFailure(positional.empty() ? "<input>" : positional[0]);
            return 1;
        } else {
            positional.emplace_back(arg);
        }
    }
    if ((!isRun && positional.empty()) || positional.size() > 2 ||
        (command != "build" && positional.size() > 1)) {
        if (command == "build") {
            printBuildError("Usage: claw build [--release] [--native-backend=<backend>] <input> [output]");
            printBuildFailure(positional.empty() ? "<input>" : positional[0]);
        } else {
            printUsage(true);
        }
        return 1;
    }
#ifndef CLAW_ENABLE_LLVM_OBJECT
    if (command == "build") {
        // Frontend-only variant: reject build/run early, after
        // command-line parsing and before progress or semantic
        // analysis. Check/fmt/doc/mir-check/validate/hir/mir/lir/
        // init/clean keep working in this build; claw llvm does
        // not (Fase 4: IR inspection uses the direct builder).
        printFrontendOnlyBuildRejection();
        printBuildFailure(positional.empty() ? "<input>" : positional[0]);
        return 1;
    }
    if (command == "llvm") {
        printFrontendOnlyLlvmRejection();
        return 1;
    }
#endif
    std::string filepath = positional.empty() ? "." : positional[0];
    if (isRun) {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path target = filepath;
        if (fs::is_directory(target, ec)) {
            if (fs::exists(target / "claw.toml")) {
                filepath = fs::absolute(target).lexically_normal().string();
            } else {
                std::vector<fs::path> sources;
                for (const auto& e : fs::recursive_directory_iterator(target, ec)) {
                    if (e.is_regular_file() && e.path().extension() == ".cat") sources.push_back(e.path());
                }
                if (sources.size() == 1) {
                    filepath = sources.front().string();
                } else {
                    std::cerr << "claw run: no claw.toml in " << target.string()
                              << ", and " << sources.size() << " .cat files found, so the entry point is unknown.\n"
                              << "Hint: run `claw init " << target.string()
                              << "` to create a project (claw.toml + main.cat), or run a single file: `claw run file.cat`.\n";
                    return 1;
                }
            }
        }
    }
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
    // Warnings are collected but emitted late, exactly once: after
    // the primary diagnostics when a later stage rejects the
    // program, or just before the success output when nothing does.
    // That covers both families: project warnings (dead code
    // CAT0301, doc CAT0007, shared-in-root-main) collected once the
    // project loads, and per-unit semantic warnings (CAT0106
    // non-final expression, CAT0118 deprecated call) collected as
    // each unit is analyzed. Emitting (and, in a release build,
    // promoting) project warnings up front used to return before
    // semantic/ownership/MIR analysis ran, so a release build with
    // dead code plus a type or borrow error reported only CAT0301
    // and hid the real error; per-unit semantic warnings used to
    // print during analysis and never promoted at all, so a release
    // build succeeded past them. The order is now deterministic in
    // every mode: stage errors first (coded, with span and tutor
    // help), then the semantic warnings in unit analysis order,
    // then the project warnings -- all promoted to errors with the
    // CAT0008 summary last in a release build, plain warnings
    // otherwise.
    std::vector<claw::frontend::Diagnostic> projectWarnings;
    std::vector<claw::frontend::Diagnostic> semanticWarnings;
    bool projectWarningsEmitted = false;
    const bool releaseBuild = command == "build" &&
        buildProfile == claw::driver::NativeBuildProfile::Release;
    const auto emitProjectWarnings = [&]() {
        if (projectWarningsEmitted ||
            (projectWarnings.empty() && semanticWarnings.empty())) {
            projectWarningsEmitted = true;
            return;
        }
        projectWarningsEmitted = true;
        buildProgress.beforeMessage();
        std::vector<claw::frontend::Diagnostic> allWarnings =
            semanticWarnings;
        allWarnings.insert(allWarnings.end(), projectWarnings.begin(),
                           projectWarnings.end());
        if (!releaseBuild) {
            std::cerr << formatDiagnosticsWithSources(
                             allWarnings, diagnosticPath, source,
                             command == "build")
                      << "\n";
            return;
        }
        // Release treats warnings as errors: show them as errors,
        // and name dead code (CAT0301) explicitly so it is clear
        // it must be fixed, not merely noted, before release.
        auto releaseDiagnostics = std::move(allWarnings);
        bool hasDeadCode = false;
        for (auto& diagnostic : releaseDiagnostics) {
            if (diagnostic.stage == "dead-code") hasDeadCode = true;
            diagnostic.severity = claw::frontend::DiagnosticSeverity::Error;
        }
        std::cerr << formatDiagnosticsWithSources(releaseDiagnostics, diagnosticPath, source, true) << "\n";
        if (hasDeadCode) {
            std::cerr << "error[CAT0008]: warnings are treated as errors in a release build, and dead code (CAT0301) must be fixed before release. Hint: fix the diagnostics above, or build without --release while iterating.\n";
        } else {
            std::cerr << "error[CAT0008]: warnings are treated as errors in a release build. Hint: fix the warnings above, or build without --release while iterating.\n";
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
            if (!std::filesystem::is_regular_file(openedPath) || openedPath.extension() != ".cat") {
                std::cerr << "claw doc expects a regular .cat source file.\n";
                return 1;
            }

            claw::frontend::Lexer lexer(source);
            claw::frontend::Parser parser(lexer.tokenize());
            auto module = parser.parseFile();
            auto warnings = attachPath(module->warnings, openedPath);
            if (!warnings.empty()) {
                std::cerr << formatDiagnosticsWithSources(warnings, diagnosticPath, source, command == "build") << "\n";
            }
            std::cout << renderDocumentation(*module);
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
            auto sema = std::make_unique<claw::frontend::SemanticAnalyzer>(unit.importedBindings, project.target);
            // Collect, do not print yet: emitProjectWarnings emits
            // these after any stage error (and promotes them in a
            // release build), exactly once. A unit whose analysis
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

        validateEntryPoint(project, *analyzers[project.entryIndex], command == "validate" || command == "build");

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

        if (command == "check" || command == "mir" || command == "mir-check" || command == "lir" || command == "llvm" || command == "build") {
            std::vector<claw::frontend::MirUnitView> units;
            units.reserve(project.units.size());
            for (size_t i = 0; i < project.units.size(); ++i) {
                units.push_back(claw::frontend::MirUnitView{project.units[i].ast.get(), analyzers[i].get(), &ownershipCheckers[i]->result(), project.units[i].path.string()});
            }

            const bool emitWholeProject = project.structuredPackage &&
                project.units[project.entryIndex].path.filename() == "main.cat" &&
                project.units[project.entryIndex].path.parent_path().lexically_normal() == project.packageRoot.lexically_normal();

            if (command == "check") {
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
                const auto program = claw::frontend::buildMirProgram(
                    project.units[project.entryIndex].ast->name, units);
                claw::frontend::mir_analysis::enforceMirCheck(program);
                emitProjectWarnings();
                std::cout << "Check passed for module: "
                          << project.units[project.entryIndex].ast->name
                          << "\n";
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
                // Fase 4: inspection prints exactly what the default
                // build lowers -- same LIR, same admission, same
                // direct builder, debug profile. A form admission
                // rejects is rejected here with the same diagnostic,
                // never displayed as if it could be built.
                const auto lir = claw::frontend::buildLirProgram(
                    project.units[project.entryIndex].ast->name, units);
                std::string irText;
                try {
                    irText = claw::codegen::emitDirectNativeIr(
                        lir, false, claw::driver::moduleSourcePaths(project));
                } catch (const std::exception& error) {
                    const std::string message = error.what();
                    if (message.rfind("unsupported for native compilation:", 0) != 0) {
                        throw;
                    }
                    throw std::runtime_error(
                        message + " The 'llvm-direct-lld' backend (the default) "
                        "supports a defined subset of the language today; this "
                        "program uses something outside that subset. No "
                        "fallback was attempted.");
                }
                emitProjectWarnings();
                std::cout << irText;
#endif
            } else {
                if (releaseBuild &&
                    (!projectWarnings.empty() || !semanticWarnings.empty())) {
                    // The release gate (warnings, dead code CAT0301
                    // and per-unit semantic warnings included, are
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
                            message + " The 'llvm-direct-lld' backend (the default) "
                            "supports a defined subset of the language today; this "
                            "program uses something outside that subset. No "
                            "fallback was attempted.");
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
                const auto builtPath = claw::driver::buildNativeExecutable(
                    project,
                    project.units[project.entryIndex].ast->name,
                    units,
                    outputPath,
                    buildProfile,
                    [&buildProgress](claw::driver::NativeBuildStage stage) {
                        buildProgress.stage(stage);
                    },
                    [&buildProgress]() { buildProgress.beforeMessage(); });
                const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - buildStarted).count();
                if (project.structuredPackage) {
                    namespace fs = std::filesystem;
                    const fs::path infoDir = builtPath.parent_path() / "build-info";
                    std::error_code ec;
                    fs::create_directories(builtPath.parent_path() / "deps", ec);
                    fs::create_directories(builtPath.parent_path() / "examples", ec);
                    fs::create_directories(infoDir, ec);
                    for (const char* sub : {"target/build/cache/source","target/build/cache/dependency","target/build/cache/metadata","target/build/intermediate/ast","target/build/intermediate/hir","target/build/intermediate/mir","target/build/intermediate/lir","target/build/objects","target/build/diagnostics","target/build/fingerprints","target/build/incremental"})
                        fs::create_directories(project.packageRoot / sub, ec);
                    if (buildProfile == claw::driver::NativeBuildProfile::Debug)
                        fs::create_directories(builtPath.parent_path() / "symbols", ec);
                    { std::ofstream o(infoDir / "build.json"); o << "{\"name\":\"" << projectName << "\",\"profile\":\"" << (buildProfile == claw::driver::NativeBuildProfile::Release ? "release" : "debug") << "\",\"entry\":\"" << (project.config.has_value() && !project.config->entry.empty() ? project.config->entry : "main.cat") << "\"}\n"; }
                    { std::ofstream o(infoDir / "compiler-version");
#ifndef CLAW_VERSION
#define CLAW_VERSION "unknown"
#endif
                      o << CLAW_VERSION << "\n"; }
                    { std::ofstream o(infoDir / "dependency-info");
                      if (project.config.has_value()) for (const auto& [n, v] : project.config->dependencies) o << n << " " << v << "\n"; }
                }
                // Debug warnings surface here, after a successful
                // build and before Completed: a failed build reports
                // its error first (see the catch blocks below).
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
                    const std::string cmd = "\"" + absoluteBuilt.string() + "\"";
                    const int rc = std::system(cmd.c_str());
                    return rc == 0 ? 0 : 1;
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
        if (command == "validate") {
            emitProjectWarnings();
            std::cout << "Workspace graph validated";
            if (project.config.has_value()) {
                std::cout << " for project " << project.config->name
                          << " (edition " << project.config->edition << ")";
            }
            std::cout << ", entry module: "
                      << project.units[project.entryIndex].ast->name << "\n";
            return 0;
        }

        emitProjectWarnings();
        std::cout << "Check passed for module: " << project.units[project.entryIndex].ast->name
                  << "\n";
    } catch (const claw::frontend::DiagnosticError& e) {
        // Primary stage errors first, then the project warnings
        // (promoted errors in a release build): dead code neither
        // hides the real error nor is swallowed by it, and the
        // once-only emitter keeps either from being duplicated.
        buildProgress.beforeMessage();
        std::cerr << formatDiagnosticsWithSources(e.diagnostics(), diagnosticPath, source, command == "build") << "\n";
        emitProjectWarnings();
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
