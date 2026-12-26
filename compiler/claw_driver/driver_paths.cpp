#include "claw_driver/driver_internal.h"

#include "claw_frontend/diagnostics/diagnostics.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {

std::string maybeConvertMsysPath(std::string_view rawPath) {
#if defined(_WIN32)
    if (rawPath.size() < 4 || rawPath[0] != '/' || rawPath[2] != '/' ||
        !std::isalpha(static_cast<unsigned char>(rawPath[1]))) {
        return {};
    }

    std::string converted;
    converted += static_cast<char>(std::toupper(static_cast<unsigned char>(rawPath[1])));
    converted += ':';
    converted += '/';

    for (size_t i = 3; i < rawPath.size(); ++i) {
        converted += rawPath[i];
    }

    return converted;
#else
    return {};
#endif
}

std::filesystem::path resolveOutputPath(std::string_view rawPath) {
    const std::string msysConverted = maybeConvertMsysPath(rawPath);
    return std::filesystem::path(msysConverted.empty() ? std::string(rawPath) : msysConverted);
}

std::vector<std::filesystem::path> buildCandidatePaths(const std::string& rawPath) {
    std::vector<std::filesystem::path> candidates;
    candidates.emplace_back(rawPath);

    const std::string msysConverted = maybeConvertMsysPath(rawPath);
    if (!msysConverted.empty() && msysConverted != rawPath) {
        candidates.emplace_back(msysConverted);
    }

    return candidates;
}

bool isMissingPathError(const std::error_code& ec) {
    return ec == std::make_error_code(std::errc::no_such_file_or_directory) ||
           ec == std::make_error_code(std::errc::not_a_directory);
}

std::string describePathKind(const std::filesystem::path& path) {
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    if (!exists) {
        if (!ec || isMissingPathError(ec)) {
            return "missing";
        }
        return std::string("status unavailable: ") + ec.message();
    }

    const auto status = std::filesystem::symlink_status(path, ec);
    if (ec) {
        return std::string("status unavailable: ") + ec.message();
    }
    if (std::filesystem::is_regular_file(status)) {
        return "regular file";
    }
    if (std::filesystem::is_directory(status)) {
        return "directory";
    }
    if (std::filesystem::is_symlink(status)) {
        return "symlink";
    }
    return "other";
}

bool resolveInputPath(
    const std::string& rawPath,
    std::filesystem::path* resolvedPath,
    std::vector<std::filesystem::path>* triedPaths) {
    const auto candidates = buildCandidatePaths(rawPath);
    if (triedPaths) {
        *triedPaths = candidates;
    }

    for (const auto& candidate : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            if (resolvedPath) {
                *resolvedPath = candidate;
            }
            return true;
        }
    }

    return false;
}

void printOpenFailure(const std::string& rawPath, const std::vector<std::filesystem::path>& triedPaths) {
    // Coded and honest (CAT0003, module loading): a missing
    // input is an input error on every verb -- including
    // `claw llvm --release missing.cat` and the frontend-only
    // variant, where it must not be covered up by a backend
    // rejection (integration batch 30).
    const std::string header = "error[CAT0003]: input path not found: '" +
                               rawPath + "'";
    std::cerr << (diagnosticColorEnabled()
                      ? "\033[1;31merror[CAT0003]:\033[0m" +
                            header.substr(std::string("error[CAT0003]:").size())
                      : header)
              << "\n";
    std::cerr << "  requested path: " << rawPath << "\n";

    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    std::cerr << "  current working directory: "
              << (ec ? std::string("<unavailable: ") + ec.message() + ">" : cwd.string())
              << "\n";

    for (size_t i = 0; i < triedPaths.size(); ++i) {
        const auto& tried = triedPaths[i];
        std::error_code absEc;
        const auto absolute = std::filesystem::absolute(tried, absEc);
        std::error_code existsEc;
        const bool exists = std::filesystem::exists(tried, existsEc);

        std::cerr << "  tried path[" << i << "]: " << tried.string() << "\n";
        std::cerr << "    absolute: "
                  << (absEc ? std::string("<unavailable: ") + absEc.message() + ">" : absolute.string())
                  << "\n";
        std::cerr << "    exists: ";
        if (existsEc && !isMissingPathError(existsEc)) {
            std::cerr << "unknown: " << existsEc.message() << "\n";
        } else {
            std::cerr << (exists ? "yes" : "no") << "\n";
        }
        std::cerr << "    kind: " << describePathKind(tried) << "\n";
    }

    std::cerr << "  hint: pass a path relative to the current working directory, or an absolute path.\n";
    if (!maybeConvertMsysPath(rawPath).empty()) {
        std::cerr << "  hint: the path looked like an MSYS-style path, so the Windows form was tried as well.\n";
    }
}

