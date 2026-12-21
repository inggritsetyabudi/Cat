#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_frontend/lexer/lexer.h"
#include "claw_frontend/parser/parser.h"

#include <array>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

std::filesystem::path ProjectLoader::normalizePath(const std::filesystem::path& path) const {
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec);
    return (ec ? path : absolute).lexically_normal();
}

std::optional<std::filesystem::path> ProjectLoader::findWorkspaceRoot(const std::filesystem::path& startDir) const {
    auto current = normalizePath(startDir);

    while (!current.empty()) {
        if (std::filesystem::exists(current / "main.cat")) {
            return current;
        }
        if (current == current.root_path()) {
            break;
        }
        current = current.parent_path();
    }

    return std::nullopt;
}

std::optional<std::filesystem::path> ProjectLoader::detectWorkspaceConfig(const std::filesystem::path& rootDir) const {
    static const std::array<const char*, 6> preferredNames = {
        "claw.toml",
        "claw.yaml",
        "claw.yml",
        "project.toml",
        "project.yaml",
        "project.yml",
    };

    for (const auto* name : preferredNames) {
        const auto candidate = normalizePath(rootDir / name);
        if (std::filesystem::exists(candidate) && std::filesystem::is_regular_file(candidate)) {
            return candidate;
        }
    }

    return std::nullopt;
}

bool ProjectLoader::isSupportedConfigFile(const std::filesystem::path& path) const {
    const auto extension = path.extension().string();
    return extension == ".toml" || extension == ".yaml" || extension == ".yml";
}

std::string ProjectLoader::readFileText(const std::filesystem::path& path) const {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        throwDiagnostic(path, "module", "Failed to open source file.");
    }

    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

std::unique_ptr<ModuleDecl> ProjectLoader::parseSourceFile(
    const std::filesystem::path& path,
    const std::string& source) const {
    try {
        Lexer lexer(source);
        Parser parser(lexer.tokenize());
        return parser.parseFile();
    } catch (const DiagnosticError& error) {
        std::vector<Diagnostic> diagnostics = error.diagnostics();
        for (auto& diagnostic : diagnostics) {
            diagnostic.path = path.string();
        }
        throw DiagnosticError(error.what(), std::move(diagnostics));
    }
}

void ProjectLoader::throwDiagnostic(
    const std::filesystem::path& path,
    const std::string& stage,
    const std::string& message,
    SourceSpan span) const {
    Diagnostic diagnostic;
    diagnostic.stage = stage;
    diagnostic.message = message;
    diagnostic.span = span;
    diagnostic.path = path.string();
    throw DiagnosticError(message, std::vector<Diagnostic>{diagnostic});
}

[[noreturn]] void ProjectLoader::throwDiagnostics(std::vector<Diagnostic> diagnostics) const {
    throw DiagnosticError(
        "Project loading failed with " + std::to_string(diagnostics.size()) + " errors.",
        std::move(diagnostics));
}

} // namespace claw::workspace
