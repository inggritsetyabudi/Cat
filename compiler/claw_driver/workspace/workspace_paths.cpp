#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_frontend/lexer/lexer.h"
#include "claw_frontend/parser/parser.h"

#include <fstream>
#include <sstream>
#include <utility>

namespace claw::workspace {

using namespace claw::frontend;
using namespace workspace_detail;

std::filesystem::path ProjectLoader::normalizePath(const std::filesystem::path& path) const {
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(path, ec);
    return (ec ? path : absolute).lexically_normal();
}

// A project is exactly a folder containing claw.toml. There
// is no second manifest spelling (claw.yaml, project.toml,
// ... were archive-design names, deleted rather than kept as
// a parallel form) and root main.cat alone does not make a
// folder a project: without claw.toml only a single .cat
// file is loaded.
bool ProjectLoader::hasProjectManifest(const std::filesystem::path& dir) const {
    std::error_code ec;
    return std::filesystem::is_regular_file(dir / "claw.toml", ec);
}

// Nearest ancestor (starting at startDir itself) that is a
// project root. Nearest wins, so a nested project inside a
// project is its own root and a module file belongs to the
// innermost project containing it.
std::optional<std::filesystem::path> ProjectLoader::findProjectRoot(const std::filesystem::path& startDir) const {
    auto current = normalizePath(startDir);

    while (!current.empty()) {
        if (hasProjectManifest(current)) {
            return current;
        }
        if (current == current.root_path()) {
            break;
        }
        current = current.parent_path();
    }

    return std::nullopt;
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