std::string readFileBestEffort(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return {};
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

std::string formatDiagnosticsWithSources(
    const std::vector<claw::frontend::Diagnostic>& diagnostics,
    std::string_view fallbackPath,
    std::string_view fallbackSource,
    bool compact) {
    std::unordered_map<std::string, std::string> sourceCache;
    sourceCache[std::string(fallbackPath)] = std::string(fallbackSource);

    std::ostringstream out;
    const size_t shown = std::min(
        diagnostics.size(), claw::frontend::kMaxPrintedDiagnostics);
    for (size_t i = 0; i < shown; ++i) {
        const auto& diagnostic = diagnostics[i];
        const std::string effectivePath = diagnostic.path.empty() ? std::string(fallbackPath) : diagnostic.path;
        if (sourceCache.find(effectivePath) == sourceCache.end()) {
            sourceCache[effectivePath] = readFileBestEffort(effectivePath);
        }
        if (i > 0) {
            out << "\n\n";
        }
        out << (compact ? claw::frontend::formatBuildDiagnostic(diagnostic, fallbackPath, sourceCache[effectivePath])
                       : claw::frontend::formatDiagnostic(diagnostic, fallbackPath, sourceCache[effectivePath]));
    }
    if (diagnostics.size() > shown) {
        bool anyError = false;
        for (size_t i = shown; i < diagnostics.size(); ++i) {
            anyError = anyError || diagnostics[i].severity ==
                claw::frontend::DiagnosticSeverity::Error;
        }
        out << "\n\n" << claw::frontend::suppressedDiagnosticsNote(
            diagnostics.size() - shown, anyError);
    }
    std::string formatted = out.str();
    if (!diagnosticColorEnabled()) {
        return formatted;
    }

    {
        std::ostringstream colored;
        std::istringstream lines(formatted);
        std::string line;
        while (std::getline(lines, line)) {
            auto paint_header = [&](const char* prefix, const char* color) {
                if (line.rfind(prefix, 0) == 0) {
                    const size_t close = line.find("]:");
                    if (close != std::string::npos) line = std::string(color) + line.substr(0, close + 2) + "\033[0m" + line.substr(close + 2);
                    else line = std::string(color) + line + "\033[0m";
                    return true;
                }
                return false;
            };
            if (!paint_header("error[", "\033[1;31m") && !paint_header("warning[", "\033[1;38;5;214m")) {
                if (line.rfind(" = help:", 0) == 0) line = "\033[36m = help:\033[0m" + line.substr(8);
                else if (line.rfind(" = note:", 0) == 0) line = "\033[2;34m" + line + "\033[0m";
            }
            colored << line << '\n';
        }
        return colored.str();
    }
}

std::vector<claw::frontend::Diagnostic> attachPath(
    std::vector<claw::frontend::Diagnostic> diagnostics,
    const std::filesystem::path& path) {
    for (auto& diagnostic : diagnostics) {
        if (diagnostic.path.empty()) {
            diagnostic.path = path.string();
        }
    }
    return diagnostics;
}

} // namespace driver_detail

} // namespace claw::driver
